#pragma once

#include <stdbool.h>
#include "esp_camera.h"
#include "esp_err.h"

/* Starts a task that grabs camera frames and looks for movement. The camera must be running. */
esp_err_t motion_start(void);

/* Stops the task and waits for it to exit; call before touching the camera yourself. */
void motion_stop(void);

/*
 * Latest result. Returns true while movement is detected and sets x and y to the movement's
 * position in the camera image, each from -1 (left/top) to 1 (right/bottom).
 */
bool motion_get(float *x, float *y);

/*
 * Called from the motion task for each photo of a burst: the first one shortly after movement begins
 * (so the subject is mostly in view), then more while it continues. index counts from 0. The frame must
 * not be kept and the call should return quickly.
 *
 * Called once with fb == NULL when the burst is over (all photos taken, movement ended early, or the
 * detector stopped). index is then the number of photos that were taken.
 */
typedef void (*motion_photo_cb_t)(const camera_fb_t *fb, unsigned index);
void motion_set_photo_callback(motion_photo_cb_t cb);
