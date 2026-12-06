#pragma once

#include "esp_err.h"
#include "lvgl.h"

// The Cardputer-Adv's keyboard (a TCA8418 on I2C) as an LVGL keypad on
// `disp`, with focus handling for the touch-made UI.
esp_err_t adv_keys_start(lv_display_t *disp);
