#pragma once

#include "esp_camera.h"
#include "esp_err.h"

/*
 * Starts clock sync and the sender task. The URL is copied, so the caller may wipe its copy afterwards.
 * Returns ESP_ERR_INVALID_STATE if there is no https webhook URL (alerts stay off).
 */
esp_err_t discord_notify_start(const char *webhook_url);

/*
 * Collects the photos of one motion burst and sends them as a single Discord message. Called from the motion
 * task for each photo (index 0, 1, ...) and once with fb == NULL when the burst is over. Each frame is encoded
 * to JPEG immediately, so the caller may reuse it. Drops the whole burst if Wi-Fi is down, the cooldown has not
 * passed, or the previous message is still sending. Call it from one task only (it keeps the burst in static state).
 */
void discord_notify_motion(const camera_fb_t *fb, unsigned index);

/*
 * Sends one ready-made JPEG as a "snapshot" message. The JPEG is copied, so the caller may release it as soon as
 * this returns. Only queues the send; the result is logged by the sender task.
 * ESP_OK: queued. ESP_ERR_INVALID_STATE: Discord is not configured or Wi-Fi is down.
 * ESP_ERR_NOT_FINISHED: too soon after the last snapshot or the previous message is still sending.
 * ESP_ERR_INVALID_ARG: empty or oversized picture. ESP_ERR_NO_MEM: could not copy it.
 * Call it from one task only (it keeps the rate-limit state in a static).
 */
esp_err_t discord_notify_send_snapshot(const uint8_t *jpeg, size_t len);
