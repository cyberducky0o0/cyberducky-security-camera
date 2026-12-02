# Design

How CyberDucky Vision is built, as of the current code. Items marked **(unmeasured)** are reasoned, not
measured on the board. Related: [Workflows](./WORKFLOWS.md), [Threat model](./THREAT_MODEL.md), [README](../README.md).

## 1. Purpose and scope

**Goals**
- Stream the ESP32-CAM picture to a browser on the local network, behind an access key.
- Let the user send one photo to Discord on demand.
- Keep the code split into small components with clear ownership of the hardware.
- Never log or hard-code secrets; take them from build-time configuration.

**Non-goals**
- Internet exposure, HTTPS on the device, multi-user accounts, recording, or protection against someone with physical
  access (see the threat model).

## 2. Hardware

| Part | Detail |
|---|---|
| Board | AI-Thinker ESP32-CAM, ESP32-D0WD, chip revision v3.1 (v3.0 or newer required) |
| CPU | Dual-core Xtensa LX6 at 240 MHz |
| Flash | 4 MB, DIO, 40 MHz |
| PSRAM | 8 MB present, 4 MB mapped by the driver, 40 MHz |
| Camera | OV5640 (the driver logs an OV3660 PID mismatch while probing; normal) |
| Display | GC9A01 240x240 round SPI (optional) |
| Input | One button, GPIO33 to GND |

### Pins

| Function | GPIO |
|---|---|
| Camera data D0..D7 | 5, 18, 19, 21, 36, 39, 34, 35 |
| Camera XCLK / PCLK / VSYNC / HREF | 0 / 22 / 25 / 23 |
| Camera SCCB SDA / SCL | 26 / 27 |
| Camera power-down | 32 |
| Display CLK / MOSI / DC | 14 / 13 / 15 (CS tied to GND, RST and BLK tied to 3.3 V) |
| Mode button | 33 (shared with the red LED, which lights while pressed) |
| PSRAM | 16, 17 (not usable) |
| Console UART | 1, 3 |

The display pins are the SD card pins, so an SD card cannot be used with this display.

## 3. Architecture

```
                 +----------------------- main/main.c (boot order only) -----------------------+
                 |  settings -> secrets -> wifi_sta -> frame_bus -> camera_display -> button   |
                 |                         discord_notify -> live_stream                       |
                 +------------------------------------------------------------------------------+

 camera (OV5640) --DMA--> esp32-camera driver --> camera_display task (core 1)
                                                      |  JPEG or RGB565 frame
                                                      v
                                                 frame_bus (1 slot, PSRAM)
                                                      |  frame_bus_take
                                                      v
                                              live_enc task (core 0)  -- copy JPEG / or software-encode RGB565
                                                      |
                                                      v
                                       shared JPEG slot (refcounted, in live_stream)
                                         |            |               |
                                   viewer task    /snapshot     /api/share --callback--> discord_notify
                                   (MJPEG)        (download)                              (HTTPS POST)
```

### 3.1 Components

| Component | Responsibility | Depends on |
|---|---|---|
| `main` | Calls each module in the right order, zeroes the secrets copy | all below |
| `secrets` | Reads menuconfig values into `secrets_t`, validates lengths and the webhook prefix | - |
| `wifi_sta` | Station mode, reconnect, `wifi_sta_is_connected()`; TX power capped at about 11 dBm, modem sleep disabled | - |
| `settings` | `app_settings_t` in NVS: mode, rotation, camera tweaks. Every value is clamped | - |
| `camera_display` | **Only** user of the camera and LCD. Init, per-frame loop, publishing | `frame_bus`, `gc9a01`, `face`, `settings` |
| `frame_bus` | One-slot hand-off: raw RGB565 (240x240) or a JPEG up to 128 KB | - |
| `live_stream` | HTTP server, auth, encoder task, MJPEG, snapshot, status, mode, share | `frame_bus`, `settings`, esp32-camera (for `fmt2jpg`) |
| `discord_notify` | Queue plus sender task; multipart HTTPS POST with the certificate bundle | `wifi_sta` |
| `mode_button` | Debounced button cycles FACE and CAM | `settings` |
| `face`, `gc9a01` | Face renderer and LCD driver | - |
| `motion`, `web_config` | **Dormant**: motion detection, the old settings page | - |

`live_stream` does not know about Discord. `main.c` registers `discord_notify_send_snapshot` through
`live_stream_set_share_handler()` (dependency inversion: the web layer depends on a function type, not on the
Discord module). If no handler is set, the page hides the button and `/api/share` answers 503.

## 4. Concurrency model

### 4.1 Tasks

| Task | Core | Priority | Stack | Role |
|---|---|---|---|---|
| `camera_display` | 1 | 5 | 4 KB | Camera init/deinit, `esp_camera_fb_get`, LCD draw, `frame_bus_publish*` |
| `live_enc` | 0 | 3 | 8 KB | Sleeps until someone wants video; then takes frames and fills the JPEG slot |
| `live_view` (one per open stream) | 0 | 4 | 4 KB | Sends multipart chunks to one browser; max 2 |
| httpd | no affinity (ESP-IDF default) | default | default | Single thread for page, login, status, mode, snapshot, share |
| Discord sender | 0 | 2 | 10 KB | Waits on a 1-slot queue, uploads |
| `mode_button` | 0 | 1 | 4 KB | Polls GPIO33 every 30 ms; two low reads in a row count as a press |

The camera interrupts must live on the core of the task that starts the camera (core 1), away from Wi-Fi on core 0.
That is why `camera_display` calls `esp_camera_init` itself and `main` never does.

### 4.2 Ownership rules (the important decision)

1. **One reader of camera frames.** Only `camera_display` calls `esp_camera_fb_get`. Anyone else gets a *copy*
   through `frame_bus`. This removes a whole class of races on the driver's frame buffers.
2. **`frame_bus` never blocks the producer.** `publish` uses a zero-timeout lock: if the consumer still holds the
   slot, the frame is dropped. Slow Wi-Fi therefore cannot slow the camera.
3. **Zero cost when nobody watches.** `frame_bus_set_demand(false)` turns `publish` into one flag check.
4. **JPEGs are reference-counted.** The encoder swaps in a new `jpeg_t`; each viewer holds a reference while it
   sends, so a slow viewer never sees a freed buffer.

### 4.3 Frame path, two modes

| | LCD video **off** (default) | LCD video **on** |
|---|---|---|
| Camera output | JPEG, made by the sensor | RGB565 240x240 |
| `camera_display` | publishes the JPEG | draws on the LCD, then publishes raw pixels |
| `live_enc` | `malloc` + `memcpy` | `fmt2jpg` in software (quality 70) |
| Measured | camera capture about 19.7 fps; browser throughput unverified | camera 18-19 fps, **stream 4.8-6.2 fps**, encode 111-124 ms |

The choice is a compile-time switch (`CONFIG_CAMERA_DISPLAY_LCD_VIDEO`), because switching pixel format needs a
camera re-init and the two modes want different buffers.

## 5. Resources

| Resource | Use | Notes |
|---|---|---|
| App flash | about 0x1180D0 bytes (1.09 MB) of a 3 MB slot | The HTTPS client does not fit in 1 MB |
| Partition table | NVS 24 KB, PHY 4 KB, factory app 3 MB | [partitions.csv](../partitions.csv) |
| PSRAM | 3 camera frame buffers; 128 KB frame-bus slot | Camera buffers are freed in FACE mode |
| Internal heap | about 147 KB free during a Discord send (measured in an earlier build) | TLS needs internal RAM |
| Sockets | `CONFIG_LWIP_MAX_SOCKETS=16`; httpd `max_open_sockets=5` | 2 streams + page + login + status |

Timing: the encoder polls for a new JPEG every 10 ms per viewer; an idle stream closes after 10 s without frames and
the page reconnects. The page reports "no signal" only after 3 consecutive bad status polls.

## 6. Interfaces

All on port 80 (`LIVE_PORT`). "Auth" means a valid `sid` cookie; "X-Live" means the header `X-Live: 1`.

| Path | Method | Auth | Purpose |
|---|---|---|---|
| `/` | GET | no | The page (public shell, no secrets). Sent with CSP, `nosniff`, `X-Frame-Options: DENY`, `no-referrer` |
| `/login` | POST | no | Header `X-Access-Key`; sets `sid` (`HttpOnly; SameSite=Strict`). A wrong key waits 1 s |
| `/api/status` | GET | yes | `{mode, signal, fps, viewers, share, uptime}` |
| `/api/mode` | POST | yes + X-Live | Body is one digit: `0` camera, `1` face |
| `/stream` | GET | yes | MJPEG (`multipart/x-mixed-replace`), max 2 viewers |
| `/snapshot` | GET | yes | One JPEG download |
| `/api/share` | POST | yes + X-Live | Queues one fresh photo for Discord. 202 queued, 429 too soon, 503 not set up or no picture |

Outbound: Discord webhook (HTTPS, certificate bundle verified, cross-signed roots enabled) and `pool.ntp.org` (SNTP).

## 7. Configuration and secrets

- Menuconfig options live in `components/secrets/Kconfig.projbuild` and `components/camera_display/Kconfig.projbuild`.
  Secret defaults are **empty** in the repository. Empty Wi-Fi name means the radio never starts; an empty key
  means no live view; an empty webhook hides the Discord button.
- `secrets_from_config()` validates (name 1-32, password 8-63, key 8-32 printable no spaces, webhook prefix). One
  invalid value disables the whole network (fail closed).
- `main.c` zeroes its `secrets_t` after handing values to modules. The live view keeps its own copy of the key.
- `sdkconfig` overrides `sdkconfig.defaults`. Change both when you change a project default.
- `SETTINGS_WATCH_ENABLED 0` switches off motion/WATCH mode at compile time; a saved WATCH mode loads as CAMERA.

## 8. Error handling

| Situation | Behaviour |
|---|---|
| Camera init fails | Display task retries every second |
| Camera frame truncated (`cam_hal: FB-SIZE`) | The driver drops it (seen on the RGB565 path, about 3% short) |
| Viewer socket error or send timeout (15 s) | Stream task ends, slot freed, `s_demand` released |
| Encoder out of memory | Frame skipped |
| Discord queue busy or rate limited | Share returns 429/`ESP_ERR_NOT_FINISHED`; nothing is queued twice |
| Discord TLS or HTTP failure | Logged (`Alert failed ...`), no retry |
| Wi-Fi lost | Station keeps retrying; the page is unreachable meanwhile |
| Brownout | Chip resets. Fix the power; do not disable the detector |

## 9. Decision log

| Decision | Reason |
|---|---|
| Credentials from menuconfig, not a setup portal | The portal was an open access point and needed the LCD. Build-time values are simpler (cost: plaintext in firmware) |
| Single frame consumer behind `frame_bus` | One owner of the camera; no locking on driver buffers |
| Hardware JPEG when the LCD is off | Software encoding capped the stream near 5 fps; the sensor does it for free |
| Share through a callback | Keeps `live_stream` independent of Discord and testable |
| Custom header `X-Live` on POSTs | A cross-site page cannot add it without a CORS preflight, which the server never approves |
| Plain HTTP | No certificate management on a hobby device; documented as a LAN-only feature |
| Keep motion and `web_config` in the tree | Possible future features, but gated off and documented as dormant |

## 10. Limitations and future work

- Hardware-JPEG browser throughput remains unverified. Camera capture logs show about 19.7 fps.
- HTTP send timeouts and substantial Wi-Fi packet loss remain unresolved; disabling modem sleep and
  increasing the send timeout did not eliminate them. The cause of earlier white flashes is also undiagnosed.
- No HTTPS, logout, session expiry, per-IP lockout, or OTA update.
- No flash encryption or secure boot (see the threat model).
- The page crops 4:3 pictures to a square.
- Only the auth helpers have automated tests; everything else needs the board.
