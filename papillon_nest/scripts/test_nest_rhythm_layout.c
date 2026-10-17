/* Host unit test for the RHYTHM roost geometry (manual §8.5.2 rows ② and ⑧).
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
 *      scripts/test_nest_rhythm_layout.c main/nest_rhythm_layout.c -lm \
 *      -o /tmp/t_layout
 *
 * Whatever this file asserts about the table in nest_rhythm_layout.c, remember
 * the failure it replaces: until 2026-10-05 these coordinates were checked here
 * on every build and drawn by nobody, because nest_world_rhythm.c kept its own
 * private copy. Now there is one table, and this test also sweeps the drift
 * envelope rather than the rest positions.
 */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "nest_rhythm_layout.h"

static int s_failures;
static int s_checks;

#define CHECK(condition, ...)                 \
    do {                                      \
        ++s_checks;                           \
        if (!(condition)) {                   \
            ++s_failures;                     \
            printf("  FAIL: ");               \
            printf(__VA_ARGS__);              \
            printf("\n");                     \
        }                                     \
    } while (0)

/* Base geometry before drift is applied: the envelope centre of each slot's
 * travel (midpoint of its x and y swing, measured over one period). P3
 * (2026-10-15) snapped the nine roosts onto three discrete concentric rings
 * (radii 110 / 122 / 132 px), so these moved from the old scattered spread.
 * Tolerance is +/-5 px: whole-pixel rounding plus the asymmetric way a radius
 * offset bends an arc. */
static const nest_rhythm_point_t k_expected_base[NEST_RHYTHM_LAYOUT_SLOT_COUNT] = {
    { 174,  70 },  /* 01  ring 0 (110) */
    { 249,  79 },  /* 02  ring 1 (122) */
    { 303, 134 },  /* 03  ring 2 (132) */
    { 283, 216 },  /* 04  ring 0 (110) */
    { 216, 296 },  /* 05  ring 1 (122) */
    { 114, 294 },  /* 06  ring 2 (132) */
    {  76, 216 },  /* 07  ring 0 (110) */
    {  63, 145 },  /* 08  ring 1 (122) */
    {  91,  82 },  /* 09  ring 2 (132) */
};

static void test_argument_guards(void)
{
    printf("test_argument_guards\n");
    nest_rhythm_point_t point = {12345, 12345};

    CHECK(!nest_rhythm_layout_at(NEST_RHYTHM_LAYOUT_SLOT_COUNT, 0, &point),
          "out-of-range slot was readable");
    CHECK(!nest_rhythm_layout_at(0, 0, NULL), "NULL output was accepted");
    CHECK(point.x == 12345 && point.y == 12345,
          "output written on a rejected call: %d,%d", point.x, point.y);

    CHECK(nest_rhythm_layout_at(NEST_RHYTHM_LAYOUT_SLOT_COUNT - 1U, 0, &point),
          "last slot (%02u) was rejected", (unsigned)NEST_RHYTHM_LAYOUT_SLOT_COUNT);
}

static void test_base_geometry(void)
{
    printf("test_base_geometry\n");
    /* Each slot's own zero-crossing: the phase term is sin(2*pi*cycles + phase),
     * so slot i is at its base angle when the fractional cycle cancels its
     * phase. Simplest reliable read is the module's own table via a very long
     * time where cycles = 0 exactly: t = 0 gives cycles 0 and phase contributes,
     * so instead compare against the envelope centre measured over one period. */
    nest_rhythm_point_t lo[NEST_RHYTHM_LAYOUT_SLOT_COUNT];
    nest_rhythm_point_t hi[NEST_RHYTHM_LAYOUT_SLOT_COUNT];
    for (uint8_t slot = 0; slot < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++slot) {
        lo[slot] = hi[slot] = k_expected_base[slot];
    }

    /* The midpoint of each slot's travel envelope has to sit near its base roost,
     * otherwise the table above stopped describing the geometry. Tolerance is
     * +/-5 px: rounding to whole pixels plus the asymmetric way a radius offset
     * bends an arc. */
    for (uint8_t slot = 0; slot < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++slot) {
        int32_t min_x = 100000, max_x = -100000;
        int32_t min_y = 100000, max_y = -100000;
        for (uint32_t t = 0; t < 200000U; t += 500U) {
            nest_rhythm_point_t p;
            CHECK(nest_rhythm_layout_at(slot, t, &p), "slot %02u unreadable",
                  (unsigned)(slot + 1U));
            if (p.x < min_x) { min_x = p.x; }
            if (p.x > max_x) { max_x = p.x; }
            if (p.y < min_y) { min_y = p.y; }
            if (p.y > max_y) { max_y = p.y; }
        }
        const int32_t mid_x = (min_x + max_x) / 2;
        const int32_t mid_y = (min_y + max_y) / 2;
        CHECK(abs(mid_x - k_expected_base[slot].x) <= 5,
              "slot %02u envelope centre x=%ld, want ~%d", (unsigned)(slot + 1U),
              (long)mid_x, k_expected_base[slot].x);
        CHECK(abs(mid_y - k_expected_base[slot].y) <= 5,
              "slot %02u envelope centre y=%ld, want ~%d", (unsigned)(slot + 1U),
              (long)mid_y, k_expected_base[slot].y);
    }
    printf("  nine envelope centres match the documented roosts\n");
}

static void test_drift_is_real(void)
{
    printf("test_drift_is_real\n");
    /* Row ⑧ exists so the page is not frozen. A table that never moves is the
     * bug this whole change set opens with. */
    for (uint8_t slot = 0; slot < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++slot) {
        int32_t min_x = 100000, max_x = -100000;
        for (uint32_t t = 0; t < 200000U; t += 500U) {
            nest_rhythm_point_t p;
            (void)nest_rhythm_layout_at(slot, t, &p);
            if (p.x < min_x) { min_x = p.x; }
            if (p.x > max_x) { max_x = p.x; }
        }
        CHECK(max_x - min_x >= 8, "slot %02u barely moves (%ld px of travel)",
              (unsigned)(slot + 1U), (long)(max_x - min_x));
        CHECK(max_x - min_x <= 40,
              "slot %02u travels %ld px - too far for position to carry identity",
              (unsigned)(slot + 1U), (long)(max_x - min_x));
    }

    /* §5.9: nine things moving together reads as a screensaver. What makes a
     * group read as one object is not being at the same place - it is moving in
     * the same direction at the same instant, which is what a rotating disc
     * does. So measure coherence: lay every slot's instantaneous displacement
     * as a unit vector and sum them. Nine in lockstep gives 9/9 = 1.0; nine
     * wandering independently gives something near sqrt(9)/9 ~ 0.33.
     *
     * Being at the extreme of travel would score as the SAFEST instant by any
     * "reached peak" test, since sine velocity is zero there - which is how the
     * first version of this check managed to be both wrong and confident. */
    double worst_coherence = 0.0;
    for (uint32_t t = 1000U; t < 200000U; t += 1000U) {
        double sx = 0.0;
        double sy = 0.0;
        for (uint8_t slot = 0; slot < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++slot) {
            nest_rhythm_point_t before;
            nest_rhythm_point_t after;
            (void)nest_rhythm_layout_at(slot, t - 40U, &before);
            (void)nest_rhythm_layout_at(slot, t + 40U, &after);
            const double dx = (double)(after.x - before.x);
            const double dy = (double)(after.y - before.y);
            const double length = sqrt(dx * dx + dy * dy);
            if (length > 0.0001) {
                sx += dx / length;
                sy += dy / length;
            }
        }
        const double coherence = sqrt(sx * sx + sy * sy) /
                                 (double)NEST_RHYTHM_LAYOUT_SLOT_COUNT;
        if (coherence > worst_coherence) {
            worst_coherence = coherence;
        }
    }
    CHECK(worst_coherence < 0.5,
          "worst-case group coherence %.2f - the nine drift too much in step, "
          "which §5.9 says a world must not do",
          worst_coherence);
    printf("  every roost moves; worst-case group coherence %.2f\n",
           worst_coherence);
}

static void test_envelope_sweep(void)
{
    printf("test_envelope_sweep\n");
    const double half_diagonal =
        sqrt(2.0) * ((double)NEST_RHYTHM_LAYOUT_BUTTERFLY_SIZE_PX / 2.0);
    double minimum_gap = 1e9;
    double maximum_corner = 0.0;
    double minimum_centre = 1e9;
    unsigned which_pair_a = 0, which_pair_b = 0;

    /* Denser and longer than the module's own selfcheck: this is the pass that
     * is allowed to be slow. */
    for (uint32_t t = 0; t <= 1200000U; t += 250U) {
        nest_rhythm_point_t points[NEST_RHYTHM_LAYOUT_SLOT_COUNT];
        for (uint8_t slot = 0; slot < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++slot) {
            CHECK(nest_rhythm_layout_at(slot, t, &points[slot]),
                  "slot %02u unreadable at t=%lu", (unsigned)(slot + 1U),
                  (unsigned long)t);
        }

        for (uint8_t a = 0; a < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++a) {
            const double dx = (double)points[a].x -
                              (double)NEST_RHYTHM_LAYOUT_CENTER_X_PX;
            const double dy = (double)points[a].y -
                              (double)NEST_RHYTHM_LAYOUT_CENTER_Y_PX;
            const double centre = sqrt(dx * dx + dy * dy);
            if (centre + half_diagonal > maximum_corner) {
                maximum_corner = centre + half_diagonal;
            }
            if (centre < minimum_centre) {
                minimum_centre = centre;
            }
            for (uint8_t b = a + 1U; b < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++b) {
                const double ex = (double)points[a].x - (double)points[b].x;
                const double ey = (double)points[a].y - (double)points[b].y;
                const double gap = sqrt(ex * ex + ey * ey);
                if (gap < minimum_gap) {
                    minimum_gap = gap;
                    which_pair_a = a + 1U;
                    which_pair_b = b + 1U;
                }
            }
        }
    }

    /* Asserted once, not per sample: 4 801 timestamps x 36 pairs would be
     * 170 000 CHECK macros, every failure message identical, and the one line
     * worth reading buried. The sweep's job is to find the worst case; judging
     * it is one assertion's worth of work. */
    printf("  minimum spacing %.1f px (%02u-%02u)\n", minimum_gap, which_pair_a,
           which_pair_b);
    printf("  farthest corner %.1f px (limit %d)\n", maximum_corner,
           NEST_RHYTHM_LAYOUT_SAFE_RADIUS_PX);
    printf("  closest to centre %.1f px (limit %d)\n", minimum_centre,
           NEST_RHYTHM_LAYOUT_MIN_CENTRE_PX);

    CHECK(minimum_gap >= (double)NEST_RHYTHM_LAYOUT_MIN_SPACING_PX,
          "closest approach over the whole drift envelope is %.1f px, below the "
          "%d px minimum (%02u-%02u)",
          minimum_gap, NEST_RHYTHM_LAYOUT_MIN_SPACING_PX, which_pair_a,
          which_pair_b);
    CHECK(minimum_gap >= 40.0,
          "only %.1f px of headroom over the minimum - the next amplitude tweak "
          "will overlap",
          minimum_gap);
    CHECK(maximum_corner <= (double)NEST_RHYTHM_LAYOUT_SAFE_RADIUS_PX,
          "farthest corner %.1f px exceeds the safe circle", maximum_corner);
    CHECK(minimum_centre >= (double)NEST_RHYTHM_LAYOUT_MIN_CENTRE_PX,
          "closest approach to the centre butterfly %.1f px is inside the %d px "
          "exclusion zone",
          minimum_centre, NEST_RHYTHM_LAYOUT_MIN_CENTRE_PX);
}

/* The bug this guards would never show up in a bench test and would be blamed
 * on "the UI got weird overnight". RHYTHM never sleeps (S1), so time_ms keeps
 * counting for as long as the world is open. */
static void test_long_run_phase_stability(void)
{
    printf("test_long_run_phase_stability\n");
    const uint32_t day = 24U * 60U * 60U * 1000U;

    for (uint8_t slot = 0; slot < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++slot) {
        nest_rhythm_point_t early;
        nest_rhythm_point_t late;
        CHECK(nest_rhythm_layout_at(slot, 1000U, &early), "slot read failed");
        CHECK(nest_rhythm_layout_at(slot, day + 1000U, &late), "slot read failed");

        /* Periods are integers in ms, so one full day is not generally a whole
         * number of cycles - but every slot's geometry must still be inside the
         * same envelope, not wandered out of it. Comparing to the rest sweep
         * below rather than to `early` is what makes that check meaningful. */
        bool inside = false;
        int32_t min_x = 100000, max_x = -100000;
        for (uint32_t t = 0; t < 200000U; t += 250U) {
            nest_rhythm_point_t p;
            (void)nest_rhythm_layout_at(slot, t, &p);
            if (p.x < min_x) { min_x = p.x; }
            if (p.x > max_x) { max_x = p.x; }
        }
        if (late.x >= min_x - 2 && late.x <= max_x + 2) {
            inside = true;
        }
        CHECK(inside, "slot %02u drifted out of its envelope after 24 h (x=%d, "
                      "envelope %d..%d)", (unsigned)(slot + 1U), late.x, min_x,
              max_x);
    }

    /* Smoothness at late timestamps is what a broken phase fold actually looks
     * like: if `cycles` stopped being exact, nearby timestamps would land on
     * unrelated phases and a butterfly would jump several pixels between two
     * frames 40 ms apart. Nothing else in this file would notice.
     *
     * Note the reason this is not a plain "t and t + period give the same point"
     * assertion: each slot is driven by TWO sines with different periods, so a
     * step that lands a slot back on its start only exists at their LCM. An
     * earlier version of this test stepped by one radius period and reported
     * nine failures that were entirely the test's fault. */
    const uint32_t probes[] = {3600000U, 36000000U, 86400000U}; /* 1 h, 10 h, 1 d */
    for (size_t p = 0; p < sizeof(probes) / sizeof(probes[0]); ++p) {
        for (uint8_t slot = 0; slot < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++slot) {
            nest_rhythm_point_t previous;
            CHECK(nest_rhythm_layout_at(slot, probes[p], &previous),
                  "slot %02u unreadable at t=%lu", (unsigned)(slot + 1U),
                  (unsigned long)probes[p]);
            for (uint32_t dt = 40U; dt <= 240U; dt += 40U) {
                nest_rhythm_point_t now;
                CHECK(nest_rhythm_layout_at(slot, probes[p] + dt, &now),
                      "slot %02u unreadable at t=%lu", (unsigned)(slot + 1U),
                      (unsigned long)(probes[p] + dt));
                const int32_t jump = abs((int32_t)now.x - (int32_t)previous.x) +
                                     abs((int32_t)now.y - (int32_t)previous.y);
                CHECK(jump <= 4,
                      "slot %02u jumps %d px in 40 ms at t=%lu - the phase fold "
                      "lost precision",
                      (unsigned)(slot + 1U), jump, (unsigned long)probes[p] + dt);
                previous = now;
            }
        }
    }
    printf("  every slot still smooth and inside its envelope after 24 h\n");
}

/* --------------------------------------------------------------------------
 * V3.1: the living orbit (T29 §5.4, values from T30 §4.5)
 * ------------------------------------------------------------------------ */

/* The one thing that must not happen when the extended path is added: every
 * existing caller and every existing assertion below reads the FROZEN
 * geometry. If the default orbit contributed anything at all, 47,233 checks
 * would silently start testing a different table. */
static void test_ext_default_matches_frozen(void)
{
    printf("test_ext_default_matches_frozen\n");
    nest_rhythm_layout_orbit_t def;
    nest_rhythm_layout_default_orbit(&def);

    for (uint32_t t = 0; t <= 400000U; t += 997U) {
        for (uint8_t slot = 0; slot < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++slot) {
            nest_rhythm_point_t frozen;
            nest_rhythm_point_t via_null;
            nest_rhythm_point_t via_default;
            CHECK(nest_rhythm_layout_at(slot, t, &frozen), "at() failed");
            CHECK(nest_rhythm_layout_at_ext(slot, t, NULL, &via_null),
                  "at_ext(NULL) failed");
            CHECK(nest_rhythm_layout_at_ext(slot, t, &def, &via_default),
                  "at_ext(default) failed");
            CHECK(frozen.x == via_null.x && frozen.y == via_null.y,
                  "at_ext(NULL) differs from at() at slot %02u t=%lu",
                  (unsigned)(slot + 1U), (unsigned long)t);
            CHECK(frozen.x == via_default.x && frozen.y == via_default.y,
                  "at_ext(default) differs from at() at slot %02u t=%lu",
                  (unsigned)(slot + 1U), (unsigned long)t);
        }
    }
    printf("  the default orbit reproduces the frozen table exactly\n");
}

/* The envelope has to hold for the V3.1 orbit too, not only for the frozen
 * one - and the only term that can move it is the +-3 px long-term radial.
 * Form is a phase bias and must not move the envelope at all; sweeping three
 * form values against three season values is what proves that. */
static void test_ext_envelope_worst_case(void)
{
    printf("test_ext_envelope_worst_case\n");
    const double half_diagonal =
        sqrt(2.0) * ((double)NEST_RHYTHM_LAYOUT_BUTTERFLY_SIZE_PX / 2.0);
    const uint16_t forms[] = {0u, 500u, 1000u};
    const uint8_t spreads[] = {0u, 128u, 255u};
    const uint16_t day_phases[] = {0u, 250u, 500u, 750u};

    double worst_gap = 1e9;
    double worst_corner = 0.0;
    double worst_centre = 1e9;

    for (size_t f = 0; f < sizeof(forms) / sizeof(forms[0]); ++f) {
        for (size_t s = 0; s < sizeof(spreads) / sizeof(spreads[0]); ++s) {
            for (size_t d = 0; d < sizeof(day_phases) / sizeof(day_phases[0]);
                 ++d) {
                nest_rhythm_layout_orbit_t orbit;
                orbit.form_permille = forms[f];
                orbit.day_phase_permille = day_phases[d];
                orbit.season_spread = spreads[s];
                orbit.butterfly_count = NEST_RHYTHM_LAYOUT_SLOT_COUNT;

                for (uint32_t t = 0; t <= 300000U; t += 1500U) {
                    nest_rhythm_point_t points[NEST_RHYTHM_LAYOUT_SLOT_COUNT];
                    for (uint8_t slot = 0;
                         slot < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++slot) {
                        CHECK(nest_rhythm_layout_at_ext(slot, t, &orbit,
                                                        &points[slot]),
                              "slot %02u unreadable", (unsigned)(slot + 1U));
                        const double dx = (double)points[slot].x -
                                          (double)NEST_RHYTHM_LAYOUT_CENTER_X_PX;
                        const double dy = (double)points[slot].y -
                                          (double)NEST_RHYTHM_LAYOUT_CENTER_Y_PX;
                        const double centre = sqrt(dx * dx + dy * dy);
                        if (centre + half_diagonal > worst_corner) {
                            worst_corner = centre + half_diagonal;
                        }
                        if (centre < worst_centre) {
                            worst_centre = centre;
                        }
                    }
                    for (uint8_t a = 0; a < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++a) {
                        for (uint8_t b = a + 1U;
                             b < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++b) {
                            const double ex =
                                (double)points[a].x - (double)points[b].x;
                            const double ey =
                                (double)points[a].y - (double)points[b].y;
                            const double gap = sqrt(ex * ex + ey * ey);
                            if (gap < worst_gap) {
                                worst_gap = gap;
                            }
                        }
                    }
                }
            }
        }
    }

    printf("  living orbit: spacing %.1f / corner %.1f / centre %.1f\n",
           worst_gap, worst_corner, worst_centre);
    CHECK(worst_gap >= (double)NEST_RHYTHM_LAYOUT_MIN_SPACING_PX,
          "living orbit spacing %.1f px is below the %d px floor", worst_gap,
          NEST_RHYTHM_LAYOUT_MIN_SPACING_PX);
    CHECK(worst_corner <= (double)NEST_RHYTHM_LAYOUT_SAFE_RADIUS_PX,
          "living orbit corner %.1f px leaves the safe circle", worst_corner);
    CHECK(worst_centre >= (double)NEST_RHYTHM_LAYOUT_MIN_CENTRE_PX,
          "living orbit centre distance %.1f px enters the %d px exclusion zone",
          worst_centre, NEST_RHYTHM_LAYOUT_MIN_CENTRE_PX);
}

/* T29 §22: the coherence check above samples t-40 / t+40 ms, where an
 * hour-scale term has a displacement of ~0 - so a whole group drifting outward
 * together over six hours would pass it while violating §5.9. This is the
 * longitudinal version: sample hours apart and require the nine radial
 * directions to disagree. */
static void test_long_term_is_not_group_motion(void)
{
    printf("test_long_term_is_not_group_motion\n");
    nest_rhythm_layout_orbit_t orbit;
    nest_rhythm_layout_default_orbit(&orbit);
    orbit.day_phase_permille = 0u;
    orbit.season_spread = 255u; /* maximum long-term amplitude */

    /* The long-term term is isolated by differencing, not by time travel.
     * Comparing t with t+6h measures the SHORT radial drift as well (it is
     * +-8 px on a 61-84 s period, so six hours later it is at an unrelated
     * phase) and reports ~16 px of "long-term" movement that is nothing of the
     * kind. Turning the term off and re-reading the SAME timestamp leaves
     * exactly the long-term contribution and nothing else. */
    nest_rhythm_layout_orbit_t off = orbit;
    off.day_phase_permille = 0xFFFFu;

    const uint32_t hour = 3600000U;
    for (uint32_t t = 0; t <= 24U * hour; t += 2U * hour) {
        int positive = 0;
        int negative = 0;
        for (uint8_t slot = 0; slot < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++slot) {
            nest_rhythm_point_t with;
            nest_rhythm_point_t without;
            CHECK(nest_rhythm_layout_at_ext(slot, t, &orbit, &with), "read");
            CHECK(nest_rhythm_layout_at_ext(slot, t, &off, &without), "read");
            const double rw =
                hypot((double)with.x - (double)NEST_RHYTHM_LAYOUT_CENTER_X_PX,
                      (double)with.y - (double)NEST_RHYTHM_LAYOUT_CENTER_Y_PX);
            const double ro = hypot(
                (double)without.x - (double)NEST_RHYTHM_LAYOUT_CENTER_X_PX,
                (double)without.y - (double)NEST_RHYTHM_LAYOUT_CENTER_Y_PX);
            const double delta = rw - ro;
            /* 3.0 px of amplitude plus pixel rounding: the module answers in
             * lroundf'd int16 screen coordinates, and each endpoint can be
             * up to 0.5 px off in x and in y, i.e. ~0.71 px along the radius.
             * 4.5 px is therefore the tightest bound this measurement can
             * carry; the real budget guard is the envelope sweep above, which
             * has no rounding in it. */
            CHECK(fabs(delta) <= 4.5,
                  "slot %02u carries %.2f px of long-term radius at t=%lu - "
                  "over the +-3 px budget",
                  (unsigned)(slot + 1U), delta, (unsigned long)t);
            if (delta > 0.05) {
                ++positive;
            } else if (delta < -0.05) {
                ++negative;
            }
        }
        CHECK(positive >= 2 && negative >= 2,
              "at t=%lu the long-term term pushes all nine the same way "
              "(%d outward, %d inward) - the per-slot day phase stagger is not "
              "doing its job",
              (unsigned long)t, positive, negative);
    }
    printf("  hour-scale change is staggered per slot, not group motion\n");
}

/* T29 §5.5: below nine butterflies the roosts are thinned by angle. Filling
 * slots in order puts three butterflies inside one 73 deg wedge. */
static void test_count_thinning(void)
{
    printf("test_count_thinning\n");
    CHECK(nest_rhythm_layout_thinned_slot(0u, 0u) == 0xFFu,
          "count 0 returned a slot");
    CHECK(nest_rhythm_layout_thinned_slot(3u, 3u) == 0xFFu,
          "k == count returned a slot");
    CHECK(nest_rhythm_layout_thinned_slot(10u, 0u) == 0xFFu,
          "count 10 returned a slot");

    for (uint8_t count = 1u; count <= NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++count) {
        bool seen[NEST_RHYTHM_LAYOUT_SLOT_COUNT] = {false};
        for (uint8_t k = 0; k < count; ++k) {
            const uint8_t slot = nest_rhythm_layout_thinned_slot(count, k);
            CHECK(slot < NEST_RHYTHM_LAYOUT_SLOT_COUNT,
                  "count %u k %u gave slot %u", (unsigned)count, (unsigned)k,
                  (unsigned)slot);
            if (slot >= NEST_RHYTHM_LAYOUT_SLOT_COUNT) {
                continue;
            }
            CHECK(!seen[slot], "count %u selected slot %02u twice",
                  (unsigned)count, (unsigned)(slot + 1U));
            seen[slot] = true;
        }
        if (count == NEST_RHYTHM_LAYOUT_SLOT_COUNT) {
            for (uint8_t slot = 0; slot < NEST_RHYTHM_LAYOUT_SLOT_COUNT;
                 ++slot) {
                CHECK(seen[slot], "count 9 left slot %02u unused",
                      (unsigned)(slot + 1U));
            }
        }
    }

    /* The concrete case the product text calls out: three butterflies. */
    const uint8_t a = nest_rhythm_layout_thinned_slot(3u, 0u);
    const uint8_t b = nest_rhythm_layout_thinned_slot(3u, 1u);
    const uint8_t c = nest_rhythm_layout_thinned_slot(3u, 2u);
    nest_rhythm_point_t pa, pb, pc;
    CHECK(nest_rhythm_layout_at(a, 0, &pa), "slot read failed");
    CHECK(nest_rhythm_layout_at(b, 0, &pb), "slot read failed");
    CHECK(nest_rhythm_layout_at(c, 0, &pc), "slot read failed");
    const double ab = hypot((double)pa.x - (double)pb.x,
                            (double)pa.y - (double)pb.y);
    const double bc = hypot((double)pb.x - (double)pc.x,
                            (double)pb.y - (double)pc.y);
    const double ca = hypot((double)pc.x - (double)pa.x,
                            (double)pc.y - (double)pa.y);
    const double smallest = ab < bc ? (ab < ca ? ab : ca) : (bc < ca ? bc : ca);
    CHECK(smallest > 73.0,
          "three butterflies are only %.1f px apart - they are still inside one "
          "wedge",
          smallest);
    printf("  three butterflies land on slots %02u %02u %02u, %.0f px apart\n",
           (unsigned)(a + 1U), (unsigned)(b + 1U), (unsigned)(c + 1U), smallest);
}

int main(void)
{
    printf("nest_rhythm_layout host test (manual §8.5.2 rows 2 and 8)\n\n");
    test_argument_guards();
    test_base_geometry();
    test_drift_is_real();
    test_envelope_sweep();
    test_long_run_phase_stability();
    test_ext_default_matches_frozen();
    test_ext_envelope_worst_case();
    test_long_term_is_not_group_motion();
    test_count_thinning();

    CHECK(nest_rhythm_layout_selfcheck(), "module selfcheck returned FAIL");

    printf("\n%d checks, %d failures\n", s_checks, s_failures);
    if (s_failures == 0) {
        printf("PASS\n");
        return EXIT_SUCCESS;
    }
    printf("FAIL\n");
    return EXIT_FAILURE;
}
