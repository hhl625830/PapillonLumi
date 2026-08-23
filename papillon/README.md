# Papillon ESP32-C3 Firmware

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
source ~/.espressif/v5.5.3/esp-idf/export.sh
idf.py set-target esp32c3
idf.py build
```

Flash and monitor:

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
