#include "mode_button.h"

#include <stdbool.h>
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "settings.h"

#define BUTTON_PIN 33 /* also the AI-Thinker red LED, which lights while the button is held */

static void toggle_mode(void)
{
    app_settings_t s;
    settings_get(&s);
    /* Face -> camera view -> face (with motion detection enabled: face -> face with motion tracking -> camera view) */
    switch (s.mode) {
    case SETTINGS_MODE_EYE:   s.mode = SETTINGS_WATCH_ENABLED ? SETTINGS_MODE_WATCH : SETTINGS_MODE_CAMERA; break;
    case SETTINGS_MODE_WATCH: s.mode = SETTINGS_MODE_CAMERA; break;
    default:                  s.mode = SETTINGS_MODE_EYE; break;
    }
    settings_set(&s);
}

static void button_task(void *arg)
{
    int low_count = 0;
    bool handled = false;

    while (true) {
        if (gpio_get_level(BUTTON_PIN) == 0) {
            /* Two consecutive low reads (~60 ms) filter out contact bounce. */
            if (++low_count >= 2 && !handled) {
                handled = true;
                toggle_mode();
            }
        } else {
            low_count = 0;
            handled = false;
        }
        vTaskDelay(pdMS_TO_TICKS(30));
    }
}

esp_err_t mode_button_start(void)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << BUTTON_PIN,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&cfg);
    if (err != ESP_OK) {
        return err;
    }
    return xTaskCreatePinnedToCore(button_task, "mode_button", 4096, NULL, 1, NULL, 0) == pdPASS
               ? ESP_OK
               : ESP_ERR_NO_MEM;
}
