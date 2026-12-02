#include "esp_err.h"
#include "esp_log.h"
#include "mbedtls/platform_util.h"
#include "camera_display.h"
#include "discord_notify.h"
#include "frame_bus.h"
#include "live_stream.h"
/* #include "motion.h" */ /* motion detection disabled (see SETTINGS_WATCH_ENABLED in settings.h) */
#include "mode_button.h"
#include "secrets.h"
#include "settings.h"
/* #include "web_config.h" */ /* old settings page disabled: the live view owns port 80 now */
#include "wifi_sta.h"

static const char *TAG = "main";

void app_main(void)
{
    ESP_ERROR_CHECK(settings_init()); /* also initialises NVS, which the Wi-Fi radio calibration data needs */

    secrets_t secrets;
    const esp_err_t secrets_err = secrets_from_config(&secrets);
    const bool network = secrets_err == ESP_OK;
    if (secrets_err == ESP_ERR_NOT_FOUND) {
        ESP_LOGW(TAG, "No Wi-Fi name configured (idf.py menuconfig > ESP32-CAM credentials); running without network");
    } else if (!network) {
        ESP_LOGE(TAG, "Invalid Wi-Fi, webhook or live view key value in menuconfig (name 1-32 chars, password 8-63 "
                      "chars, discord.com webhook URL, key 8-32 printable chars); running without network");
    }

    /* Wi-Fi radio calibration is a current peak; do it before the camera draws power. */
    if (network) {
        ESP_ERROR_CHECK(wifi_sta_start(&secrets));
    }
    ESP_ERROR_CHECK(frame_bus_init()); /* before the camera tasks start offering frames */
    ESP_ERROR_CHECK(camera_display_start());
    ESP_ERROR_CHECK(mode_button_start());
    /* Discord is only used for the manual "send to Discord" button on the live page; motion alerts are off. */
    if (network && discord_notify_start(secrets.discord_url) == ESP_OK) {
        live_stream_set_share_handler(discord_notify_send_snapshot);
    }
    const bool live_view = network && secrets.stream_key[0] != '\0';
    esp_err_t live_err = live_view ? live_stream_start(secrets.stream_key) : ESP_ERR_NOT_SUPPORTED;
    mbedtls_platform_zeroize(&secrets, sizeof(secrets));

    /* Old settings page disabled. It listens on port 80, which the live view now uses; re-enabling it
     * needs the live view moved to another port (LIVE_PORT and LIVE_CTRL_PORT in live_stream.c).
    if (network) {
        esp_err_t err = web_config_start();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Settings server failed to start: %s", esp_err_to_name(err));
        }
    }
    */
    if (network) {
        if (live_view && live_err != ESP_OK) {
            ESP_LOGE(TAG, "Live view failed to start: %s", esp_err_to_name(live_err));
        } else if (!live_view) {
            ESP_LOGI(TAG, "Live view is off (set a key in menuconfig > ESP32-CAM credentials to turn it on)");
        }
    }
}
