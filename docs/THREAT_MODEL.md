# Threat Model

Scope: CyberDucky Vision firmware as built (live view, manual Discord snapshot, optional face display).
This is a **design-level review from reading the code**. Nothing here was exploited, fuzzed or penetration-tested, and
no claim is made that the device is secure. Related: [Design](./DESIGN.md), [Workflows](./WORKFLOWS.md), [README](../README.md).

## 1. Context and assumptions

- A hobby device on a **home Wi-Fi network**, powered by USB, in a room the owner controls.
- Users are the owner and people the owner gives the access key to.
- The device is never port-forwarded to the internet. If someone does that, most risks below become High.
- Out of scope: attacks on Discord, the router, ESP32 silicon (fault injection), and the owner's computer.
- Because the source is **public**, assume the attacker knows every line of code. Security rests on the secrets
  (Wi-Fi password, access key, webhook URL), not on obscurity.

## 2. Assets

| ID | Asset | Why it matters | Where it lives |
|---|---|---|---|
| A1 | Wi-Fi name and password | Access to the home network | `sdkconfig`, `build/`, flash (plaintext) |
| A2 | Discord webhook URL | Anyone holding it can post to the channel and delete the webhook | Same as A1 |
| A3 | Camera images | Privacy of people in view | RAM only; sent to browsers (A4) and, on demand, to Discord |
| A4 | Live view access key and session cookie | Whoever has them can watch the camera and send photos | Key: same as A1. Cookie: RAM, random per boot |
| A5 | Firmware and device integrity | A network-connected camera running attacker code | Flash |
| A6 | Availability | The stream is only useful if it stays up | Device |

## 3. Trust boundaries and entry points

```
 Internet                       Home LAN                               Device
 [Discord] <==TLS=============== [ESP32-CAM  :80 HTTP ] <---- browsers (anyone on the LAN can connect)
 [NTP]                                 ^
                                       | USB-UART / physical access (flash, console, GPIO0)
 Developer PC --(sdkconfig, build/, repo)--> published code
```

| Boundary | Crossed by | Protection |
|---|---|---|
| TB1 LAN to device | HTTP on port 80 | Access key + cookie; no TLS |
| TB2 Device to internet | HTTPS to Discord, SNTP | Certificate bundle verifies Discord; SNTP is unauthenticated |
| TB3 Developer machine to public repo | `git push`, zip, screenshots, logs | `.gitignore`, empty Kconfig defaults, the check in [Workflows 8.3](./WORKFLOWS.md) |
| TB4 Physical | Flash dump, console, reflash | None (see T8) |

Untrusted input reaches the device through: the `Cookie` header, `X-Access-Key`, `X-Live`, the one-byte body of
`/api/mode`, the URL and headers parsed by the HTTP server, and Discord's HTTP status line. Parsers are bounded:
`get_header()` never truncates (a too-long header is treated as missing), the cookie parser checks lengths, `/api/mode`
accepts exactly one byte `0` or `1`, and the Discord response body is not parsed.

## 4. Threats (STRIDE)

### T1. Secrets leak when the project is published (Information disclosure)
- Credentials are compiled into the firmware and stored plain in `sdkconfig`, `build/` (including binaries and logs),
  and the flashed chip.
- Mitigations: Kconfig defaults are empty; `sdkconfig`, `sdkconfig.old`, `build/`, `*.bak` and `.vscode/` are ignored;
  a scan of the current tree found no secret values outside the ignored files.
- **Residual:** the original development folder had no Git history to inspect. Zipping or syncing the whole
  folder would include ignored files. Terminal output can contain secrets: ESP-IDF tools can print Kconfig
  values. A screenshot or pasted log can too. Existing remotes and other clones require a separate audit.
- Action: use the explicit source export and staged-file checks in [Publishing](PUBLISHING.md), and **rotate the
  webhook and Wi-Fi password if they ever appeared in a log, a chat, or a commit.**

### T2. Plain HTTP on the LAN (Information disclosure, Spoofing)
- The access key travels in the `X-Access-Key` header and the cookie in every request, unencrypted. A device on the
  same network (or one that joined it, or a compromised router) can read the video, the key and the cookie.
- No mitigation in code; the design accepts it for a trusted LAN. Do not forward the port.
- Fix, if needed: put a TLS reverse proxy (or VPN such as WireGuard/Tailscale) in front, or move to
  `esp_https_server` with a certificate.

### T3. Key guessing (Spoofing)
- Keys are 8-32 characters. Compare is constant-time (`live_auth_equal`), and a wrong key waits 1 s before the reply.
- Weaknesses: no lockout, no per-address limit. The 1 s wait **blocks the single HTTP thread**, so a LAN host can
  also use bad logins to stall the service (see T7). A short or common key is guessable offline from sniffed traffic
  too. Use a long random key.

### T4. Session handling (Spoofing, Elevation)
- One random 128-bit token per boot, shared by all clients: `sid`, `HttpOnly; SameSite=Strict`.
- Weaknesses: no logout, no expiry, no per-user identity; a stolen cookie works until reboot. Rebooting invalidates all
  sessions.

### T5. Cross-site and rebinding attacks (Tampering)
- State-changing POSTs (`/api/mode`, `/api/share`) require the cookie **and** a custom `X-Live: 1` header. A page on
  another site cannot add that header without a CORS preflight, and the server never answers one. `SameSite=Strict` stops
  the cookie being sent on cross-site requests.
- DNS rebinding: an attacker page that rebinds its name to the device can send requests, but without the key it has no
  valid cookie, so every protected endpoint answers 401. The server does not check the `Host` header; that is fine only
  as long as authentication holds.
- `/stream` and `/snapshot` are GET and cookie-protected; they change nothing.
- The page is served with a strict CSP (no external scripts, fonts or images), `nosniff`, `X-Frame-Options: DENY`.

### T6. Photos leave the home (Information disclosure, privacy)
- **SEND TO DISCORD** uploads one fresh image to a third party, where it persists and is visible to everyone in the
  channel. It needs the cookie and `X-Live`, is limited to one per 5 s, and the webhook URL is never logged.
- Anyone holding the access key can push a current image of the room to the channel. People in view did not consent.
- Anyone holding the webhook URL can post to the channel but **cannot read** it.
- The old motion alerts (automatic uploads) are disabled in this build. Re-enabling them removes the human from the loop.
- Action: use a private channel; limit who has the key.

### T7. Denial of service (Denial of service)
- The HTTP server is single-threaded for normal requests: bad logins (1 s each), slow clients, or an open socket can delay
  the page. Streams run in their own tasks, limited to 2 viewers and 5 sockets; socket sends time out after 15 s.
- A third viewer is refused, so two authorized viewers can keep others out.
- Wi-Fi deauthentication, jamming or unplugging power always work. The device does not detect or report them.
- Impact is low for a hobby device; no fix planned.

### T8. Physical access (Information disclosure, Tampering)
- No flash encryption, no secure boot, console UART enabled, download mode reachable with GPIO0. Someone holding the
  board can read A1, A2 and A4 from the flash, or reflash it.
- Accept for this hardware. If a device is lost or sold: change the Wi-Fi password, the access key and the webhook.
- Enabling flash encryption and secure boot is possible on ESP32 but is irreversible and awkward on this board
  (fuses, limited flash).

### T9. Supply chain (Tampering)
- Dependencies: ESP-IDF 6.0.1 and `espressif/esp32-camera` 2.1.7 (pinned in `main/idf_component.yml` and
  `dependencies.lock`). No signature checking beyond what the tooling does; no automated dependency scanning.
- Anyone who modifies a clone before you flash it controls the device. Flash from a source you trust.

### T10. Memory-safety and parsing bugs (Elevation)
- C code on a network-facing device. The risky parsers are small, bounded and the cookie parser and constant-time
  compare have a host test. There is no fuzzing, no sanitizer run on the HTTP handlers, and no static analysis in CI.
- The embedded HTTP server and TLS stack are ESP-IDF's; keep ESP-IDF updated.

### T11. Logging and detection gaps (Repudiation)
- Application log calls avoid the key, cookie, webhook URL and Wi-Fi password. ESP-IDF build output can
  print configured secrets, and Wi-Fi driver logs include network identifiers. Raw logs are private artifacts.
- `Login failed` is logged without a source address; there is no audit trail of who sent a photo.
- Acceptable here; add the peer address to the log if you need attribution.

### T12. Flash wear (Denial of service)
- Each mode change writes NVS. An authenticated user toggling modes in a loop could wear the sector over a long time.
  Low impact; add a minimum interval if it matters.

### T13. Dormant code reviving an unsafe feature (Tampering)
- `components/web_config` is an old settings page with **no authentication**. It is compiled but not started. If someone
  re-enables it, any LAN host can change the settings. Add authentication first.
- `motion` and `discord_notify_motion` are dormant too; see T6.

### T14. Certificate dates are not enforced (Spoofing)
- `CONFIG_MBEDTLS_HAVE_TIME_DATE` is not set (checked in `sdkconfig`), so a certificate's validity dates are ignored.
  The chain is still verified against the bundled root certificates and the host name is checked.
- SNTP is unauthenticated, so an on-path attacker could fake the clock; with dates unchecked that matters less, but an
  expired or revoked certificate would still be accepted.
- Impact: low to medium. It needs a man-in-the-middle position and a certificate that chains to a bundled root and
  matches `discord.com`. Enabling `MBEDTLS_HAVE_TIME_DATE` would enforce dates but make Discord depend on SNTP succeeding.

## 5. Mitigations in place

| Control | Evidence |
|---|---|
| Secret defaults are empty; secrets are ignored by git | `Kconfig.projbuild`, `.gitignore` |
| Fail-closed config validation | `secrets_from_config()` disables the network on any bad value |
| Constant-time key compare, 1 s failure delay | `live_auth_equal`, `login_handler` |
| Random per-boot session token, `HttpOnly; SameSite=Strict` | `live_stream_start`, `login_handler` |
| Custom header on state-changing requests | `has_custom_header()` |
| Bounded header and cookie parsing | `get_header()`, `live_auth_cookie_get()` |
| CSP and related headers on the page | `index_handler` |
| Viewer, socket and idle limits | `MAX_VIEWERS`, `max_open_sockets`, `STREAM_IDLE_MS` |
| Share rate limit and size cap | `SNAPSHOT_COOLDOWN_MS`, `SNAPSHOT_MAX_BYTES` |
| TLS to Discord with the certificate bundle (chain and host name; not dates, see T14) | `discord_notify.c` (`esp_crt_bundle_attach`) |
| Application log calls avoid secrets | Framework build output and network logs still need redaction (T11) |
| Secrets struct zeroed after start-up | `main.c` (`mbedtls_platform_zeroize`) |
| Host unit test for the auth helpers | `components/live_stream/test_host/` |

## 6. Risk summary

Likelihood and impact are the author's judgement for a home LAN, not measurements.

| ID | Threat | Likelihood | Impact | Rating |
|---|---|---|---|---|
| T1 | Secrets leak when publishing | Medium | High | **High** until the checks are done |
| T2 | Sniffing plain HTTP | Medium on shared or untrusted Wi-Fi | High | **High** (untrusted LAN) / Medium (home) |
| T3 | Key guessing | Low-Medium | High | Medium |
| T4 | Stolen or shared session | Low | High | Medium |
| T6 | Photos reach Discord without consent | Medium | Medium | Medium |
| T8 | Physical flash dump | Low | High | Medium (accept) |
| T5, T9, T14 | Cross-site attacks, supply chain, certificate dates | Low | Medium | Low |
| T7, T10, T11, T12, T13 | DoS, parser bugs, logging, wear, dormant code | Low | Low-Medium | Low |

## 7. Recommendations, in order

1. **Before publishing:** publish from a clean clone; run the checks in Workflows 8.3; rotate the webhook and Wi-Fi
   password if they ever appeared in a chat, log or screenshot.
2. Use a **long random access key** (a password manager can generate 32 characters).
3. Keep it on a trusted network; no port forwarding. For remote access use a VPN, not an open port.
4. Put the camera on a **guest or IoT VLAN/SSID** if your router supports it.
5. Use a private Discord channel and tell people who may be on camera.
6. Possible code work, by value: HTTPS; logout and token expiry; per-address lockout; log the peer address on login
   failure and share; move login delay off the HTTP thread; authentication for `web_config` before any re-enable.
7. Keep ESP-IDF and `esp32-camera` updated.

## 8. Verification status

| Check | Status |
|---|---|
| Secrets absent from tracked-candidate files (scan of the working tree, values not printed) | Done once on this tree; repeat before each release |
| `live_auth` unit test | Passes on a computer |
| Firmware builds | Passes |
| Login failure delay, 401 on missing cookie, 400 on missing `X-Live`, 429 on rapid share | Reasoned from the code; **not exercised on the device** |
| Behaviour with two viewers and a stalled client | Not tested |
| TLS to Discord | Works in practice (an earlier failure was fixed by enabling cross-signed roots). Chain and host name are checked; dates are not (T14) |
| Penetration test, fuzzing, static analysis | Not done |
