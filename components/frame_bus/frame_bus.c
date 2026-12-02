#include "frame_bus.h"

#include <stdatomic.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/semphr.h"

static const char *TAG = "frame_bus";

/* Raw frames are exactly 240x240 RGB565 (the camera is configured for that); JPEGs may be any size up to the cap. */
#define RAW_BYTES  (240u * 240u * 2u)
#define SLOT_BYTES (RAW_BYTES > FRAME_BUS_MAX_JPEG ? RAW_BYTES : FRAME_BUS_MAX_JPEG)

static uint8_t *s_slot;
static uint16_t s_width;
static uint16_t s_height;
static size_t s_len;
static bool s_jpeg;
static uint32_t s_seq;            /* written only while s_lock is held */
static uint32_t s_taken_seq;      /* last seq returned by frame_bus_take, consumer-only */
static SemaphoreHandle_t s_lock;  /* held by a producer while copying, by the consumer while reading */
static SemaphoreHandle_t s_fresh; /* given once per stored frame to wake the consumer */
static atomic_bool s_demand;

esp_err_t frame_bus_init(void)
{
    if (s_slot) {
        return ESP_OK;
    }
    s_slot = heap_caps_malloc(SLOT_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_lock = xSemaphoreCreateMutex();
    s_fresh = xSemaphoreCreateBinary();
    if (!s_slot || !s_lock || !s_fresh) {
        ESP_LOGE(TAG, "Out of memory");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void frame_bus_set_demand(bool wanted)
{
    atomic_store(&s_demand, wanted);
}

static void store(const uint8_t *buf, size_t len, uint16_t width, uint16_t height, bool jpeg)
{
    if (!s_slot || !atomic_load(&s_demand)) {
        return;
    }
    /* Zero timeout: if the consumer is still encoding the previous frame, drop this one. */
    if (xSemaphoreTake(s_lock, 0) != pdTRUE) {
        return;
    }
    memcpy(s_slot, buf, len);
    s_len = len;
    s_jpeg = jpeg;
    s_width = width;
    s_height = height;
    s_seq++;
    xSemaphoreGive(s_lock);
    xSemaphoreGive(s_fresh);
}

void frame_bus_publish(const uint8_t *buf, size_t len, uint16_t width, uint16_t height)
{
    if (len == RAW_BYTES) {
        store(buf, len, width, height, false);
    }
}

void frame_bus_publish_jpeg(const uint8_t *buf, size_t len, uint16_t width, uint16_t height)
{
    if (len > 0 && len <= FRAME_BUS_MAX_JPEG) {
        store(buf, len, width, height, true);
    }
}

bool frame_bus_take(frame_bus_frame_t *out, TickType_t timeout)
{
    if (!s_slot || xSemaphoreTake(s_fresh, timeout) != pdTRUE) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_seq == s_taken_seq) { /* stale wake-up from an earlier frame */
        xSemaphoreGive(s_lock);
        return false;
    }
    s_taken_seq = s_seq;
    out->data = s_slot;
    out->len = s_len;
    out->jpeg = s_jpeg;
    out->width = s_width;
    out->height = s_height;
    out->seq = s_seq;
    return true;
}

void frame_bus_release(void)
{
    xSemaphoreGive(s_lock);
}
