#include "gc9a01.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

static const char *TAG = "gc9a01";

static spi_device_handle_t s_spi_dev = NULL;

/* 10 lines of 240 pixels @ 2 bytes/pixel = 4800 bytes */
#define CHUNK_LINES 10
#define CHUNK_SIZE  (GC9A01_WIDTH * 2 * CHUNK_LINES)

static uint8_t *s_dma_chunk_buf = NULL;
static uint8_t *s_dma_chunk_buf2 = NULL;

/* Low-level command send */
static void gc9a01_write_cmd(uint8_t cmd)
{
    gpio_set_level(GC9A01_PIN_DC, 0); // DC = 0 for command

    spi_transaction_t t = {
        .length = 8,
        .tx_buffer = &cmd,
    };
    esp_err_t ret = spi_device_polling_transmit(s_spi_dev, &t);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to send command 0x%02X: %s", cmd, esp_err_to_name(ret));
    }
}

/* Low-level data send */
static void gc9a01_write_data(const uint8_t *data, size_t len)
{
    if (len == 0) return;

    gpio_set_level(GC9A01_PIN_DC, 1); // DC = 1 for data

    spi_transaction_t t = {
        .length = len * 8,
        .tx_buffer = data,
    };
    esp_err_t ret = spi_device_polling_transmit(s_spi_dev, &t);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to send data (%zu bytes): %s", len, esp_err_to_name(ret));
    }
}

typedef struct {
    uint8_t cmd;
    uint8_t data[16];
    uint8_t data_len;
    uint16_t delay_ms;
} gc9a01_init_cmd_t;

/* Standard GC9A01 initialization command table */
static const gc9a01_init_cmd_t s_init_cmds[] = {
    { 0xEF, {0}, 0, 0 },
    { 0xEB, {0x14}, 1, 0 },
    { 0xFE, {0}, 0, 0 },
    { 0xEF, {0}, 0, 0 },
    { 0xEB, {0x14}, 1, 0 },
    { 0x84, {0x40}, 1, 0 },
    { 0x85, {0xFF}, 1, 0 },
    { 0x86, {0xFF}, 1, 0 },
    { 0x87, {0xFF}, 1, 0 },
    { 0x88, {0x0A}, 1, 0 },
    { 0x89, {0x21}, 1, 0 },
    { 0x8A, {0x00}, 1, 0 },
    { 0x8B, {0x80}, 1, 0 },
    { 0x8C, {0x01}, 1, 0 },
    { 0x8D, {0x01}, 1, 0 },
    { 0x8E, {0xFF}, 1, 0 },
    { 0x8F, {0xFF}, 1, 0 },
    { 0xB6, {0x00, 0x20}, 2, 0 }, // Display Function Control
    { 0x36, {0x08}, 1, 0 },       // MADCTL: Memory Access Control (0x08 = BGR, 0x48/0xC8 = rotated)
    { 0x3A, {0x05}, 1, 0 },       // COLMOD: 16-bit RGB565
    { 0x90, {0x08, 0x08, 0x08, 0x08}, 4, 0 },
    { 0xBD, {0x06}, 1, 0 },
    { 0xBC, {0x00}, 1, 0 },
    { 0xFF, {0x60, 0x01, 0x04}, 3, 0 },
    { 0xC3, {0x13}, 1, 0 },       // Power Control 2
    { 0xC4, {0x13}, 1, 0 },       // Power Control 3
    { 0xC9, {0x22}, 1, 0 },       // Power Control 4
    { 0xBE, {0x11}, 1, 0 },
    { 0xE1, {0x10, 0x0E}, 2, 0 },
    { 0xDF, {0x21, 0x0C, 0x02}, 3, 0 },
    { 0xF0, {0x45, 0x09, 0x08, 0x08, 0x26, 0x2A}, 6, 0 },
    { 0xF1, {0x43, 0x70, 0x72, 0x36, 0x37, 0x6F}, 6, 0 },
    { 0xF2, {0x45, 0x09, 0x08, 0x08, 0x26, 0x2A}, 6, 0 },
    { 0xF3, {0x43, 0x70, 0x72, 0x36, 0x37, 0x6F}, 6, 0 },
    { 0xED, {0x1B, 0x0B}, 2, 0 },
    { 0xAE, {0x77}, 1, 0 },
    { 0xCD, {0x63}, 1, 0 },
    { 0x70, {0x07, 0x07, 0x04, 0x0E, 0x0F, 0x09, 0x07, 0x08, 0x03}, 9, 0 },
    { 0xE8, {0x34}, 1, 0 },
    { 0x62, {0x18, 0x0D, 0x71, 0xED, 0x70, 0x70, 0x18, 0x0F, 0x71, 0xEF, 0x70, 0x70}, 12, 0 },
    { 0x63, {0x18, 0x11, 0x71, 0xF1, 0x70, 0x70, 0x18, 0x13, 0x71, 0xF3, 0x70, 0x70}, 12, 0 },
    { 0x64, {0x28, 0x29, 0xF1, 0x01, 0xF1, 0x00, 0x07}, 7, 0 },
    { 0x66, {0x3C, 0x00, 0xCD, 0x67, 0x45, 0x45, 0x10, 0x00, 0x00, 0x00}, 10, 0 },
    { 0x67, {0x00, 0x3C, 0x00, 0x00, 0x00, 0x01, 0x54, 0x10, 0x32, 0x98}, 10, 0 },
    { 0x74, {0x10, 0x85, 0x80, 0x00, 0x00, 0x4E, 0x00}, 7, 0 },
    { 0x98, {0x3E, 0x07}, 2, 0 },
    { 0x35, {0}, 0, 0 },          // Tearing effect ON
    { 0x21, {0}, 0, 0 },          // INVON: Display Inversion ON (required for IPS)
    { 0x11, {0}, 0, 120 },        // SLPOUT: Sleep Out, wait 120ms
    { 0x29, {0}, 0, 20 },         // DISPON: Display ON, wait 20ms
};

esp_err_t gc9a01_init(void)
{
    ESP_LOGI(TAG, "Initializing GC9A01 display on SPI (CLK:%d, MOSI:%d, DC:%d)...",
             GC9A01_PIN_CLK, GC9A01_PIN_MOSI, GC9A01_PIN_DC);

    // 1. Configure the DC pin as output
    gpio_config_t dc_conf = {
        .pin_bit_mask = (1ULL << GC9A01_PIN_DC),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&dc_conf));

    // 2. Configure the hardware SPI bus (SPI2 / HSPI)
    spi_bus_config_t buscfg = {
        .miso_io_num = -1,
        .mosi_io_num = GC9A01_PIN_MOSI,
        .sclk_io_num = GC9A01_PIN_CLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = CHUNK_SIZE,
    };
    esp_err_t ret = spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize SPI bus: %s", esp_err_to_name(ret));
        return ret;
    }

    // 3. Attach the display to the SPI bus
    spi_device_interface_config_t devcfg = {
        .clock_speed_hz = 40 * 1000 * 1000, // 40 MHz SPI clock for fast frame rate
        .mode = 0,                          // SPI mode 0 (CPOL=0, CPHA=0)
        .spics_io_num = -1,                 // CS handled externally (tied to GND)
        .queue_size = 2,
    };
    ret = spi_bus_add_device(SPI2_HOST, &devcfg, &s_spi_dev);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add SPI device: %s", esp_err_to_name(ret));
        return ret;
    }

    // 4. Allocate two DMA-capable chunk buffers in internal SRAM (the SPI DMA cannot read PSRAM)
    s_dma_chunk_buf = heap_caps_malloc(CHUNK_SIZE, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    s_dma_chunk_buf2 = heap_caps_malloc(CHUNK_SIZE, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!s_dma_chunk_buf || !s_dma_chunk_buf2) {
        ESP_LOGE(TAG, "Failed to allocate internal DMA chunk buffer (%d bytes)", CHUNK_SIZE);
        return ESP_ERR_NO_MEM;
    }

    // 5. Send initialization command sequence
    size_t num_cmds = sizeof(s_init_cmds) / sizeof(s_init_cmds[0]);
    for (size_t i = 0; i < num_cmds; i++) {
        gc9a01_write_cmd(s_init_cmds[i].cmd);
        if (s_init_cmds[i].data_len > 0) {
            gc9a01_write_data(s_init_cmds[i].data, s_init_cmds[i].data_len);
        }
        if (s_init_cmds[i].delay_ms > 0) {
            vTaskDelay(pdMS_TO_TICKS(s_init_cmds[i].delay_ms));
        }
    }

    ESP_LOGI(TAG, "GC9A01 initialized successfully (240x240 RGB565)");
    return ESP_OK;
}

void gc9a01_set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    uint8_t data_x[4] = {
        (uint8_t)(x0 >> 8), (uint8_t)(x0 & 0xFF),
        (uint8_t)(x1 >> 8), (uint8_t)(x1 & 0xFF)
    };
    uint8_t data_y[4] = {
        (uint8_t)(y0 >> 8), (uint8_t)(y0 & 0xFF),
        (uint8_t)(y1 >> 8), (uint8_t)(y1 & 0xFF)
    };

    gc9a01_write_cmd(0x2A); // CASET: Column Address Set
    gc9a01_write_data(data_x, 4);

    gc9a01_write_cmd(0x2B); // RASET: Row Address Set
    gc9a01_write_data(data_y, 4);

    gc9a01_write_cmd(0x2C); // RAMWR: Memory Write
}

void gc9a01_set_orientation(uint8_t rotation, bool mirror)
{
    /* MADCTL bits: MY 0x80, MX 0x40, MV 0x20, BGR 0x08 */
    static const uint8_t madctl[4] = {0x08, 0x68, 0xC8, 0xA8};
    uint8_t value = madctl[rotation & 3];

    if (mirror) {
        value ^= 0x40;
    }
    gc9a01_write_cmd(0x36);
    gc9a01_write_data(&value, 1);
}

void gc9a01_set_invert(bool invert)
{
    gc9a01_write_cmd(invert ? 0x21 : 0x20);
}

typedef void (*chunk_fill_fn)(uint8_t *dst, size_t offset, size_t n, void *ctx);

/* Ping-pong: the SPI DMA sends one chunk while the CPU fills the next one. */
static void stream_frame(size_t total, chunk_fill_fn fill, void *ctx)
{
    if (!s_dma_chunk_buf || !s_dma_chunk_buf2 || !s_spi_dev) return;

    gc9a01_set_window(0, 0, GC9A01_WIDTH - 1, GC9A01_HEIGHT - 1);
    gpio_set_level(GC9A01_PIN_DC, 1);

    uint8_t *bufs[2] = {s_dma_chunk_buf, s_dma_chunk_buf2};
    spi_transaction_t trans[2] = {0};
    int in_flight = 0;
    size_t offset = 0;
    int idx = 0;

    while (offset < total) {
        size_t to_send = total - offset;
        if (to_send > CHUNK_SIZE) {
            to_send = CHUNK_SIZE;
        }
        if (in_flight == 2) {
            spi_transaction_t *done;
            spi_device_get_trans_result(s_spi_dev, &done, portMAX_DELAY);
            in_flight--;
        }
        fill(bufs[idx], offset, to_send, ctx);
        trans[idx].length = to_send * 8;
        trans[idx].tx_buffer = bufs[idx];
        if (spi_device_queue_trans(s_spi_dev, &trans[idx], portMAX_DELAY) != ESP_OK) {
            break;
        }
        in_flight++;
        idx ^= 1;
        offset += to_send;
    }

    while (in_flight > 0) {
        spi_transaction_t *done;
        spi_device_get_trans_result(s_spi_dev, &done, portMAX_DELAY);
        in_flight--;
    }
}

static void fill_from_buffer(uint8_t *dst, size_t offset, size_t n, void *ctx)
{
    memcpy(dst, (const uint8_t *)ctx + offset, n);
}

void gc9a01_draw_frame(const uint8_t *frame_buffer, size_t len)
{
    if (!frame_buffer) return;
    stream_frame(len, fill_from_buffer, (void *)frame_buffer);
}

typedef struct {
    gc9a01_row_fn fn;
    void *ctx;
} rows_ctx_t;

static void fill_from_rows(uint8_t *dst, size_t offset, size_t n, void *ctx)
{
    const rows_ctx_t *r = ctx;
    const size_t row_bytes = GC9A01_WIDTH * 2;
    r->fn((int)(offset / row_bytes), (int)(n / row_bytes), (uint16_t *)dst, r->ctx);
}

void gc9a01_draw_rows(gc9a01_row_fn fn, void *ctx)
{
    rows_ctx_t r = {.fn = fn, .ctx = ctx};
    stream_frame((size_t)GC9A01_WIDTH * GC9A01_HEIGHT * 2, fill_from_rows, &r);
}

void gc9a01_fill_color(uint16_t color)
{
    if (!s_dma_chunk_buf || !s_spi_dev) return;

    /* Fill chunk buffer with the requested color (16-bit RGB565) */
    uint16_t *buf16 = (uint16_t *)s_dma_chunk_buf;
    size_t pixels_in_chunk = CHUNK_SIZE / 2;
    for (size_t i = 0; i < pixels_in_chunk; i++) {
        buf16[i] = (color >> 8) | (color << 8); // Swap endianness for SPI transmission
    }

    gc9a01_set_window(0, 0, GC9A01_WIDTH - 1, GC9A01_HEIGHT - 1);

    size_t total_bytes = GC9A01_WIDTH * GC9A01_HEIGHT * 2;
    size_t offset = 0;
    while (offset < total_bytes) {
        size_t to_send = total_bytes - offset;
        if (to_send > CHUNK_SIZE) {
            to_send = CHUNK_SIZE;
        }
        gc9a01_write_data(s_dma_chunk_buf, to_send);
        offset += to_send;
    }
}

