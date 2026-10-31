#!/usr/bin/env bash
# Every host contract/unit test in one command. This is the "run the tests"
# step of AGENTS.md §12 - each test compiles the *same* translation unit that
# ships in the firmware, with ESP-IDF replaced by the narrow stubs in
# scripts/host_stubs, so a pass here is evidence about shipped code and not
# about a copy of it.
#
#   bash scripts/run_host_tests.sh            # all tests
#   bash scripts/run_host_tests.sh radio pair # a subset, no .c suffix
#
# Adding a test: append one row below (name|include flags|sources|extra libs)
# matching the compile command in the test file's header comment. Keep those two
# in sync - a row that is missing a translation unit fails to link, which is how
# the radio row drifted after T02-P0 moved serialization into L1.

set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 1

CFLAGS="-std=c11 -Wall -Wextra -Werror -O2"

TESTS=(
    "beat|-I main|scripts/test_nest_beat.c main/nest_beat.c|-lm"
    "beat_synth|-I main|scripts/test_nest_beat_synth.c main/nest_beat_synth.c main/nest_beat.c|-lm"
    "beat_spectrum|-I main|scripts/test_nest_beat_spectrum.c main/nest_beat.c|-lm"
    "season|-I main|scripts/test_nest_season.c main/nest_season.c|-lm"
    "lunar|-I main|scripts/test_nest_lunar.c main/nest_lunar.c|"
    "protocol|-I main|scripts/test_nest_papillon_protocol.c main/nest_papillon_protocol.c|"
    "response|-I main|scripts/test_nest_response.c|"
    "effect_encode|-I main|scripts/test_nest_effect_encode.c main/nest_papillon_protocol.c|"
    "effect_weight|-I scripts/host_stubs -I main|scripts/test_nest_effect_weight.c main/nest_effect.c|"
    "radio|-I scripts/host_stubs -I main|scripts/test_nest_radio.c main/nest_radio.c main/nest_papillon_protocol.c|"
    "pair|-I main|scripts/test_nest_pair.c main/nest_pair.c|"
    "device_store|-I scripts/host_stubs -I main|scripts/test_nest_device_store.c main/nest_device_store.c|"
    "rhythm_layout|-I main|scripts/test_nest_rhythm_layout.c main/nest_rhythm_layout.c|-lm"
    "rhythm_flight|-I main|scripts/test_nest_rhythm_flight.c main/nest_rhythm_flight.c|-lm"
    "rhythm_phase|-I main|scripts/test_nest_rhythm_phase.c main/nest_rhythm_phase.c main/nest_rhythm_flight.c|-lm"
    "rhythm_orbit|-I main|scripts/test_nest_rhythm_orbit.c main/nest_rhythm_orbit.c main/nest_rhythm_layout.c main/nest_rhythm_flight.c|-lm"
    "gesture|-I scripts/host_stubs -I main|scripts/test_nest_gesture.c main/nest_gesture.c|"
    "page_state|-I main|scripts/test_nest_page_state.c|"
    "transition|-I main|scripts/test_nest_transition.c main/nest_page_manager.c main/nest_transition.c|"
    "saver|-I main|scripts/test_nest_saver.c main/nest_saver.c|"
    "coex|-I scripts/host_stubs -I main|scripts/test_nest_radio_coex.c main/nest_radio_coex.c|"
    "selftest|-I main|scripts/test_nest_selftest.c main/nest_selftest.c|"
    "motion|-I main|scripts/test_nest_motion.c main/nest_motion.c|"
    "ota|-I main|scripts/test_nest_ota.c|"
)

# Subset mode: keep rows whose name was asked for.
selected=()
if [ "$#" -gt 0 ]; then
    for row in "${TESTS[@]}"; do
        name="${row%%|*}"
        for want in "$@"; do
            if [ "$name" = "$want" ]; then
                selected+=("$row")
            fi
        done
    done
    if [ "${#selected[@]}" -eq 0 ]; then
        echo "no test matches: $*"
        exit 2
    fi
    TESTS=("${selected[@]}")
fi

# ---------------------------------------------------------------------------
# Layering assertions (AGENTS.md §4, automated)
#
# Run before the compile loop: a layering break should cost one grep, not twenty
# compiles. A/B/C are the three §4 greps; D guards a product ruling rather than
# a layering rule.
#
# Three things about how these are written, all deliberate:
#
#   1. Comment lines are stripped BEFORE the match is decided. Otherwise the four
#      dated comments that record WHY the SoftAP channel was deleted
#      (nest_radio_coex.h:30, nest_wifi_ui.c:87 and :394, nest_wifi_ui.h:31)
#      would keep D red forever. Those comments are the record of the ruling and
#      must survive - this gate is not to be "passed" by deleting them.
#
#   2. Only a line whose FIRST non-space content is a comment marker is stripped,
#      so a trailing "// ..." on a line of real code still counts. For an
#      anti-regression gate a false red is cheaper than a false green.
#
#      Which marker counts depends on the file kind, and getting this wrong makes
#      the gate useless rather than merely noisy: '#' is a comment marker in
#      sdkconfig.defaults, but in a .c file it is the PREPROCESSOR, so stripping
#      it would hide '#include "nest_wifi_prov_softap.h"' - the single most
#      likely way this channel comes back. Hence two filters, not one.
#
#   3. Never write these as a bare `grep` under `set -e`: grep exits 1 when it
#      finds nothing, and nothing found IS the clean case. Command substitution +
#      `|| true` + an explicit `exit 1` is what §4 asks for. This file runs under
#      `set -u` (not `set -e`), but the shape is kept identical to §4 so the
#      block can be copied back into AGENTS.md without changing meaning.
# ---------------------------------------------------------------------------

# Comment-line filters. Shaped like AGENTS.md §4's so the block can be copied
# back there without changing meaning.
NEST_STRIP_COMMENTS=':[0-9]+:[[:space:]]*(\*|/\*|//)'   # C sources
NEST_STRIP_HASH=':[0-9]+:[[:space:]]*#'                  # build / definition files

# A. L2 and above must not name a transport symbol (R1, lower half).
#    Scanned over the directory rather than §4's fixed file list: a fixed list
#    goes quietly green the day a new L2/L3 file appears, which is exactly the
#    drift §4 warns about. The three L0 transport owners are the documented
#    exception (AGENTS.md §3.2). protocomm / wifi_prov_mgr are deliberately NOT
#    in this pattern - they are D's job, which reports with the ruling attached.
nest_layer_files=()
for f in main/*.c; do
    case "$f" in
        */nest_ble_central.c|*/nest_espnow.c|*/nest_wifi_prov.c) continue ;;
    esac
    nest_layer_files+=("$f")
done
A=$(grep -nIE 'esp_now_send|ble_gatt|ble_gap_|nimble_port' "${nest_layer_files[@]}" \
    | grep -vE "$NEST_STRIP_COMMENTS" || true)

# B. Transport / HAL must not touch LVGL (R2). nest_lcd.c is the LVGL display
#    port's host - a permanent exception - so it is not in the list.
B=$(grep -lE '\blv_[a-z_]+\(' \
      main/nest_ble_central.c main/nest_espnow.c main/nest_wifi_prov.c \
      main/nest_i2c.c main/nest_audio.c main/nest_sd.c main/nest_rtc.c \
      main/nest_touch.c main/nest_mic.c main/nest_imu_qmi8658.c \
      main/nest_imu_probe.c main/nest_mic_probe.c 2>/dev/null || true)

# C. The world layer must not name any transport (R1 proper).
C=$(grep -nIE 'nest_radio_|nest_espnow_|nest_ble_central|esp_now_send|ble_gatt' \
      main/nest_ui.c main/nest_music.c main/nest_world_nature.c main/nest_world_rhythm.c \
    | grep -vE "$NEST_STRIP_COMMENTS" || true)

# D. The SoftAP / wifi_prov_mgr provisioning channel is gone for good (ruling
#    2026-10-16, T18 item 83). Only the BLE mini program remains, so a residual
#    symbol is a regression and not a leftover to be tidied: there is no fallback
#    channel to restore and nothing here is meant to be re-enabled.
#    Scope is main/ (which covers main/CMakeLists.txt), scripts/, sdkconfig.
#    defaults plus dependencies.lock - the last one is where
#    espressif/network_provisioning used to be pinned, so a re-add there is the
#    same regression one file earlier. Drop that argument if you disagree.
NEST_SOFTAP_PATTERNS='nest_wifi_prov_softap|nest_wifi_prov_portal|wifi_prov_mgr|network_provisioning|protocomm'
# Case-INsensitive on purpose. The line actually deleted from sdkconfig.defaults
# was CONFIG_ESP_PROTOCOMM_SUPPORT_SECURITY_VERSION_0=y - upper case - so a
# case-sensitive 'protocomm' would sail straight past the exact regression this
# gate exists to catch. Both this and the '#' issue below were found by running
# the gate against planted regressions, not by reading it.
#
# The patterns have to be spelled out in this file, so this file matches itself.
# Skipping it by basename rather than by invocation path keeps the skip correct
# whether the script is called as `scripts/x.sh` or by absolute path.
NEST_SELF="$(basename "${BASH_SOURCE[0]}")"
# C sources: C comment markers only. Third-party lcd_driver/ is excluded - it is
# vendored and "do not modify unless necessary", so a hit there is noise.
D_SRC=$(find main scripts -type f \( -name '*.c' -o -name '*.h' \) \
            ! -path '*/lcd_driver/*' -print \
        | xargs grep -HinIE "$NEST_SOFTAP_PATTERNS" 2>/dev/null \
        | grep -v "${NEST_SELF}:" \
        | grep -vE "$NEST_STRIP_COMMENTS" || true)
# Build / definition files: '#' is the comment marker, and an ACTIVE setting
# (CONFIG_ESP_PROTOCOMM_...=y) has no leading '#', so it still trips.
D_CFG=$(grep -HinIE "$NEST_SOFTAP_PATTERNS" \
          main/CMakeLists.txt main/Kconfig.projbuild main/idf_component.yml \
          sdkconfig.defaults dependencies.lock 2>/dev/null \
        | grep -vE "$NEST_STRIP_HASH" || true)
D="$D_SRC$D_CFG"

if [ -z "$A" ] && [ -z "$B" ] && [ -z "$C" ] && [ -z "$D" ]; then
    echo "LAYER CHECK OK (R1/R2 clean, SoftAP removal intact)"
else
    echo "LAYER CHECK FAILED - fix before committing:"
    if [ -n "$A" ]; then
        printf 'R1 - L2 or above names a transport symbol:\n%s\n' "$A"
    fi
    if [ -n "$B" ]; then
        printf 'R2 - transport/HAL touches LVGL:\n%s\n' "$B"
    fi
    if [ -n "$C" ]; then
        printf 'R1 - world layer names a transport:\n%s\n' "$C"
    fi
    if [ -n "$D" ]; then
        printf '%s\n%s\n' \
            "SoftAP 配网通道已被永久删除（2026-10-16 定案，T18 第 83 条），检测到残留符号，疑似回退。配网只剩微信小程序 BLE 一条通道，没有兜底。" \
            "$D"
    fi
    exit 1
fi

passed=0
failed=0
for row in "${TESTS[@]}"; do
    IFS='|' read -r name inc srcs libs <<<"$row"
    printf '%-16s ' "$name"
    # shellcheck disable=SC2086 # deliberate word splitting of -I flags and sources
    if ! cc $CFLAGS $inc $srcs -o "/tmp/ht_${name}" $libs 2>"/tmp/ht_${name}.err"; then
        echo "BUILD FAIL"
        tail -n 8 "/tmp/ht_${name}.err"
        failed=$((failed + 1))
        continue
    fi
    if out="$(/tmp/ht_"${name}" 2>&1)"; then
        echo "PASS  $(printf '%s' "$out" | tail -n 2 | tr '\n' ' ')"
        passed=$((passed + 1))
    else
        echo "FAIL  $(printf '%s' "$out" | tail -n 2 | tr '\n' ' ')"
        failed=$((failed + 1))
    fi
done

echo "-----------------------------------------"
printf 'suites passed: %d   failed: %d\n' "$passed" "$failed"
[ "$failed" -eq 0 ]
