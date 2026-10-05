#!/usr/bin/env python3
"""Dump the butterfly's UART log — the fastest way to see what the device
actually did, and the only way to catch a boot-time fault.

Needs pyserial, which ships with the ESP-IDF python env but not with a bare
system python3:

    ~/.espressif/python_env/idf6.0_py3.14_env/bin/python scripts/serial_log.py --reset

Usage
-----
    python3 scripts/serial_log.py                    # watch 8 s, no reset
    python3 scripts/serial_log.py --reset            # pulse reset, catch boot log
    python3 scripts/serial_log.py -t 20              # watch longer
    python3 scripts/serial_log.py -p /dev/cu.usbmodem3101

Why the reset is a manual DTR/RTS pulse rather than esptool: the boot log is
the interesting part and it scrolls past within the first second. Resetting
from inside this script means the reader is already attached when the ROM
loader starts talking.
"""

from __future__ import annotations

import argparse
import glob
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


def find_port() -> str | None:
    for pattern in ("/dev/cu.usbmodem*", "/dev/cu.usbserial*", "/dev/ttyUSB*", "/dev/ttyACM*"):
        matches = sorted(glob.glob(pattern))
        if matches:
            return matches[0]
    return None


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-p", "--port", help="serial port (auto-detected if omitted)")
    ap.add_argument("-t", "--seconds", type=float, default=8.0, help="how long to capture (default 8)")
    ap.add_argument("--reset", action="store_true", help="pulse reset first to capture the boot log")
    ap.add_argument("--baud", type=int, default=BAUD)
    args = ap.parse_args()

    port = args.port or find_port()
    if not port:
        print("no USB serial port found — is the board plugged in?", file=sys.stderr)
        print("candidates checked: /dev/cu.usbmodem*, /dev/cu.usbserial*, /dev/ttyUSB*, /dev/ttyACM*", file=sys.stderr)
        return 2

    try:
        ser = serial.Serial(port, args.baud, timeout=0.3)
    except serial.SerialException as exc:
        print(f"cannot open {port}: {exc}", file=sys.stderr)
        print("if the port is busy, close idf.py monitor / any other serial tool", file=sys.stderr)
        return 2

    if args.reset:
        # ESP32-C3 auto-reset: RTS drives EN, DTR drives GPIO9 (boot select).
        # Holding DTR low keeps GPIO9 released, so this resets without
        # falling into the download stub.
        ser.setDTR(False)
        ser.setRTS(True)
        time.sleep(0.15)
        ser.setRTS(False)
        time.sleep(0.05)
    ser.reset_input_buffer()

    print(f"--- {port} @ {args.baud} for {args.seconds:g}s ---", file=sys.stderr)
    deadline = time.time() + args.seconds
    captured = 0
    try:
        while time.time() < deadline:
            chunk = ser.read(4096)
            if chunk:
                captured += len(chunk)
                sys.stdout.write(chunk.decode("utf-8", "replace"))
                sys.stdout.flush()
    except KeyboardInterrupt:
        pass
    finally:
        ser.close()

    print(f"\n--- captured {captured} bytes ---", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
