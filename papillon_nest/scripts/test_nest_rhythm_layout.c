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

/* Base geometry before drift is applied: the phase of every slot is a multiple
 * of 0.9 rad, not zero, so the rest positions quoted here are read at each
 * slot's own zero-crossing rather than at t = 0 for the whole group. They are
 * what the manual's row ② table should be updated to. */
static const nest_rhythm_point_t k_expected_base[NEST_RHYTHM_LAYOUT_SLOT_COUNT] = {
    { 174,  70 },  /* 01 */
    { 241,  90 },  /* 02 */
    { 289, 141 },  /* 03 */
    { 291, 218 },  /* 04 */
    { 214, 291 },  /* 05 */
    { 122, 280 },  /* 06 */
    {  63, 220 },  /* 07 */
    {  57, 145 },  /* 08 */
    {  93,  83 },  /* 09 */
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

int main(void)
{
    printf("nest_rhythm_layout host test (manual §8.5.2 rows 2 and 8)\n\n");
    test_argument_guards();
    test_base_geometry();
    test_drift_is_real();
    test_envelope_sweep();
    test_long_run_phase_stability();

    CHECK(nest_rhythm_layout_selfcheck(), "module selfcheck returned FAIL");

    printf("\n%d checks, %d failures\n", s_checks, s_failures);
    if (s_failures == 0) {
        printf("PASS\n");
        return EXIT_SUCCESS;
    }
    printf("FAIL\n");
    return EXIT_FAILURE;
}
