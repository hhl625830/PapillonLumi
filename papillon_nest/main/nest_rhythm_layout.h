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
 * Shape: the COSMOS planets gave the skeleton - even angular sectors on a
 * rising radius (§5.4 pairs butterfly NN with planet NN, so the two worlds
 * should share a spatial grammar). The planet radii were NOT reusable as-is:
 * they start at 54 px around a small sun, while RHYTHM has a 120 px centre
 * butterfly, so slots 01-03 would have perched on top of it. Each slot also
 * takes a permanent angular and radial offset, because an evenly spaced ring
 * reads as a dial and a dial reads as a gauge.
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
