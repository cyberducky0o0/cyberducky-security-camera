#pragma once

#include "esp_err.h"

/* Button between GPIO33 and GND: each press cycles face / face with motion tracking / camera view. */
esp_err_t mode_button_start(void);
