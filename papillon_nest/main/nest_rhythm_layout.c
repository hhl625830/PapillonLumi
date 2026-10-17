#include "nest_rhythm_layout.h"

#include <math.h>

/* Row ② base geometry, one entry per roost.
 *
 * P3 (2026-10-15): the nine roosts now sit on THREE discrete concentric rings
 * (radii 110 / 122 / 132 px) instead of nine near-equal scattered radii
 * (108.25-130 px before). The old spread read as one fuzzy ring; snapping to
 * three bands makes the "planetary orbit" metaphor legible - each ring carries
 * three butterflies at organic COSMOS angles, so it reads as orbits, not a dial.
 *
 * Radial budget is tight. The 120 px centre butterfly forces MIN_CENTRE 95 px
 * and the 32 px roost size forces SAFE_RADIUS 168 px (see header), leaving only
 * ~106-134 px of usable radius. 110/122/132 is the widest clean 3-band split
 * that still clears every envelope assertion: spacing 43 px, worst-case group
 * coherence 0.45 (§5.9 < 0.5), centre 101 px, far corner 163 px. The naive
 * "80-150 px" span from the original P3 note is physically impossible here -
 * 80 px would bury the roost in the centre butterfly, 150 px would leave the
 * screen. Do not widen the bands without first shrinking the centre/roost art.
 *
 * angle_deg still follows the COSMOS planets - uneven 40 deg sectors - so the
 * ring never reads as a gauge. The two drift periods per slot are unchanged
 * from P2 (jittered 9-19.5 s; see the note below).
 *
 * §5.9 forbids the nine drifting in step (worst-case group coherence < 0.5). The
 * periods are deliberately NON-arithmetic: an even 10-19 s spread scored 0.65 -
 * the short periods let the nine velocity directions align too often - so the
 * values were searched to keep coherence at 0.356 (P2) / 0.45 (P3, the discrete
 * radii bend velocity directions a little) with the swing still perceptible
 * (peak ~4-8 px/s). Do not "tidy" them into a regular ladder. */
static const struct {
    float angle_deg;
    float radius_px;
    uint32_t period_angle_ms;
    uint32_t period_radius_ms;
    float phase_angle;
    float phase_radius;
} s_slots[NEST_RHYTHM_LAYOUT_SLOT_COUNT] = {
    {  -93.0f, 110.000f, 19378U, 11783U, 0.0f, 0.0f },  /* 01  ring 0 (110) */
    {  -56.0f, 122.000f, 17810U, 12694U, 0.9f, 1.7f },  /* 02  ring 1 (122) */
    {  -20.0f, 132.000f, 13621U, 12730U, 1.8f, 3.4f },  /* 03  ring 2 (132) */
    {   19.0f, 110.000f, 16908U, 13891U, 2.7f, 5.1f },  /* 04  ring 0 (110) */
    {   73.0f, 122.000f, 15269U, 12425U, 3.6f, 6.8f },  /* 05  ring 1 (122) */
    {  120.0f, 132.000f, 14339U, 12104U, 4.5f, 8.5f },  /* 06  ring 2 (132) */
    {  161.0f, 110.000f, 11294U,  9016U, 5.4f, 10.2f }, /* 07  ring 0 (110) */
    {  196.0f, 122.000f, 10464U, 19532U, 6.3f, 11.9f }, /* 08  ring 1 (122) */
    {  228.0f, 132.000f, 15592U, 17126U, 7.2f, 13.6f }, /* 09  ring 2 (132) */
};

#define LAYOUT_PI 3.14159265f

/* One sine leg: same phase today as after a week, which is harder than it
 * sounds.
 *
 * The naive sinf(2*PI * time_ms / period_ms) loses its argument long before the
 * period ever repeats: after a few hours the cycles term is large enough that a
 * float cannot separate two nearby phases, and the drift degrades into a slow
 * wander nobody specified. Taking an INTEGER remainder first keeps cycles inside
 * [0,1) however long RHYTHM has been open - and RHYTHM is the one world that
 * never sleeps (S1), so "how long" has no upper bound. */
static float drift_sine(uint32_t time_ms, uint32_t period_ms, float phase)
{
    const uint32_t remainder = time_ms % period_ms;
    const float cycles = (float)remainder / (float)period_ms;
    return sinf(2.0f * LAYOUT_PI * cycles + phase);
}

/* --------------------------------------------------------------------------
 * V3.1 living orbit
 * ------------------------------------------------------------------------ */

void nest_rhythm_layout_default_orbit(nest_rhythm_layout_orbit_t *out)
{
    if (out == NULL) {
        return;
    }
    /* 500 = Form B (neutral). 0xFFFF day phase and neutral spread both reduce
     * their terms to zero, so every slot lands exactly where the frozen table
     * puts it. */
    out->form_permille = 500u;
    out->day_phase_permille = 0xFFFFu;
    out->season_spread = 128u;
    out->butterfly_count = NEST_RHYTHM_LAYOUT_SLOT_COUNT;
}

uint8_t nest_rhythm_layout_thinned_slot(uint8_t count, uint8_t k)
{
    if (count == 0u || count > NEST_RHYTHM_LAYOUT_SLOT_COUNT) {
        return 0xFFu;
    }
    if (k >= count) {
        return 0xFFu;
    }
    /* Even angular thinning: the k-th of `count` butterflies takes the slot at
     * k * 9 / count. Three butterflies therefore land on slots 0, 3, 6
     * (-93 / 19 / 161 deg) instead of 0, 1, 2 (-93 / -56 / -20 deg), which is
     * the 73 deg wedge T29 §5.5 calls out. Nine butterflies land on every
     * slot, so the count==9 case is unchanged. */
    return (uint8_t)(((uint16_t)k * (uint16_t)NEST_RHYTHM_LAYOUT_SLOT_COUNT) /
                     (uint16_t)count);
}

/* Long-term sine for slot `slot`. Two properties matter:
 *   - the argument is built from an INTEGER remainder first (same discipline
 *     as drift_sine), so it survives a week of uptime;
 *   - each slot carries its own -i/9 phase, so the nine long-term terms are
 *     never in step. Without the stagger a seasonal expansion is nine
 *     butterflies moving outward together, which is §5.9's screensaver. */
static float long_sine(uint8_t slot, uint32_t time_ms, uint16_t day_phase_permille)
{
    const uint32_t offset_ms =
        (uint32_t)(((uint64_t)NEST_RHYTHM_LAYOUT_DAY_PERIOD_MS *
                    (uint64_t)slot) /
                   (uint64_t)NEST_RHYTHM_LAYOUT_SLOT_COUNT);
    const uint64_t shifted =
        ((uint64_t)time_ms + (uint64_t)offset_ms) %
        (uint64_t)NEST_RHYTHM_LAYOUT_DAY_PERIOD_MS;
    const float cycles = (float)shifted / (float)NEST_RHYTHM_LAYOUT_DAY_PERIOD_MS;
    const float day_phase =
        (day_phase_permille == 0xFFFFu)
            ? 0.0f
            : (2.0f * LAYOUT_PI * (float)day_phase_permille / 1000.0f);
    return sinf(2.0f * LAYOUT_PI * cycles + day_phase);
}

bool nest_rhythm_layout_at_ext(uint8_t slot, uint32_t time_ms,
                               const nest_rhythm_layout_orbit_t *in,
                               nest_rhythm_point_t *out)
{
    if (out == NULL || slot >= NEST_RHYTHM_LAYOUT_SLOT_COUNT) {
        return false;
    }

    nest_rhythm_layout_orbit_t orbit;
    if (in == NULL) {
        nest_rhythm_layout_default_orbit(&orbit);
    } else {
        orbit = *in;
        /* Clamp rather than trust: this runs every frame from L3 with values
         * derived from RTC and season tables, and an out-of-range form or
         * spread would otherwise move a butterfly outside the envelope the
         * selfcheck proved. */
        if (orbit.form_permille > 1000u) {
            orbit.form_permille = 1000u;
        }
        if (orbit.day_phase_permille != 0xFFFFu &&
            orbit.day_phase_permille > 999u) {
            orbit.day_phase_permille = 999u;
        }
        if (orbit.butterfly_count == 0u ||
            orbit.butterfly_count > NEST_RHYTHM_LAYOUT_SLOT_COUNT) {
            orbit.butterfly_count = NEST_RHYTHM_LAYOUT_SLOT_COUNT;
        }
    }

    /* Form A/B/C: a PHASE bias, not an amplitude. Full alignment would put all
     * nine at their angular extreme together, so the bias is capped at 0.6 rad
     * - enough to read as gathering or spreading, short of lockstep. */
    const float form_bias =
        ((float)orbit.form_permille - 500.0f) / 500.0f * 0.6f;

    /* Day/night and season: per-slot phase-staggered radial term only. */
    float long_term = 0.0f;
    if (orbit.day_phase_permille != 0xFFFFu) {
        const float season_factor =
            ((float)orbit.season_spread - 128.0f) / 127.0f; /* -1 .. +1 */
        long_term = NEST_RHYTHM_LAYOUT_LONG_RADIUS_PX * season_factor *
                    long_sine(slot, time_ms, orbit.day_phase_permille);
    }

    const float angle_deg =
        s_slots[slot].angle_deg +
        NEST_RHYTHM_LAYOUT_DRIFT_ANGLE_DEG *
            drift_sine(time_ms, s_slots[slot].period_angle_ms,
                       s_slots[slot].phase_angle + form_bias);
    const float radius_px =
        s_slots[slot].radius_px +
        NEST_RHYTHM_LAYOUT_DRIFT_RADIUS_PX *
            drift_sine(time_ms, s_slots[slot].period_radius_ms,
                       s_slots[slot].phase_radius) +
        long_term;

    const float radians = angle_deg * LAYOUT_PI / 180.0f;
    /* lroundf before the int16_t cast: the caller sets LVGL positions in whole
     * pixels, and rounding here rather than letting a truncating cast do it
     * keeps a slot from sticking to its starting pixel while neighbours move. */
    out->x = (int16_t)lroundf((float)NEST_RHYTHM_LAYOUT_CENTER_X_PX +
                              cosf(radians) * radius_px);
    out->y = (int16_t)lroundf((float)NEST_RHYTHM_LAYOUT_CENTER_Y_PX +
                              sinf(radians) * radius_px);
    return true;
}

bool nest_rhythm_layout_at(uint8_t slot, uint32_t time_ms, nest_rhythm_point_t *out)
{
    /* The frozen path. It is a degenerate call to the extended one rather than
     * a second copy of the geometry: two copies of one geometry rule is how the
     * previous table ended up verified by a host test and drawn by nobody.
     * Every existing caller and all 47,233 host assertions keep their exact
     * numbers because the default orbit contributes nothing. */
    return nest_rhythm_layout_at_ext(slot, time_ms, NULL, out);
}

static float point_distance(const nest_rhythm_point_t *a, const nest_rhythm_point_t *b)
{
    const float dx = (float)a->x - (float)b->x;
    const float dy = (float)a->y - (float)b->y;
    return sqrtf(dx * dx + dy * dy);
}

/* The selfcheck sweeps TIME, not just the rest positions. That distinction is
 * the reason this function exists: the static table it replaced was verified at
 * rest, and was therefore one amplitude change away from two butterflies landing
 * on each other's heads with nothing in the build noticing.
 *
 * 1500 s covers every slot's period many times over, and since the nine periods
 * share no divisor their relative phases walk through most combinations on the
 * way through. It is a regression net, not a proof - the host test sweeps harder
 * than this, which is why the boot cost is kept to about 2000 samples. */
#define SELFCHECK_STEP_MS 750U
#define SELFCHECK_SPAN_MS 1500000U

/* The worst-case orbit inputs. The long-term radial term is +-3 px and it is
 * the only V3.1 term that changes the envelope at all, so these two corners
 * (fully expanded summer, fully gathered winter) are the whole added risk.
 * Form is deliberately included: it is a phase bias and cannot move the
 * envelope, and sweeping it here is what keeps that claim honest. */
static const nest_rhythm_layout_orbit_t s_selfcheck_orbits[] = {
    { .form_permille = 1000u, .day_phase_permille = 0u,
      .season_spread = 255u, .butterfly_count = 9u },
    { .form_permille = 0u, .day_phase_permille = 500u,
      .season_spread = 0u, .butterfly_count = 9u },
};
#define SELFCHECK_ORBIT_COUNT \
    (sizeof(s_selfcheck_orbits) / sizeof(s_selfcheck_orbits[0]))

static bool sweep_one_orbit(const nest_rhythm_layout_orbit_t *orbit,
                            float half_diagonal)
{
    for (uint32_t t = 0; t <= SELFCHECK_SPAN_MS; t += SELFCHECK_STEP_MS) {
        nest_rhythm_point_t points[NEST_RHYTHM_LAYOUT_SLOT_COUNT];

        for (uint8_t slot = 0; slot < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++slot) {
            if (!nest_rhythm_layout_at_ext(slot, t, orbit, &points[slot])) {
                return false;
            }

            const float dx = (float)points[slot].x -
                             (float)NEST_RHYTHM_LAYOUT_CENTER_X_PX;
            const float dy = (float)points[slot].y -
                             (float)NEST_RHYTHM_LAYOUT_CENTER_Y_PX;
            const float centre = sqrtf(dx * dx + dy * dy);

            if (centre + half_diagonal > (float)NEST_RHYTHM_LAYOUT_SAFE_RADIUS_PX) {
                return false;
            }
            if (centre < (float)NEST_RHYTHM_LAYOUT_MIN_CENTRE_PX) {
                return false;
            }
        }

        for (uint8_t a = 0; a < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++a) {
            for (uint8_t b = a + 1U; b < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++b) {
                if (point_distance(&points[a], &points[b]) <
                    (float)NEST_RHYTHM_LAYOUT_MIN_SPACING_PX) {
                    return false;
                }
            }
        }
    }

    return true;
}

bool nest_rhythm_layout_selfcheck(void)
{
    const float half_diagonal =
        sqrtf(2.0f) * ((float)NEST_RHYTHM_LAYOUT_BUTTERFLY_SIZE_PX / 2.0f);

    /* NULL orbit = the frozen geometry, exactly as before. */
    if (!sweep_one_orbit(NULL, half_diagonal)) {
        return false;
    }
    for (size_t i = 0; i < SELFCHECK_ORBIT_COUNT; ++i) {
        if (!sweep_one_orbit(&s_selfcheck_orbits[i], half_diagonal)) {
            return false;
        }
    }

    return true;
}
