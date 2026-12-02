#pragma once

#include "esp_err.h"

/* Initializes the GC9A01 display and the camera, then starts a task that
 * draws live camera frames on the display. */
esp_err_t camera_display_start(void);
