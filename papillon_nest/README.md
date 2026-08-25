# Papillon Nest V0 Prototype

Papillon Nest is the ESP-IDF prototype for the physical butterfly interaction center.

Target hardware:

- Waveshare ESP32-S3-Touch-LCD-1.85
- ESP32-S3R8, 16 MB flash, 8 MB PSRAM
- ST77916 360 x 360 display
- CST816 touch
- QMI8658 IMU
- PCF85063 RTC

V0 scope:

- Scan nearby `PAPILLON-xxxxxx` BLE peripherals.
- Track up to 3 butterflies.
- Connect up to 3 butterflies by starting one connection procedure at a time.
- Discover Papillon service and status / command characteristics.
- Subscribe status notifications.
- Decode status packet v3.
- Show the selected butterfly, MAC suffix, connection state, temperature,
  humidity, and alert dots on the LVGL 9 round-screen status page.
- Read CST816 touch gestures for device switching, brightness adjustment, and
  manual status refresh.

Papillon Nest should remain a separate ESP-IDF project from the butterfly firmware.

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

V0.1 touch behavior:

- Swipe left / right switches the selected butterfly.
- Swipe up / down adjusts the selected butterfly brightness.
- Tap, double tap, or long press refreshes the selected butterfly status.
