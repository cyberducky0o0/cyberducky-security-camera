#include "motion.h"

#include <stdlib.h>
#include <string.h>
#include "esp_camera.h"
#include "esp_log.h"
#include "frame_bus.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "motion";

#define FRAME_W        240
#define FRAME_H        240
#define CELL           8
#define GRID_W         (FRAME_W / CELL)
#define GRID_H         (FRAME_H / CELL)
#define CELLS          (GRID_W * GRID_H)

/* Each cell is the sum of two neighbouring 6-bit green values (0..126). */
#define CELL_THRESHOLD 8
#define MIN_CELLS      6
#define MIN_STREAK     2
#define PHOTO_FIRST_MS 250  /* first photo after motion starts: the subject is usually still entering */
#define PHOTO_GAP_MS   300  /* between photos of one burst */
#define PHOTO_COUNT    4    /* at most; fewer if the movement ends first */
#define HOLD_MS        800  /* motion "ends" after this long without a moving cell */
#define WARMUP_FRAMES  10   /* auto exposure and white balance settle after a camera start */
#define MAX_CELLS_PCT  75   /* more cells than this means a lighting change, not an object */

/* Compared with the previous frame, so only what moves right now counts. A background
 * model kept stale blobs "moving" for many seconds and the face stared at them. */
static int s_prev[CELLS];
static bool s_have_prev;
static int s_warmup;
static int s_streak;
static bool s_was_active;
static TickType_t s_last_hit;

static motion_photo_cb_t s_photo_cb;
static bool s_burst_active;
static unsigned s_photos_taken;
static TickType_t s_photo_due;
static TickType_t s_motion_start;

void motion_set_photo_callback(motion_photo_cb_t cb)
{
    s_photo_cb = cb;
}

static void finish_burst(void)
{
    s_burst_active = false;
    if (s_photo_cb) {
        s_photo_cb(NULL, s_photos_taken);
    }
}

/* Runs after analyze() on every frame, on the motion task, so the burst state needs no locking. */
static void photo_step(const camera_fb_t *fb)
{
    if (!s_burst_active) {
        return;
    }
    if (!s_was_active) {
        finish_burst(); /* movement ended before the burst did; send what we have */
        return;
    }
    const TickType_t now = xTaskGetTickCount();
    if ((int32_t)(now - s_photo_due) < 0) {
        return;
    }
    if (s_photo_cb) {
        s_photo_cb(fb, s_photos_taken);
    }
    s_photos_taken++;
    s_photo_due = now + pdMS_TO_TICKS(PHOTO_GAP_MS);
    if (s_photos_taken >= PHOTO_COUNT) {
        finish_burst();
    }
}

static volatile bool s_stop;
static volatile bool s_running;
/* bit 16 = active, bits 8..15 = y, bits 0..7 = x (each a signed value in -100..100) */
static volatile uint32_t s_result;

static void publish(bool active, float x, float y)
{
    const uint32_t packed = ((uint32_t)active << 16) |
                            ((uint32_t)(uint8_t)(int8_t)(y * 100.0f) << 8) |
                            (uint32_t)(uint8_t)(int8_t)(x * 100.0f);
    __atomic_store_n(&s_result, packed, __ATOMIC_RELAXED);
}

bool motion_get(float *x, float *y)
{
    const uint32_t packed = __atomic_load_n(&s_result, __ATOMIC_RELAXED);
    *x = (int8_t)(packed & 0xFF) / 100.0f;
    *y = (int8_t)((packed >> 8) & 0xFF) / 100.0f;
    return (packed >> 16) & 1;
}

static void analyze(const uint8_t *buf)
{
    /* Static: 3.6 KB would otherwise eat the whole task stack (only one motion task exists). */
    static int sample[CELLS];
    for (int gy = 0; gy < GRID_H; gy++) {
        const uint8_t *row = buf + (size_t)(gy * CELL + CELL / 2) * FRAME_W * 2;
        for (int gx = 0; gx < GRID_W; gx++) {
            const uint8_t *p = row + (gx * CELL + CELL / 2) * 2;
            /* RGB565 bytes are big-endian; green is the closest cheap match for brightness. */
            const int g0 = ((p[0] & 7) << 3) | (p[1] >> 5);
            const int g1 = ((p[2] & 7) << 3) | (p[3] >> 5);
            sample[gy * GRID_W + gx] = g0 + g1;
        }
    }

    if (!s_have_prev) {
        memcpy(s_prev, sample, sizeof(s_prev));
        s_have_prev = true;
        return;
    }

    int sum = 0;
    for (int i = 0; i < CELLS; i++) {
        sum += sample[i] - s_prev[i];
    }
    /* Removing the average change ignores whole-image brightness shifts from auto exposure. */
    const int mean = sum / CELLS;

    int count = 0, sx = 0, sy = 0;
    for (int i = 0; i < CELLS; i++) {
        if (abs(sample[i] - s_prev[i] - mean) > CELL_THRESHOLD) {
            count++;
            sx += i % GRID_W;
            sy += i / GRID_W;
        }
        s_prev[i] = sample[i];
    }

    if (s_warmup > 0) {
        s_warmup--;
        return;
    }

    const bool hit = count >= MIN_CELLS && count <= CELLS * MAX_CELLS_PCT / 100;
    s_streak = hit ? s_streak + 1 : 0;
    const TickType_t now = xTaskGetTickCount();

    if (s_streak >= MIN_STREAK) {
        s_last_hit = now;
        const float cx = (float)sx / count;
        const float cy = (float)sy / count;
        const float nx = (cx - (GRID_W - 1) / 2.0f) / ((GRID_W - 1) / 2.0f);
        const float ny = (cy - (GRID_H - 1) / 2.0f) / ((GRID_H - 1) / 2.0f);
        publish(true, nx, ny);
        if (!s_was_active) {
            s_was_active = true;
            s_motion_start = now;
            s_burst_active = true;
            s_photos_taken = 0;
            s_photo_due = now + pdMS_TO_TICKS(PHOTO_FIRST_MS);
            /* Integers in percent: float formatting needs far more stack than this task has. */
            ESP_LOGI(TAG, "Motion detected: %d cells at x=%d%% y=%d%%", count,
                     (int)(nx * 100), (int)(ny * 100));
        }
    } else if (s_was_active && (int32_t)(now - s_last_hit) >= (int32_t)pdMS_TO_TICKS(HOLD_MS)) {
        s_was_active = false;
        publish(false, 0, 0);
        ESP_LOGI(TAG, "Motion ended after %u ms",
                 (unsigned)((now - s_motion_start) * portTICK_PERIOD_MS));
    }
}

static void motion_task(void *arg)
{
    s_have_prev = false;
    s_warmup = WARMUP_FRAMES;
    s_streak = 0;
    s_was_active = false;
    s_burst_active = false;
    s_photos_taken = 0;

    int missed = 0;
    while (!s_stop) {
        camera_fb_t *fb = esp_camera_fb_get();
        if (!fb) {
            if (++missed % 50 == 1) {
                ESP_LOGW(TAG, "No camera frame (%d in a row)", missed);
            }
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        missed = 0;
        if (fb->width == FRAME_W && fb->height == FRAME_H &&
            fb->len == (size_t)FRAME_W * FRAME_H * 2) {
            analyze(fb->buf);
            photo_step(fb);
            frame_bus_publish(fb->buf, fb->len, fb->width, fb->height);
        }
        esp_camera_fb_return(fb);
    }

    if (s_burst_active) {
        finish_burst(); /* flush a half-collected burst so the sender never waits for it */
    }
    publish(false, 0, 0);
    s_running = false;
    vTaskDelete(NULL);
}

esp_err_t motion_start(void)
{
    if (s_running) {
        return ESP_OK;
    }
    s_stop = false;
    s_running = true;
    if (xTaskCreatePinnedToCore(motion_task, "motion", 6144, NULL, 3, NULL, 0) != pdPASS) {
        s_running = false;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void motion_stop(void)
{
    s_stop = true;
    while (s_running) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
