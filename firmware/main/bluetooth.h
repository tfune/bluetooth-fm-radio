#pragma once

#include "track.h"
#include <stdbool.h>

#include "esp_err.h"

esp_err_t bluetooth_init(void);
void bluetooth_service(void);
esp_err_t bluetooth_toggle_playback(void);
bool bluetooth_connected(void);

// Application task only. Services AVRCP and copies the latest track.
void bluetooth_track(radio_track_t *out);
