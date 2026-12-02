#include "live_stream.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_camera.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "frame_bus.h"
#include "img_converters.h"
#include "live_auth.h"
#include "settings.h"

static const char *TAG = "live";

#define LIVE_PORT         80
#define LIVE_CTRL_PORT    32768 /* httpd default; must differ from any other httpd instance (the old settings page used it) */
#define MAX_VIEWERS       2
#define KEY_MIN_LEN       8
#define JPEG_QUALITY      70
#define SIGNAL_TIMEOUT_MS 3000  /* no new frame for this long = "no signal" */
#define STREAM_IDLE_MS    10000 /* a stream with no frames this long is closed; the page reconnects */
#define SNAPSHOT_WAIT_MS  2000
#define LOGIN_DELAY_MS    1000  /* slows down guessing; the server handles one request at a time */
#define ENCODER_STACK     8192
#define VIEWER_STACK      4096
#define BOUNDARY          "frame"

/* The page may only talk to this device: no outside scripts, fonts, images or frames. */
#define CSP "default-src 'self'; img-src 'self' blob: data:; style-src 'self' 'unsafe-inline'; " \
            "script-src 'self' 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'"

extern const uint8_t index_html_start[] asm("_binary_index_html_start");
extern const uint8_t index_html_end[] asm("_binary_index_html_end");

/* One encoded picture. Shared by every viewer; freed when the last holder lets go. */
typedef struct {
    uint8_t *data;
    size_t len;
    uint32_t seq;
    int refs; /* guarded by s_jpeg_lock */
} jpeg_t;

static char s_key[LIVE_AUTH_MAX_LEN + 1];
static char s_token[LIVE_AUTH_TOKEN_HEX + 1]; /* random per boot; the value of the "sid" cookie */

static SemaphoreHandle_t s_jpeg_lock;
static jpeg_t *s_latest;
static TaskHandle_t s_encoder;
static live_stream_share_fn s_share;
static httpd_handle_t s_server;
static atomic_int s_demand;  /* streams + snapshots currently wanting frames */
static atomic_int s_viewers; /* open streams */
static atomic_uint s_last_frame_tick;
static atomic_uint s_fps_x10;

/* ---- shared JPEG slot -------------------------------------------------------------------------------- */

static void jpeg_unref(jpeg_t *j)
{
    if (!j) {
        return;
    }
    xSemaphoreTake(s_jpeg_lock, portMAX_DELAY);
    const bool last = --j->refs == 0;
    xSemaphoreGive(s_jpeg_lock);
    if (last) {
        free(j->data);
        free(j);
    }
}

/* Returns the newest picture with a reference the caller must release, or NULL if none is newer than seq. */
static jpeg_t *jpeg_ref_if_newer(uint32_t seq)
{
    jpeg_t *j = NULL;
    xSemaphoreTake(s_jpeg_lock, portMAX_DELAY);
    if (s_latest && s_latest->seq != seq) {
        j = s_latest;
        j->refs++;
    }
    xSemaphoreGive(s_jpeg_lock);
    return j;
}

static uint32_t jpeg_latest_seq(void)
{
    xSemaphoreTake(s_jpeg_lock, portMAX_DELAY);
    const uint32_t seq = s_latest ? s_latest->seq : 0;
    xSemaphoreGive(s_jpeg_lock);
    return seq;
}

static void jpeg_replace(jpeg_t *fresh)
{
    xSemaphoreTake(s_jpeg_lock, portMAX_DELAY);
    jpeg_t *old = s_latest;
    s_latest = fresh;
    xSemaphoreGive(s_jpeg_lock);
    jpeg_unref(old);
}

/* Polls rather than blocks: with at most a few viewers a 10 ms poll is cheaper than a wake-up scheme. */
static jpeg_t *jpeg_wait_newer(uint32_t seq, uint32_t timeout_ms)
{
    const TickType_t start = xTaskGetTickCount();
    for (;;) {
        jpeg_t *j = jpeg_ref_if_newer(seq);
        if (j) {
            return j;
        }
        if ((xTaskGetTickCount() - start) >= pdMS_TO_TICKS(timeout_ms)) {
            return NULL;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

/* ---- demand and encoder ------------------------------------------------------------------------------ */

static void demand_acquire(void)
{
    atomic_fetch_add(&s_demand, 1);
    xTaskNotifyGive(s_encoder);
}

static void demand_release(void)
{
    atomic_fetch_sub(&s_demand, 1);
}

static void update_fps(TickType_t now, TickType_t *prev)
{
    const uint32_t dt = (now - *prev) * portTICK_PERIOD_MS;
    *prev = now;
    if (dt == 0 || dt > 1000) { /* first frame after a pause */
        return;
    }
    const unsigned old = atomic_load(&s_fps_x10);
    const unsigned inst = 10000u / dt;
    atomic_store(&s_fps_x10, old == 0 ? inst : (old * 7 + inst * 3) / 10);
}

/* Turns frames from frame_bus into JPEGs (software-encoding RGB565, passing camera JPEGs through), but only while somebody is watching. */
static void encoder_task(void *arg)
{
    TickType_t prev_frame = 0;
    TickType_t log_at = xTaskGetTickCount();
    uint32_t seq = 0, encoded = 0, enc_ms = 0, bytes = 0;

    for (;;) {
        if (atomic_load(&s_demand) == 0) {
            frame_bus_set_demand(false);
            jpeg_replace(NULL); /* hand the memory back while idle */
            atomic_store(&s_fps_x10, 0);
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            frame_bus_set_demand(true);
            log_at = xTaskGetTickCount();
            encoded = enc_ms = bytes = 0;
            continue;
        }

        frame_bus_frame_t f;
        if (!frame_bus_take(&f, pdMS_TO_TICKS(500))) {
            continue; /* camera off or no new frame yet */
        }
        uint8_t *buf = NULL;
        size_t len = 0;
        const TickType_t t0 = xTaskGetTickCount();
        bool ok;
        if (f.jpeg) { /* the camera already compressed it: just take a copy out of the slot */
            buf = malloc(f.len);
            ok = buf != NULL;
            if (ok) {
                memcpy(buf, f.data, f.len);
                len = f.len;
            }
        } else {
            ok = fmt2jpg((uint8_t *)f.data, f.len, f.width, f.height, PIXFORMAT_RGB565, JPEG_QUALITY, &buf, &len);
        }
        frame_bus_release(); /* producers can store the next frame while we publish this one */
        if (!ok) {
            ESP_LOGW(TAG, "JPEG encoding failed");
            continue;
        }
        const TickType_t now = xTaskGetTickCount();

        jpeg_t *j = malloc(sizeof(*j));
        if (!j) {
            free(buf);
            continue;
        }
        j->data = buf;
        j->len = len;
        j->seq = ++seq;
        j->refs = 1; /* the slot's own reference */
        jpeg_replace(j);

        atomic_store(&s_last_frame_tick, now);
        update_fps(now, &prev_frame);
        encoded++;
        enc_ms += (now - t0) * portTICK_PERIOD_MS;
        bytes += len;
        if (now - log_at >= pdMS_TO_TICKS(5000) && encoded > 0) {
            ESP_LOGI(TAG, "%.1f fps, encode %u ms, %u KB/frame, %d viewer(s), encoder stack spare %u B",
                     atomic_load(&s_fps_x10) / 10.0f, (unsigned)(enc_ms / encoded), (unsigned)(bytes / encoded / 1024),
                     atomic_load(&s_viewers), (unsigned)uxTaskGetStackHighWaterMark(NULL));
            log_at = now;
            encoded = enc_ms = bytes = 0;
        }
    }
}

/* ---- authentication ---------------------------------------------------------------------------------- */

/* Copies a request header into out. False if it is missing or does not fit (never truncates). */
static bool get_header(httpd_req_t *req, const char *name, char *out, size_t out_size)
{
    const size_t len = httpd_req_get_hdr_value_len(req, name);
    if (len == 0 || len >= out_size) {
        return false;
    }
    return httpd_req_get_hdr_value_str(req, name, out, out_size) == ESP_OK;
}

static bool authorized(httpd_req_t *req)
{
    char cookies[256];
    char sid[LIVE_AUTH_TOKEN_HEX + 1];
    return get_header(req, "Cookie", cookies, sizeof(cookies)) &&
           live_auth_cookie_get(cookies, "sid", sid, sizeof(sid)) && live_auth_equal(sid, s_token);
}

static esp_err_t send_unauthorized(httpd_req_t *req)
{
    httpd_resp_set_status(req, "401 Unauthorized");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, "login required", HTTPD_RESP_USE_STRLEN);
}

static esp_err_t send_unavailable(httpd_req_t *req, const char *message)
{
    httpd_resp_set_status(req, "503 Service Unavailable");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, message, HTTPD_RESP_USE_STRLEN);
}

/* State-changing requests must carry a custom header, which a web page on another site cannot add without
 * the browser first asking this server for permission (it never grants it). */
static bool has_custom_header(httpd_req_t *req)
{
    char v[4];
    return get_header(req, "X-Live", v, sizeof(v)) && strcmp(v, "1") == 0;
}

static esp_err_t login_handler(httpd_req_t *req)
{
    char given[LIVE_AUTH_MAX_LEN + 1];
    const bool ok = get_header(req, "X-Access-Key", given, sizeof(given)) && live_auth_equal(given, s_key);
    memset(given, 0, sizeof(given));
    if (!ok) {
        ESP_LOGW(TAG, "Login failed");
        vTaskDelay(pdMS_TO_TICKS(LOGIN_DELAY_MS));
        return send_unauthorized(req);
    }
    char cookie[96];
    if (snprintf(cookie, sizeof(cookie), "sid=%s; HttpOnly; SameSite=Strict; Path=/", s_token) >= (int)sizeof(cookie)) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "error");
    }
    httpd_resp_set_hdr(req, "Set-Cookie", cookie);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, "ok", HTTPD_RESP_USE_STRLEN);
}

/* ---- simple pages and endpoints ---------------------------------------------------------------------- */

static esp_err_t index_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Content-Security-Policy", CSP);
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
    return httpd_resp_send(req, (const char *)index_html_start, index_html_end - index_html_start);
}

static esp_err_t status_handler(httpd_req_t *req)
{
    if (!authorized(req)) {
        return send_unauthorized(req);
    }
    app_settings_t s;
    settings_get(&s);
    const uint32_t since_ms = (xTaskGetTickCount() - atomic_load(&s_last_frame_tick)) * portTICK_PERIOD_MS;
    const bool signal = s.mode != SETTINGS_MODE_EYE && atomic_load(&s_demand) > 0 && since_ms < SIGNAL_TIMEOUT_MS;

    char json[160];
    snprintf(json, sizeof(json),
             "{\"mode\":%u,\"signal\":%s,\"fps\":%.1f,\"viewers\":%d,\"share\":%s,\"uptime\":%u}",
             (unsigned)s.mode, signal ? "true" : "false", atomic_load(&s_fps_x10) / 10.0f, atomic_load(&s_viewers),
             s_share ? "true" : "false", (unsigned)(xTaskGetTickCount() / configTICK_RATE_HZ));
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

/* Body is a single digit: 0 camera, 1 face (2 = watch, only when SETTINGS_WATCH_ENABLED). */
static esp_err_t mode_handler(httpd_req_t *req)
{
    if (!authorized(req)) {
        return send_unauthorized(req);
    }
    char body[4] = {0};
    if (!has_custom_header(req) || req->content_len != 1 || httpd_req_recv(req, body, 1) != 1 ||
        body[0] < '0' || body[0] > (SETTINGS_WATCH_ENABLED ? '2' : '1')) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad request");
    }
    app_settings_t s;
    settings_get(&s);
    s.mode = (uint8_t)(body[0] - '0');
    if (settings_set(&s) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "could not save");
    }
    ESP_LOGI(TAG, "Mode set to %u from the live page", (unsigned)s.mode);
    return httpd_resp_send(req, "ok", HTTPD_RESP_USE_STRLEN);
}

static esp_err_t snapshot_handler(httpd_req_t *req)
{
    if (!authorized(req)) {
        return send_unauthorized(req);
    }
    demand_acquire();
    jpeg_t *j = jpeg_wait_newer(jpeg_latest_seq(), SNAPSHOT_WAIT_MS);
    demand_release();
    if (!j) {
        return send_unavailable(req, "no picture (camera off?)");
    }
    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"snapshot.jpg\"");
    const esp_err_t err = httpd_resp_send(req, (const char *)j->data, j->len);
    jpeg_unref(j);
    return err;
}

/* Sends a fresh picture (taken after the click) to the share handler, e.g. Discord. Returns once it is queued. */
static esp_err_t share_handler(httpd_req_t *req)
{
    if (!authorized(req)) {
        return send_unauthorized(req);
    }
    if (!has_custom_header(req)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad request");
    }
    if (!s_share) {
        return send_unavailable(req, "sharing is not set up");
    }
    demand_acquire();
    jpeg_t *j = jpeg_wait_newer(jpeg_latest_seq(), SNAPSHOT_WAIT_MS);
    demand_release();
    if (!j) {
        return send_unavailable(req, "no picture (camera off?)");
    }
    const esp_err_t err = s_share(j->data, j->len);
    jpeg_unref(j);
    switch (err) {
    case ESP_OK:
        ESP_LOGI(TAG, "Snapshot queued for sharing");
        httpd_resp_set_status(req, "202 Accepted");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        return httpd_resp_send(req, "queued", HTTPD_RESP_USE_STRLEN);
    case ESP_ERR_NOT_FINISHED:
        httpd_resp_set_status(req, "429 Too Many Requests");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        return httpd_resp_send(req, "wait a few seconds", HTTPD_RESP_USE_STRLEN);
    default:
        ESP_LOGW(TAG, "Share failed: %s", esp_err_to_name(err));
        return send_unavailable(req, "could not send (offline or not configured)");
    }
}

/* ---- MJPEG stream ------------------------------------------------------------------------------------ */

static esp_err_t send_part(httpd_req_t *req, const jpeg_t *j)
{
    char head[96];
    const int n = snprintf(head, sizeof(head),
                           "\r\n--" BOUNDARY "\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n", (unsigned)j->len);
    esp_err_t err = httpd_resp_send_chunk(req, head, n);
    return err == ESP_OK ? httpd_resp_send_chunk(req, (const char *)j->data, j->len) : err;
}

/* One task per open stream, so the HTTP server's own thread stays free for /api/status and friends. */
static void viewer_task(void *arg)
{
    httpd_req_t *req = arg;
    httpd_resp_set_type(req, "multipart/x-mixed-replace;boundary=" BOUNDARY);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    uint32_t seq = 0;
    TickType_t last_frame = xTaskGetTickCount();
    bool failed = false;
    while (!failed) {
        jpeg_t *j = jpeg_wait_newer(seq, 200);
        if (!j) {
            if (xTaskGetTickCount() - last_frame > pdMS_TO_TICKS(STREAM_IDLE_MS)) {
                break; /* camera is off; free the slot, the page reconnects when frames return */
            }
            continue;
        }
        seq = j->seq;
        last_frame = xTaskGetTickCount();
        failed = send_part(req, j) != ESP_OK; /* a send timeout or closed socket ends the stream */
        jpeg_unref(j);
    }

    if (failed) {
        httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req));
    } else {
        httpd_resp_send_chunk(req, NULL, 0);
    }
    demand_release();
    atomic_fetch_sub(&s_viewers, 1);
    httpd_req_async_handler_complete(req);
    vTaskDelete(NULL);
}

static esp_err_t stream_handler(httpd_req_t *req)
{
    if (!authorized(req)) {
        return send_unauthorized(req);
    }
    if (atomic_fetch_add(&s_viewers, 1) >= MAX_VIEWERS) {
        atomic_fetch_sub(&s_viewers, 1);
        return send_unavailable(req, "too many viewers");
    }
    httpd_req_t *async_req = NULL;
    if (httpd_req_async_handler_begin(req, &async_req) != ESP_OK) {
        atomic_fetch_sub(&s_viewers, 1);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "busy");
    }
    demand_acquire();
    if (xTaskCreatePinnedToCore(viewer_task, "live_view", VIEWER_STACK, async_req, 4, NULL, 0) != pdPASS) {
        demand_release();
        atomic_fetch_sub(&s_viewers, 1);
        httpd_resp_send_err(async_req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
        httpd_req_async_handler_complete(async_req);
    }
    return ESP_OK;
}

/* ---- start-up ---------------------------------------------------------------------------------------- */

void live_stream_set_share_handler(live_stream_share_fn fn)
{
    s_share = fn;
}

esp_err_t live_stream_start(const char *access_key)
{
    const size_t key_len = access_key ? strnlen(access_key, LIVE_AUTH_MAX_LEN + 1) : 0;
    if (key_len < KEY_MIN_LEN || key_len > LIVE_AUTH_MAX_LEN) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_server) {
        return ESP_OK;
    }
    memcpy(s_key, access_key, key_len);
    s_key[key_len] = '\0';

    uint8_t raw[LIVE_AUTH_TOKEN_BYTES];
    esp_fill_random(raw, sizeof(raw));
    live_auth_token_to_hex(raw, s_token);

    if (!s_encoder) { /* a failed earlier start may already have created these */
        s_jpeg_lock = xSemaphoreCreateMutex();
        if (!s_jpeg_lock ||
            xTaskCreatePinnedToCore(encoder_task, "live_enc", ENCODER_STACK, NULL, 3, &s_encoder, 0) != pdPASS) {
            return ESP_ERR_NO_MEM;
        }
    }

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = LIVE_PORT;
    config.ctrl_port = LIVE_CTRL_PORT;
    config.max_open_sockets = 5; /* 2 streams, plus the page, status and login */
    config.send_wait_timeout = 15; /* tolerate Wi-Fi stalls, but still bound a stalled viewer's wait */
    config.lru_purge_enable = true;

    httpd_handle_t server = NULL;
    esp_err_t err = httpd_start(&server, &config);
    if (err != ESP_OK) {
        return err;
    }
    const httpd_uri_t uris[] = {
        {.uri = "/", .method = HTTP_GET, .handler = index_handler},
        {.uri = "/login", .method = HTTP_POST, .handler = login_handler},
        {.uri = "/api/status", .method = HTTP_GET, .handler = status_handler},
        {.uri = "/api/mode", .method = HTTP_POST, .handler = mode_handler},
        {.uri = "/snapshot", .method = HTTP_GET, .handler = snapshot_handler},
        {.uri = "/api/share", .method = HTTP_POST, .handler = share_handler},
        {.uri = "/stream", .method = HTTP_GET, .handler = stream_handler},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        err = httpd_register_uri_handler(server, &uris[i]);
        if (err != ESP_OK) {
            httpd_stop(server);
            return err;
        }
    }
    s_server = server;
    ESP_LOGI(TAG, "Live view started on port %d", LIVE_PORT);
    return ESP_OK;
}
