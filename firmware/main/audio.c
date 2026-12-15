#include <stdatomic.h>
#include "audio.h"
#include "driver/i2s_std.h"
#include "radio_pins.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/ringbuf.h"
#include <string.h>

#define AUDIO_BUFFER_FRAMES 256
#define AUDIO_FRAME_BYTES 4

static const char *TAG = "AUDIO";

static i2s_chan_handle_t tx_handle = NULL;
static RingbufHandle_t audio_ringbuf = NULL;
static TaskHandle_t audio_task_handle = NULL;
static bool i2s_enabled = false;

static atomic_uint bt_level = 0;

void audio_set_volume(unsigned level) {
    atomic_store(&bt_level, level > RADIO_VOLUME_MAX ? RADIO_VOLUME_MAX : level);
}

// Convert Stereo Audio to Mono Audio
static void stereo_to_mono(int16_t *samples, size_t frame_count) {
    const int32_t level = (int32_t)atomic_load(&bt_level);
    for (size_t i = 0; i < frame_count; i++) {
        int16_t left = samples[2 * i];
        int16_t right = samples[(2 * i) + 1];

        int32_t sum = (int32_t)left + right;
        int16_t mono = (int16_t)((sum * level) / (2 * RADIO_VOLUME_MAX));

        samples[2 * i] = mono;
        samples[(2 * i) + 1] = mono;
    }
}

// Audio Task
static void audio_task(void *pvParameters) {
    (void)pvParameters;

    int16_t audio_buffer[AUDIO_BUFFER_FRAMES * 2];
    size_t buffered_bytes = 0;

    while (1) {
        size_t received_bytes = 0;
        uint8_t *pcm_data = xRingbufferReceive(audio_ringbuf, &received_bytes, portMAX_DELAY);

        if (pcm_data == NULL) {
            continue;
        }

        size_t consumed_bytes = 0;

        while (consumed_bytes < received_bytes) {
            size_t available = sizeof(audio_buffer) - buffered_bytes;
            size_t remaining = received_bytes - consumed_bytes;

            size_t to_copy = (remaining < available) ? remaining : available;

            memcpy((uint8_t *)audio_buffer + buffered_bytes, pcm_data + consumed_bytes, to_copy);

            buffered_bytes += to_copy;
            consumed_bytes += to_copy;

            size_t complete_bytes = (buffered_bytes / AUDIO_FRAME_BYTES) * AUDIO_FRAME_BYTES;

            if (complete_bytes > 0) {
                size_t frame_count = complete_bytes / AUDIO_FRAME_BYTES;

                stereo_to_mono(audio_buffer, frame_count);

                size_t written_bytes = 0;

                esp_err_t ret = i2s_channel_write(tx_handle, audio_buffer, complete_bytes, &written_bytes, 1000);

                static uint32_t write_count = 0;

                if (ret == ESP_OK && written_bytes == complete_bytes) {
                    write_count++;

                    if (write_count % 1000 == 0) {
                        ESP_LOGI(TAG, "I2S writes: %lu, bytes: %u",
                                (unsigned long)write_count,
                                (unsigned int)written_bytes);
                    }
                }

                if (ret != ESP_OK || written_bytes != complete_bytes) {
                    ESP_LOGE(TAG, "I2S write failed");
                }

                buffered_bytes -= complete_bytes;

                if (buffered_bytes > 0) {
                    memmove(audio_buffer, (uint8_t *)audio_buffer + complete_bytes, buffered_bytes);
                }
            }
        }

        vRingbufferReturnItem(audio_ringbuf, pcm_data);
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
            .bclk = RADIO_I2S_BCK,
            .ws = RADIO_I2S_WS,
            .dout = RADIO_I2S_DOUT,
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
