#include "discord_notify.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "img_converters.h"

#include "secrets.h"
#include "wifi_sta.h"

static const char *TAG = "discord";

static char s_webhook_url[SECRETS_URL_MAX + 1];

#define COOLDOWN_MS  5000
#define JPEG_QUALITY 80
#define SNAPSHOT_COOLDOWN_MS 5000
#define SNAPSHOT_MAX_BYTES   (200 * 1024) /* a 240x240 JPEG is ~10 KB; this only guards against nonsense */
#define BURST_MAX    4 /* must be >= PHOTO_COUNT in motion.c; Discord allows up to 10 files per message */
#define BOUNDARY     "----esp32cam-motion-7f3a9c"

static const char BODY_PREFIX[] =
    "--" BOUNDARY "\r\n"
    "Content-Disposition: form-data; name=\"payload_json\"\r\n"
    "Content-Type: application/json\r\n\r\n"
    "{\"content\":\"Motion detected by the ESP32-CAM\"}\r\n";
static const char SNAPSHOT_PREFIX[] =
    "--" BOUNDARY "\r\n"
    "Content-Disposition: form-data; name=\"payload_json\"\r\n"
    "Content-Type: application/json\r\n\r\n"
    "{\"content\":\"Snapshot from CyberDucky Vision\"}\r\n";
static const char FILE_END[] = "\r\n";
static const char BODY_SUFFIX[] = "--" BOUNDARY "--\r\n";

typedef struct {
    uint8_t *jpeg[BURST_MAX];
    size_t len[BURST_MAX];
    unsigned count;
    bool manual; /* a snapshot requested by a person, not a motion burst */
} burst_t;

/* send_burst() sizes the body from one header, which only works while every file index is a single digit. */
_Static_assert(BURST_MAX <= 10, "file index must stay one digit");

static QueueHandle_t s_queue;
static TickType_t s_next_allowed;
static TickType_t s_next_manual; /* snapshot rate limit; only touched by the caller of discord_notify_send_snapshot */
/* Only touched by the motion task (the caller of discord_notify_motion). */
static burst_t s_collect;
static bool s_collecting;

static void burst_free(burst_t *b)
{
    for (unsigned i = 0; i < b->count; i++) {
        free(b->jpeg[i]);
    }
    memset(b, 0, sizeof(*b));
}

static bool write_all(esp_http_client_handle_t client, const char *data, size_t len)
{
    while (len > 0) {
        int n = esp_http_client_write(client, data, len);
        if (n <= 0) {
            return false;
        }
        data += n;
        len -= n;
    }
    return true;
}

/* Header of one file part. Returns its length, or 0 if it did not fit. */
static size_t file_header(char *buf, size_t size, unsigned index, bool manual)
{
    const int n = snprintf(buf, size,
                           "--" BOUNDARY "\r\n"
                           "Content-Disposition: form-data; name=\"files[%u]\"; filename=\"%s-%u.jpg\"\r\n"
                           "Content-Type: image/jpeg\r\n\r\n",
                           index, manual ? "snapshot" : "motion", index);
    return n > 0 && (size_t)n < size ? (size_t)n : 0;
}

static void send_burst(const burst_t *burst)
{
    char header[160];
    const size_t header_len = file_header(header, sizeof(header), BURST_MAX - 1, burst->manual);
    const char *prefix = burst->manual ? SNAPSHOT_PREFIX : BODY_PREFIX;
    const size_t prefix_len = burst->manual ? sizeof(SNAPSHOT_PREFIX) - 1 : sizeof(BODY_PREFIX) - 1;
    if (header_len == 0) {
        ESP_LOGE(TAG, "Internal error: file header too long");
        return;
    }

    /* The body length must be known up front. Index digits are 1 char for every index below 10. */
    size_t body_len = prefix_len + sizeof(BODY_SUFFIX) - 1;
    size_t total_bytes = 0;
    for (unsigned i = 0; i < burst->count; i++) {
        body_len += header_len + burst->len[i] + sizeof(FILE_END) - 1;
        total_bytes += burst->len[i];
    }

    esp_http_client_config_t config = {
        .url = s_webhook_url,
        .method = HTTP_METHOD_POST,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 15000,
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        ESP_LOGE(TAG, "HTTP client init failed");
        return;
    }
    esp_http_client_set_header(client, "Content-Type",
                               "multipart/form-data; boundary=" BOUNDARY);

    bool ok = esp_http_client_open(client, body_len) == ESP_OK &&
              write_all(client, prefix, prefix_len);
    for (unsigned i = 0; ok && i < burst->count; i++) {
        file_header(header, sizeof(header), i, burst->manual);
        ok = write_all(client, header, header_len) &&
             write_all(client, (const char *)burst->jpeg[i], burst->len[i]) &&
             write_all(client, FILE_END, sizeof(FILE_END) - 1);
    }
    ok = ok && write_all(client, BODY_SUFFIX, sizeof(BODY_SUFFIX) - 1);

    if (ok && esp_http_client_fetch_headers(client) >= 0) {
        const int status = esp_http_client_get_status_code(client);
        if (status >= 200 && status < 300) {
            ESP_LOGI(TAG, "%s sent (%u photos, %u KB)", burst->manual ? "Snapshot" : "Alert", burst->count, (unsigned)(total_bytes / 1024));
        } else {
            ESP_LOGE(TAG, "Discord rejected the alert: HTTP %d", status);
        }
    } else {
        ESP_LOGE(TAG, "Alert failed (connection or TLS error)");
    }

    esp_http_client_close(client);
    esp_http_client_cleanup(client);
}

static void sender_task(void *arg)
{
    /* Best effort: certificates are still checked without a synced clock in this build. */
    if (esp_netif_sntp_sync_wait(pdMS_TO_TICKS(10000)) != ESP_OK) {
        ESP_LOGW(TAG, "Clock not synced yet; sending anyway");
    }

    burst_t burst;
    while (true) {
        if (xQueueReceive(s_queue, &burst, portMAX_DELAY) == pdTRUE) {
            ESP_LOGI(TAG, "Sending alert; free heap %u KB (internal)",
                     (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
            send_burst(&burst);
            burst_free(&burst);
        }
    }
}

esp_err_t discord_notify_start(const char *webhook_url)
{
    if (!webhook_url || strncmp(webhook_url, "https://", 8) != 0) {
        ESP_LOGW(TAG, "No webhook URL saved; alerts are disabled");
        return ESP_ERR_INVALID_STATE;
    }
    strlcpy(s_webhook_url, webhook_url, sizeof(s_webhook_url));

    s_queue = xQueueCreate(1, sizeof(burst_t));
    if (!s_queue) {
        return ESP_ERR_NO_MEM;
    }

    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    esp_err_t err = esp_netif_sntp_init(&sntp);
    if (err != ESP_OK) {
        return err;
    }

    /* TLS needs a deep stack; core 0 keeps it away from the display and camera on core 1. */
    return xTaskCreatePinnedToCore(sender_task, "discord", 10240, NULL, 2, NULL, 0) == pdPASS
               ? ESP_OK
               : ESP_ERR_NO_MEM;
}

static void flush_burst(void)
{
    s_collecting = false;
    if (s_collect.count == 0) {
        return;
    }
    if (xQueueSend(s_queue, &s_collect, 0) == pdTRUE) {
        memset(&s_collect, 0, sizeof(s_collect)); /* ownership moved to the sender task */
    } else {
        ESP_LOGW(TAG, "Previous alert still sending; dropping this one");
        burst_free(&s_collect);
    }
}

void discord_notify_motion(const camera_fb_t *fb, unsigned index)
{
    if (!s_queue) {
        return;
    }
    if (!fb) { /* burst over */
        if (s_collecting) {
            flush_burst();
        }
        return;
    }

    if (index == 0) {
        s_collecting = false;
        burst_free(&s_collect);
        if (!wifi_sta_is_connected()) {
            return;
        }
        const TickType_t now = xTaskGetTickCount();
        if ((int32_t)(now - s_next_allowed) < 0) {
            return;
        }
        s_next_allowed = now + pdMS_TO_TICKS(COOLDOWN_MS);
        s_collecting = true;
    }
    if (!s_collecting || s_collect.count >= BURST_MAX) {
        return;
    }

    uint8_t *jpeg = NULL;
    size_t len = 0;
    if (!fmt2jpg(fb->buf, fb->len, fb->width, fb->height, fb->format, JPEG_QUALITY, &jpeg, &len)) {
        ESP_LOGE(TAG, "JPEG encoding failed");
        return;
    }
    s_collect.jpeg[s_collect.count] = jpeg;
    s_collect.len[s_collect.count] = len;
    s_collect.count++;
}

esp_err_t discord_notify_send_snapshot(const uint8_t *jpeg, size_t len)
{
    if (!s_queue || !wifi_sta_is_connected()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!jpeg || len == 0 || len > SNAPSHOT_MAX_BYTES) {
        return ESP_ERR_INVALID_ARG;
    }
    const TickType_t now = xTaskGetTickCount();
    if ((int32_t)(now - s_next_manual) < 0) {
        return ESP_ERR_NOT_FINISHED;
    }

    burst_t b = {.count = 1, .manual = true};
    b.jpeg[0] = malloc(len);
    if (!b.jpeg[0]) {
        return ESP_ERR_NO_MEM;
    }
    memcpy(b.jpeg[0], jpeg, len);
    b.len[0] = len;
    if (xQueueSend(s_queue, &b, 0) != pdTRUE) {
        free(b.jpeg[0]);
        return ESP_ERR_NOT_FINISHED;
    }
    s_next_manual = now + pdMS_TO_TICKS(SNAPSHOT_COOLDOWN_MS);
    return ESP_OK;
}
