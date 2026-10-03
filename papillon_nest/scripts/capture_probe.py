#!/usr/bin/env python3
"""Capture the STEP 05 T01 probe output from a PAPILLON nest board.

Why this exists instead of `idf.py monitor`: the T01 verdict is printed once, in
the first ~12 s after boot, and everything needed to judge it is already in the
log. A monitor is the wrong tool for a bounded capture - it wants a TTY, it
re-decodes panics, and its option set moves between IDF releases (`--no-keys`
does not exist in v6.0.2). This script does one thing: reset the board, read the
serial port for N seconds, print what came out, and highlight the VERDICT line.

Usage (from the project root, with the IDF env sourced):
    python3 scripts/capture_probe.py
    python3 scripts/capture_probe.py --port /dev/cu.usbmodem1234 --seconds 30
    python3 scripts/capture_probe.py --no-reset      # board already booted

Pulsing RTS/DTR puts the ESP32-S3 into its download stub and then lets it boot,
which is the same reset esptool performs at the end of a flash.
"""

import argparse
import os
import sys
import time

try:
    import serial
except ImportError:
    sys.exit("pyserial is missing. Run this through scripts/_idf_env.sh:\n"
             "  PROJECT_DIR=$PWD source ../scripts/_idf_env.sh && python3 scripts/capture_probe.py")


def default_port() -> str | None:
    import glob
    ports = sorted(glob.glob("/dev/cu.usbmodem*"))
    return ports[0] if ports else None


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default=None)
    ap.add_argument("--seconds", type=float, default=30.0)
    ap.add_argument("--baud", type=int, default=115200,
                    help="monitor baud; ignored on native USB CDC but harmless")
    ap.add_argument("--no-reset", action="store_true",
                    help="do not pulse RTS/DTR - use when the board already booted "
                         "and you only want whatever it prints from now on")
    ap.add_argument("--grep", default=None,
                    help="only print lines containing this substring (e.g. mic_probe)")
    args = ap.parse_args()

    port = args.port or default_port()
    if not port or not os.path.exists(port):
        sys.exit(f"no serial port found (looked for /dev/cu.usbmodem*); "
                 f"check 'ls /dev/cu.*' and pass --port")

    print(f"# port={port}  capture={args.seconds}s  reset={'no' if args.no_reset else 'yes'}",
          file=sys.stderr)

    ser = serial.Serial(port, args.baud, timeout=0.2)

    if not args.no_reset:
        # Same sequence esptool uses for a hard reset: DTR low -> RTS high ->
        # both low. Leaves the chip running from flash, not the stub.
        ser.dtr = False
        ser.rts = True
        time.sleep(0.15)
        ser.rts = False
        ser.dtr = True
        time.sleep(0.05)
        ser.dtr = False

    deadline = time.monotonic() + args.seconds
    buf = bytearray()
    while time.monotonic() < deadline:
        try:
            chunk = ser.read(4096)
        except serial.SerialException as exc:
            print(f"# serial error: {exc}", file=sys.stderr)
            break
        if chunk:
            buf += chunk
            if not args.grep:
                sys.stdout.write(chunk.decode("utf-8", "replace"))
                sys.stdout.flush()
        else:
            # Drain whatever the OS buffer still holds.
            waiting = ser.in_waiting
            if waiting:
                continue

    ser.close()

    if args.grep:
        for line in buf.decode("utf-8", "replace").splitlines():
            if args.grep in line:
                print(line)

    text = buf.decode("utf-8", "replace")
    verdicts = [l for l in text.splitlines() if "VERDICT" in l]
    print("\n" + "=" * 72, file=sys.stderr)
    if verdicts:
        print(f"# {len(verdicts)} VERDICT line(s) captured:", file=sys.stderr)
        for v in verdicts:
            print(f"#   {v.strip()}", file=sys.stderr)
    else:
        print("# NO VERDICT LINE - the probe did not finish. Either the capture window\n"
              "#   was too short, or it stopped early. Re-run with --seconds 45.", file=sys.stderr)
        if "rst:0x" in text or "Boot panic" in text:
            print("#   (the log mentions a reset/panic - look above for the cause)",
                  file=sys.stderr)
    print("=" * 72, file=sys.stderr)
    return 0 if verdicts else 1


if __name__ == "__main__":
    sys.exit(main())
