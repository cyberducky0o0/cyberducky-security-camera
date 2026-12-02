#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* GC9A01 display geometry */
#define GC9A01_WIDTH  240
#define GC9A01_HEIGHT 240

/* Hardware SPI Pin configuration for ESP32-CAM (AI-Thinker) */
#define GC9A01_PIN_CLK   14  /* SCL  - HSPI CLK  */
#define GC9A01_PIN_MOSI  13  /* SDA  - HSPI MOSI */
#define GC9A01_PIN_DC    15  /* DC   - Data/Command select */
/* Note: CS is tied to GND. RST is tied to 3.3V or board EN. */

/**
 * @brief Initialize the SPI bus and send the GC9A01 startup command sequence.
 * @return ESP_OK on success, or error code on failure.
 */
esp_err_t gc9a01_init(void);

/**
 * @brief Set the active drawing memory window on the GC9A01.
 * @param x0 Start column (0..239)
 * @param y0 Start row (0..239)
 * @param x1 End column (0..239)
 * @param y1 End row (0..239)
 */
void gc9a01_set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1);

/**
 * @brief Stream a full 240x240 RGB565 frame to the display.
 *        Uses internal SRAM DMA chunking to bypass the ESP32 PSRAM DMA limit.
 * @param frame_buffer Pointer to raw 240x240 RGB565 pixel data (115,200 bytes).
 * @param len Total length of frame data in bytes.
 */
void gc9a01_draw_frame(const uint8_t *frame_buffer, size_t len);

/**
 * @brief Called for each band of rows while a frame is generated.
 * @param y0 First row of the band.
 * @param lines Number of rows to fill.
 * @param dst lines * 240 pixels, already in panel byte order (use gc9a01_color).
 */
typedef void (*gc9a01_row_fn)(int y0, int lines, uint16_t *dst, void *ctx);

/**
 * @brief Draw a full frame generated on the fly, without a frame buffer.
 */
void gc9a01_draw_rows(gc9a01_row_fn fn, void *ctx);

/* RGB888 to an RGB565 value in the byte order the panel expects over SPI. */
static inline uint16_t gc9a01_color(uint8_t r, uint8_t g, uint8_t b)
{
    uint16_t v = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    return (uint16_t)((v >> 8) | (v << 8));
}

/**
 * @brief Set the display rotation and mirroring.
 * @param rotation 0..3, in 90 degree steps.
 * @param mirror Mirror the image horizontally.
 */
void gc9a01_set_orientation(uint8_t rotation, bool mirror);

/**
 * @brief Enable or disable display color inversion (needed for most IPS panels).
 */
void gc9a01_set_invert(bool invert);

/**
 * @brief Fill the entire 240x240 screen with a single RGB565 color.
 * @param color 16-bit RGB565 color value (e.g. 0x0000 = Black, 0xFFFF = White).
 */
void gc9a01_fill_color(uint16_t color);

#ifdef __cplusplus
}
#endif

