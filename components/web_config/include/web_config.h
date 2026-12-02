#pragma once

#include "esp_err.h"

/* Starts the settings web server on port 80. It never serves camera video. */
esp_err_t web_config_start(void);
