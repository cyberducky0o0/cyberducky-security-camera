#pragma once

#include "esp_err.h"

#include "secrets.h"

/* Starts the Wi-Fi station for the saved network and returns immediately. The
 * credentials are copied into the driver, so the caller may wipe them afterwards.
 * It keeps reconnecting if the connection drops; use wifi_sta_is_connected() to
 * see whether an IP address is held. Call this before the camera starts: radio
 * calibration is a current peak. */
esp_err_t wifi_sta_start(const secrets_t *secrets);

/* True while the station has an IP address. */
bool wifi_sta_is_connected(void);
