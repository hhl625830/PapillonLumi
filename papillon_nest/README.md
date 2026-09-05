# Papillon Nest V0 Prototype

Papillon Nest is the ESP-IDF prototype for the physical butterfly interaction center.

Target hardware:

- Waveshare ESP32-S3-Touch-LCD-1.85
- ESP32-S3R8, 16 MB flash, 8 MB PSRAM
- ST77916 360 x 360 display
- CST816 touch
- QMI8658 IMU
- PCF85063 RTC

The board wiring reference is the
[official Waveshare Wiki](https://www.waveshare.net/wiki/ESP32-S3-Touch-LCD-1.85).
The current drivers use the documented pin map:

| Function | ESP32-S3 pins |
| --- | --- |
| LCD QSPI D0/D1/D2/D3 | GPIO46/45/42/41 |
| LCD QSPI clock / CS / backlight | GPIO40 / GPIO21 / GPIO5 |
| LCD reset | TCA9554 EXIO2 |
| Touch SDA / SCL / INT | GPIO1 / GPIO3 / GPIO4 |
| Touch reset | TCA9554 EXIO1 |
| QMI8658 and PCF85063 I2C SDA / SCL | GPIO11 / GPIO10 |
| PCF85063 interrupt | GPIO9 |

The QMI8658 and PCF85063 share the GPIO10/11 I2C bus. The CST816 touch
controller uses a separate I2C bus on GPIO1/3.

V0 scope:

- Scan nearby `PAPILLON-xxxxxx` BLE peripherals.
- Track up to 3 butterflies.
- Connect up to 3 butterflies by starting one connection procedure at a time.
- Discover Papillon service and status / command characteristics.
- Subscribe status notifications.
- Decode status packet v3.
- Show a clock-first black watch face on the LVGL 9 round-screen page.
- Show the selected butterfly's ambient temperature and humidity on the home
  page (HDC1080 sensor on the butterfly, decoded from BLE status packet v3).
- Keep RTC running offline and use optional Wi-Fi SNTP sync when connected.
- Configure Wi-Fi on-screen: scan, pick an AP, type the password with an
  on-screen keyboard, and store the credentials in NVS.
- Broadcast light commands to every butterfly over ESP-NOW group control.
- Read CST816 touch gestures and raw coordinates for page switching, light
  scene control, quick color control, and brightness ring control.

Papillon Nest should remain a separate ESP-IDF project from the butterfly firmware.

## Wi-Fi

Wi-Fi is optional and only needed for SNTP time sync and ESP-NOW group
control. The STA stack is always started, even without credentials, so the
on-screen setup and ESP-NOW keep working.

Three ways to get credentials in:

1. **On-screen setup (recommended).** Tap the Wi-Fi icon at the top-right of
   the home page, pick a scanned SSID, and type the password with the
   on-screen keyboard. Credentials are stored in NVS and reused on boot.
2. **NVS credentials** left over from a previous on-screen setup.
3. **Compile-time fallback.** Copy `main/wifi_config_local.h.example` to
   `main/wifi_config_local.h` and fill in SSID / password. Used only when NVS
   has no saved credentials yet.

Leave both empty to keep RTC-only time. The Wi-Fi icon is grey `#4a5262` when
offline and turns bright white once connected.

## ESP-NOW Group Control

ESP-NOW broadcasts the same Papillon command payloads used over BLE, wrapped in
a `50 4E 01` (ASCII `PN`, version 1) header, to the broadcast MAC
`ff:ff:ff:ff:ff:ff` on the current STA channel.

- Sending is fire-and-forget; no peer pairing or ACK handling.
- Each command is repeated in an 18-frame burst (~2 s, one frame per 110 ms)
  so it always overlaps the butterfly's full channel sweep. The burst is
  preempted by the next gesture, so rapid taps never queue stale commands.
- Every command sent from the effect / color / brightness pages is also
  broadcast over ESP-NOW when the stack is ready, so one gesture drives all
  butterflies in range. BLE stays the primary link and keeps carrying status
  notifications back to the nest.
- Status still travels over BLE only; ESP-NOW is command-out only today.
- Music 律动 is automatic: when the MP3/WAV player starts, the nest broadcasts
  `1D` (music mode, burst) so the butterflies park on this channel, then a
  `1E <energy>` frame every ~80 ms (single frame, bypassing the burst queue).
  Energy is the RMS of the PCM being decoded (`nest_player.c`), quantized to
  0-255. Pausing/stopping broadcasts `09` (default) to end the 律动.
- The butterfly firmware in `../papillon` has a matching receiver
  (`main/papillon_espnow.c`); it hops all 13 channels until it catches a
  frame, then parks on that channel for a minute of silence. Both sides
  share the same command decoder, so a frame over ESP-NOW is handled by the
  same code path as a BLE write.

## Build

```sh
source ~/.espressif/v6.0.2/esp-idf/export.sh
cd papillon_nest
idf.py set-target esp32s3
idf.py build
```

Flash and monitor:

```sh
idf.py -p /dev/cu.usbmodemXXXX flash monitor
```

## V0 Notes

Serial logs remain the first diagnostic surface for BLE behavior, while the
round-screen LVGL page renders the current device snapshot. BLE callbacks do not
call LVGL directly; `nest_ui.*` reads the device store and updates the screen on
its own timer.

V0.6 touch behavior:

- Page 1 shows a minimalist watch-face clock view on a black background, plus
  the selected butterfly's temperature (left, colour-graded cold-to-warm) and
  humidity (right, dry-to-wet blue ramp).
- Page 1 top-right has a Wi-Fi status icon; tapping it opens the Wi-Fi setup
  overlay (AP list, then an on-screen keyboard for the password).
- While the overlay is open, swipe gestures are swallowed so the page cannot
  change underneath it.
- Page 2 controls butterfly light effects with nine planet selectors.
- Page 3 controls quick color and brightness only.
- Page 4 is an MP3 player page ported from the LVGL music demo
  (`nest_music.c`): a 360-degree butterfly-coloured spectrum ring around a
  smaller album cover, plus prev / play-pause / next controls and a progress
  bar. It reuses the demo's assets and spectrum tables via
  `CONFIG_LV_USE_DEMO_MUSIC=y`. Since V0.7 it actually plays audio: the
  on-board ES8311 codec + I2S + PA path is live (`nest_audio.c`), tracks are
  read from a TF card on the 1-bit SDMMC bus (`nest_sd.c`), and MP3/WAV files
  are decoded by the vendored libhelix component (`components/libhelix_mp3/`)
  inside the `nest_player.c` state machine. The first track starts playing on
  boot; without a card the page falls back to the old UI-only demo behaviour.
- Swipe left / right cycles through the four pages.
- On the effect page, tap a planet to send its matching planet effect command.
- On the effect page, swipe up / down cycles the planet effect.
- On the music page, tap prev / play-pause / next (or the album art) to
  control playback; swipe up / down switches tracks.
- On the color page, tap the bottom dots to send the mini-program quick colors.
- On the color page, drag the brightness ring; releasing sends command
  `06 <brightness>`.
- Tap on the environment page refreshes the selected butterfly status.
- Boot shows a lightweight LVGL butterfly fly-through animation before the
  current page remains active.

## Source Layout

| Module | Responsibility |
| --- | --- |
| `nest_wifi.c` | STA lifecycle, NVS credentials, blocking AP scan |
| `nest_wifi_ui.c` | Wi-Fi setup overlay: AP list + on-screen keyboard |
| `nest_espnow.c` | ESP-NOW broadcast of Papillon command frames |
| `nest_music.c` | MP3 player page ported from the LVGL music demo |
| `nest_audio.c` | ES8311 codec + I2S TX + PA enable audio output path |
| `nest_sd.c` | TF card mount (1-bit SDMMC) and track discovery |
| `nest_player.c` | Playback state machine, MP3/WAV decode task (libhelix) + music-energy sync task |
| `nest_ui.c` | Four-page UI, watch face, hit testing, toasts |
| `nest_time.c` | RTC + SNTP only (Wi-Fi was moved out to `nest_wifi.c`) |

V0.4 keeps the existing BLE command bytes and extends the simple command range
for nine planet effects:

- `01`: off
- `02`: full white
- `03`: scan
- `04`: rainbow
- `05 RR GG BB`: set color
- `06 XX`: set brightness
- `07`: request status
- `08`: demo
- `09`: default
- `0E`: Mercury planet effect
- `0F`: Venus planet effect
- `10`: Earth planet effect
- `11`: Mars planet effect
- `12`: Jupiter planet effect
- `13`: Saturn planet effect
- `14`: Uranus planet effect
- `15`: Neptune planet effect
- `16`: Pluto planet effect
- `1D`: music mode (enter music rhythm; butterfly listens for the energy stream)
- `1E XX`: music energy (0-255, continuous stream — sent direct, bypasses the burst queue)
- `1F`: wave (butterflies derive their phase from their MAC)
