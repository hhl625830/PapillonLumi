#!/usr/bin/env bash
set -euo pipefail

# Flash papillon_nest over USB-serial-JTAG.
#
# Same bootstrap as build_v6_0_2.sh: the repo-root _idf_env.sh pins
# IDF_PYTHON_ENV_PATH to the venv that actually exists and drops the IDE's
# PYTHONPATH shim. Do NOT hand-write `source export.sh` - see the header of
# scripts/_idf_env.sh for why that fails here.
#
# Usage:
#   bash scripts/flash_v6_0_2.sh                 # auto-pick the first usbmodem
#   PORT=/dev/cu.usbmodemXXXX bash scripts/flash_v6_0_2.sh
#
# Optional env:
#   BAUD=460800        flash download speed
#   ERASE=1            run `esptool erase_flash` first (full chip wipe)

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export CCACHE_DIR="${PROJECT_DIR}/.ccache"

source "${PROJECT_DIR}/../scripts/_idf_env.sh"

cd "${PROJECT_DIR}"

if [[ -z "${PORT:-}" ]]; then
    # Prefer a native USB-serial-JTAG CDC port; fall back to any usbmodem.
    PORT="$(ls /dev/cu.usbmodem* 2>/dev/null | head -1 || true)"
    if [[ -z "${PORT}" ]]; then
        echo "no /dev/cu.usbmodem* found - plug the board in and check 'ls /dev/cu.*'" >&2
        exit 1
    fi
fi
if [[ ! -e "${PORT}" ]]; then
    echo "PORT ${PORT} does not exist - 'ls /dev/cu.*' to list what is plugged in" >&2
    exit 1
fi

BAUD="${BAUD:-460800}"

echo "PORT=${PORT}  BAUD=${BAUD}"

if [[ "${ERASE:-0}" == "1" ]]; then
    echo "=== erasing flash (this takes a moment) ==="
    python -m esptool --chip esp32s3 --port "${PORT}" erase_flash
fi

idf.py -p "${PORT}" -b "${BAUD}" flash

echo
echo "=== flashed. monitor:  bash scripts/monitor_v6_0_2.sh ${PORT}  (Ctrl-] to quit) ==="
