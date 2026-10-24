#!/usr/bin/env python3
"""One-shot BLE triage for a single butterfly.

Plug the board in, run this, read the verdict. It answers the only question
that matters when "N butterflies, only some have Bluetooth": is this unit
advertising at all, and if not, at which stage did it die?

What it collects
----------------
1. Chip identity via esptool: chip type, eFuse MAC, flash manufacturer/size.
   The MAC is the one piece of evidence that resolves "all five units look
   like one device" — if two boards report the same MAC they advertise with
   the same BLE address AND the same "PAPILLON-XXXXXX" name, and a phone can
   only ever see them as a single entry.
2. The boot log, captured right after a reset pulse, because everything that
   can stop advertising happens inside the first second.
3. A verdict derived from markers in that log.

Usage
-----
    ~/.espressif/python_env/idf6.0_py3.14_env/bin/python scripts/ble_triage.py
    ... -p /dev/cu.usbmodem1101 -t 20

Leave the board plugged in afterwards — the script ends with a reset pulse so
the unit is left running its application, not parked in the ROM bootloader.
"""

from __future__ import annotations

import argparse
import glob
import os
import re
import subprocess
import sys
import time

try:
    import serial
except ImportError:  # pragma: no cover - depends on which python is used
    sys.exit(
        "pyserial not found. Use the ESP-IDF python:\n"
        "  ~/.espressif/python_env/idf6.0_py3.14_env/bin/python "
        + " ".join(sys.argv)
    )

BAUD = 115200

# Markers we look for in the boot log, in rough order of severity.
RE_RESET_LINE = re.compile(r"rst:0x[0-9a-fA-F]+ \(([^)]*)\)")
RE_PANIC = re.compile(r"Guru Meditation Error|Core dump|Register dump|abort\(\) was called|assert failed")
RE_BROWNOUT = re.compile(r"Brownout detector was triggered", re.IGNORECASE)
RE_STAMP = re.compile(r"firmware (\S+) version_code=(\d+) build=(\d+) release=(\S+) git (\S+)")
RE_NO_MAC = re.compile(r"No MAC address|using default MAC|failed to get MAC", re.IGNORECASE)
RE_READY = re.compile(r"PAPILLON BLE service ready")
RE_ADDR = re.compile(r"device address: ([0-9a-fA-F:]{17})")
RE_ADVERTISING = re.compile(r"advertising as (\S+)")
RE_ADV_FAIL = re.compile(r"start advertising failed|set advertising data failed|set scan response data failed")
RE_HOST_RESET = re.compile(r"BLE host reset")
RE_BLE_INIT_FAIL = re.compile(r"init NimBLE failed|init NVS failed")
RE_SENSOR = re.compile(r"HDC1080 (ready|unavailable)")
RE_FLASH = re.compile(r"flash size|Flash size|partition (?:table|.*) invalid")


def find_port() -> str | None:
    for pattern in ("/dev/cu.usbmodem*", "/dev/cu.usbserial*", "/dev/ttyUSB*", "/dev/ttyACM*"):
        matches = sorted(glob.glob(pattern))
        if matches:
            return matches[0]
    return None


def run_esptool(port: str, command: str) -> str:
    """Run an esptool subcommand in-process style but through the CLI so the
    usual PATH/port handling applies. Returns combined stdout+stderr."""
    proc = subprocess.run(
        [sys.executable, "-m", "esptool", "--port", port, command],
        capture_output=True,
        text=True,
    )
    return (proc.stdout or "") + (proc.stderr or "")


def probe_chip(port: str) -> dict:
    info: dict = {}
    out = run_esptool(port, "chip_id")
    mac = re.search(r"MAC:\s+([0-9a-fA-F:]{17})", out)
    if mac:
        info["mac"] = mac.group(1).lower()
    m = re.search(r"Chip is\s+(\S+)", out) or re.search(r"Chip type:\s+(\S+)", out)
    if m:
        info["chip"] = m.group(1)
    m = re.search(r"Chip Revision:\s+([\d.]+)", out)
    if m:
        info["chip_rev"] = m.group(1)
    if "is ESP32-C6" in out or ("Chip is" in out and "C6" in out):
        info["chip"] = f"{info.get('chip', '')} (!! not C3 !!)"
    if "Detecting chip type" not in out and not mac:
        info["chip"] = info.get("chip", "unknown/failed to sync")

    flash = run_esptool(port, "flash_id")
    fm = re.search(r"Manufacturer:\s*(.+)", flash)
    sz = re.search(r"Detected flash size:\s*(.+)", flash)
    if fm:
        info["flash_mfr"] = fm.group(1).strip()
    if sz:
        info["flash_size"] = sz.group(1).strip()
    return info


def reset_pulse(ser) -> None:
    """ESP32-C3 auto-reset: RTS drives EN, DTR drives GPIO9 (boot select).
    Holding DTR low keeps GPIO9 released so we reset instead of landing in
    the download stub."""
    ser.setDTR(False)
    ser.setRTS(True)
    time.sleep(0.15)
    ser.setRTS(False)
    time.sleep(0.05)


def capture(port: str, seconds: float) -> str:
    ser = serial.Serial(port, BAUD, timeout=0.3)
    try:
        reset_pulse(ser)
        ser.reset_input_buffer()
        deadline = time.time() + seconds
        chunks: list[bytes] = []
        while time.time() < deadline:
            chunk = ser.read(4096)
            if chunk:
                chunks.append(chunk)
                sys.stdout.write(chunk.decode("utf-8", "replace"))
                sys.stdout.flush()
        return b"".join(chunks).decode("utf-8", "replace")
    finally:
        ser.close()


def mac_tail(name: str) -> str:
    m = re.search(r"-([0-9A-F]{6})$", name or "")
    return m.group(1) if m else ""


def verdict(port: str, chip: dict, log: str) -> list[str]:
    lines: list[str] = []
    add = lines.append

    add("")
    add("=" * 68)
    add(f"VERDICT  {port}")
    add("=" * 68)
    add(f"  MAC (eFuse)   : {chip.get('mac', '?')}")
    add(f"  chip          : {chip.get('chip', '?')} rev {chip.get('chip_rev', '?')}")
    add(f"  flash         : {chip.get('flash_mfr', '?')} / {chip.get('flash_size', '?')}")

    stamp = RE_STAMP.search(log)
    add(f"  firmware      : {stamp.group(0) if stamp else 'NOT SEEN'}")

    sensor = RE_SENSOR.search(log)
    if sensor:
        add(f"  HDC1080       : {sensor.group(1)}")

    resets = RE_RESET_LINE.findall(log)
    reset_reasons = ", ".join(sorted(set(resets))) if resets else "none"
    add(f"  resets seen   : {len(resets)} ({reset_reasons})")

    addr = RE_ADDR.search(log)
    adv = RE_ADVERTISING.search(log)
    if addr:
        add(f"  BLE address   : {addr.group(1)}")
        # NimBLE prints it reversed relative to how humans read it.
        add(f"                  (read right-to-left: {' '.join(reversed(addr.group(1).split(':')))})")
    if adv:
        add(f"  advertising as: {adv.group(1)}")
        tail = mac_tail(adv.group(1))
        if tail:
            if addr:
                # The name embeds bytes 3..5 of the BT/public address, taken from
                # esp_read_mac(ESP_MAC_BT). So the name suffix must equal the BLE
                # address tail — that is the real consistency check.
                ble_tail = addr.group(1).replace(":", "")[-6:].upper()
                add(f"                  name suffix {tail} vs BLE addr tail {ble_tail}: "
                    f"{'match' if tail == ble_tail else 'MISMATCH (investigate!)'}")
            if chip.get("mac"):
                # On ESP32 the BT MAC = eFuse base MAC + 2 (STA=base, AP=+1, BT=+2).
                # So the BLE address legitimately differs from the eFuse MAC; this is
                # NOT a fault and must not be flagged as MISMATCH.
                efuse = chip["mac"].replace(":", "")
                ble = addr.group(1).replace(":", "") if addr else ""
                if ble:
                    delta = (int(ble[-2:], 16) - int(efuse[-2:], 16)) & 0xFF
                    add(f"                  (eFuse tail {efuse[-6:].upper()}: BT addr = eFuse+{delta}, "
                        f"expected +2 on ESP32)")
    add("")

    # ---- classification, worst case first -------------------------------
    if not log.strip():
        add("=> NO OUTPUT. Board is not talking at all.")
        add("   Check: USB cable (many are charge-only), orientation, or the")
        add("   unit simply has no power. Nothing software-side explains silence.")
        return lines

    if RE_BROWNOUT.search(log):
        add("=> BROWNOUT LOOP. The rail dips below ~2.4 V and the chip resets")
        add("   before it can bring the radio up.")
        add("   Try a known-good supply / shorter cable before suspecting firmware.")
        return lines

    if RE_PANIC.search(log) or len(resets) >= 3:
        add("=> CRASH / RESET LOOP. The app never reaches steady state, so it")
        add("   never advertises. The log above shows the fault.")
        hit = RE_PANIC.search(log)
        if hit:
            start = max(0, hit.start() - 200)
            add("   --- fault context ---")
            for line in log[start:hit.end() + 400].splitlines():
                add(f"   {line}")
        if RE_NO_MAC.search(log):
            add("   NOTE: no usable eFuse MAC reported — this feeds straight into")
            add("         the assert in papillon_ble_on_sync() and reboots the chip.")
        return lines

    if RE_BLE_INIT_FAIL.search(log):
        add("=> BLE INIT FAILED. NVS or the NimBLE port refused to come up;")
        add("   app_main uses ESP_ERROR_CHECK here so the board reboots instead.")
        return lines

    if RE_HOST_RESET.search(log):
        add("=> BLE HOST RESET. The controller came up and then reset itself.")
        return lines

    if adv:
        add("=> BLE OK. This unit is advertising.")
        add("   If the phone still cannot see it, the fault is on the phone side")
        add("   (or RF range) — cross-check with the phone's own system Bluetooth")
        add("   list, which does no filtering at all.")
        return lines

    if RE_READY.search(log) and RE_ADV_FAIL.search(log):
        add("=> SERVICE REGISTERED BUT ADVERTISING REFUSED (see rc= above).")
        return lines

    if RE_READY.search(log):
        add("=> NimBLE came up but no advertising line was captured.")
        add("   Either the window was too short (rerun with -t 25) or gap_event")
        add("   never fired. Widen the capture first.")
        return lines

    add("=> BOOTLOG TRUNCATED BEFORE BLE INIT.")
    add("   papillon_ble_init() runs early, so reaching this point means the")
    add("   log starts too late or the app stalls before line 'PAPILLON BLE")
    add("   service ready'. Rerun with -t 25 and check what precedes it.")
    return lines


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-p", "--port", help="serial port (auto-detected if omitted)")
    ap.add_argument("-t", "--seconds", type=float, default=14.0, help="how long to capture (default 14)")
    ap.add_argument("--no-esptool", action="store_true", help="skip the chip/flash probe")
    args = ap.parse_args()

    port = args.port or find_port()
    if not port:
        print("no USB serial port found — is the board plugged in?", file=sys.stderr)
        return 2

    chip: dict = {}
    if not args.no_esptool:
        print(f"--- probing {port} with esptool (what the silicon says) ---", file=sys.stderr)
        try:
            chip = probe_chip(port)
        except Exception as exc:  # noqa: BLE001 - triage tool, report and continue
            print(f"esptool probe failed: {exc}", file=sys.stderr)

    print(f"--- capturing {args.seconds:g}s of boot log (what the firmware says) ---", file=sys.stderr)
    try:
        log = capture(port, args.seconds)
    except serial.SerialException as exc:
        print(f"cannot open {port}: {exc}", file=sys.stderr)
        print("if the port is busy, close idf.py monitor / any other serial tool", file=sys.stderr)
        return 2

    for line in verdict(port, chip, log):
        print(line)
    return 0


if __name__ == "__main__":
    sys.exit(main())
