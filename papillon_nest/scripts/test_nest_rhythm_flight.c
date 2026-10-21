/* Host unit test for the colour butterfly's flight (T29 §4, Flight Language
 * V1.0).
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
 *      scripts/test_nest_rhythm_flight.c main/nest_rhythm_flight.c -lm \
 *      -o /tmp/ht_rhythm_flight
 *
 * The four things this file exists to prove, in the order they were broken or
 * nearly broken while writing the module:
 *
 *   1. the butterfly never leaves the safe circle, measured to the FAR CORNER
 *      of a 72 px image - not to its centre;
 *   2. it never moves more than MAX_STEP_PX in one tick, whatever the inputs
 *      say. "Do not fly fast" is a product sentence and this is its number;
 *   3. six states and four trajectories are all reachable and RETURN always
 *      converges on HOME (Stage 06: the butterfly does not disappear);
 *   4. snapshot -> move -> restore reproduces every field. Leaving RHYTHM
 *      freezes the butterfly, and a snapshot that loses one field is a
 *      butterfly that jumps on the way back in.
 */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nest_rhythm_flight.h"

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

/* The reserved snapshot area has to keep holding the module's state. It is
 * checked here rather than in the header because the header cannot see how
 * large the internal struct is. */
typedef struct {
    uint32_t magic;
    uint32_t reserved_words[30];
} snapshot_probe_t;

static nest_rhythm_flight_input_t base_input(void)
{
    nest_rhythm_flight_input_t in;
    memset(&in, 0, sizeof(in));
    in.dt_ms = 80u;
    in.energy01 = 0.5f;
    in.bpm = 110.0f;
    in.confidence = 0.8f;
    in.phase = 0.0f;
    in.band_low01 = -1.0f;
    in.band_mid01 = -1.0f;
    in.band_high01 = -1.0f;
    in.resonance_permille = 0u;
    in.emotion = NEST_RHYTHM_EMOTION_CALM;
    return in;
}

static double radius_from_centre(const nest_rhythm_flight_pose_t *pose)
{
    const double dx = (double)pose->x - (double)NEST_RHYTHM_FLIGHT_CENTER_X_PX;
    const double dy = (double)pose->y - (double)NEST_RHYTHM_FLIGHT_CENTER_Y_PX;
    return sqrt(dx * dx + dy * dy);
}

static void test_argument_guards(void)
{
    printf("test_argument_guards\n");
    nest_rhythm_flight_reset();
    nest_rhythm_flight_pose_t pose;
    CHECK(!nest_rhythm_flight_step(NULL), "NULL input was accepted");
    CHECK(nest_rhythm_flight_pose(&pose), "pose unreadable after reset");
    CHECK(pose.state == NEST_RHYTHM_FLIGHT_HOME, "reset did not land on HOME");
    CHECK(pose.x == NEST_RHYTHM_FLIGHT_CENTER_X_PX &&
              pose.y == NEST_RHYTHM_FLIGHT_CENTER_Y_PX,
          "HOME is not at the centre seat: %d,%d", pose.x, pose.y);

    nest_rhythm_flight_snapshot_t snap;
    memset(&snap, 0, sizeof(snap));
    CHECK(!nest_rhythm_flight_restore(&snap), "a zeroed snapshot restored");
    CHECK(!nest_rhythm_flight_restore(NULL), "NULL snapshot restored");
}

/* Six states, in the order the product specifies, and RETURN must converge. */
static void test_state_machine_walks_the_whole_arc(void)
{
    printf("test_state_machine_walks_the_whole_arc\n");
    nest_rhythm_flight_reset();

    bool seen[6] = {false, false, false, false, false, false};
    nest_rhythm_flight_input_t in = base_input();
    /* HOME is where reset puts it; the first step already leaves, so it has to
     * be recorded before anything is stepped. */
    seen[nest_rhythm_flight_state()] = true;

    /* HOME -> WAKE -> EXPLORE -> DANCE -> PEAK */
    in.emotion = NEST_RHYTHM_EMOTION_FLOW;
    in.energy01 = 0.4f;
    for (int i = 0; i < 60; ++i) {
        (void)nest_rhythm_flight_step(&in);
        seen[nest_rhythm_flight_state()] = true;
    }
    in.emotion = NEST_RHYTHM_EMOTION_ACTIVE;
    for (int i = 0; i < 200; ++i) {
        (void)nest_rhythm_flight_step(&in);
        seen[nest_rhythm_flight_state()] = true;
    }
    in.emotion = NEST_RHYTHM_EMOTION_PEAK;
    in.resonance_permille = 900u;
    in.energy01 = 0.9f;
    for (int i = 0; i < 200; ++i) {
        (void)nest_rhythm_flight_step(&in);
        seen[nest_rhythm_flight_state()] = true;
    }

    CHECK(seen[NEST_RHYTHM_FLIGHT_HOME], "HOME never held");
    CHECK(seen[NEST_RHYTHM_FLIGHT_WAKE], "WAKE was never entered");
    CHECK(seen[NEST_RHYTHM_FLIGHT_EXPLORE], "EXPLORE was never entered");
    CHECK(seen[NEST_RHYTHM_FLIGHT_DANCE], "DANCE was never entered");
    CHECK(seen[NEST_RHYTHM_FLIGHT_PEAK], "PEAK was never entered");

    /* PEAK must be left through DANCE, never straight to RETURN: a butterfly
     * that drops out of the climax in one frame reads as a glitch. */
    in.emotion = NEST_RHYTHM_EMOTION_ACTIVE;
    CHECK(nest_rhythm_flight_state() == NEST_RHYTHM_FLIGHT_PEAK,
          "not in PEAK before the exit test");
    (void)nest_rhythm_flight_step(&in);
    CHECK(nest_rhythm_flight_state() == NEST_RHYTHM_FLIGHT_PEAK,
          "PEAK exited after a single tick instead of holding");

    /* FADE -> RETURN -> HOME. */
    in.emotion = NEST_RHYTHM_EMOTION_FADE;
    in.energy01 = 0.0f;
    int steps = 0;
    while (nest_rhythm_flight_state() != NEST_RHYTHM_FLIGHT_HOME &&
           steps < 4000) {
        (void)nest_rhythm_flight_step(&in);
        seen[nest_rhythm_flight_state()] = true;
        ++steps;
    }
    CHECK(seen[NEST_RHYTHM_FLIGHT_RETURN], "RETURN was never entered");
    CHECK(nest_rhythm_flight_state() == NEST_RHYTHM_FLIGHT_HOME,
          "RETURN did not converge on HOME within %d steps", steps);
    printf("  full arc walked; RETURN converged in %d steps\n", steps);

    /* Stage 06: the butterfly does not disappear. */
    nest_rhythm_flight_pose_t pose;
    CHECK(nest_rhythm_flight_pose(&pose), "pose unreadable");
    CHECK(pose.opa >= 200u, "the butterfly faded out on the way home (%u)",
          (unsigned)pose.opa);
}

/* The two hard promises, swept across the whole input space. */
static void test_envelope_and_speed_ceiling(void)
{
    printf("test_envelope_and_speed_ceiling\n");
    const double half_diagonal =
        sqrt(2.0) * ((double)NEST_RHYTHM_FLIGHT_IMAGE_SIZE_PX / 2.0);
    const float energies[] = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
    const float bpms[] = {0.0f, 55.0f, 110.0f, 180.0f};
    const float confs[] = {0.0f, 0.45f, 0.95f};

    double worst_corner = 0.0;
    int worst_step = 0;

    for (size_t e = 0; e < sizeof(energies) / sizeof(energies[0]); ++e) {
        for (size_t b = 0; b < sizeof(bpms) / sizeof(bpms[0]); ++b) {
            for (size_t c = 0; c < sizeof(confs) / sizeof(confs[0]); ++c) {
                nest_rhythm_flight_reset();
                nest_rhythm_flight_input_t in = base_input();
                in.energy01 = energies[e];
                in.bpm = bpms[b];
                in.confidence = confs[c];

                nest_rhythm_flight_pose_t previous;
                (void)nest_rhythm_flight_step(&in);
                CHECK(nest_rhythm_flight_pose(&previous), "pose unreadable");

                for (int i = 0; i < 700; ++i) {
                    /* Sweep the emotion too: the state machine is what decides
                     * how far out the butterfly is allowed to go. */
                    in.emotion =
                        (nest_rhythm_emotion_t)((i / 70) %
                                                (int)NEST_RHYTHM_EMOTION_FADE);
                    in.resonance_permille = (uint16_t)((i * 7u) % 1000u);
                    in.phase = (float)((i % 25) / 25.0f);
                    (void)nest_rhythm_flight_step(&in);

                    nest_rhythm_flight_pose_t pose;
                    CHECK(nest_rhythm_flight_pose(&pose), "pose unreadable");

                    const double corner = radius_from_centre(&pose) +
                                          half_diagonal;
                    if (corner > worst_corner) {
                        worst_corner = corner;
                    }
                    /* Euclidean, not Manhattan: a 10 px diagonal move is
                     * |7|+|7| = 14 by Manhattan and still 10 px of travel. */
                    const double ex = (double)pose.x - (double)previous.x;
                    const double ey = (double)pose.y - (double)previous.y;
                    const int step = (int)lround(sqrt(ex * ex + ey * ey));
                    if (step > worst_step) {
                        worst_step = step;
                    }
                    /* NaN would silently pass every comparison above. */
                    CHECK(pose.x == pose.x && pose.y == pose.y,
                          "pose went NaN at e=%.2f bpm=%.0f conf=%.2f",
                          energies[e], bpms[b], confs[c]);
                    CHECK(pose.zoom >= 40u && pose.zoom < 600u,
                          "zoom %u out of range", (unsigned)pose.zoom);
                    previous = pose;
                }
            }
        }
    }

    printf("  farthest corner %.1f px (limit 168), largest step %d px (limit %d)\n",
           worst_corner, worst_step, NEST_RHYTHM_FLIGHT_MAX_STEP_PX);
    CHECK(worst_corner <= 168.0,
          "farthest corner %.1f px leaves the safe circle", worst_corner);
    CHECK(worst_step <= (int)NEST_RHYTHM_FLIGHT_MAX_STEP_PX + 1,
          "the butterfly moved %d px in one tick - it can fly faster than the "
          "ceiling allows",
          worst_step);
}

/* "No flickering" (T29 §4.3) as a number, and "zoom belongs to energy" (T29 §18)
 * as an ordering - restored 2026-10-16, but with a floor at the seat size so the
 * flyer never shrinks below the empty-seat white that is drawn in its place. */
static void test_opa_is_rate_limited_and_zoom_follows_energy(void)
{
    printf("test_opa_is_rate_limited_and_zoom_follows_energy\n");
    nest_rhythm_flight_reset();
    nest_rhythm_flight_input_t in = base_input();
    in.emotion = NEST_RHYTHM_EMOTION_PEAK;
    in.energy01 = 1.0f;
    in.resonance_permille = 1000u;

    uint8_t previous_opa = 0u;
    bool have_previous = false;
    for (int i = 0; i < 600; ++i) {
        (void)nest_rhythm_flight_step(&in);
        nest_rhythm_flight_pose_t pose;
        CHECK(nest_rhythm_flight_pose(&pose), "pose unreadable");
        if (have_previous) {
            const int delta = (int)pose.opa - (int)previous_opa;
            CHECK(abs(delta) <= (int)NEST_RHYTHM_FLIGHT_MAX_OPA_STEP,
                  "opacity jumped %d in one tick - that is the flicker the "
                  "product forbids",
                  abs(delta));
        }
        previous_opa = pose.opa;
        have_previous = true;
    }

    /* 2026-10-16: the flyer's size is EFFECT-DRIVEN (T29 §18 restored) - louder
     * music, larger wing - but it must NEVER shrink below the seat size (zoom
     * 154 = 120 px), because the empty-seat white is drawn at the flyer's own
     * size and must read as the same object. Min/max are sampled because the
     * wing-beat adds +-3 % on top of the energy term. */
    uint16_t qmin = 65535u, qmax = 0u;
    nest_rhythm_flight_reset();
    in = base_input();
    in.emotion = NEST_RHYTHM_EMOTION_ACTIVE;
    in.energy01 = 0.1f;
    for (int i = 0; i < 400; ++i) {
        (void)nest_rhythm_flight_step(&in);
        nest_rhythm_flight_pose_t p;
        (void)nest_rhythm_flight_pose(&p);
        if (p.zoom < qmin) { qmin = p.zoom; }
        if (p.zoom > qmax) { qmax = p.zoom; }
    }

    uint16_t lmin = 65535u, lmax = 0u;
    nest_rhythm_flight_reset();
    in = base_input();
    in.emotion = NEST_RHYTHM_EMOTION_ACTIVE;
    in.energy01 = 1.0f;
    for (int i = 0; i < 400; ++i) {
        (void)nest_rhythm_flight_step(&in);
        nest_rhythm_flight_pose_t p;
        (void)nest_rhythm_flight_pose(&p);
        if (p.zoom < lmin) { lmin = p.zoom; }
        if (p.zoom > lmax) { lmax = p.zoom; }
    }

    CHECK(qmin >= 148u && lmin >= 148u,
          "the flyer shrank below the seat size (quiet %u, loud %u) - it must "
          "never be smaller than the empty-seat white it hands the seat to",
          (unsigned)qmin, (unsigned)lmin);
    CHECK(lmax > qmax,
          "louder music did not enlarge the flyer (max %u vs %u) - size is "
          "supposed to be effect-driven", (unsigned)qmax, (unsigned)lmax);
    CHECK(lmax <= 172u,
          "the flyer grew past the effect ceiling (%u)", (unsigned)lmax);
    printf("  zoom quiet %u..%u -> loud %u..%u (seat floor 154)\n",
           (unsigned)qmin, (unsigned)qmax, (unsigned)lmin, (unsigned)lmax);
}

/* Trajectory selection: hysteresis + minimum dwell. Without both, a noisy
 * confidence retargets the trajectory several times a second and the butterfly
 * twitches instead of flying. */
static void test_path_dwell_and_hysteresis(void)
{
    printf("test_path_dwell_and_hysteresis\n");
    nest_rhythm_flight_reset();
    nest_rhythm_flight_input_t in = base_input();
    in.emotion = NEST_RHYTHM_EMOTION_ACTIVE;
    in.energy01 = 0.8f;
    in.bpm = 120.0f;
    in.confidence = 0.95f;

    int changes = 0;
    nest_rhythm_flight_path_t previous = nest_rhythm_flight_path();
    /* 30 s at 80 ms. A minimum dwell of 10 s allows at most three changes
     * here, and a well-behaved input should produce none. */
    for (int i = 0; i < 375; ++i) {
        /* Confidence jittering around the threshold is the exact input that
         * used to make it twitch. */
        in.confidence = (i % 2 == 0) ? 0.95f : 0.42f;
        (void)nest_rhythm_flight_step(&in);
        if (nest_rhythm_flight_path() != previous) {
            ++changes;
            previous = nest_rhythm_flight_path();
        }
    }
    CHECK(changes <= 3,
          "the trajectory changed %d times in 30 s of jittering confidence - "
          "the dwell gate is not holding",
          changes);
    printf("  %d trajectory changes under a jittering confidence\n", changes);

    /* PEAK owns SPIRAL. */
    in.confidence = 0.95f;
    in.emotion = NEST_RHYTHM_EMOTION_PEAK;
    in.resonance_permille = 900u;
    for (int i = 0; i < 400; ++i) {
        (void)nest_rhythm_flight_step(&in);
    }
    CHECK(nest_rhythm_flight_path() == NEST_RHYTHM_FLIGHT_PATH_SPIRAL ||
              nest_rhythm_flight_state() != NEST_RHYTHM_FLIGHT_PEAK,
          "PEAK is running trajectory %s, not SPIRAL",
          nest_rhythm_flight_path_name(nest_rhythm_flight_path()));
}

/* Freeze / restore (T29 §7.5). Every field, not just the position: a snapshot
 * that keeps x,y but loses the trajectory state brings the butterfly back
 * somewhere it was never heading. */
static void test_snapshot_restore_is_exact(void)
{
    printf("test_snapshot_restore_is_exact\n");
    nest_rhythm_flight_reset();
    nest_rhythm_flight_input_t in = base_input();
    in.emotion = NEST_RHYTHM_EMOTION_ACTIVE;
    in.energy01 = 0.7f;
    for (int i = 0; i < 250; ++i) {
        (void)nest_rhythm_flight_step(&in);
    }

    nest_rhythm_flight_pose_t before;
    CHECK(nest_rhythm_flight_pose(&before), "pose unreadable");
    const nest_rhythm_flight_state_t state_before = nest_rhythm_flight_state();
    const nest_rhythm_flight_path_t path_before = nest_rhythm_flight_path();
    CHECK(state_before != NEST_RHYTHM_FLIGHT_HOME,
          "still at HOME - the snapshot would prove nothing");

    nest_rhythm_flight_snapshot_t snap;
    nest_rhythm_flight_snapshot(&snap);

    /* Move a long way away. */
    for (int i = 0; i < 300; ++i) {
        (void)nest_rhythm_flight_step(&in);
    }
    nest_rhythm_flight_pose_t moved;
    (void)nest_rhythm_flight_pose(&moved);
    CHECK(moved.x != before.x || moved.y != before.y,
          "the butterfly did not move - the restore would prove nothing");

    CHECK(nest_rhythm_flight_restore(&snap), "restore failed");
    nest_rhythm_flight_pose_t after;
    CHECK(nest_rhythm_flight_pose(&after), "pose unreadable");

    CHECK(after.x == before.x && after.y == before.y,
          "position drifted across freeze: %d,%d -> %d,%d", before.x, before.y,
          after.x, after.y);
    CHECK(after.angle_tenths == before.angle_tenths, "angle drifted");
    CHECK(after.zoom == before.zoom, "zoom drifted");
    CHECK(after.opa == before.opa, "opa drifted");
    CHECK(after.height_permille == before.height_permille, "altitude drifted");
    CHECK(after.y_offset_px == before.y_offset_px, "altitude offset drifted");
    CHECK(after.state == before.state, "state drifted");
    CHECK(after.path == before.path, "trajectory drifted");
    CHECK(nest_rhythm_flight_state() == state_before, "internal state drifted");
    CHECK(nest_rhythm_flight_path() == path_before, "internal path drifted");
    printf("  snapshot -> 300 steps -> restore is field-exact\n");
}

/* 24 h of uptime. RHYTHM is the world that never sleeps (S1), so this is not
 * an exotic case - it is Tuesday. */
static void test_long_run_stability(void)
{
    printf("test_long_run_stability\n");
    nest_rhythm_flight_reset();
    nest_rhythm_flight_input_t in = base_input();
    in.emotion = NEST_RHYTHM_EMOTION_ACTIVE;
    in.energy01 = 0.6f;

    /* 24 h at the real 80 ms cadence is 1.08M steps; sweep the emotion and let
     * the clock fold do its work. */
    const int steps = 1080000;
    nest_rhythm_flight_pose_t previous;
    (void)nest_rhythm_flight_step(&in);
    (void)nest_rhythm_flight_pose(&previous);
    const double half_diagonal =
        sqrt(2.0) * ((double)NEST_RHYTHM_FLIGHT_IMAGE_SIZE_PX / 2.0);
    double worst_corner = 0.0;
    int worst_step = 0;

    for (int i = 0; i < steps; ++i) {
        in.emotion = (nest_rhythm_emotion_t)((i / 5000) %
                                             (int)NEST_RHYTHM_EMOTION_FADE);
        in.energy01 = (float)((i % 700) / 700.0f);
        (void)nest_rhythm_flight_step(&in);
        nest_rhythm_flight_pose_t pose;
        if (!nest_rhythm_flight_pose(&pose)) {
            CHECK(false, "pose unreadable at step %d", i);
            break;
        }
        if (pose.x == 0 && pose.y == 0) {
            CHECK(false, "pose collapsed to the origin at step %d", i);
            break;
        }
        const double corner = radius_from_centre(&pose) + half_diagonal;
        if (corner > worst_corner) {
            worst_corner = corner;
        }
        const double ex = (double)pose.x - (double)previous.x;
        const double ey = (double)pose.y - (double)previous.y;
        const int step = (int)lround(sqrt(ex * ex + ey * ey));
        if (step > worst_step) {
            worst_step = step;
        }
        previous = pose;
    }

    printf("  24 h: farthest corner %.1f px, largest step %d px\n", worst_corner,
           worst_step);
    CHECK(worst_corner <= 168.0,
          "after 24 h the butterfly reaches %.1f px - outside the safe circle",
          worst_corner);
    CHECK(worst_step <= (int)NEST_RHYTHM_FLIGHT_MAX_STEP_PX + 1,
          "after 24 h it moved %d px in a tick", worst_step);
}

/* Degenerate inputs: the bands are unavailable in V1 and must not poison the
 * arithmetic. */
static void test_unavailable_bands_degrade_cleanly(void)
{
    printf("test_unavailable_bands_degrade_cleanly\n");
    nest_rhythm_flight_reset();
    nest_rhythm_flight_input_t in = base_input();
    in.emotion = NEST_RHYTHM_EMOTION_FLOW;
    in.energy01 = 0.5f;
    in.band_low01 = -1.0f;
    in.band_mid01 = -1.0f;
    in.band_high01 = -1.0f;

    for (int i = 0; i < 300; ++i) {
        (void)nest_rhythm_flight_step(&in);
        nest_rhythm_flight_pose_t pose;
        CHECK(nest_rhythm_flight_pose(&pose), "pose unreadable");
        CHECK(pose.height_permille <= 1000u, "altitude out of range");
        CHECK(pose.y_offset_px >= -20 && pose.y_offset_px <= 20,
              "altitude offset %d px out of range", pose.y_offset_px);
    }

    /* A NaN from upstream must not reach the pose. */
    nest_rhythm_flight_reset();
    in = base_input();
    in.energy01 = NAN;
    in.bpm = NAN;
    in.confidence = NAN;
    in.phase = NAN;
    for (int i = 0; i < 100; ++i) {
        (void)nest_rhythm_flight_step(&in);
        nest_rhythm_flight_pose_t pose;
        CHECK(nest_rhythm_flight_pose(&pose), "pose unreadable");
        CHECK(pose.x == pose.x && pose.y == pose.y, "NaN reached the pose");
        CHECK(radius_from_centre(&pose) +
                  sqrt(2.0) * ((double)NEST_RHYTHM_FLIGHT_IMAGE_SIZE_PX / 2.0) <=
                  168.0,
              "NaN inputs pushed the butterfly outside the safe circle");
    }
    printf("  unavailable bands and NaN inputs degrade cleanly\n");
}

/* 2026-10-21 regression: after the music stops the audio chain sits in FADE
 * for the whole T_QUIET window while the AGC keeps energy01 well above
 * WAKE_ENERGY (an empty room reads ~0.24). WAKE had to exclude FADE, or the
 * butterfly looped HOME -> WAKE -> EXPLORE -> RETURN for half a minute and
 * never settled back onto the seat. FLOW must still wake it - that is the
 * "it heard something" beat. */
static void test_fade_does_not_wake_the_seat(void)
{
    printf("test_fade_does_not_wake_the_seat\n");

    nest_rhythm_flight_reset();
    nest_rhythm_flight_input_t in = base_input();
    in.emotion = NEST_RHYTHM_EMOTION_FADE;
    in.energy01 = 0.24f;              /* the AGC's empty-room floor */
    for (int i = 0; i < 375; ++i) {   /* the full 30 s T_QUIET window */
        (void)nest_rhythm_flight_step(&in);
        CHECK(nest_rhythm_flight_state() == NEST_RHYTHM_FLIGHT_HOME,
              "FADE woke the butterfly out of HOME at tick %d (state %s)",
              i, nest_rhythm_flight_state_name(nest_rhythm_flight_state()));
    }

    /* The same input with FLOW must still wake it: the gate is on the emotion,
     * not on a harder energy number. */
    in.emotion = NEST_RHYTHM_EMOTION_FLOW;
    (void)nest_rhythm_flight_step(&in);
    CHECK(nest_rhythm_flight_state() == NEST_RHYTHM_FLIGHT_WAKE,
          "FLOW no longer wakes the seat (state %s)",
          nest_rhythm_flight_state_name(nest_rhythm_flight_state()));
}

int main(void)
{
    printf("nest_rhythm_flight host test (T29 §4 Flight Language V1.0)\n\n");
    test_argument_guards();
    test_state_machine_walks_the_whole_arc();
    test_envelope_and_speed_ceiling();
    test_opa_is_rate_limited_and_zoom_follows_energy();
    test_path_dwell_and_hysteresis();
    test_snapshot_restore_is_exact();
    test_long_run_stability();
    test_unavailable_bands_degrade_cleanly();
    test_fade_does_not_wake_the_seat();

    CHECK(nest_rhythm_flight_selfcheck(), "module selfcheck returned FAIL");

    printf("\n%d checks, %d failures\n", s_checks, s_failures);
    return s_failures == 0 ? 0 : 1;
}
