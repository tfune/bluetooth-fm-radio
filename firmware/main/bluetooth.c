#include <stdlib.h>
#include "nvs.h"
#include <string.h>
#include "esp_timer.h"
#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_avrc_api.h"
#include "bluetooth.h"
#include "audio.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_bt_api.h"
#include "esp_log.h"
#include "esp_a2dp_api.h"

static const char *TAG = "BLUETOOTH";
static uint32_t dropped_audio_chunks = 0;

// AVRCP is optional for audio. Only the application task sends commands.
static atomic_bool remote_ready;
static atomic_bool streaming;
static atomic_bool connected;

bool bluetooth_connected(void) {
    return atomic_load(&connected);
}

static QueueHandle_t playback_status;
static bool controller_initialized;

// The stack owns attribute bytes only until remote_event returns.
static portMUX_TYPE track_lock = portMUX_INITIALIZER_UNLOCKED;
static radio_track_t track;
static atomic_bool query_caps, request_track, arm_track;

static void clear_track(void) {
    portENTER_CRITICAL(&track_lock);
    track.title[0] = track.artist[0] = 0;
    portEXIT_CRITICAL(&track_lock);
}

static void store_attribute(const esp_avrc_ct_cb_param_t *p) {
    const uint8_t id = p->meta_rsp.attr_id;
    if (id != ESP_AVRC_MD_ATTR_TITLE && id != ESP_AVRC_MD_ATTR_ARTIST) return;
    char *field = id == ESP_AVRC_MD_ATTR_TITLE ? track.title : track.artist;
    int len = p->meta_rsp.attr_length;
    if (!p->meta_rsp.attr_text || len < 0) len = 0;
    if (len >= (int)sizeof(track.title)) len = sizeof(track.title) - 1;
    portENTER_CRITICAL(&track_lock);
    if (len) memcpy(field, p->meta_rsp.attr_text, len);
    field[len] = 0;
    portEXIT_CRITICAL(&track_lock);
}

static void remote_event(esp_avrc_ct_cb_event_t event, esp_avrc_ct_cb_param_t *param) {
    switch (event) {
        case ESP_AVRC_CT_CONNECTION_STATE_EVT:
            clear_track();
            atomic_store(&arm_track, false);
            atomic_store(&query_caps, param->conn_stat.connected);
            atomic_store(&request_track, param->conn_stat.connected);
            atomic_store(&remote_ready, param->conn_stat.connected);
            ESP_LOGI(TAG, "AVRCP %s", param->conn_stat.connected ? "connected" : "disconnected");
            break;
        case ESP_AVRC_CT_GET_RN_CAPABILITIES_RSP_EVT:
            if (esp_avrc_rn_evt_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_TEST,
                    &param->get_rn_caps_rsp.evt_set, ESP_AVRC_RN_TRACK_CHANGE)) {
                atomic_store(&arm_track, true);
            }
            break;
        case ESP_AVRC_CT_CHANGE_NOTIFY_EVT:
            if (param->change_ntf.event_id == ESP_AVRC_RN_TRACK_CHANGE) {
                clear_track();
                atomic_store(&request_track, true);
                atomic_store(&arm_track, true);
            }
            break;
        case ESP_AVRC_CT_METADATA_RSP_EVT:
            if (atomic_load(&remote_ready)) store_attribute(param);
            break;
        case ESP_AVRC_CT_PLAY_STATUS_RSP_EVT:
            xQueueOverwrite(playback_status, &param->play_status_rsp.play_status);
            break;
        case ESP_AVRC_CT_PASSTHROUGH_RSP_EVT:
            if (param->psth_rsp.rsp_code != ESP_AVRC_RSP_ACCEPT) {
                ESP_LOGW(TAG, "AVRCP key response %d", param->psth_rsp.rsp_code);
            }
            break;
        default:
            break;
    }
}

static esp_err_t remote_init(void) {
    playback_status = xQueueCreate(1, sizeof(esp_avrc_playback_stat_t));
    if (!playback_status) return ESP_ERR_NO_MEM;
    esp_err_t ret = esp_avrc_ct_register_callback(remote_event);
    if (ret == ESP_OK) ret = esp_avrc_ct_init();
    controller_initialized = ret == ESP_OK;
    if (!controller_initialized) {
        vQueueDelete(playback_status);
        playback_status = NULL;
    }
    return ret;
}

static uint8_t next_label(void) {
    static uint8_t label;
    // Label 15 is reserved for the long-lived track notification.
    label = (label + 1) % 15;
    return label;
}

void bluetooth_track(radio_track_t *out) {
    static bool subscribed;
    static int64_t next_poll;
    if (!atomic_load(&remote_ready) || !bluetooth_connected()) {
        *out = (radio_track_t){0};
        return;
    }
    if (atomic_exchange(&query_caps, false)) {
        subscribed = false;
        esp_avrc_ct_send_get_rn_capabilities_cmd(next_label());
    }
    if (atomic_exchange(&arm_track, false)) {
        subscribed = esp_avrc_ct_send_register_notification_cmd(
            15, ESP_AVRC_RN_TRACK_CHANGE, 0) == ESP_OK;
    }
    portENTER_CRITICAL(&track_lock);
    *out = track;
    portEXIT_CRITICAL(&track_lock);

    // Poll only while streaming without notifications or missing both fields.
    int64_t now = esp_timer_get_time();
    bool poll = !subscribed || (!out->title[0] && !out->artist[0]);
    if (atomic_exchange(&request_track, false) ||
        (poll && atomic_load(&streaming) && now >= next_poll)) {
        esp_err_t ret = esp_avrc_ct_send_metadata_cmd(next_label(),
            ESP_AVRC_MD_ATTR_TITLE | ESP_AVRC_MD_ATTR_ARTIST);
        if (ret != ESP_OK) {
            subscribed = false;
            ESP_LOGW(TAG, "Track request failed: %s", esp_err_to_name(ret));
        }
        next_poll = now + 5000000;
    }
}

esp_err_t bluetooth_toggle_playback(void) {
    if (!atomic_load(&remote_ready)) return ESP_ERR_INVALID_STATE;
    // Some phones keep A2DP streaming silence after pause. Prefer phone status.
    esp_avrc_playback_stat_t status;
    xQueueReset(playback_status);
    bool playing = atomic_load(&streaming);
    if (esp_avrc_ct_send_get_play_status_cmd(next_label()) == ESP_OK &&
        xQueueReceive(playback_status, &status, pdMS_TO_TICKS(250)) == pdTRUE &&
        status != ESP_AVRC_PLAYBACK_ERROR) {
        playing = status != ESP_AVRC_PLAYBACK_PAUSED && status != ESP_AVRC_PLAYBACK_STOPPED;
    }
    if (!atomic_load(&remote_ready)) return ESP_ERR_INVALID_STATE;
    uint8_t key = playing ? ESP_AVRC_PT_CMD_PAUSE : ESP_AVRC_PT_CMD_PLAY;
    esp_err_t ret = esp_avrc_ct_send_passthrough_cmd(next_label(), key, ESP_AVRC_PT_CMD_STATE_PRESSED);
    if (ret != ESP_OK) return ret;
    vTaskDelay(pdMS_TO_TICKS(60));
    if (!atomic_load(&remote_ready)) return ESP_ERR_INVALID_STATE;
    ret = esp_avrc_ct_send_passthrough_cmd(next_label(), key, ESP_AVRC_PT_CMD_STATE_RELEASED);
    if (ret == ESP_OK) ESP_LOGI(TAG, "AVRCP sent %s", playing ? "PAUSE" : "PLAY");
    return ret;
}

// Callbacks only publish link state. The application task owns NVS and retry timing.
static portMUX_TYPE link_lock = portMUX_INITIALIZER_UNLOCKED;
static struct {
    bool ready, busy, remember, restart, allowed;
    esp_bd_addr_t peer;
} link = { .allowed = true };

static void link_event(const esp_a2d_cb_param_t *p) {
    const int state = p->conn_stat.state;
    portENTER_CRITICAL(&link_lock);
    link.busy = state != ESP_A2D_CONNECTION_STATE_DISCONNECTED;
    if (state == ESP_A2D_CONNECTION_STATE_CONNECTED) {
        memcpy(link.peer, p->conn_stat.remote_bda, sizeof(link.peer));
        link.remember = true;
        link.allowed = false;
        link.restart = false;
    } else if (!link.busy && atomic_load(&connected)) {
        // A failed outbound attempt never reached CONNECTED. Keep its retry budget.
        link.allowed = p->conn_stat.disc_rsn == ESP_A2D_DISC_RSN_ABNORMAL;
        link.restart = link.allowed;
    }
    portEXIT_CRITICAL(&link_lock);
}

static esp_err_t saved_peer(esp_bd_addr_t peer, bool write) {
    nvs_handle_t handle;
    esp_err_t ret = nvs_open("radio", write ? NVS_READWRITE : NVS_READONLY, &handle);
    if (ret != ESP_OK) return ret;
    size_t size = sizeof(esp_bd_addr_t);
    if (write) {
        ret = nvs_set_blob(handle, "last_a2dp", peer, size);
        if (ret == ESP_OK) ret = nvs_commit(handle);
    } else {
        ret = nvs_get_blob(handle, "last_a2dp", peer, &size);
        if (ret == ESP_OK && size != sizeof(esp_bd_addr_t)) ret = ESP_ERR_INVALID_SIZE;
    }
    nvs_close(handle);
    return ret;
}

static bool bonded_peer(esp_bd_addr_t target) {
    int count = esp_bt_gap_get_bond_device_num();
    if (count <= 0) return false;
    esp_bd_addr_t *list = calloc(count, sizeof(*list));
    if (!list) return false;
    bool found = false;
    if (esp_bt_gap_get_bond_device_list(&count, list) == ESP_OK) {
        if (count == 1) {
            // First boot after upgrading an already paired radio.
            memcpy(target, list[0], sizeof(*list));
            found = true;
        } else {
            for (int i = 0; i < count; ++i) {
                if (!memcmp(list[i], target, sizeof(*list))) {
                    found = true;
                    break;
                }
            }
        }
    }
    free(list);
    return found;
}

void bluetooth_service(void) {
    static bool loaded;
    static esp_bd_addr_t last;
    static unsigned attempts;
    static int64_t due;
    esp_bd_addr_t peer;
    portENTER_CRITICAL(&link_lock);
    bool ready = link.ready;
    bool remember = link.remember;
    bool restart = link.restart;
    bool idle = link.allowed && !link.busy;
    if (ready) {
        if (remember) memcpy(peer, link.peer, sizeof(peer));
        link.remember = link.restart = false;
    }
    portEXIT_CRITICAL(&link_lock);
    if (!ready) return;

    int64_t now = esp_timer_get_time();
    if (!loaded || restart) {
        attempts = 0;
        due = now + 2000000;
    }
    if (!loaded) {
        if (saved_peer(last, false) != ESP_OK) memset(last, 0, sizeof(last));
        loaded = true;
    }
    if (remember && memcmp(peer, last, sizeof(last))) {
        esp_err_t ret = saved_peer(peer, true);
        if (ret == ESP_OK) memcpy(last, peer, sizeof(last));
        else ESP_LOGW(TAG, "Could not save last phone: %s", esp_err_to_name(ret));
    }
    if (!idle || attempts >= 3 || now < due) return;
    memcpy(peer, last, sizeof(peer));
    if (!bonded_peer(peer)) {
        attempts = 3;
        ESP_LOGI(TAG, "No unique saved phone, waiting for manual connection");
        return;
    }
    // A phone may have initiated a connection during the bond lookup.
    portENTER_CRITICAL(&link_lock);
    idle = link.allowed && !link.busy && !link.remember;
    portEXIT_CRITICAL(&link_lock);
    if (!idle) return;
    ++attempts;
    due = now + 10000000;
    ESP_LOGI(TAG, "Bluetooth reconnect attempt %u/3", attempts);
    esp_err_t ret = esp_a2d_sink_connect(peer);
    if (ret != ESP_OK) ESP_LOGW(TAG, "Reconnect request failed: %s", esp_err_to_name(ret));
}

// Bluetooth GAP Callback
static void bluetooth_gap_callback(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param) {
    switch (event) {
        case ESP_BT_GAP_AUTH_CMPL_EVT:
            if (param->auth_cmpl.stat == ESP_BT_STATUS_SUCCESS) {
                ESP_LOGI(TAG, "Bluetooth authentication completed");
            } else {
                ESP_LOGE(TAG, "Bluetooth authentication failed");
            }
            break;

        default:
            break;
    }
}

// Bluetooth A2DP Callback
static void bluetooth_a2dp_callback(esp_a2d_cb_event_t event, esp_a2d_cb_param_t *param) {
    switch (event) {
        case ESP_A2D_CONNECTION_STATE_EVT:
            link_event(param);
            if (param->conn_stat.state == ESP_A2D_CONNECTION_STATE_CONNECTED) {
                atomic_store(&request_track, true);
                atomic_store(&connected, true);
                ESP_LOGI(TAG, "Bluetooth audio connected");
            }
            else if (param->conn_stat.state == ESP_A2D_CONNECTION_STATE_DISCONNECTED) {
                atomic_store(&connected, false);
                clear_track();
                atomic_store(&streaming, false);
                ESP_LOGI(TAG, "Bluetooth audio disconnected");
            }
            break;

        case ESP_A2D_PROF_STATE_EVT:
            if (param->a2d_prof_stat.init_state == ESP_A2D_INIT_SUCCESS) {
                portENTER_CRITICAL(&link_lock);
                link.ready = true;
                portEXIT_CRITICAL(&link_lock);
                ESP_LOGI(TAG, "A2DP sink initialized successfully");
            }
            break;

        case ESP_A2D_AUDIO_CFG_EVT:
            if (param->audio_cfg.mcc.type == ESP_A2D_MCT_SBC) {
                ESP_LOGI(TAG, "SBC codec configured successfully");

                uint8_t sample_freq = param->audio_cfg.mcc.cie.sbc_info.samp_freq;

                if (sample_freq & ESP_A2D_SBC_CIE_SF_44K) {
                    ESP_LOGI(TAG, "Sample rate: 44100 Hz");
                }
                else if (sample_freq & ESP_A2D_SBC_CIE_SF_48K) {
                    ESP_LOGI(TAG, "Sample rate: 48000 Hz");
                }
                else {
                    ESP_LOGW(TAG, "Unexpected sample rate");
                }
            }

            break;

        case ESP_A2D_AUDIO_STATE_EVT:
            atomic_store(&streaming, param->audio_stat.state == ESP_A2D_AUDIO_STATE_STARTED);
            if (param->audio_stat.state == ESP_A2D_AUDIO_STATE_STARTED) {
                atomic_store(&request_track, true);
                ESP_LOGI(TAG, "Bluetooth audio streaming started");
            }
            else if (param->audio_stat.state == ESP_A2D_AUDIO_STATE_SUSPEND) {
                ESP_LOGI(TAG, "Bluetooth audio streaming suspended");
            }
            break;

        default:
            break;
    }
}

// Bluetooth PCM Audio Callback
static void bluetooth_audio_callback(const uint8_t *data, uint32_t len) {
    static uint32_t callback_count = 0;
    if (len == 0) {
        return;
    }

    callback_count++;

    if (callback_count % 500 == 0) {
        ESP_LOGI(TAG, "PCM: callbacks: %lu, bytes: %lu, dropped: %lu",
                (unsigned long)callback_count,
                (unsigned long)len,
                (unsigned long)dropped_audio_chunks);
    }

    if (audio_write(data, len) != ESP_OK) {
        dropped_audio_chunks++;
    }
}

// Initialize Bluetooth
esp_err_t bluetooth_init(void) {
    esp_err_t ret;

    // Initialize Bluetooth Controller
    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();

    if ((ret = esp_bt_controller_init(&bt_cfg)) != ESP_OK) {
        return ret;
    }

    // Enable Bluetooth Controller
    if ((ret = esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT)) != ESP_OK) {
        goto cleanup_controller;
    }

    // Initialize Bluedroid
    if ((ret = esp_bluedroid_init()) != ESP_OK) {
        goto cleanup_controller_enabled;
    }

    // Enable Bluedroid
    if ((ret = esp_bluedroid_enable()) != ESP_OK) {
        goto cleanup_bluedroid;
    }

    // Register GAP Callback
    if ((ret = esp_bt_gap_register_callback(bluetooth_gap_callback)) != ESP_OK) {
        goto cleanup_bluedroid_enabled;
    }

    // Configure Bluetooth Pairing
    esp_bt_io_cap_t iocap = ESP_BT_IO_CAP_NONE;

    if ((ret = esp_bt_gap_set_security_param(ESP_BT_SP_IOCAP_MODE, &iocap, sizeof(iocap))) != ESP_OK) {
        goto cleanup_bluedroid_enabled;
    }

    // Set Device Name
    if ((ret = esp_bt_gap_set_device_name("Bluetooth FM Radio")) != ESP_OK) {
        goto cleanup_bluedroid_enabled;
    }

    // Register A2DP Callback
    if ((ret = esp_a2d_register_callback(bluetooth_a2dp_callback)) != ESP_OK) {
        goto cleanup_bluedroid_enabled;
    }

    ret = remote_init();
    if (ret != ESP_OK) ESP_LOGW(TAG, "AVRCP unavailable: %s", esp_err_to_name(ret));

    // Initialize A2DP Sink
    if ((ret = esp_a2d_sink_init()) != ESP_OK) {
        goto cleanup_bluedroid_enabled;
    }

    // Register Bluetooth Audio Callback
    if ((ret = esp_a2d_sink_register_data_callback(bluetooth_audio_callback)) != ESP_OK) {
        goto cleanup_a2dp;
    }

    // Make Device Discoverable
    if ((ret = esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_GENERAL_DISCOVERABLE))
        != ESP_OK) {
        goto cleanup_a2dp;
    }

    return ESP_OK;

cleanup_a2dp:
    esp_a2d_sink_deinit();

cleanup_bluedroid_enabled:
    if (controller_initialized) esp_avrc_ct_deinit();
    esp_bluedroid_disable();

cleanup_bluedroid:
    esp_bluedroid_deinit();

cleanup_controller_enabled:
    esp_bt_controller_disable();

cleanup_controller:
    esp_bt_controller_deinit();

    return ret;
}
