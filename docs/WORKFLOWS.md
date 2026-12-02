# Workflows

What happens at runtime, what fails and how to recover, and how to work on the code.
Related: [Design](./DESIGN.md), [Threat model](./THREAT_MODEL.md), [README](../README.md).

## 1. Boot sequence

`app_main` ([main/main.c](../main/main.c)) runs these steps in order. The order matters.

```
1. settings_init()        NVS + saved settings (also needed by Wi-Fi calibration data)
2. secrets_from_config()  read and validate menuconfig credentials
      empty Wi-Fi name -> "running without network"
      any invalid value -> same, with an error log (fail closed)
3. wifi_sta_start()       BEFORE the camera: radio calibration is a current peak
4. frame_bus_init()       before any task offers frames
5. camera_display_start() creates the display task on core 1 (the camera starts there, never here)
6. mode_button_start()
7. discord_notify_start() + live_stream_set_share_handler()   only if the network is up and a webhook is set
8. live_stream_start(key) only if the network is up and the key is not empty
9. zeroize the local secrets copy
```

The initial default is **FACE** mode. Later boots restore the saved mode from NVS. In FACE mode,
the camera stays off until you pick CAM on the page or press the button.

## 2. Watching the stream

```
Browser                                Device
  | GET /                    ------->  page (no secrets)
  | POST /login  X-Access-Key ----->   constant-time compare; wrong key: wait 1 s, 401
  | <------ 200 + Set-Cookie sid       sid = random 16 bytes (hex), HttpOnly, SameSite=Strict
  | GET /api/status  (every second)    mode, signal, fps, viewers, share, uptime
  | GET /stream  ------------------>   async handler: starts a live_view task, demand +1
  |                                    encoder wakes -> frame_bus_set_demand(true)
  | <==== multipart JPEG parts ====    one part per new frame, until the browser leaves
```

- When the last viewer leaves, demand drops to 0; the encoder frees the JPEG and stops copying frames.
- If no frame arrives for 10 s the stream is closed; the page reconnects.
- A third viewer gets `503 too many viewers`.

## 3. Inside one frame

LCD video **off** (default):
```
sensor compresses -> driver DMA -> camera_display: fb->format == JPEG
  -> frame_bus_publish_jpeg (drop if busy or > 128 KB)
  -> live_enc: malloc + memcpy -> jpeg_replace() -> viewers send it
```
LCD video **on**:
```
sensor RGB565 -> camera_display: gc9a01_draw_frame, then frame_bus_publish (must be exactly 240x240x2 bytes)
  -> live_enc: fmt2jpg (software, ~120 ms) -> jpeg_replace() -> viewers
```

## 4. Changing the mode

From the page: `POST /api/mode` with body `0` (camera) or `1` (face), cookie and `X-Live: 1` required.
From the button: each press cycles FACE and CAM. Both call `settings_set()`, which clamps the value and writes NVS
(one flash write per change). The display task notices the new settings version, then starts or stops the camera.

## 5. Sending a photo to Discord

```
Click SEND TO DISCORD  (or key D)
  POST /api/share  + cookie + X-Live: 1
    -> live_stream waits (max 2 s) for a frame NEWER than the one in the slot
    -> calls the registered handler: discord_notify_send_snapshot(jpeg, len)
         checks: configured, Wi-Fi up, 1..200 KB, 5 s cooldown, queue free
         copies the JPEG, queues it (zero wait)
    <- 202 "queued"  | 429 too soon | 503 not set up / no picture / could not send
  Sender task (core 0): SNTP sync (best effort) -> HTTPS multipart POST (TLS, cert bundle)
    -> log: "Snapshot sent" or the failure reason (the URL is never logged)
```
The page cannot tell whether Discord accepted the upload; check the channel or the serial log.

## 6. Wi-Fi lifecycle

The station connects with WPA2 minimum, TX power capped at about 11 dBm, and modem sleep disabled. On disconnect it retries and logs the
reason code. With no credentials the radio is never started and the device only shows the face.

## 7. Failure and recovery

| Symptom | Likely cause | What to do |
|---|---|---|
| `Brownout detector was triggered`, reboot loop (even before `app_main`) | 3.3 V rail dips under camera + PSRAM + Wi-Fi load | Better power: 5V pin, 1 A+ supply, short thick cable, 470 uF capacitor. Never disable the detector |
| `Camera init failed` | Ribbon loose, bad power, wrong pins | Reseat the ribbon; check power |
| Log: invalid value, "running without network" | Key shorter than 8 characters, bad webhook prefix, short Wi-Fi password | Fix it in `idf.py menuconfig` and reflash |
| Page unreachable | Wi-Fi not connected (wrong password, 5 GHz only), or no key set | Check the log for `Connected: http://...` |
| `ERR_CONTENT_LENGTH_MISMATCH` with `httpd_sock_err: error in send : 11` | Response transmission timed out; current hardware tests show substantial packet loss | Compare device and router ping results; check supply, antenna and placement. A correct page length cannot fix a failing link. Current 15 s timeout and disabled modem sleep have not resolved the issue |
| `cam_hal: FB-SIZE ... != ...`, `FB-OVF`, `EV-VSYNC-OVF` | Camera missed its memory copy deadline; frames are dropped | Lower XCLK, picture size or JPEG quality; reduce Wi-Fi load |
| Stream shows "NO SIGNAL" | Device is in FACE mode, or no frames for 3 s | Click CAM; check `fps` in the log |
| Stream flashes white | **Not diagnosed.** Possible: truncated frames, auto-exposure, power | Send the `live` log line and any `cam_hal` messages when reporting |
| `Alert failed (connection or TLS error)` | No internet, low internal heap, TLS problem | Check Wi-Fi and the logged free heap |
| `Discord rejected ... HTTP 4xx` | Webhook deleted or wrong | Create a new webhook, update menuconfig, reflash |
| `Failed to connect ... No serial data` when flashing | Wiring or download mode | See README "Flashing tips" |

To reset saved settings: `idf.py erase-flash`, then flash again.
To recover a device you cannot reach: hold GPIO0 to GND, reset, flash again. Nothing in the firmware can prevent this.

## 8. Development

### 8.1 First-time setup
```
source "$HOME/.espressif/v6.0.1/esp-idf/export.sh"
idf.py set-target esp32
idf.py menuconfig          # credentials and video options
idf.py build
idf.py -p <port> flash monitor
```
`sdkconfig` overrides `sdkconfig.defaults`. After pulling changes that add Kconfig options, run `idf.py reconfigure`.

### 8.2 Where to edit

| Task | File |
|---|---|
| Page look and behaviour | `components/live_stream/web/index.html` (embedded into the firmware) |
| New endpoint | `components/live_stream/live_stream.c`: handler, then add it to `uris[]` in `live_stream_start` |
| Camera settings, format, size | `components/camera_display/camera_display.c` |
| Discord message text or limits | `components/discord_notify/discord_notify.c` |
| Stream limits (`MAX_VIEWERS`, timeouts) | top of `live_stream.c` |
| Port | `LIVE_PORT` and `LIVE_CTRL_PORT` in `live_stream.c` |

### 8.3 Safe-sharing check before you publish

Follow [Publishing](PUBLISHING.md). Run `python3 tools/check_public.py --export` to create a source-only
archive, or `python3 tools/check_public.py --staged` to check every file in the Git index. Both require
Gitleaks and suppress matched credential values. Install the local commit hook before committing.

The original development folder had no Git history. Any earlier repository or remote needs a separate
history review. Rotate exposed credentials; an ignore rule cannot revoke a leaked secret.

### 8.4 First-run checklist

Earlier development recorded browser streaming, mode switching, and about 5 fps on the RGB565 path.
Recent logs confirm boot, Wi-Fi association and about 19.7 camera captures per second with hardware JPEG,
but HTTP send timeouts and packet loss prevent claiming a stable current browser stream.
**Still to verify:** hardware-JPEG browser throughput, Discord snapshots end to end on a fresh build,
two viewers, long-run stability, and current draw while streaming.

- [ ] Log shows `Live view started on port 80` and `Connected: http://<ip>`
- [ ] Login with a wrong key fails after about 1 s; the right key shows the video
- [ ] `live: N fps` line after 5 s with one viewer; note the value
- [ ] SEND TO DISCORD: photo arrives; a second click within 5 s shows the wait message
- [ ] Open the page in a second browser: both stream; a third is refused
- [ ] Unplug the camera ribbon and boot, then pick CAM: the log shows `Camera init failed` and retries every second
- [ ] Leave it streaming for an hour; check for resets or growing heap use

### 8.5 Host test
`live_auth` (constant-time compare, cookie parser, token hex) is covered by a plain C test; see the README for the command.
