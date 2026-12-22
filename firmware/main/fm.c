#include "fm.h"
#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "FM";
static i2c_master_dev_handle_t tuner;

enum {
    CTRL = 2, CHANNEL = 3, AUDIO = 4, GAIN = 5, STATUS = 10,
    OUTPUT = 1 << 15, UNMUTE = 1 << 14, MONO = 1 << 13,
    SEEK = 1 << 8, RESET = 2, ENABLE = 1, SOFT_MUTE = 1 << 9, DE_50US = 1 << 11, TUNE = 1 << 4,
    STC = 1 << 14, CHANNEL_MASK = 0x3ff, VOLUME_MASK = 15,
    TIMEOUT_MS = 50
};

static esp_err_t read_reg(uint8_t reg, uint16_t *value) {
    uint8_t bytes[2];
    for (int attempt = 1; ; ++attempt) {
        esp_err_t err = i2c_master_transmit_receive(tuner, &reg, 1, bytes, 2, TIMEOUT_MS);
        if (err == ESP_OK) {
            *value = ((uint16_t)bytes[0] << 8) | bytes[1];
            if (attempt > 1) ESP_LOGI(TAG, "Read 0x%02x recovered on attempt %d", reg, attempt);
            return ESP_OK;
        }
        if (attempt >= 3 || (err != ESP_ERR_INVALID_RESPONSE && err != ESP_ERR_TIMEOUT)) {
            ESP_LOGE(TAG, "Read 0x%02x failed on attempt %d: %s", reg, attempt, esp_err_to_name(err));
            return err;
        }
        ESP_LOGW(TAG, "Read 0x%02x: %s, retrying", reg, esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(10 * attempt));
    }
}

static esp_err_t write_reg(uint8_t reg, uint16_t value) {
    const uint8_t bytes[] = {reg, value >> 8, value & 0xff};
    // Only replay configuration writes. Reset, seek and tune are commands.
    const bool retryable = reg == GAIN || reg == AUDIO ||
                           (reg == CTRL && !(value & (RESET | SEEK)));
    for (int attempt = 1; ; ++attempt) {
        esp_err_t err = i2c_master_transmit(tuner, bytes, sizeof(bytes), TIMEOUT_MS);
        if (err == ESP_OK) {
            if (attempt > 1) ESP_LOGI(TAG, "Write 0x%02x recovered on attempt %d", reg, attempt);
            return ESP_OK;
        }
        if (!retryable || attempt >= 3 ||
            (err != ESP_ERR_INVALID_RESPONSE && err != ESP_ERR_TIMEOUT)) {
            ESP_LOGE(TAG, "Write 0x%02x failed on attempt %d: %s", reg, attempt, esp_err_to_name(err));
            return err;
        }
        ESP_LOGW(TAG, "Write 0x%02x: %s, retrying", reg, esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(10 * attempt));
    }
}

static esp_err_t update_reg(uint8_t reg, uint16_t mask, uint16_t bits) {
    uint16_t value;
    ESP_RETURN_ON_ERROR(read_reg(reg, &value), TAG, "Read before update");
    return write_reg(reg, (value & ~mask) | bits);
}

esp_err_t fm_set_volume(unsigned level) {
    if (!tuner) return ESP_ERR_INVALID_STATE;
    if (level > VOLUME_MASK) return ESP_ERR_INVALID_ARG;
    if (!level) {
        ESP_RETURN_ON_ERROR(update_reg(CTRL, UNMUTE, 0), TAG, "Mute");
    }
    ESP_RETURN_ON_ERROR(update_reg(GAIN, VOLUME_MASK, level), TAG, "Gain");
    return level ? update_reg(CTRL, UNMUTE, UNMUTE) : ESP_OK;
}

esp_err_t fm_init(i2c_master_bus_handle_t bus) {
    const i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x11, // RDA5807M indexed register access
        .scl_speed_hz = 100000,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &config, &tuner), TAG, "Attach");
    ESP_RETURN_ON_ERROR(write_reg(CTRL, RESET | ENABLE), TAG, "Reset");
    vTaskDelay(pdMS_TO_TICKS(100));
    ESP_RETURN_ON_ERROR(write_reg(CTRL, OUTPUT | MONO | ENABLE), TAG, "Power up");
    vTaskDelay(pdMS_TO_TICKS(500));
    ESP_RETURN_ON_ERROR(update_reg(AUDIO, DE_50US | SOFT_MUTE, 0), TAG, "US de-emphasis");
    ESP_RETURN_ON_ERROR(fm_set_volume(0), TAG, "Startup mute");

    uint16_t ctrl, audio, gain;
    ESP_RETURN_ON_ERROR(read_reg(CTRL, &ctrl), TAG, "Control");
    ESP_RETURN_ON_ERROR(read_reg(AUDIO, &audio), TAG, "Audio");
    ESP_RETURN_ON_ERROR(read_reg(GAIN, &gain), TAG, "Volume");
    ESP_LOGI(TAG, "CTRL=%04x AUDIO=%04x GAIN=%04x", ctrl, audio, gain);
    const unsigned expected = OUTPUT | MONO | ENABLE;
    if ((ctrl & (expected | UNMUTE | RESET)) != expected ||
        (audio & (DE_50US | SOFT_MUTE)) || (gain & VOLUME_MASK)) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    ESP_LOGI(TAG, "Mono, 75 us, muted, volume 0");
    return ESP_OK;
}

esp_err_t fm_tune(unsigned frequency) {
    if (!tuner) return ESP_ERR_INVALID_STATE;
    if (frequency < 879 || frequency > 1079 || frequency % 2 == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    // BAND=00 starts at 87.0 MHz. SPACE=00 (100 kHz) reaches odd US tenths.
    const unsigned channel = frequency - 870;
    ESP_RETURN_ON_ERROR(write_reg(CHANNEL, (channel << 6) | TUNE), TAG, "Tune");
    uint16_t status = 0;
    for (int attempt = 0; attempt < 50; ++attempt) {
        vTaskDelay(pdMS_TO_TICKS(20));
        ESP_RETURN_ON_ERROR(read_reg(STATUS, &status), TAG, "Tune status");
        if ((status & STC) && (status & CHANNEL_MASK) == channel) {
            vTaskDelay(pdMS_TO_TICKS(40));
            ESP_LOGI(TAG, "Tuned %u.%u MHz, channel=%u",
                     frequency / 10, frequency % 10, channel);
            return ESP_OK;
        }
    }
    ESP_LOGW(TAG, "Tune timeout, status=%04x", status);
    return ESP_ERR_TIMEOUT;
}
