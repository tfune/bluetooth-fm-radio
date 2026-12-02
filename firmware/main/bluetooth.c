#include "bluetooth.h"
#include "audio.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_bt_api.h"
#include "esp_log.h"
#include "esp_a2dp_api.h"

static const char *TAG = "BLUETOOTH";
static uint32_t dropped_audio_chunks = 0;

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
            if (param->conn_stat.state == ESP_A2D_CONNECTION_STATE_CONNECTED) {
                ESP_LOGI(TAG, "Bluetooth audio connected");
            }
            else if (param->conn_stat.state == ESP_A2D_CONNECTION_STATE_DISCONNECTED) {
                ESP_LOGI(TAG, "Bluetooth audio disconnected");
            }
            break;

        case ESP_A2D_PROF_STATE_EVT:
            if (param->a2d_prof_stat.init_state == ESP_A2D_INIT_SUCCESS) {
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
            if (param->audio_stat.state == ESP_A2D_AUDIO_STATE_STARTED) {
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
    esp_bluedroid_disable();

cleanup_bluedroid:
    esp_bluedroid_deinit();

cleanup_controller_enabled:
    esp_bt_controller_disable();

cleanup_controller:
    esp_bt_controller_deinit();

    return ret;
}