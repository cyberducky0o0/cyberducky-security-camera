#pragma once

#include <stdbool.h>
#include "esp_err.h"

#define SECRETS_SSID_MAX 32
#define SECRETS_PASS_MAX 63
#define SECRETS_URL_MAX  255
#define SECRETS_KEY_MIN  8
#define SECRETS_KEY_MAX  32

/* Credentials come from menuconfig (components/secrets/Kconfig.projbuild) and are compiled into the firmware. They live in the
 * local sdkconfig, never in a source file. */
typedef struct {
    char wifi_ssid[SECRETS_SSID_MAX + 1];
    char wifi_pass[SECRETS_PASS_MAX + 1];
    char discord_url[SECRETS_URL_MAX + 1]; /* empty = motion alerts off */
    char stream_key[SECRETS_KEY_MAX + 1];  /* empty = live view off */
} secrets_t;

/* Fills out from the menuconfig values and validates them. Returns ESP_ERR_NOT_FOUND if no Wi-Fi name is
 * configured (run without network) and ESP_ERR_INVALID_ARG if a value is malformed (out is then wiped). */
esp_err_t secrets_from_config(secrets_t *out);

/* ESP_ERR_INVALID_ARG unless the SSID, WPA2 password, (optional) Discord webhook URL and (optional) live view
 * key are well formed. */
esp_err_t secrets_validate(const secrets_t *s);
