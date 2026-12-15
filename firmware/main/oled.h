#pragma once

#include "track.h"

#include "driver/i2c_master.h"

esp_err_t oled_init(i2c_master_bus_handle_t bus);
esp_err_t oled_update(bool fm, int frequency, bool connected, int volume,
                      const radio_track_t *track);
