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
    "season|-I main|scripts/test_nest_season.c main/nest_season.c|-lm"
    "lunar|-I main|scripts/test_nest_lunar.c main/nest_lunar.c|"
    "protocol|-I main|scripts/test_nest_papillon_protocol.c main/nest_papillon_protocol.c|"
    "effect_encode|-I main|scripts/test_nest_effect_encode.c main/nest_papillon_protocol.c|"
    "effect_weight|-I scripts/host_stubs -I main|scripts/test_nest_effect_weight.c main/nest_effect.c|"
    "radio|-I scripts/host_stubs -I main|scripts/test_nest_radio.c main/nest_radio.c main/nest_papillon_protocol.c|"
    "pair|-I main|scripts/test_nest_pair.c main/nest_pair.c|"
    "rhythm_layout|-I main|scripts/test_nest_rhythm_layout.c main/nest_rhythm_layout.c|-lm"
    "rhythm_flight|-I main|scripts/test_nest_rhythm_flight.c main/nest_rhythm_flight.c|-lm"
    "rhythm_phase|-I main|scripts/test_nest_rhythm_phase.c main/nest_rhythm_phase.c main/nest_rhythm_flight.c|-lm"
    "rhythm_orbit|-I main|scripts/test_nest_rhythm_orbit.c main/nest_rhythm_orbit.c main/nest_rhythm_layout.c main/nest_rhythm_flight.c|-lm"
    "gesture|-I scripts/host_stubs -I main|scripts/test_nest_gesture.c main/nest_gesture.c|"
    "transition|-I main|scripts/test_nest_transition.c main/nest_page_manager.c main/nest_transition.c|"
    "saver|-I main|scripts/test_nest_saver.c main/nest_saver.c|"
    "coex|-I scripts/host_stubs -I main|scripts/test_nest_radio_coex.c main/nest_radio_coex.c|"
    "selftest|-I main|scripts/test_nest_selftest.c main/nest_selftest.c|"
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
