# CyberDucky Vision

A live video web page, in a retro CRT style, served by an **AI-Thinker ESP32-CAM**. Open the
page from any computer or phone on your Wi-Fi, enter an access key, and watch the camera. A button
on the page sends a snapshot to a Discord channel. An optional round GC9A01 display can show an
animated face (or the video).

> **Status: hobby project, not security-audited.** The page is plain HTTP on your local network
> and the Wi-Fi password is stored unencrypted in the firmware. Read
> [Security notes](#security-notes) before you expose it to anything you do not trust.

**Current hardware issue:** HTTP responses can time out with `httpd_sock_err: error in send : 11`
and the browser can report `ERR_CONTENT_LENGTH_MISMATCH`. Recent tests found severe packet loss
to the device while the camera continued capturing. Modem sleep is disabled and the send timeout
is 15 seconds, but the problem remains unresolved. This is an experimental source release.

**Publishing this project:** use the audited source export and commit checks in
[Publishing](docs/PUBLISHING.md). Never ZIP the entire development folder or share configured firmware.

## Features

- **Live MJPEG stream** at `http://<device-ip>/`, behind an access key you choose.
- **Retro web UI:** CRT frame, scanlines, phosphor colors, on-screen display, system log, fullscreen,
  and snapshot download. These effects only change how your browser shows the picture.
- **Send to Discord:** one click (or the `D` key) posts a fresh photo to a channel through a webhook.
- **Hardware JPEG:** by default the OV5640 compresses frames itself, so the ESP32 only forwards them.
- **Face mode:** the round LCD shows an animated face and the camera is powered down.
- **Small, split code base:** one ESP-IDF component per job, with a host-side unit test for the auth helpers.

## Hardware

| Part | Notes |
|---|---|
| AI-Thinker ESP32-CAM (ESP32-D0WD, 4 MB flash, PSRAM) | Chip revision v3.0 or newer is required |
| OV5640 camera module | The OV2640 that ships with some boards is detected by the driver but is not what this was tested with |
| GC9A01 240x240 round SPI display | Optional |
| Push button | Optional, GPIO33 to GND, cycles FACE and CAM |
| USB-UART adapter (FTDI or similar) | Only for flashing |
| **Solid 5 V supply** | See [Power](#power-and-brownouts); this is the most common cause of trouble |

Wiring and pin map: [docs/DESIGN.md](docs/DESIGN.md#pins).

## Quick start

You need [ESP-IDF](https://docs.espressif.com/projects/esp-idf/) **6.0.1** (tested version).

```bash
source "$HOME/.espressif/v6.0.1/esp-idf/export.sh"
idf.py set-target esp32
idf.py menuconfig        # set the values under "ESP32-CAM credentials" (next section)
idf.py build
idf.py -p /dev/cu.usbserial-XXXX flash monitor
```

The first build downloads `espressif/esp32-camera` 2.1.7 (pinned in `main/idf_component.yml` and
`dependencies.lock`).

When the board connects, the serial log prints `Connected: http://<ip>`. Open `http://<device-ip>/`, enter the access key,
and click **CAM** if needed. The initial default is FACE, where the camera is off; subsequent boots
restore the mode saved in NVS.

### Configuration (`idf.py menuconfig`)

| Menu | Option | Default | Meaning |
|---|---|---|---|
| ESP32-CAM credentials | Wi-Fi network name | empty | 2.4 GHz only. Empty means **no network at all** |
| | Wi-Fi password | empty | WPA2, 8-63 characters |
| | Discord webhook URL | empty | Optional. Must start with `https://discord.com/api/webhooks/`. Empty hides the Discord button |
| | Live view access key | empty | 8-32 printable characters, no spaces. Empty means the live view never starts |
| CyberDucky Vision video | Show live camera video on the round LCD | off | Off: hardware JPEG, LCD dark in CAM mode. On: LCD shows video, software JPEG, slower |
| | Camera clock (XCLK) | 20 MHz | 10-20. Lower it if you see `cam_hal` errors or resets |
| | Web stream picture size | 240x240 | 320x320 or 640x480 are also available (the page crops 4:3 to a square) |
| | Camera JPEG quality | 12 | Lower number means better picture and larger files |

An invalid value (for example a 3-character key) disables the network and logs the reason.
Everything you enter is stored **in plain text** in `sdkconfig`, in `build/` and in the flashed firmware.
Never commit or share those. They are in `.gitignore`; the publication guard also rejects them if
force-added to Git. ESP-IDF tools can echo configuration values into build output, so review and
redact logs before sharing them.

## Using the page

| Control | Key | What it does |
|---|---|---|
| CAM / FACE | `1` / `2` | Switches the device between camera and the face on the LCD (saved in flash) |
| SNAPSHOT | `S` | Downloads the current frame as a JPEG |
| SEND TO DISCORD | `D` | Sends a fresh photo to the webhook channel. At most one every 5 seconds. Shown only when a webhook is set |
| FULLSCREEN | `F` | |
| Color | `T` | Cycles phosphor colors |

At most 2 browsers can stream at the same time. When the device accepts a Discord send, the page logs
"SENDING TO DISCORD"; whether Discord accepted it is only visible in the serial log
(`Snapshot sent` or the failure reason).

## Discord setup

1. In Discord: channel settings > Integrations > Webhooks > New Webhook > Copy Webhook URL.
2. Paste it into menuconfig and reflash.
3. Anyone with that URL can post to your channel, so treat it like a password. If it leaks, delete the
   webhook in Discord and create a new one.

The photo goes to a third party. Use a private channel and tell people who might be in view.

## Performance

| Path | Measured on the board |
|---|---|
| LCD video **on** (RGB565, software JPEG) | Camera about 18-19 fps, but the stream only **4.8-6.2 fps**: encoding took 111-124 ms per frame |
| LCD video **off** (hardware JPEG, default) | Camera capture about 19.7 fps in recent logs; browser stream throughput remains unverified while Wi-Fi packet loss is investigated |

Memory is not the bottleneck. The limits are the camera clock, software JPEG encoding (avoided by the
default path), and Wi-Fi.

## Power and brownouts

`Brownout detector was triggered` followed by a reboot means the 3.3 V rail dipped. It is a power
problem, not a code bug, and the detector must stay on. In order of effect:

1. Power the board from its **5V pin** with a supply rated 1 A or more, not from a USB-UART adapter.
2. Use a short, thick cable.
3. Add a 470 uF (or larger) capacitor across 5V and GND at the board.
4. Remove the LCD while testing; its backlight shares the supply.

## Flashing tips

- Wiring: adapter TX to U0R (GPIO3), adapter RX to U0T (GPIO1), common GND, 3.3 V logic levels.
- Put the board in download mode: **IO0 to GND, then reset**. Remove the IO0 jumper and reset again to run.
- `Failed to connect ... No serial data received`: close any serial monitor, check TX/RX are crossed,
  check the board has its own 5 V, and reset again while it says `Connecting...`.
- The app slot is 3 MB (`partitions.csv`), because the HTTPS client does not fit in 1 MB.

## Project layout

Each module is an ESP-IDF component in `components/<name>/` with a small public header.

| Component | Job |
|---|---|
| `main/` | Boot order and wiring only |
| `secrets` | Reads and validates the menuconfig credentials |
| `wifi_sta` | Wi-Fi station and reconnect |
| `camera_display` | Owns the camera and the LCD: picks JPEG or RGB565, draws, publishes frames |
| `frame_bus` | One-slot hand-off of frames from the camera task to the web encoder |
| `live_stream` | HTTP server: login, stream, snapshot, status, mode, share. Contains `web/index.html` and `live_auth.c` |
| `discord_notify` | Sends a snapshot to the webhook over HTTPS |
| `settings`, `mode_button`, `face`, `gc9a01` | Saved settings, the button, the face renderer, the LCD driver |
| `motion`, `web_config` | **Dormant** (see below) |

`hardware/` holds a 3D-printable rubber-duck enclosure ([hardware/README.md](hardware/README.md)).

**Dormant code, kept in the tree:** motion detection and Discord motion alerts (`SETTINGS_WATCH_ENABLED`
in `settings.h`, `discord_notify_motion`) and the old settings page `web_config`. They are not
started. Do **not** re-enable `web_config` without adding authentication: it has none.

## Security notes

- **Plain HTTP.** Anyone who can sniff your network can read the key, the session cookie and the video.
  Use it on a network you trust and never forward port 80 to the internet.
- **Secrets are in the firmware.** Anyone with physical access can dump the flash and read them.
  There is no flash encryption or secure boot. If a device is lost, change your Wi-Fi password,
  the access key and the webhook.
- **One shared session.** The access key gives a cookie valid until the next reboot; there is no logout.

Full analysis: [docs/THREAT_MODEL.md](docs/THREAT_MODEL.md). Please report vulnerabilities privately
to the repository owner rather than in a public issue.

## Tests

The key comparison and cookie parser are plain C and run on a computer:

```bash
cc -Wall -Wextra -Werror -Icomponents/live_stream components/live_stream/live_auth.c \
   components/live_stream/test_host/live_auth_test.c -o /tmp/live_auth_test && /tmp/live_auth_test
```

Everything else needs the hardware. See the checklist in [docs/WORKFLOWS.md](docs/WORKFLOWS.md#first-run-checklist).

## Documentation

- [Design](docs/DESIGN.md): architecture, tasks, memory, endpoints, decisions.
- [Workflows](docs/WORKFLOWS.md): boot, frame path, login, Discord, failures, development.
- [Threat model](docs/THREAT_MODEL.md): assets, threats, mitigations, recommendations.
- [Publishing](docs/PUBLISHING.md): source export, credential checks, Git identity and history precautions.
- [Engineering article](docs/ARTICLE.md): the implementation, measured results and unfinished work.

## License

[MIT](LICENSE). The camera driver `espressif/esp32-camera` is downloaded by the build and has its own
license (Apache-2.0).
# cyberducky-vision
