# Papillon Nest Agent Guide

This file gives AI assistants working in this repository the local rules to
follow.

## Project Snapshot

Papillon Nest is an ESP-IDF prototype for a physical butterfly interaction
center built around:

- ESP32-S3-Touch-LCD-1.85
- ST77916 360x360 display
- CST816 touch
- QMI8658 IMU
- PCF85063 RTC

Hardware pin assignments must follow the
[official Waveshare board Wiki](https://www.waveshare.net/wiki/ESP32-S3-Touch-LCD-1.85):

- LCD QSPI: D0/D1/D2/D3 = GPIO46/45/42/41, clock = GPIO40, CS = GPIO21,
  backlight = GPIO5, reset = TCA9554 EXIO2.
- CST816 touch: SDA/SCL/INT = GPIO1/3/4, reset = TCA9554 EXIO1.
- QMI8658 and PCF85063 share SDA/SCL = GPIO11/GPIO10; PCF85063 INT is GPIO9.
- Keep the touch controller on its separate I2C bus. Do not move RTC/QMI devices
  onto the touch bus without checking the board wiring.

The app is a firmware project, not a desktop app. Treat timing, memory use,
and hardware wiring as first-class constraints.

## Requirement Source Of Truth

- Treat `README.md` and the current code as the authoritative description of
  what this branch actually does today.
- `docs/v0_prototype.md` mixes current scope and future vision. When it
  conflicts with README or code, call out the mismatch and follow the
  implemented contract unless the task explicitly asks to change behavior.
- The current UI is 5 worlds plus the boot sequence, not 4 pages: `TIME /
  COSMOS / NATURE / MUSIC / RHYTHM` (see `nest_page_t` in
  `main/nest_page_state.h`). NATURE and RHYTHM are placeholders today. COLOR is
  not a world: the palette and brightness ring live on a cross-screen overlay.
  MP3 is implemented; ESP-NOW and the RHYTHM world are future work.
- The home page is clock-first today. Butterfly temperature and humidity are
  **already rendered on TIME** (`clock_temp` / `clock_humi`), which conflicts
  with manual §4.1 ("TIME owns time only"). They are kept deliberately until
  the networked-weather change lands; see `TODO(C-7)` in `main/nest_ui.c`.
  Alert overlays are still a planned extension.
- If you are working on the home page dial, use `docs/page1_dial_plan.md` as
  the target layout reference.
- Current touch semantics are page switching plus effect/color actions; do not
  rewire them as butterfly navigation without explicit product direction.

## Repo Boundaries

- Main application code lives in `main/`.
- Keep changes small and local to the module you are touching.
- Treat `components/lvgl/` as vendored third-party code. Do not edit it unless
  the task explicitly requires an LVGL change.
- Treat `main/assets/*.c` as generated source assets. Do not hand-edit their
  byte arrays unless there is no other path.
- Keep `sdkconfig.defaults` aligned with the supported hardware and build
  story.

## Module Rules

- Prefer the existing `nest_*` C-module style.
- Keep module-private state in the `.c` file and headers thin.
- Do not introduce C++.
- Keep BLE, UI, touch, RTC, and display responsibilities separated.
- BLE callbacks must not call LVGL directly. Update the device store first,
  then let `nest_ui` refresh on its own timer.

## Build And Verify

Use ESP-IDF v6.0.2 for this project.

- Export environment:
  `source ~/.espressif/v6.0.2/esp-idf/export.sh`
- Or use:
  `scripts/build_v6_0_2.sh`
- Build:
  `idf.py build`
- Flash and monitor:
  `idf.py -p <PORT> flash monitor`

For changes in BLE, touch, display, RTC, timing, or asset code, build locally
and verify on hardware when available.

## Hardware And UX Rules

- This is a round-screen device; keep layouts compact and readable at
  360x360.
- Preserve the current device snapshot flow unless the task explicitly changes
  it.
- Keep touch gestures and page switching stable unless the request says
  otherwise.
- Serial logs are the first diagnostic surface for this project.
- Respect the current BLE limits: central + observer roles, up to 3 tracked
  butterflies, and one connection procedure at a time.

## Protocol Rules

- If you change command bytes, packet layout, or status decoding, update the
  README and any related docs at the same time.
- Keep the nest firmware and butterfly firmware protocol in sync.

## Safety And Hygiene

- Do not commit secrets, local prefs, or build output.
- Avoid unrelated refactors.
- If a change cannot be validated fully, say what was checked and what remains
  unverified.
