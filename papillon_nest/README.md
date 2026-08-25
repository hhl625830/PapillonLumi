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
- Read CST816 touch gestures and raw coordinates for page switching, light
  scene control, quick color control, and brightness ring control.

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

V0.4 touch behavior:

- Page 1 shows a watch-face style temperature and humidity status view.
- Page 2 controls butterfly light effects with nine planet selectors.
- Page 3 controls quick color and brightness only.
- Swipe left / right cycles through the three pages.
- On the effect page, tap a planet to send its matching planet effect command.
- On the effect page, swipe up / down cycles the planet effect.
- On the color page, tap the bottom dots to send the mini-program quick colors.
- On the color page, drag the brightness ring; releasing sends command
  `06 <brightness>`.
- Tap on the environment page refreshes the selected butterfly status.
- Boot shows a lightweight LVGL butterfly fly-through animation before the
  current page remains active.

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
