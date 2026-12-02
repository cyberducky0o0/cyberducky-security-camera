#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    /* Display */
    uint8_t rotation;       /* 0..3, in 90 degree steps */
    bool mirror;
    bool invert;
    /* Camera */
    int8_t brightness;      /* -2..2 */
    int8_t contrast;        /* -2..2 */
    int8_t saturation;      /* -2..2 */
    int8_t ae_level;        /* -2..2 exposure compensation */
    bool hmirror;
    bool vflip;
    uint8_t special_effect; /* 0..6 */
    uint8_t wb_mode;        /* 0 = auto, 1..4 = presets */
    /* Robot */
    uint8_t mode;           /* SETTINGS_MODE_* */
    uint8_t eye_color;      /* 0..5 iris color preset */
} app_settings_t;

#define SETTINGS_MODE_CAMERA 0
#define SETTINGS_MODE_EYE    1
#define SETTINGS_MODE_WATCH  2 /* eye on the LCD, camera tracks movement */
/* Motion detection is switched off for now. While 0, WATCH is not selectable and a saved WATCH mode loads as CAMERA. */
#define SETTINGS_WATCH_ENABLED 0
#define SETTINGS_EYE_COLORS  6

/* Initializes NVS and loads saved settings, or defaults if none are valid. */
esp_err_t settings_init(void);

/* Incremented every time the settings change. */
uint32_t settings_version(void);

void settings_get(app_settings_t *out);

/* Clamps values to their valid ranges, stores the result and saves it to NVS. */
esp_err_t settings_set(const app_settings_t *in);

void settings_defaults(app_settings_t *out);
