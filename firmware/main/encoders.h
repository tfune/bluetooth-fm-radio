#pragma once

#include "esp_err.h"

typedef enum { VOL, TUNE, KNOBS } knob_t;
typedef enum { DOWN = -1, NONE, UP, PRESS, RELEASE } action_t;
typedef void (*encoder_handler_t)(knob_t knob, action_t action, int steps);

esp_err_t encoders_start(void);
void encoders_poll(encoder_handler_t handle);
