#include "settings.h"

#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"

#define NVS_NAMESPACE "cfg"
#define NVS_KEY       "settings"

static const char *TAG = "settings";
static SemaphoreHandle_t s_lock;
static app_settings_t s_current;
static uint32_t s_version;

static int clamp_int(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static void sanitize(app_settings_t *s)
{
    s->rotation = clamp_int(s->rotation, 0, 3);
    s->brightness = clamp_int(s->brightness, -2, 2);
    s->contrast = clamp_int(s->contrast, -2, 2);
    s->saturation = clamp_int(s->saturation, -2, 2);
    s->ae_level = clamp_int(s->ae_level, -2, 2);
    s->special_effect = clamp_int(s->special_effect, 0, 6);
    s->wb_mode = clamp_int(s->wb_mode, 0, 4);
    s->mode = clamp_int(s->mode, SETTINGS_MODE_CAMERA, SETTINGS_MODE_WATCH);
    if (!SETTINGS_WATCH_ENABLED && s->mode == SETTINGS_MODE_WATCH) {
        s->mode = SETTINGS_MODE_CAMERA;
    }
    s->eye_color = clamp_int(s->eye_color, 0, SETTINGS_EYE_COLORS - 1);
    s->mirror = !!s->mirror;
    s->invert = !!s->invert;
    s->hmirror = !!s->hmirror;
    s->vflip = !!s->vflip;
}

void settings_defaults(app_settings_t *out)
{
    memset(out, 0, sizeof(*out));
    out->invert = true; /* required by the IPS panel */
    out->mode = SETTINGS_MODE_EYE;
}

static void save(const app_settings_t *s)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGW(TAG, "Could not open NVS; settings will not persist");
        return;
    }
    if (nvs_set_blob(h, NVS_KEY, s, sizeof(*s)) != ESP_OK || nvs_commit(h) != ESP_OK) {
        ESP_LOGW(TAG, "Could not save settings");
    }
    nvs_close(h);
}

esp_err_t settings_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        return err;
    }

    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) {
        return ESP_ERR_NO_MEM;
    }

    settings_defaults(&s_current);

    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        app_settings_t stored;
        size_t len = sizeof(stored);
        if (nvs_get_blob(h, NVS_KEY, &stored, &len) == ESP_OK && len == sizeof(stored)) {
            s_current = stored;
            sanitize(&s_current);
        }
        nvs_close(h);
    }

    s_version = 1;
    return ESP_OK;
}

uint32_t settings_version(void)
{
    return __atomic_load_n(&s_version, __ATOMIC_SEQ_CST);
}

void settings_get(app_settings_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_current;
    xSemaphoreGive(s_lock);
}

esp_err_t settings_set(const app_settings_t *in)
{
    app_settings_t next = *in;
    sanitize(&next);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (memcmp(&next, &s_current, sizeof(next)) != 0) {
        s_current = next;
        save(&s_current);
        __atomic_add_fetch(&s_version, 1, __ATOMIC_SEQ_CST);
    }
    xSemaphoreGive(s_lock);
    return ESP_OK;
}
