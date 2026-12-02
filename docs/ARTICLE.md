# Building CyberDucky Vision with an ESP32 Camera

*A local camera viewer, a round animated display, and the debugging work behind a small embedded project.*

By CyberDucky

The browser told me the page had the wrong content length. The camera's serial log kept reporting nearly twenty frames per second.

Both observations were real. Neither explained the whole problem.

That has been one of the most useful lessons from building CyberDucky Vision: a camera can capture images while the network fails to deliver them. Getting a picture out of a sensor is one part of the system. Getting it reliably into a browser takes several more.

I built this project to understand those parts. It now has firmware for a local video viewer, access-key login, snapshot downloads, optional sharing to Discord, and an animated face on a small round display. It also has an unresolved Wi-Fi reliability problem that I am still investigating. This is the project as it stands, including the work that remains.

## The hardware behind the duck

The board is an AI-Thinker ESP32-CAM with an **OV5640 camera module**. Many ESP32-CAM examples use the OV2640 that commonly ships with the board, but the sensor detected in this build is an OV5640.

The ESP32 has two processor cores, Wi-Fi, 4 MB of flash, and external PSRAM. On this board, the startup log reports an 8 MB PSRAM device with 4 MB mapped for use. That external memory gives the firmware room for camera buffers and shared image data.

I also added support for a GC9A01 round display with a resolution of 240 by 240 pixels, plus a button on GPIO33 to switch modes. In FACE mode, the display draws an animated character and the camera is powered down. In CAM mode, the camera captures images for the web viewer. The selected mode is saved, so later boots restore it; FACE is the initial default.

The wiring has consequences. The display uses pins that overlap with the board's SD card interface. This build does not record video to an SD card, and the display wiring would need reconsideration before adding that feature.

## A web interface served by the device

I used Espressif's native ESP-IDF framework, with version 6.0.1 in the development setup. The application code is C, organized into components for the camera and display, Wi-Fi, settings, image sharing, authentication, and HTTP endpoints.

The ESP32 serves a single embedded HTML page. Its retro CRT appearance comes from browser-side styling: scanlines, phosphor colors, a system log, and a fullscreen view. The page does not need outside fonts or scripts to render.

After entering an access key, a viewer can switch between CAM and FACE, download a JPEG snapshot, or request a photo upload to Discord when a webhook is configured. The stream uses MJPEG: a sequence of JPEG images delivered over one HTTP response. The firmware allows up to two simultaneous stream viewers, although testing that limit under sustained load is still on the checklist.

The round screen's animated face is a drawing routine. There is no face recognition or face-detection model running in the active application.

## Giving camera frames one owner

One design decision made the rest of the application easier to reason about: only the camera-display task takes frames directly from the camera driver.

Other components receive image data through a shared frame buffer. The producer offers the latest image without waiting for a busy consumer. If that buffer is occupied, it skips the update. For a live view, a recent frame is generally more useful than a growing queue of old ones.

The path looks like this:

**OV5640 → camera driver and DMA → camera task → shared frame buffer → JPEG slot → browser**

DMA helps move the incoming camera data into memory. FreeRTOS tasks then divide the work. The camera task runs on core 1; the encoder and stream tasks run on core 0. The camera initializes its interrupts from its own core to keep them away from the core used by Wi-Fi.

Each viewer holds a reference to the JPEG it is sending. The firmware frees that image only after every holder releases it. A slow network client therefore cannot accidentally send a buffer that another task has already freed.

When nobody needs a picture, the encoder sleeps and the frame-sharing layer stops copying images. The camera itself can still be running in CAM mode; switching to FACE is what powers it down.

## Letting the sensor compress the image

The firmware supports two image paths.

With live video on the round LCD enabled, the camera produces RGB565 pixels. The display draws those pixels, and the ESP32 compresses a copy into JPEG for the browser. Earlier measurements recorded about 18–19 camera frames per second, but only about 4.8–6.2 frames per second through the software encoder. Encoding took roughly 111–124 milliseconds per frame.

The default configuration now uses the OV5640's JPEG output. The ESP32 copies and forwards those compressed frames, avoiding that software compression step. The round LCD is blank in CAM mode with this setting, while FACE mode still draws the animation.

Recent logs show the camera producing about 19.7 frames per second on the hardware-JPEG path. That number measures capture, not browser playback. I do not yet have a reliable end-to-end stream benchmark for this configuration.

## Debugging the incomplete webpage

The browser error was `ERR_CONTENT_LENGTH_MISMATCH`. It meant the response did not finish with the number of bytes the browser expected.

The embedded page and its linked length both measured 28,788 bytes. The serial log then supplied a more useful clue: the HTTP server was timing out while sending. Even a tiny status response could stall after its headers.

I disabled Wi-Fi modem sleep and extended the send timeout from five to fifteen seconds. The next log confirmed the updated firmware was running, but the timeouts continued.

A short network test lost six of eight packets sent to the device. The two replies took roughly 630 and 1,605 milliseconds. A comparison test to the router returned all five packets in about three to five milliseconds each. Those measurements moved the investigation toward the device's network path. They did not establish whether the cause was power, antenna placement, radio interference, or another Wi-Fi issue.

The firmware also caps transmit power at about 11 dBm because power stability had been a development concern. That setting is another variable to investigate alongside the supply and antenna. Increasing a timeout alone does not repair a connection that is losing packets.

The useful lesson was to separate capture rate, encoding time, and network delivery. One healthy number cannot stand in for all three.

## Local viewing and its security limits

The live viewer is served on the local network. Credentials come from local build configuration, and the public source has empty defaults. Login checks the access key and returns an HTTP-only, same-site session cookie generated from a random token at boot. State-changing requests also require a custom header, and the webpage has headers that restrict outside content and framing.

Those controls have a clear limit: the device serves plain HTTP. The access key, cookie, and images are not encrypted in transit on the LAN. The session is shared between authorized viewers and lasts until reboot, with no logout or per-user account system. Credentials are also present in the flashed firmware without flash encryption.

I treat this as a hobby device for a trusted network, with no internet port forwarding. Publishing its source does not make it a hardened security camera.

Discord sharing is an explicit exception to local viewing. Clicking SEND TO DISCORD queues a fresh image for an HTTPS upload. A successful queue response means the device accepted the job; the serial log reports whether Discord accepted the upload. The firmware limits requests to one every five seconds. Configuring a webhook also enables network time synchronization.

Preparing the code for publication raised a separate security problem: generated firmware and build logs can contain credentials even when the source files do not. The release process now packages an explicit list of public files, scans that snapshot, and excludes local configuration and build artifacts. A commit hook checks the staged bytes before they enter Git history.

## The experiments that remain experiments

There is frame-differencing motion code in the repository, but motion detection and automatic motion alerts are disabled in the current application. An older settings webpage is also retained without being started; it needs authentication before it could be safely re-enabled.

The enclosure is a parametric OpenSCAD design with front and back shells, a beak, and a tilted stand. It is intended for an ESP32-CAM stacked on an ESP32-CAM-MB board, with the lens positioned as the duck's eye. The repository includes rendered previews and STL exports.

It is still an unprinted draft. Board dimensions and clearances need measurements and a physical fit test. The current design also does not establish a mounting arrangement for every optional display or button component.

## The next engineering steps

My immediate next step is to stabilize the network connection and then measure what actually reaches the browser. After that come longer streaming tests, two-viewer testing, and another end-to-end check of the Discord snapshot path.

The enclosure needs its own cycle of measuring, printing, and fitting. Motion detection can be revisited once the active camera and network path are dependable. Robotics and more ambitious computer vision remain future directions.

What I have built so far is a small system that makes its tradeoffs visible: memory ownership, compression cost, radio behavior, power delivery, and the boundary between local use and third-party sharing. Working through those tradeoffs is the part of CyberDucky Vision that has taught me the most.
