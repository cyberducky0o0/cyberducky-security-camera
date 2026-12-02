#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/* Sends one JPEG somewhere (for example Discord). Same return codes as discord_notify_send_snapshot(). */
typedef esp_err_t (*live_stream_share_fn)(const uint8_t *jpeg, size_t len);

/*
 * Enables the "send to Discord" button on the page. Call before live_stream_start(); without it the button is
 * hidden and the endpoint answers 503. Kept as a callback so this component does not depend on discord_notify.
 */
void live_stream_set_share_handler(live_stream_share_fn fn);

/*
 * Starts the live view: a retro web page and an MJPEG video stream on port 80, protected by an access key.
 *
 * The key is copied; the caller may wipe its own copy. An empty or too-short key is refused with
 * ESP_ERR_INVALID_ARG and nothing is started, so the camera is never exposed without a password.
 * Needs the network stack (Wi-Fi started) and frame_bus_init() to have been called.
 */
esp_err_t live_stream_start(const char *access_key);
