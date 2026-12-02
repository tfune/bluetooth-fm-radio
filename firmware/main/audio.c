#include "audio.h"
#include "driver/i2s_std.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/ringbuf.h"

static const char *TAG = "AUDIO";

static i2s_chan_handle_t tx_handle = NULL;
static RingbufHandle_t audio_ringbuf = NULL;
static TaskHandle_t audio_task_handle = NULL;
static bool i2s_enabled = false;

// Audio Task
static void audio_task(void *pvParameters) {
    (void)pvParameters;

    while(1) {
        size_t len;
        uint8_t *data = xRingbufferReceive(audio_ringbuf, &len, portMAX_DELAY);

        if (data != NULL) {
            // TODO: Send PCM data to I2S

            vRingbufferReturnItem(audio_ringbuf, data);
        }
    }
}

// Clean Up Audio Resources
static void audio_cleanup(void) {
    // Delete Audio Task
    if (audio_task_handle != NULL) {
        vTaskDelete(audio_task_handle);
        audio_task_handle = NULL;
    }

    // Delete Ring Buffer
    if (audio_ringbuf != NULL) {
        vRingbufferDelete(audio_ringbuf);
        audio_ringbuf = NULL;
    }

    // Disable and Delete I2S Channel
    if (tx_handle != NULL) {
        if (i2s_enabled) {
            i2s_channel_disable(tx_handle);
            i2s_enabled = false;
        }

        i2s_del_channel(tx_handle);
        tx_handle = NULL;
    }
}

// Initialize Audio
esp_err_t audio_init(void) {
    esp_err_t ret;

    // Create I2S Channel
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);

    if ((ret = i2s_new_channel(&chan_cfg, &tx_handle, NULL)) != ESP_OK) {
        goto cleanup;
    }

    // Configure I2S Channel
    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(44100),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = GPIO_NUM_26,
            .ws = GPIO_NUM_27,
            .dout = GPIO_NUM_25,
            .din = I2S_GPIO_UNUSED
        }
    };

    if ((ret = i2s_channel_init_std_mode(tx_handle, &std_cfg)) != ESP_OK) {
        goto cleanup;
    }

    // Enable I2S Channel
    if ((ret = i2s_channel_enable(tx_handle)) != ESP_OK) {
        goto cleanup;
    }

    i2s_enabled = true;

    // Create Audio Ring Buffer
    if ((audio_ringbuf = xRingbufferCreate(16 * 1024, RINGBUF_TYPE_BYTEBUF)) == NULL) {
        ESP_LOGE(TAG, "Ring buffer creation failed");
        ret = ESP_ERR_NO_MEM;
        goto cleanup;
    }

    // Create Audio Task
    if (xTaskCreate(audio_task, "Audio Task", 4096, NULL, 5, &audio_task_handle) != pdPASS) {
        ESP_LOGE(TAG, "Audio task creation failed");
        ret = ESP_ERR_NO_MEM;
        goto cleanup;
    }

    return ESP_OK;

cleanup:
    audio_cleanup();
    return ret;
}

// Copies PCM Samples Into Ring Buffer
esp_err_t audio_write(const uint8_t *data, size_t len) {
    if (data == NULL || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    if (audio_ringbuf == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    if (xRingbufferSend(audio_ringbuf, data, len, 0) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    return ESP_OK;
}