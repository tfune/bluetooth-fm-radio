#pragma once

#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

esp_err_t audio_init(void);
esp_err_t audio_write(const uint8_t *data, size_t len);

#define RADIO_VOLUME_MAX 15

void audio_set_volume(unsigned level);
