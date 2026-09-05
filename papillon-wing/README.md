# Papillon-Wing ESP32-C3 Firmware

Minimal ESP-IDF firmware for the FPC butterfly lighting board, targeting ESP32-C3FH4X.

## Hardware Assumptions

| Function | GPIO |
| --- | --- |
| WS2812 group A, 12 LEDs | GPIO3 |
| WS2812 group B, 12 LEDs | GPIO4 |
| Blue LED 1 | GPIO5 |
| Blue LED 2 | GPIO6 |
| HDC1080 SDA | GPIO7 |
| HDC1080 SCL | GPIO8 |

WS2812 power is assumed to be 5 V from USB 5 V, with ESP32-C3 and LEDs sharing GND.
HDC1080 should be powered from 3.3 V, and the I2C pull-ups should also go to 3.3 V.
The firmware limits LED brightness in software, but the hardware should still be sized for the expected current.

## Build

```sh
source ~/.espressif/v6.0.2/esp-idf/export.sh
idf.py set-target esp32c3
idf.py build
```

Or use the convenience script that pins the v6.0.2 toolchain:

```sh
bash scripts/build_v6_0_2.sh
```

Build, flash, and monitor in one command:

```sh
bash scripts/flash_v6_0_2.sh /dev/cu.usbmodemXXXX
```

Flash and monitor an existing build:

```sh
idf.py -p /dev/cu.usbmodemXXXX flash monitor
```

This build enables BLE provisioning and uses the ESP32-C3FH4X 4 MB embedded flash with a 2 MB factory app partition.

## BLE Provisioning

On a fresh device, the firmware starts ESP BLE Wi-Fi provisioning.
Use Espressif's `ESP BLE Provisioning` app.

Defaults:

- BLE service name: `PAPILLON_xxxxxx`, where `xxxxxx` comes from the device MAC
- Proof of possession: `papillon`

Both can be changed in `idf.py menuconfig` under `Papillon Configuration`.
After provisioning, Wi-Fi credentials are stored in NVS and the device connects automatically on later boots.
To provision again, erase NVS or flash with `idf.py erase-flash flash monitor`.

## BLE Light Control

- Light-control BLE advertises as `PAPILLON-xxxxxx`, where `xxxxxx` comes from the chip MAC.
- The custom service UUID remains `9f7d0001-3d5a-4f6b-9f8d-8b6f3a2c0001`.
- Multiple boards can use the same firmware image; phone-side tools should distinguish boards by BLE address / `deviceId`.

## ESP-NOW Group Control

When `CONFIG_PAPILLON_ESPNOW_ENABLE=y` (default), the firmware also listens
for Papillon command frames broadcast by the control terminal
(`../papillon_nest`), so one gesture on the nest drives every butterfly in
range at once. Commands still arrive over BLE exactly as before; ESP-NOW is
an additional group-broadcast channel.

Wire format (must stay in sync with `papillon_nest/main/nest_espnow.c`):

```
offset 0..1  magic 0x50 0x4e  ("PN")
offset 2     frame version (1)
offset 3..   Papillon command payload, byte-identical to the BLE
             command characteristic value
```

Channel alignment: this device never associates with an AP, so it hops
across all 13 2.4 GHz channels (~150 ms each, ~2 s per sweep) until it
catches a broadcast. Once a frame lands it parks on that channel for a
minute of silence before resuming. Set `CONFIG_PAPILLON_ESPNOW_CHANNEL` to
1..13 to pin it to a single channel instead (only works if the nest's AP
uses that channel).

The nest repeats each command in an 18-frame burst (~2 s) so a burst always
overlaps one full channel sweep. Duplicate frames within a 500 ms window
are dropped locally.

Both transports share the same command decoder
(`papillon_ble_parse_command`) and the same command queue, so a frame
received over ESP-NOW is handled by exactly the same code path as a BLE
write.

Wi-Fi and NimBLE coexist on the single C3 radio; the build reserves ~45%
of DRAM statically, leaving ~173 KB of heap at runtime.

## Current Behavior

- On boot, group A shows red and group B shows green briefly to verify wiring.
- After Wi-Fi connects, SNTP syncs local China time using `CST-8`.
- Normal mode shows random colors on both WS2812 groups.
- At minute `00`, non-quarter hours show one solid color.
- At `12 / 3 / 6 / 9` hours, minute `00` shows a rainbow party effect.
- HDC1080 is sampled every 2 seconds.
- Temperature `>= 30 C` uses the board-mounted 2020 WS2812 LEDs for pink-to-red alerts.
- Humidity `>= 60% RH` uses the board-mounted 2020 WS2812 LEDs for light-blue-to-deep-blue alerts.
- Environmental alerts fast-flash for 1 minute, then switch to light breathing until values return normal.
- When temperature and humidity are both high, the left wing shows temperature and the right wing shows humidity.
- The two blue LEDs blink at 1 Hz heartbeat after time sync.
