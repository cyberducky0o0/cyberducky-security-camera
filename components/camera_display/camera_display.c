#include "camera_display.h"

#include <stdbool.h>

#include "esp_camera.h"
#include "esp_heap_caps.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "face.h"
#include "frame_bus.h"
#include "gc9a01.h"
#include "settings.h"
#if SETTINGS_WATCH_ENABLED
#include "motion.h"
#endif

#ifdef CONFIG_CAMERA_DISPLAY_LCD_VIDEO
#define LCD_VIDEO 1
#else
#define LCD_VIDEO 0 /* an unset Kconfig bool defines no macro at all */
#endif

/* Without the LCD video the camera compresses to JPEG itself; with it, we need raw pixels for the LCD. */
#if LCD_VIDEO
#define CAM_PIXEL_FORMAT PIXFORMAT_RGB565
#define CAM_FRAME_SIZE   FRAMESIZE_240X240
#else
#define CAM_PIXEL_FORMAT PIXFORMAT_JPEG
#if defined(CONFIG_CAMERA_STREAM_VGA)
#define CAM_FRAME_SIZE FRAMESIZE_VGA
#elif defined(CONFIG_CAMERA_STREAM_320)
#define CAM_FRAME_SIZE FRAMESIZE_320X320
#else
#define CAM_FRAME_SIZE FRAMESIZE_240X240
#endif
#endif
#if LCD_VIDEO
#define CAM_JPEG_QUALITY 12 /* unused for RGB565 */
#else
#define CAM_JPEG_QUALITY CONFIG_CAMERA_JPEG_QUALITY
#endif

static const char *TAG = "camera_display";

/* 4 ticks = 40 ms = 25 fps; enough for the face, and the CPU idles between frames. */
#define EYE_FRAME_TICKS 4

static bool s_camera_on;
#if SETTINGS_WATCH_ENABLED
static bool s_motion_on;
#endif

/* AI-Thinker ESP32-CAM pin map */
#define CAM_PIN_PWDN   32
#define CAM_PIN_RESET  -1
#define CAM_PIN_XCLK    0
#define CAM_PIN_SIOD   26
#define CAM_PIN_SIOC   27

#define CAM_PIN_D7     35
#define CAM_PIN_D6     34
#define CAM_PIN_D5     39
#define CAM_PIN_D4     36
#define CAM_PIN_D3     21
#define CAM_PIN_D2     19
#define CAM_PIN_D1     18
#define CAM_PIN_D0      5
#define CAM_PIN_VSYNC  25
#define CAM_PIN_HREF   23
#define CAM_PIN_PCLK   22

static esp_err_t camera_init(void)
{
    const bool has_psram = heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0;
    camera_config_t config = {
        .pin_pwdn = CAM_PIN_PWDN,
        .pin_reset = CAM_PIN_RESET,
        .pin_xclk = CAM_PIN_XCLK,
        .pin_sccb_sda = CAM_PIN_SIOD,
        .pin_sccb_scl = CAM_PIN_SIOC,

        .pin_d7 = CAM_PIN_D7,
        .pin_d6 = CAM_PIN_D6,
        .pin_d5 = CAM_PIN_D5,
        .pin_d4 = CAM_PIN_D4,
        .pin_d3 = CAM_PIN_D3,
        .pin_d2 = CAM_PIN_D2,
        .pin_d1 = CAM_PIN_D1,
        .pin_d0 = CAM_PIN_D0,

        .pin_vsync = CAM_PIN_VSYNC,
        .pin_href = CAM_PIN_HREF,
        .pin_pclk = CAM_PIN_PCLK,

        /* The OV5640 pixel clock scales with XCLK: faster means more fps but less slack for the PSRAM copy. */
        .xclk_freq_hz = CONFIG_CAMERA_XCLK_MHZ * 1000000,
        .ledc_timer = LEDC_TIMER_0,
        .ledc_channel = LEDC_CHANNEL_0,

        .pixel_format = CAM_PIXEL_FORMAT,
        .frame_size = CAM_FRAME_SIZE,
        .jpeg_quality = CAM_JPEG_QUALITY,
        .fb_count = has_psram ? 3 : 1,
        .grab_mode = has_psram ? CAMERA_GRAB_LATEST : CAMERA_GRAB_WHEN_EMPTY,
        .fb_location = has_psram ? CAMERA_FB_IN_PSRAM : CAMERA_FB_IN_DRAM,
    };

    if (!has_psram) {
        ESP_LOGW(TAG, "PSRAM unavailable; using a single internal-RAM frame buffer (slower)");
    }

    esp_err_t err = esp_camera_init(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Camera init failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "Camera initialized (%s, %d MHz clock, LCD video %s, interrupts on core %d)",
             has_psram ? "PSRAM" : "internal RAM", CONFIG_CAMERA_XCLK_MHZ,
             LCD_VIDEO ? "on" : "off", xPortGetCoreID());
    return ESP_OK;
}

static void apply_display(const app_settings_t *s)
{
    gc9a01_set_orientation(s->rotation, s->mirror);
    gc9a01_set_invert(s->invert);
}

static void apply_sensor(const app_settings_t *s)
{
    sensor_t *sensor = esp_camera_sensor_get();
    if (!sensor) {
        return;
    }
    if (sensor->set_brightness) sensor->set_brightness(sensor, s->brightness);
    if (sensor->set_contrast) sensor->set_contrast(sensor, s->contrast);
    if (sensor->set_saturation) sensor->set_saturation(sensor, s->saturation);
    if (sensor->set_ae_level) sensor->set_ae_level(sensor, s->ae_level);
    if (sensor->set_hmirror) sensor->set_hmirror(sensor, s->hmirror);
    if (sensor->set_vflip) sensor->set_vflip(sensor, s->vflip);
    if (sensor->set_special_effect) sensor->set_special_effect(sensor, s->special_effect);
    if (sensor->set_whitebal) sensor->set_whitebal(sensor, 1);
    if (sensor->set_wb_mode) sensor->set_wb_mode(sensor, s->wb_mode);
}

static void camera_display_task(void *pvParameters)
{
    ESP_LOGI(TAG, "Display task started (Core %d)", xPortGetCoreID());

    /* Interrupts are bound to the core that registers them. The camera driver's I2S and VSYNC interrupts must
     * live on the camera task's core (1), not on core 0 where Wi-Fi can delay them and cost the driver a DMA
     * buffer (cam_hal FB-SIZE / FB-OVF). The GPIO ISR service outlives camera_deinit, so install it here first. */
    const esp_err_t isr_err = gpio_install_isr_service(ESP_INTR_FLAG_LOWMED | ESP_INTR_FLAG_IRAM);
    if (isr_err != ESP_OK && isr_err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "GPIO ISR service: %s", esp_err_to_name(isr_err));
    }

    app_settings_t settings;
    settings_get(&settings);
    uint32_t applied_version = 0;
    bool sensor_dirty = true;
    bool lcd_blanked = false;
    uint32_t frames = 0;
    TickType_t fps_start = xTaskGetTickCount();
    TickType_t last_wake = xTaskGetTickCount();

    while (true) {
        /* Only this task touches the display and camera hardware. */
        const uint32_t version = settings_version();
        if (version != applied_version) {
            settings_get(&settings);
            apply_display(&settings);
            applied_version = version;
            sensor_dirty = true;
        }

        const bool want_camera = settings.mode != SETTINGS_MODE_EYE;
        if (want_camera && !s_camera_on) {
            if (camera_init() != ESP_OK) {
                vTaskDelay(pdMS_TO_TICKS(1000));
                continue;
            }
            s_camera_on = true;
            sensor_dirty = true;
            frames = 0;
            fps_start = xTaskGetTickCount();
        } else if (!want_camera && s_camera_on) {
            /* Powering the camera down frees its PSRAM buffers and the memory bus. */
#if SETTINGS_WATCH_ENABLED
            if (s_motion_on) {
                motion_stop();
                s_motion_on = false;
            }
#endif
            esp_camera_deinit();
            s_camera_on = false;
            ESP_LOGI(TAG, "Camera stopped (face mode)");
            last_wake = xTaskGetTickCount();
        }

        if (s_camera_on && sensor_dirty) {
            apply_sensor(&settings);
            sensor_dirty = false;
        }

#if SETTINGS_WATCH_ENABLED
        /* Only one reader may take camera frames: the motion task or this task. */
        const bool want_motion = s_camera_on && settings.mode == SETTINGS_MODE_WATCH;
        if (want_motion && !s_motion_on) {
            s_motion_on = motion_start() == ESP_OK;
        } else if (!want_motion && s_motion_on) {
            motion_stop();
            s_motion_on = false;
        }
#endif

        if (settings.mode != SETTINGS_MODE_CAMERA || !s_camera_on) {
#if SETTINGS_WATCH_ENABLED
            if (s_motion_on) {
                float x, y;
                const bool moving = motion_get(&x, &y);
                face_set_attention(moving, x, y);
            }
#endif
            lcd_blanked = false;
            face_draw_frame(settings.eye_color);
            xTaskDelayUntil(&last_wake, EYE_FRAME_TICKS);
            continue;
        }

        camera_fb_t *fb = esp_camera_fb_get();
        if (!fb) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        if (LCD_VIDEO) {
            gc9a01_draw_frame(fb->buf, fb->len);
        } else if (!lcd_blanked) {
            gc9a01_fill_color(0x0000);
            lcd_blanked = true;
        }
        if (fb->format == PIXFORMAT_JPEG) {
            frame_bus_publish_jpeg(fb->buf, fb->len, fb->width, fb->height);
        } else {
            frame_bus_publish(fb->buf, fb->len, fb->width, fb->height);
        }
        esp_camera_fb_return(fb);

        frames++;
        const TickType_t elapsed = xTaskGetTickCount() - fps_start;
        if (elapsed >= pdMS_TO_TICKS(5000)) {
            ESP_LOGI(TAG, "%.1f fps", frames * 1000.0f / (elapsed * portTICK_PERIOD_MS));
            frames = 0;
            fps_start = xTaskGetTickCount();
        }
    }
}

esp_err_t camera_display_start(void)
{
    esp_err_t err = gc9a01_init();
    if (err != ESP_OK) {
        return err;
    }
    gc9a01_fill_color(0x0000);

    /* The camera is started by the display task (core 1), never here: app_main runs on core 0 and would bind
     * the camera interrupts to the Wi-Fi core. Plain face mode keeps the camera powered down. */
    return xTaskCreatePinnedToCore(camera_display_task, "camera_display", 4096,
                                   NULL, 5, NULL, 1) == pdPASS
               ? ESP_OK
               : ESP_ERR_NO_MEM;
}
