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

Prefer the script over a bare `idf.py build`: it is the only path that
regenerates `main/firmware_version.h`, which is what makes the board report a
real build number over UART (see the version-stamp diagram at the bottom of
this file). A bare build reuses whatever stamp happens to be lying around, so
the log line can name a build that has nothing to do with the image.

This build enables BLE provisioning and uses the ESP32-C3FH4X 4 MB embedded flash with a 2 MB factory app partition.

## Flash

Four ways in, roughly in the order you should reach for them.

### 0. Before flashing — find the port, confirm the board

```sh
ls /dev/cu.usbmodem*                     # what is plugged in?
PROJECT_DIR="$PWD" && source ../scripts/_idf_env.sh
esptool.py -p /dev/cu.usbmodem1101 chip-id
```

Expect `ESP32-C3 AZ (QFN32) (revision v1.1)` with a 4 MB embedded flash. If the
port does not exist, the board is in USB-Serial/JTAG mode but not enumerated —
reseat the cable.

### 1. VS Code task (recommended — `Cmd-Shift-B`)

`.vscode/tasks.json` defines:

| Task | Does |
| --- | --- |
| `PAPILLON: Build (stamped)` | `scripts/build_v6_0_2.sh` |
| `PAPILLON: Flash` | `scripts/flash_v6_0_2.sh <port>` |
| `PAPILLON: Build + Flash` | the two above, in sequence |
| `PAPILLON: Serial log (12 s)` | reset + capture the boot log |
| `PAPILLON: Chip info` | `esptool.py chip-id` |

The port is a prompt with `/dev/cu.usbmodem1101` as the default, so nothing is
hard-coded per machine.

The ESP-IDF extension's own 🔨/🔥 buttons work too, but **`.vscode/settings.json`
must keep `"idf.buildPath": "build_v6_0_2"`**. The extension default is `build`,
which is a *second, different* image directory — leave it at the default and
the IDE and the command line silently disagree about what is on the board.
(Note the key is `idf.buildPath`, not `buildDirectoryName`.)

### 2. Command line (most predictable)

```sh
cd /Users/huhonglin/Documents/PapillonLumi/papillon_wing
unset PYTHONPATH PYTHONSTARTUP          # see "Traps" below — do not skip
bash scripts/build_v6_0_2.sh            # optional: refresh the version stamp
bash scripts/flash_v6_0_2.sh /dev/cu.usbmodem1101
```

The flash script is `idf.py -B build_v6_0_2 -p <port> flash` plus the
toolchain bootstrap; it writes all four images and hash-verifies each one.
It does **not** open a monitor — use `Serial log` or `idf.py monitor` for that.

### 3. Manual `esptool` (single-image or partial reflash)

Useful when you only changed the app and do not want to touch the bootloader
or the OTA data partition. Offsets come from `build_v6_0_2/flash_args`:

| Offset | Image |
| --- | --- |
| `0x0` | `bootloader/bootloader.bin` |
| `0x8000` | `partition_table/partition-table.bin` |
| `0xd000` | `ota_data_initial.bin` |
| `0x10000` | `papillon-wing.bin` (the app) |

```sh
esptool.py -p /dev/cu.usbmodem1101 --chip esp32c3 write_flash \
    --flash-mode dio --flash-freq 80m --flash-size 4MB \
    0x0     build_v6_0_2/bootloader/bootloader.bin \
    0x8000  build_v6_0_2/partition_table/partition-table.bin \
    0xd000  build_v6_0_2/ota_data_initial.bin \
    0x10000 build_v6_0_2/papillon-wing.bin
```

Dropping `--chip esp32c3` is legal but then a wrong board on the cable gets
flashed with C3 offsets instead of being rejected.

### 4. OTA from the cloud (no cable)

```sh
bash scripts/build_v6_0_2.sh --release   # takes a new version_code
bash scripts/upload_to_cloud.sh          # bin + manifest -> WeChat cloud storage
```

`--release` is what advances `version_code` (the number the mini program
compares against the cloud manifest); a plain verification build deliberately
reports the *previous* release's `version_code` so it cannot be mistaken for
a published image. The device pulls from `CONFIG_PAPILLON_OTA_URL`.

### Verifying what actually landed

```sh
PROJECT_DIR="$PWD" && source ../scripts/_idf_env.sh
python3 scripts/serial_log.py --reset -t 12 -p /dev/cu.usbmodem1101
```

Look for the boot line, which is the only trustworthy answer to "what is
running on this board":

```
papillon_app: firmware 1.4.0 version_code=68 build=79 release=no git f928199b
```

If the `git` field does not match `git rev-parse --short HEAD`, the image was
built before the last commit — rebuild with `scripts/build_v6_0_2.sh`.

### Traps

- **`unset PYTHONPATH PYTHONSTARTUP` is load-bearing.** Host tooling (IDE
  terminals, editor shims) injects a `sitecustomize` that turns `idf.py`'s
  `os.mkdir(build/log)` `FileExistsError` into a `PermissionError`, so every
  incremental build dies. `../scripts/_idf_env.sh` does this for you; a bare
  `idf.py` does not.
- **Two build directories exist.** `build_v6_0_2/` is canonical (used by the
  build and flash scripts and by `idf.buildPath`). A stray `build/` from a bare
  `idf.py build` is a different image — compare `shasum -a 256` on the two
  `.bin` files before trusting either.
- **`/dev/cu.*` vs `/dev/tty.*`.** Both work on macOS; prefer `/dev/cu.*` for
  scripting because `tty.*` blocks waiting for DTR to be asserted.
  `.vscode/settings.json` currently uses `/dev/tty.usbmodem1101`, and VS Code's
  terminal will hold that node open — release it (quit the monitor) before
  flashing from the command line or the port will be busy.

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

<svg viewBox="0 0 680 290" width="100%" role="img" xmlns="http://www.w3.org/2000/svg">
<title>PAPILLON 固件版本号的来源与消费链路</title>
<desc>sdkconfig 中三个 CONFIG_PAPILLON_FIRMWARE_VERSION_* 是唯一权威源。一条路径经构建脚本生成 firmware_version.h，产出 PAPILLON_FW_BUILD 与 PAPILLON_FW_VERSION_NAME；另一条经 IDF Kconfig 系统生成 sdkconfig.h 供代码直接引用。最终 BUILD 决定 BLE version_code 用于 OTA 判新，CONFIG 宏直接决定 BLE semver 字节，而 VERSION_NAME 字符串在固件内没有被任何代码消费。</desc>
<defs>
<marker id="arrow" viewBox="0 0 10 10" refX="8" refY="5" markerWidth="6" markerHeight="6" orient="auto-start-reverse">
<path d="M2 1L8 5L2 9" fill="none" stroke="context-stroke" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"/>
</marker>
</defs>

<path d="M310 76 L212 108" fill="none" stroke="#888780" stroke-width="1.5" marker-end="url(#arrow)"/>
<path d="M370 76 L468 108" fill="none" stroke="#888780" stroke-width="1.5" marker-end="url(#arrow)"/>
<path d="M190 168 L148 204" fill="none" stroke="#5F5E5A" stroke-width="1.5" marker-end="url(#arrow)"/>
<path d="M215 168 L342 204" fill="none" stroke="#B4B2A9" stroke-width="1.5" stroke-dasharray="4 3" marker-end="url(#arrow)"/>
<path d="M470 168 L552 204" fill="none" stroke="#5F5E5A" stroke-width="1.5" marker-end="url(#arrow)"/>

<rect x="140" y="20" width="400" height="56" rx="8" fill="#E6F1FB" stroke="#185FA5" stroke-width="0.5"/>
<text x="340" y="39" text-anchor="middle" dominant-baseline="central" font-family="var(--font-sans)" font-size="14" font-weight="500" fill="#0C447C">sdkconfig — 唯一权威源</text>
<text x="340" y="59" text-anchor="middle" dominant-baseline="central" font-family="var(--font-mono)" font-size="11" fill="#185FA5">CONFIG_PAPILLON_FIRMWARE_VERSION_MAJOR / MINOR / PATCH</text>

<rect x="90" y="112" width="220" height="56" rx="8" fill="#F1EFE8" stroke="#5F5E5A" stroke-width="0.5"/>
<text x="200" y="131" text-anchor="middle" dominant-baseline="central" font-family="var(--font-mono)" font-size="13" font-weight="500" fill="#2C2C2A">build_v6_0_2.sh</text>
<text x="200" y="151" text-anchor="middle" dominant-baseline="central" font-family="var(--font-sans)" font-size="12" fill="#5F5E5A">生成 firmware_version.h</text>

<rect x="370" y="112" width="220" height="56" rx="8" fill="#F1EFE8" stroke="#5F5E5A" stroke-width="0.5"/>
<text x="480" y="131" text-anchor="middle" dominant-baseline="central" font-family="var(--font-sans)" font-size="13" font-weight="500" fill="#2C2C2A">IDF Kconfig 系统</text>
<text x="480" y="151" text-anchor="middle" dominant-baseline="central" font-family="var(--font-sans)" font-size="12" fill="#5F5E5A">生成 sdkconfig.h 宏</text>

<rect x="40" y="208" width="200" height="56" rx="8" fill="#F1EFE8" stroke="#5F5E5A" stroke-width="0.5"/>
<text x="140" y="227" text-anchor="middle" dominant-baseline="central" font-family="var(--font-mono)" font-size="12" font-weight="500" fill="#2C2C2A">PAPILLON_FW_BUILD</text>
<text x="140" y="247" text-anchor="middle" dominant-baseline="central" font-family="var(--font-sans)" font-size="12" fill="#5F5E5A">FW_VERSION[0..3] OTA 判新</text>

<rect x="250" y="208" width="200" height="56" rx="8" fill="#F1EFE8" stroke="#B4B2A9" stroke-width="0.5" stroke-dasharray="4 3"/>
<text x="350" y="227" text-anchor="middle" dominant-baseline="central" font-family="var(--font-mono)" font-size="11" font-weight="500" fill="#5F5E5A">PAPILLON_FW_VERSION_NAME</text>
<text x="350" y="247" text-anchor="middle" dominant-baseline="central" font-family="var(--font-sans)" font-size="12" fill="#888780">固件内无消费点</text>

<rect x="460" y="208" width="200" height="56" rx="8" fill="#F1EFE8" stroke="#5F5E5A" stroke-width="0.5"/>
<text x="560" y="227" text-anchor="middle" dominant-baseline="central" font-family="var(--font-mono)" font-size="12" font-weight="500" fill="#2C2C2A">CONFIG_* 直接引用</text>
<text x="560" y="247" text-anchor="middle" dominant-baseline="central" font-family="var(--font-sans)" font-size="12" fill="#5F5E5A">FW_VERSION[4..6] semver</text>
</svg>

CONFIG_PAPILLON_FIRMWARE_VERSION_MAJOR=1
CONFIG_PAPILLON_FIRMWARE_VERSION_MINOR=3    ← 改这里 2→3
CONFIG_PAPILLON_FIRMWARE_VERSION_PATCH=0    ← 改这里 1→0

cd /Users/huhonglin/Documents/PapillonLumi/papillon_wing
sed -i '' 's/^CONFIG_PAPILLON_FIRMWARE_VERSION_MINOR=.*/CONFIG_PAPILLON_FIRMWARE_VERSION_MINOR=3/' sdkconfig
sed -i '' 's/^CONFIG_PAPILLON_FIRMWARE_VERSION_PATCH=.*/CONFIG_PAPILLON_FIRMWARE_VERSION_PATCH=0/' sdkconfig

PAPILLON_FW_VERSION_NAME 这个宏在固件代码里没有任何使用点（只有个 #ifndef 兜底）。真正决定 BLE 上报 semver 字节的是 sdkconfig 那三个 CONFIG_*，它们被 papillon_ble.c 和 papillon_device_info.c 直接引用。所以你改完 sdkconfig，BLE 那边会跟着变 1.3.0，这点没问题——只是别指望靠改 firmware_version.h 里那个宏生效



