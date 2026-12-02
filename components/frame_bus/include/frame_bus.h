#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

/*
 * A one-frame hand-off between whoever owns the camera and anyone who wants to look at the picture.
 *
 * Only one task may call esp_camera_fb_get(): the display task in CAMERA mode, the motion task in WATCH
 * mode. Instead of a second reader, those tasks offer each frame here. Nothing is copied unless a
 * consumer has asked for frames (frame_bus_set_demand) and the slot is free, so the cost when nobody
 * is watching is one flag check per frame.
 *
 * A frame is either raw RGB565 (exactly 240x240) or a JPEG the camera already compressed (up to
 * FRAME_BUS_MAX_JPEG bytes). This module knows nothing about the camera driver itself, so producers
 * pass the raw fields.
 */

/* Largest JPEG the slot accepts; bigger ones are dropped. */
#define FRAME_BUS_MAX_JPEG (128u * 1024u)

typedef struct {
    const uint8_t *data; /* valid only until frame_bus_release() */
    size_t len;
    uint16_t width;
    uint16_t height;
    bool jpeg; /* true: data is already a JPEG; false: RGB565 */
    uint32_t seq; /* increments for every frame that was stored */
} frame_bus_frame_t;

/* Allocates the slot in PSRAM. Call once, before any other function. */
esp_err_t frame_bus_init(void);

/* Consumers call this with true while they need frames, and false when they stop. */
void frame_bus_set_demand(bool wanted);

/*
 * Producer side. Never blocks: if nobody wants frames, the slot is busy being read, or the frame has
 * an unexpected size, the frame is silently skipped.
 */
void frame_bus_publish(const uint8_t *buf, size_t len, uint16_t width, uint16_t height);

/*
 * Consumer side. Waits up to timeout for a frame newer than the last one this call returned, then
 * returns true with the slot locked: the producers skip frames until frame_bus_release() is called, so
 * keep the time between the two calls short (one JPEG encode).
 */
/* Same as frame_bus_publish() for a frame that is already a JPEG. */
void frame_bus_publish_jpeg(const uint8_t *buf, size_t len, uint16_t width, uint16_t height);

bool frame_bus_take(frame_bus_frame_t *out, TickType_t timeout);
void frame_bus_release(void);
