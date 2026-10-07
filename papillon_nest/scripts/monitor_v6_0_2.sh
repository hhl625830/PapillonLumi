#!/usr/bin/env bash
set -euo pipefail

# Attach the serial monitor to the board.
#
# The STEP 05 T01 probe prints its whole verdict in the first ~12 s after boot
# (I2C scan ~1 s + MIC_SD sweep 1.2 s + RX 5 blocks 0.2 s + a 10 s beat window),
# so run this right after a flash, or after pressing RST if the boot log already
# scrolled past. The one line that matters is the last VERDICT: line.
#
# Usage:
#   bash scripts/monitor_v6_0_2.sh                  # auto-pick, 15 s, then exit
#   SECONDS=60 bash scripts/monitor_v6_0_2.sh       # longer capture
#   bash scripts/monitor_v6_0_2.sh /dev/cu.usbmodem1234
#
# Ctrl-] quits an interactive idf.py monitor; this wrapper is non-interactive on
# purpose so it can be driven from a script.

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export CCACHE_DIR="${PROJECT_DIR}/.ccache"

source "${PROJECT_DIR}/../scripts/_idf_env.sh"

cd "${PROJECT_DIR}"

if [[ -n "${1:-}" ]]; then
    PORT="$1"
else
    PORT="$(ls /dev/cu.usbmodem* 2>/dev/null | head -1 || true)"
    if [[ -z "${PORT}" ]]; then
        echo "no /dev/cu.usbmodem* found - 'ls /dev/cu.*'" >&2
        exit 1
    fi
fi
if [[ ! -e "${PORT}" ]]; then
    echo "PORT ${PORT} does not exist" >&2
    exit 1
fi

CAPTURE_SECONDS="${SECONDS:-15}"
echo "PORT=${PORT}  capturing ${CAPTURE_SECONDS}s (press RST on the board now if it already booted)"

# --no-reset so attaching does not itself reboot the target; we want the real
# boot sequence, not a monitor-induced one.
#
# macOS has no coreutils `timeout`, and esp_idf_monitor only exits on Ctrl-] or a
# closed port, so the capture window is enforced by us: background it, sleep, kill.
LOG="${TMPDIR:-/tmp}/nest_monitor_$$.log"
# --no-keys is gone in IDF 6.0.2 (esp_idf_monitor dropped it); passing it makes
# the monitor exit immediately with "No such option". Capture is bounded by the
# sleep/kill pair below, which is what actually makes this non-interactive.
python -m esp_idf_monitor --port "${PORT}" --no-reset >"${LOG}" 2>&1 &
MON_PID=$!
sleep "${CAPTURE_SECONDS}"
kill "${MON_PID}" 2>/dev/null || true
wait "${MON_PID}" 2>/dev/null || true

cat "${LOG}"
rm -f "${LOG}"
