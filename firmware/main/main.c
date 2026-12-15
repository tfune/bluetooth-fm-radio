#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "encoders.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_err.h"
#include "nvs_flash.h"

#include "bluetooth.h"
#include "audio.h"
#include "fm.h"
#include "oled.h"
#include "radio_pins.h"

static const char *TAG = "BT_RADIO";

static i2c_master_bus_handle_t radio_bus;

// Only the application task changes radio state or accesses the tuner.
static bool fm_available, fm_active, oled_ready;
static int frequency = 933; // Tenths of a MHz
enum { FM_START_VOLUME = 5, BT_FALLBACK_VOLUME = 1 };
static int volume = BT_FALLBACK_VOLUME;

static void report_state(void) {
    if (fm_active) {
        ESP_LOGI(TAG, "FM %d.%d MHz | volume %d/15", frequency / 10, frequency % 10, volume);
    } else {
        ESP_LOGI(TAG, "Bluetooth | volume %d/15", volume);
    }
}

static esp_err_t select_bluetooth(void) {
    esp_err_t mute = fm_set_volume(0);
    vTaskDelay(pdMS_TO_TICKS(40));
    esp_err_t ret = gpio_set_level(RADIO_AUDIO_SEL, 0);
    if (ret != ESP_OK) return ret;
    fm_active = false;
    vTaskDelay(pdMS_TO_TICKS(40));
    audio_set_volume(volume);
    return mute;
}

static esp_err_t tune_muted(int target) {
    esp_err_t ret = fm_set_volume(0);
    if (ret != ESP_OK) return ret;
    ret = fm_tune(target);
    if (ret != ESP_OK) return ret;
    frequency = target;
    if (!fm_active) {
        audio_set_volume(0);
        vTaskDelay(pdMS_TO_TICKS(100));
        ret = gpio_set_level(RADIO_AUDIO_SEL, 1);
        if (ret != ESP_OK) return ret;
        fm_active = true;
        vTaskDelay(pdMS_TO_TICKS(40));
    }
    return fm_set_volume(volume);
}

// GPIO14 starts LOW. Keep Bluetooth silent until the initial source is ready.
static void select_startup_source(void) {
    if (fm_available) {
        volume = FM_START_VOLUME;
        esp_err_t ret = tune_muted(frequency);
        if (ret == ESP_OK) return;
        volume = BT_FALLBACK_VOLUME;
        ESP_LOGW(TAG, "FM startup failed: %s", esp_err_to_name(ret));
        if (fm_active) {
            ret = select_bluetooth();
            if (ret != ESP_OK) ESP_LOGE(TAG, "Bluetooth fallback error: %s", esp_err_to_name(ret));
            return;
        }
    }
    ESP_LOGW(TAG, "Starting on Bluetooth because FM is unavailable");
    audio_set_volume(volume);
}

static int clamp(int value, int min_value, int max_value) {
    return value < min_value ? min_value : value > max_value ? max_value : value;
}

static void control(knob_t knob, action_t action, int steps) {
    esp_err_t ret = ESP_OK;
    if (knob == VOL && action == PRESS) {
        if (fm_active) return;
        ret = bluetooth_toggle_playback();
        if (ret != ESP_OK) ESP_LOGW(TAG, "Play/pause unavailable: %s", esp_err_to_name(ret));
        return;
    }
    if (knob == TUNE && action == PRESS) {
        if (!fm_available) {
            ESP_LOGW(TAG, "FM unavailable");
            return;
        }
        ret = fm_active ? select_bluetooth() : tune_muted(frequency);
    } else if (knob == VOL && steps) {
        int target = clamp(volume + steps, 0, RADIO_VOLUME_MAX);
        if (fm_active) ret = fm_set_volume(target);
        else audio_set_volume(target);
        if (ret == ESP_OK) volume = target;
    } else if (knob == TUNE && steps && fm_active) {
        int target = clamp(frequency + 2 * steps, 879, 1079);
        if (target != frequency) ret = tune_muted(target);
    } else {
        return;
    }
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Control failed: %s, selecting Bluetooth", esp_err_to_name(ret));
        ret = select_bluetooth();
        if (ret != ESP_OK) ESP_LOGE(TAG, "Recovery error: %s", esp_err_to_name(ret));
    }
    report_state();
}

static void init_radio_bus(void) {
    bool fm_present = false, oled_present = false;
    const i2c_master_bus_config_t config = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = RADIO_I2C_SDA,
        .scl_io_num = RADIO_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = false,
    };
    esp_err_t ret = i2c_new_master_bus(&config, &radio_bus);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "I2C init failed: %s", esp_err_to_name(ret));
        return;
    }

    // ESP-IDF v6.1.1 probes at 100 kHz. ACK alone does not verify register access.
    static const struct {
        uint8_t address;
        const char *name;
    } targets[] = {
        {0x10, "FM sequential"},
        {0x11, "FM random"},
        {0x3C, "OLED"},
        {0x3D, "OLED"},
    };
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); ++i) {
        ret = i2c_master_probe(radio_bus, targets[i].address, 50);
        ESP_LOGI(TAG, "I2C 0x%02X (%s): %s", (unsigned)targets[i].address,
                 targets[i].name, ret == ESP_OK ? "ACK" :
                 ret == ESP_ERR_NOT_FOUND ? "NACK" : esp_err_to_name(ret));
        if (targets[i].address == 0x11 && ret == ESP_OK) fm_present = true;
        if (targets[i].address == 0x3C && ret == ESP_OK) oled_present = true;
        if (ret != ESP_OK && ret != ESP_ERR_NOT_FOUND) {
            ESP_LOGW(TAG, "I2C probe stopped");
            break;
        }
    }

    if (fm_present) {
        ret = fm_init(radio_bus);
        fm_available = ret == ESP_OK;

        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "FM init failed: %s", esp_err_to_name(ret));
        }
    }

    if (oled_present) {
        ret = oled_init(radio_bus);
        oled_ready = ret == ESP_OK;
        if (ret == ESP_OK) ESP_LOGI(TAG, "OLED configured at 0x3C");
        else ESP_LOGW(TAG, "OLED init failed: %s", esp_err_to_name(ret));
    }
}

void app_main(void) {
    // Preload LOW before enabling the output. The external pull-down selects BT at reset.
    esp_err_t ret = gpio_set_level(RADIO_AUDIO_SEL, 0);
    if (ret == ESP_OK) {
        const gpio_config_t select = {
            .pin_bit_mask = 1ULL << RADIO_AUDIO_SEL,
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        ret = gpio_config(&select);
    }
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Source selection failed: %s", esp_err_to_name(ret));
        return;
    }
    ESP_LOGI(TAG, "Initial muted output (GPIO%d LOW)", (int)RADIO_AUDIO_SEL);

    ret = nvs_flash_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "NVS initialization failed: %s, preserving data", esp_err_to_name(ret));
        return;
    }
    ESP_LOGI(TAG, "NVS initialized successfully");

    // Initialize Audio
    audio_set_volume(0);
    ret = audio_init();

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Audio initialization failed");
        return;
    }

    ESP_LOGI(TAG, "Audio initialized successfully");

    ret = bluetooth_init();
    bool bt_started = ret == ESP_OK;
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Bluetooth initialization failed: %s", esp_err_to_name(ret));
    } else {
        ESP_LOGI(TAG, "Bluetooth initialized successfully");
    }
    init_radio_bus();
    select_startup_source();
    report_state();
    ret = encoders_start();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Encoder startup failed: %s", esp_err_to_name(ret));
        return;
    }
    while (true) {
        if (bt_started) bluetooth_service();
        if (oled_ready) {
            radio_track_t track = {0};
            if (!fm_active) bluetooth_track(&track);
            ret = oled_update(fm_active, frequency, bluetooth_connected(), volume, &track);
            if (ret != ESP_OK) {
                ESP_LOGW(TAG, "Display updates disabled: %s", esp_err_to_name(ret));
                oled_ready = false;
            }
        }
        encoders_poll(control);
    }
}
