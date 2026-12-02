#include "esp_log.h"
#include "esp_err.h"
#include "nvs_flash.h"

#include "bluetooth.h"
#include "audio.h"

static const char *TAG = "BT_RADIO";

void app_main(void) {
    // Initialize NVS
    esp_err_t ret = nvs_flash_init();

    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }

    ESP_ERROR_CHECK(ret);
    ESP_LOGI(TAG, "NVS initialized successfully");

    // Initialize Audio
    ret = audio_init();

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Audio initialiation failed");
        return;
    }

    ESP_LOGI(TAG, "Audio initialized successfully");

    // Initialize Bluetooth
    ret = bluetooth_init();

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Bluetooth initialization failed: %s", esp_err_to_name(ret));
        return;
    }

    ESP_LOGI(TAG, "Bluetooth initialized successfully");
}