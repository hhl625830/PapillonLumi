#pragma once

/* L1 ALGORITHM: where the nine white butterflies are (manual §8.5.2 row ②,
 * revised 2026-10-05 to add row ⑧ slow drift).
 *
 * This module is the single source for roost geometry. Until 2026-10-05 there
 * were two: the table here and a second copy inside nest_world_rhythm.c. Only
 * the second ever reached the glass, so these coordinates were verified by a
 * host test on every build and drawn by nobody. A rule about geometry that
 * lives in two files is a rule that gets honoured in one of them.
 *
 * Shape: the COSMOS planets gave the skeleton - uneven angular sectors - and the
 * roosts sit on THREE discrete concentric rings (radii 110 / 122 / 132 px,
 * P3 2026-10-15) instead of a single scattered band, so the "planetary orbit"
 * metaphor reads. A single even ring would read as a dial and a dial as a gauge;
 * the COSMOS angles stay uneven and each ring carries three butterflies at
 * organic angles, so the result reads as orbits. The 120 px centre butterfly
 * caps the radial budget (see MIN_CENTRE / SAFE_RADIUS below), which is why the
 * three bands are only ~12 px apart and the roost art cannot grow without first
 * shrinking the centre butterfly.
 *
 * Motion (row ⑧): each butterfly drifts around its own roost on two sines with
 * a period of its own, so the group never moves as one. Amplitudes stay small
 * (~30 px of travel) for two reasons - §5.9 is explicit that nine things moving
 * together turn a page into a screensaver, and row ⑦ makes position carry
 * identity, so a butterfly you cannot find again has lost its number.
 *
 * The invariants below hold across the WHOLE drift envelope, not at rest:
 *   no two butterflies closer than MIN_SPACING_PX
 *   no butterfly reaches past SAFE_RADIUS_PX, measured to its far corner
 *   no butterfly crowds the centre butterfly (MIN_CENTRE_PX)
 * nest_rhythm_layout_selfcheck() sweeps time to prove it, and the host test
 * sweeps harder. Checking only the rest positions is how the previous static
 * table passed review while sitting one amplitude change away from overlapping.
 *
 * Pure computation only: no LVGL or ESP-IDF dependencies.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NEST_RHYTHM_LAYOUT_SLOT_COUNT         9U
#define NEST_RHYTHM_LAYOUT_SCREEN_SIZE_PX     360
#define NEST_RHYTHM_LAYOUT_CENTER_X_PX        180
#define NEST_RHYTHM_LAYOUT_CENTER_Y_PX        180
#define NEST_RHYTHM_LAYOUT_SAFE_RADIUS_PX     168
#define NEST_RHYTHM_LAYOUT_BUTTERFLY_SIZE_PX  32
#define NEST_RHYTHM_LAYOUT_MIN_SPACING_PX     32

/* The centre butterfly is 120 px across, so the inner 60 px belong to it, and
 * half a white butterfly is another 16 px. What is left is the gap that keeps a
 * roosting butterfly from looking like it is sitting on the centre one's wing.
 * Nothing else in the tree defined this distance, which is why it lives here. */
#define NEST_RHYTHM_LAYOUT_MIN_CENTRE_PX      95

/* Row ⑧ drift amplitude: per slot, in degrees and in pixels. */
#define NEST_RHYTHM_LAYOUT_DRIFT_ANGLE_DEG    6.0f
#define NEST_RHYTHM_LAYOUT_DRIFT_RADIUS_PX    8.0f

typedef struct {
    int16_t x;
    int16_t y;
} nest_rhythm_point_t;

/* --------------------------------------------------------------------------
 * V3.1 living-orbit input (T29 §5.4, values from T30 §4.5)
 *
 * The roost geometry above is frozen by the manual (§8.5.2 ②⑧) and its
 * envelope is enforced by 47,233 host assertions. V3.1 adds a slow, long-term
 * term on top of it - the "living constellation" - and the only way to add one
 * without touching those assertions is to stay inside the envelope the frozen
 * amplitudes already occupy.
 *
 * T30 §4.5 scanned the parameter space against the real base table and found
 * the binding constraints are NOT the 32 px minimum spacing everyone watches:
 *
 *     centre distance  >= 95 px     current 99.6   margin  4.6   <- tightest
 *     far corner       <= 168 px    current 161.2  margin  6.8
 *     min spacing      >= 32 px     current 42.0   margin 10.0   <- loosest
 *
 * and that the radial budget is what buys room:
 *
 *     Rtot_max = min(base_r_min - 95, 145.37 - base_r_max) = 13.25 px
 *
 * with 8 px already spent by the frozen row-⑧ radial drift. Hence the split
 * below, which spends the remaining 3 px on the long-term term and NOTHING on
 * anything else:
 *
 *     short radial   +-8 px    (frozen, untouched)
 *     long radial    +-3 px    (new; per-slot phase offset, period T_DAY)
 *     angular        +-6 deg   (frozen, untouched)
 *
 * The angular amplitude is deliberately NOT increased. T30 §4.5 finding 1 is
 * the reason: raising it from 6 deg to 9 deg collapses the minimum spacing
 * from 42.0 px to 28.1 px, i.e. straight through the 32 px floor. Angle is the
 * only switch that protects spacing, so it stays where the manual put it.
 *
 * Day/night is therefore expressed as a PER-SLOT PHASE OFFSET of the existing
 * angular excursion (T29 §5.4 ①) plus the +-3 px radial term - never as a
 * common radial scale. A common scale is what §5.9 calls "nine things moving
 * together", and T31 decision 5 rules it out explicitly.
 * ------------------------------------------------------------------------ */

/* Per-slot phase offset across one day: slot i lags slot 0 by i/9 of a day.
 * With nine slots that is ~2.7 h of stagger, so at any moment the nine radial
 * terms point in different directions and the group never expands as one. */
#define NEST_RHYTHM_LAYOUT_DAY_PERIOD_MS       86400000u /* 24 h */
#define NEST_RHYTHM_LAYOUT_LONG_RADIUS_PX      3.0f

typedef struct {
    /* 0..1000: Form A (cluster) -> B (orbit) -> C (expansion). Expressed as a
     * PHASE bias on each slot's angular excursion plus breath amplitude, never
     * as an amplitude or radius change - see the envelope note above. */
    uint16_t form_permille;
    /* 0..999 position within the day; 0xFFFF = unavailable (no RTC / no time),
     * which disables the long-term term entirely. */
    uint16_t day_phase_permille;
    /* 0..255 from nest_season_state_t.spread; 128 = neutral. Scales the
     * long-term radial term (winter pulls in, summer pushes out). */
    uint8_t  season_spread;
    /* 1..9. How many butterflies are present; below nine the roosts are
     * thinned by angle (T29 §5.5), not filled in slot order. */
    uint8_t  butterfly_count;
} nest_rhythm_layout_orbit_t;

/* The default orbit input: for every slot and every t this reproduces
 * nest_rhythm_layout_at() bit for bit, which is what keeps the 47,233 existing
 * assertions meaningful after this change. */
void nest_rhythm_layout_default_orbit(nest_rhythm_layout_orbit_t *out);

/* Which slots carry a butterfly when fewer than nine are present (T29 §5.5).
 * Filling slots in order packs three butterflies into one 73 deg sector;
 * thinning by angle spreads them around the ring instead. Returns the 0-based
 * base slot for the k-th of `count` butterflies, or 0xFF out of range. */
uint8_t nest_rhythm_layout_thinned_slot(uint8_t count, uint8_t k);

/* The extended placement. NULL `in` means "use the default orbit", i.e. the
 * frozen behaviour. */
bool nest_rhythm_layout_at_ext(uint8_t slot, uint32_t time_ms,
                               const nest_rhythm_layout_orbit_t *in,
                               nest_rhythm_point_t *out);

/* Where `slot` (0-based) sits once `time_ms` of drift has passed.
 *
 * time_ms is elapsed, not wall clock, and callers may hand it any value: the
 * phase is folded into fractional cycles before it reaches sinf(). Feeding
 * sinf() a large argument is the classic way to ship a layout that is correct
 * for the first hour and quietly wrong by the evening - a float cannot resolve
 * 2*PI*300000 rad well enough to know where in the cycle it even is.
 *
 * Returns false for a bad slot or a NULL out; *out is untouched on failure. */
bool nest_rhythm_layout_at(uint8_t slot, uint32_t time_ms, nest_rhythm_point_t *out);

/* The sweep described above. Called once at boot from app_main. */
bool nest_rhythm_layout_selfcheck(void);

#ifdef __cplusplus
}
#endif
