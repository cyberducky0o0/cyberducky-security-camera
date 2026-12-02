#include "secrets.h"

#include <string.h>

#include "mbedtls/platform_util.h"
#include "sdkconfig.h"

/* A value too long for its buffer fails the build instead of being silently truncated. */
_Static_assert(sizeof(CONFIG_ESP32CAM_WIFI_SSID) <= SECRETS_SSID_MAX + 1, "Wi-Fi name is longer than 32 bytes");
_Static_assert(sizeof(CONFIG_ESP32CAM_WIFI_PASSWORD) <= SECRETS_PASS_MAX + 1, "Wi-Fi password is longer than 63 bytes");
_Static_assert(sizeof(CONFIG_ESP32CAM_DISCORD_WEBHOOK_URL) <= SECRETS_URL_MAX + 1, "webhook URL is longer than 255 bytes");
_Static_assert(sizeof(CONFIG_ESP32CAM_STREAM_KEY) <= SECRETS_KEY_MAX + 1, "live view key is longer than 32 bytes");

/* Only real Discord webhooks are accepted, so a mistyped or malicious URL can't make the device post photos elsewhere. */
static const char *const WEBHOOK_PREFIXES[] = {
    "https://discord.com/api/webhooks/",
    "https://discordapp.com/api/webhooks/",
};

static bool is_terminated(const char *s, size_t size)
{
    return memchr(s, '\0', size) != NULL;
}

static bool all_in_range(const char *s, unsigned char lo, unsigned char hi)
{
    for (; *s; s++) {
        const unsigned char c = (unsigned char)*s;
        if (c < lo || c > hi) {
            return false;
        }
    }
    return true;
}

static bool valid_webhook(const char *url)
{
    if (url[0] == '\0') {
        return true;
    }
    for (size_t i = 0; i < sizeof(WEBHOOK_PREFIXES) / sizeof(WEBHOOK_PREFIXES[0]); i++) {
        const size_t n = strlen(WEBHOOK_PREFIXES[i]);
        if (strncmp(url, WEBHOOK_PREFIXES[i], n) == 0 && url[n] != '\0') {
            return all_in_range(url, 0x21, 0x7E);
        }
    }
    return false;
}

/* Printable ASCII without spaces, so the key can travel in an HTTP header unchanged. */
static bool valid_stream_key(const char *key)
{
    const size_t n = strlen(key);
    return n == 0 || (n >= SECRETS_KEY_MIN && all_in_range(key, 0x21, 0x7E));
}

esp_err_t secrets_validate(const secrets_t *s)
{
    if (!is_terminated(s->wifi_ssid, sizeof(s->wifi_ssid)) ||
        !is_terminated(s->wifi_pass, sizeof(s->wifi_pass)) ||
        !is_terminated(s->discord_url, sizeof(s->discord_url)) ||
        !is_terminated(s->stream_key, sizeof(s->stream_key))) {
        return ESP_ERR_INVALID_ARG;
    }
    const size_t ssid_len = strlen(s->wifi_ssid);
    const size_t pass_len = strlen(s->wifi_pass);
    /* SSIDs may be UTF-8, so only control characters are rejected. */
    const bool ssid_ok = ssid_len >= 1 && all_in_range(s->wifi_ssid, 0x20, 0xFF) &&
                         memchr(s->wifi_ssid, 0x7F, ssid_len) == NULL;
    const bool pass_ok = pass_len >= 8 && all_in_range(s->wifi_pass, 0x20, 0x7E);
    return ssid_ok && pass_ok && valid_webhook(s->discord_url) &&
                   valid_stream_key(s->stream_key) ? ESP_OK : ESP_ERR_INVALID_ARG;
}

esp_err_t secrets_from_config(secrets_t *out)
{
    memset(out, 0, sizeof(*out));
    if (CONFIG_ESP32CAM_WIFI_SSID[0] == '\0') {
        return ESP_ERR_NOT_FOUND;
    }
    strlcpy(out->wifi_ssid, CONFIG_ESP32CAM_WIFI_SSID, sizeof(out->wifi_ssid));
    strlcpy(out->wifi_pass, CONFIG_ESP32CAM_WIFI_PASSWORD, sizeof(out->wifi_pass));
    strlcpy(out->discord_url, CONFIG_ESP32CAM_DISCORD_WEBHOOK_URL, sizeof(out->discord_url));
    strlcpy(out->stream_key, CONFIG_ESP32CAM_STREAM_KEY, sizeof(out->stream_key));

    if (secrets_validate(out) != ESP_OK) {
        mbedtls_platform_zeroize(out, sizeof(*out));
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}
