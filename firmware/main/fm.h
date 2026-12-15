#pragma once

#include "driver/i2c_master.h"

// Call from the application task only. Frequency is in tenths of MHz.
esp_err_t fm_init(i2c_master_bus_handle_t bus);
esp_err_t fm_tune(unsigned frequency);
esp_err_t fm_set_volume(unsigned level);
