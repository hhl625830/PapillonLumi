/* Host unit test for the white butterflies' living constellation (T29 §5).
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
 *      scripts/test_nest_rhythm_orbit.c main/nest_rhythm_orbit.c \
 *      main/nest_rhythm_layout.c main/nest_rhythm_flight.c -lm \
 *      -o /tmp/ht_rhythm_orbit
 *
 * The three things this file is for, each of which is a rule the product states
 * and a renderer would happily break:
 *
 *   1. music cannot move a white butterfly (§24-24 L-A). Same timestamp, same
 *      geometry, whatever the audio says.
 *   2. the whites do not follow the beat (§5.1). Onset is not even an input -
 *      this test proves the consequence: two runs differing only in onset are
 *      identical.
 *   3. group synchrony never reaches full alignment, and it is capped in the
 *      ENCODING, not requested of callers (T30 §4.2). Sending 255 on the wire
 *      must produce 0.35, not 1.0.
 */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nest_rhythm_orbit.h"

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

#define TICK_MS 80u

static nest_rhythm_orbit_input_t quiet_galaxy(void)
{
    nest_rhythm_orbit_input_t in;
    memset(&in, 0, sizeof(in));
    in.dt_ms = TICK_MS;
    in.group_sync_permille = 0u;
    in.life_intensity = 0u;
    in.emotion = NEST_RHYTHM_EMOTION_CALM;
    return in;
}

static nest_rhythm_orbit_context_t full_house(void)
{
    nest_rhythm_orbit_context_t ctx;
    ctx.day_phase_permille = 0xFFFFu;
    ctx.season_spread = 128u;
    ctx.butterfly_count = NEST_RHYTHM_ORBIT_SLOT_COUNT;
    return ctx;
}

/* The single most important assertion in this file. */
static void test_music_cannot_move_a_white_butterfly(void)
{
    printf("test_music_cannot_move_a_white_butterfly\n");
    nest_rhythm_orbit_node_t silent[NEST_RHYTHM_ORBIT_SLOT_COUNT];
    nest_rhythm_orbit_node_t loud[NEST_RHYTHM_ORBIT_SLOT_COUNT];

    nest_rhythm_orbit_reset();
    nest_rhythm_orbit_input_t quiet = quiet_galaxy();
    nest_rhythm_orbit_context_t ctx = full_house();
    for (int i = 0; i < 200; ++i) {
        (void)nest_rhythm_orbit_step((uint32_t)(i * TICK_MS), &quiet, &ctx);
    }
    for (uint8_t s = 0; s < NEST_RHYTHM_ORBIT_SLOT_COUNT; ++s) {
        CHECK(nest_rhythm_orbit_node(s, &silent[s]), "node %u unreadable",
              (unsigned)s);
    }

    nest_rhythm_orbit_reset();
    nest_rhythm_orbit_input_t loud_in = quiet_galaxy();
    loud_in.group_sync_permille = 1000u;
    loud_in.life_intensity = 255u;
    loud_in.emotion = NEST_RHYTHM_EMOTION_PEAK;
    for (int i = 0; i < 200; ++i) {
        (void)nest_rhythm_orbit_step((uint32_t)(i * TICK_MS), &loud_in, &ctx);
    }
    for (uint8_t s = 0; s < NEST_RHYTHM_ORBIT_SLOT_COUNT; ++s) {
        CHECK(nest_rhythm_orbit_node(s, &loud[s]), "node %u unreadable",
              (unsigned)s);
    }

    for (uint8_t s = 0; s < NEST_RHYTHM_ORBIT_SLOT_COUNT; ++s) {
        CHECK(silent[s].x == loud[s].x && silent[s].y == loud[s].y,
              "slot %02u moved from %d,%d to %d,%d when the music got loud - "
              "position is L-A and music must not touch it",
              (unsigned)(s + 1U), silent[s].x, silent[s].y, loud[s].x,
              loud[s].y);
    }
    printf("  identical geometry with the room silent and at full climax\n");
}

/* The encoding, not a request. */
static void test_k_sync_is_capped_by_the_encoding(void)
{
    printf("test_k_sync_is_capped_by_the_encoding\n");
    CHECK(nest_rhythm_orbit_k_sync_permille(0u) == 0u, "0 on the wire is not 0");
    const uint16_t full = nest_rhythm_orbit_k_sync_permille(1000u);
    CHECK(full == NEST_RHYTHM_ORBIT_K_SYNC_MAX_PERMILLE,
          "255 on the wire produced %u permille, want %u - the whole point is "
          "that it never reaches 1000",
          (unsigned)full, (unsigned)NEST_RHYTHM_ORBIT_K_SYNC_MAX_PERMILLE);
    CHECK(full < 1000u, "the wire can express full alignment - it must not");
    const uint16_t half = nest_rhythm_orbit_k_sync_permille(500u);
    CHECK(half <= full && half > 0u, "half scale gave %u", (unsigned)half);
    CHECK(nest_rhythm_orbit_k_sync_permille(9999u) ==
              NEST_RHYTHM_ORBIT_K_SYNC_MAX_PERMILLE,
          "an out-of-range wire value was not clamped");
    CHECK(NEST_RHYTHM_ORBIT_DISPLACEMENT_K_SYNC_PERMILLE == 0u,
          "displacement synchrony is switched on - T29 §24-18 forbids it");
    printf("  255 -> %u permille (0.%02u), displacement channel %u\n",
           (unsigned)full, (unsigned)(full / 10u),
           (unsigned)NEST_RHYTHM_ORBIT_DISPLACEMENT_K_SYNC_PERMILLE);
}

/* "Phase convergence, not everyone flashing together" (§5.2): the group gets
 * tighter but the spread never collapses to zero. */
static void test_group_never_fully_aligns(void)
{
    printf("test_group_never_fully_aligns\n");
    nest_rhythm_orbit_reset();
    nest_rhythm_orbit_input_t in = quiet_galaxy();
    nest_rhythm_orbit_context_t ctx = full_house();
    in.life_intensity = 255u;
    in.emotion = NEST_RHYTHM_EMOTION_PEAK;
    in.group_sync_permille = 1000u;

    double worst_spread = 1e9;
    double best_spread = 0.0;
    for (int i = 0; i < 400; ++i) {
        (void)nest_rhythm_orbit_step((uint32_t)(i * TICK_MS), &in, &ctx);
        double sum = 0.0;
        for (uint8_t s = 0; s < NEST_RHYTHM_ORBIT_SLOT_COUNT; ++s) {
            nest_rhythm_orbit_node_t n;
            CHECK(nest_rhythm_orbit_node(s, &n), "node unreadable");
            sum += (double)n.breath_permille / 1000.0;
        }
        const double mean = sum / (double)NEST_RHYTHM_ORBIT_SLOT_COUNT;
        double variance = 0.0;
        for (uint8_t s = 0; s < NEST_RHYTHM_ORBIT_SLOT_COUNT; ++s) {
            nest_rhythm_orbit_node_t n;
            (void)nest_rhythm_orbit_node(s, &n);
            const double d = (double)n.breath_permille / 1000.0 - mean;
            variance += d * d;
        }
        const double spread = sqrt(variance / (double)NEST_RHYTHM_ORBIT_SLOT_COUNT);
        if (spread < worst_spread) {
            worst_spread = spread;
        }
        if (spread > best_spread) {
            best_spread = spread;
        }
    }
    /* At full synchrony the group is tighter than it ever is at rest, but it
     * must never become one object. */
    CHECK(worst_spread > 0.02,
          "at full synchrony the nine breaths are within %.3f of each other - "
          "that is nine lamps, not a galaxy",
          worst_spread);
    printf("  breath spread at full synchrony: %.3f (never below 0.02)\n",
           worst_spread);
}

/* Five states, and the state the group is in must follow the emotion the L2
 * arbiter broadcast - never a local opinion. */
static void test_states_follow_the_broadcast(void)
{
    printf("test_states_follow_the_broadcast\n");
    nest_rhythm_orbit_reset();
    nest_rhythm_orbit_input_t in = quiet_galaxy();
    nest_rhythm_orbit_context_t ctx = full_house();

    bool seen[5] = {false};
    seen[nest_rhythm_orbit_state()] = true;

    in.emotion = NEST_RHYTHM_EMOTION_FLOW;
    in.life_intensity = 120u;
    for (int i = 0; i < 100; ++i) {
        (void)nest_rhythm_orbit_step((uint32_t)(i * TICK_MS), &in, &ctx);
        seen[nest_rhythm_orbit_state()] = true;
    }
    CHECK(nest_rhythm_orbit_state() == NEST_RHYTHM_ORBIT_FLOW ||
              nest_rhythm_orbit_state() == NEST_RHYTHM_ORBIT_AWAKE,
          "flowing music left the galaxy in %s",
          nest_rhythm_orbit_state_name(nest_rhythm_orbit_state()));

    in.emotion = NEST_RHYTHM_EMOTION_PEAK;
    in.life_intensity = 255u;
    for (int i = 0; i < 100; ++i) {
        (void)nest_rhythm_orbit_step((uint32_t)(i * TICK_MS), &in, &ctx);
        seen[nest_rhythm_orbit_state()] = true;
    }
    CHECK(nest_rhythm_orbit_state() == NEST_RHYTHM_ORBIT_EXPAND,
          "a climax did not expand the galaxy: %s",
          nest_rhythm_orbit_state_name(nest_rhythm_orbit_state()));

    in.emotion = NEST_RHYTHM_EMOTION_FADE;
    for (int i = 0; i < 40; ++i) {
        (void)nest_rhythm_orbit_step((uint32_t)(i * TICK_MS), &in, &ctx);
        seen[nest_rhythm_orbit_state()] = true;
    }
    CHECK(nest_rhythm_orbit_state() == NEST_RHYTHM_ORBIT_RESTORE,
          "the music ending did not restore the galaxy: %s",
          nest_rhythm_orbit_state_name(nest_rhythm_orbit_state()));

    in.emotion = NEST_RHYTHM_EMOTION_CALM;
    in.life_intensity = 0u;
    for (int i = 0; i < 200; ++i) {
        (void)nest_rhythm_orbit_step((uint32_t)(i * TICK_MS), &in, &ctx);
        seen[nest_rhythm_orbit_state()] = true;
    }
    CHECK(nest_rhythm_orbit_state() == NEST_RHYTHM_ORBIT_ORBIT,
          "a silent room did not settle back to ORBIT: %s",
          nest_rhythm_orbit_state_name(nest_rhythm_orbit_state()));

    CHECK(seen[NEST_RHYTHM_ORBIT_ORBIT], "ORBIT never held");
    CHECK(seen[NEST_RHYTHM_ORBIT_AWAKE], "AWAKE never held");
    CHECK(seen[NEST_RHYTHM_ORBIT_FLOW], "FLOW never held");
    CHECK(seen[NEST_RHYTHM_ORBIT_EXPAND], "EXPAND never held");
    CHECK(seen[NEST_RHYTHM_ORBIT_RESTORE], "RESTORE never held");
    printf("  all five galaxy states reachable from the broadcast alone\n");
}

/* The form follows SEASON and TIME OF DAY, never the music - that split is what
 * lets T29 §5.3 (Form C at the climax) and §24-24 (music cannot move a white
 * butterfly) both hold. It is also rate limited, because a form change is
 * something the room did while nobody was watching. */
static void test_form_follows_season_not_music(void)
{
    printf("test_form_follows_season_not_music\n");
    nest_rhythm_orbit_reset();
    nest_rhythm_orbit_input_t in = quiet_galaxy();
    nest_rhythm_orbit_context_t ctx = full_house();

    /* A climax with a neutral season and no clock: the form must not move. */
    in.emotion = NEST_RHYTHM_EMOTION_PEAK;
    in.life_intensity = 255u;
    for (int i = 0; i < 400; ++i) {
        (void)nest_rhythm_orbit_step((uint32_t)(i * TICK_MS), &in, &ctx);
    }
    const uint16_t neutral = nest_rhythm_orbit_form_permille();
    CHECK(neutral >= 480u && neutral <= 520u,
          "a climax with a neutral season moved the form to %u - the form must "
          "not answer the music",
          (unsigned)neutral);

    /* Summer, midday: the galaxy opens, slowly. */
    nest_rhythm_orbit_reset();
    ctx.day_phase_permille = 500u;
    ctx.season_spread = 255u;
    uint16_t previous = nest_rhythm_orbit_form_permille();
    int largest_step = 0;
    for (int i = 0; i < 1000; ++i) {
        (void)nest_rhythm_orbit_step((uint32_t)(i * TICK_MS), &in, &ctx);
        const uint16_t now = nest_rhythm_orbit_form_permille();
        const int step = abs((int)now - (int)previous);
        if (step > largest_step) {
            largest_step = step;
        }
        previous = now;
    }
    /* 40 permille/s at an 80 ms tick is ~3 permille per tick. A jump of
     * hundreds would be a visible morph. */
    CHECK(largest_step <= 8,
          "the form moved %d permille in one tick - that is an animation, not "
          "a room that rearranged itself",
          largest_step);
    const uint16_t summer = nest_rhythm_orbit_form_permille();
    CHECK(summer > 700u, "summer midday never opened the galaxy: form %u",
          (unsigned)summer);

    /* Winter, midnight: the galaxy gathers. */
    nest_rhythm_orbit_reset();
    ctx.day_phase_permille = 0u;
    ctx.season_spread = 0u;
    for (int i = 0; i < 1000; ++i) {
        (void)nest_rhythm_orbit_step((uint32_t)(i * TICK_MS), &in, &ctx);
    }
    CHECK(nest_rhythm_orbit_form_permille() < 300u,
          "winter midnight never gathered the galaxy: form %u",
          (unsigned)nest_rhythm_orbit_form_permille());
    printf("  neutral %u, summer midday %u, winter midnight %u; step <= %d\n",
           (unsigned)neutral, (unsigned)summer,
           (unsigned)nest_rhythm_orbit_form_permille(), largest_step);
}

/* Fewer than nine butterflies: thinned by angle, not filled in slot order. */
static void test_thinning_below_nine(void)
{
    printf("test_thinning_below_nine\n");
    nest_rhythm_orbit_reset();
    nest_rhythm_orbit_input_t in = quiet_galaxy();
    nest_rhythm_orbit_context_t ctx = full_house();

    for (uint8_t count = 1u; count <= NEST_RHYTHM_ORBIT_SLOT_COUNT; ++count) {
        ctx.butterfly_count = count;
        (void)nest_rhythm_orbit_step(0u, &in, &ctx);
        int present = 0;
        for (uint8_t s = 0; s < NEST_RHYTHM_ORBIT_SLOT_COUNT; ++s) {
            nest_rhythm_orbit_node_t n;
            CHECK(nest_rhythm_orbit_node(s, &n), "node unreadable");
            if (n.present) {
                ++present;
            }
        }
        CHECK(present == (int)count,
              "count %u showed %d butterflies", (unsigned)count, present);
    }

    /* The case the product calls out: three butterflies must not share a wedge. */
    ctx.butterfly_count = 3u;
    (void)nest_rhythm_orbit_step(0u, &in, &ctx);
    nest_rhythm_orbit_node_t nodes[NEST_RHYTHM_ORBIT_SLOT_COUNT];
    for (uint8_t s = 0; s < NEST_RHYTHM_ORBIT_SLOT_COUNT; ++s) {
        (void)nest_rhythm_orbit_node(s, &nodes[s]);
    }
    double smallest = 1e9;
    for (uint8_t a = 0; a < NEST_RHYTHM_ORBIT_SLOT_COUNT; ++a) {
        if (!nodes[a].present) {
            continue;
        }
        for (uint8_t b = a + 1U; b < NEST_RHYTHM_ORBIT_SLOT_COUNT; ++b) {
            if (!nodes[b].present) {
                continue;
            }
            const double d = hypot((double)nodes[a].x - (double)nodes[b].x,
                                   (double)nodes[a].y - (double)nodes[b].y);
            if (d < smallest) {
                smallest = d;
            }
        }
    }
    CHECK(smallest > 73.0,
          "three butterflies sit %.0f px apart - still inside one wedge",
          smallest);
    printf("  three butterflies are %.0f px apart\n", smallest);
}

/* The galaxy has to survive a day of uptime with the day term switched on, and
 * it must never move as one thing. */
static void test_day_long_run(void)
{
    printf("test_day_long_run\n");
    nest_rhythm_orbit_reset();
    nest_rhythm_orbit_input_t in = quiet_galaxy();
    nest_rhythm_orbit_context_t ctx = full_house();
    ctx.day_phase_permille = 0u;
    ctx.season_spread = 255u;

    const float half_diagonal =
        sqrtf(2.0f) * ((float)NEST_RHYTHM_LAYOUT_BUTTERFLY_SIZE_PX / 2.0f);
    double worst_corner = 0.0;
    double worst_gap = 1e9;
    double worst_centre = 1e9;

    /* 24 h at a 5 min step: fine enough to catch the day term, cheap enough to
     * run on every build. */
    for (uint32_t t = 0; t <= 86400000u; t += 300000u) {
        (void)nest_rhythm_orbit_step(t, &in, &ctx);
        for (uint8_t a = 0; a < NEST_RHYTHM_ORBIT_SLOT_COUNT; ++a) {
            nest_rhythm_orbit_node_t na;
            CHECK(nest_rhythm_orbit_node(a, &na), "node unreadable");
            const double dx = (double)na.x -
                              (double)NEST_RHYTHM_LAYOUT_CENTER_X_PX;
            const double dy = (double)na.y -
                              (double)NEST_RHYTHM_LAYOUT_CENTER_Y_PX;
            const double r = sqrt(dx * dx + dy * dy);
            if (r + half_diagonal > worst_corner) {
                worst_corner = r + half_diagonal;
            }
            if (r < worst_centre) {
                worst_centre = r;
            }
            for (uint8_t b = a + 1U; b < NEST_RHYTHM_ORBIT_SLOT_COUNT; ++b) {
                nest_rhythm_orbit_node_t nb;
                (void)nest_rhythm_orbit_node(b, &nb);
                const double gap = hypot((double)na.x - (double)nb.x,
                                         (double)na.y - (double)nb.y);
                if (gap < worst_gap) {
                    worst_gap = gap;
                }
            }
        }
    }
    printf("  24 h: corner %.1f / spacing %.1f / centre %.1f\n", worst_corner,
           worst_gap, worst_centre);
    CHECK(worst_corner <= (double)NEST_RHYTHM_LAYOUT_SAFE_RADIUS_PX,
          "corner %.1f px leaves the glass", worst_corner);
    CHECK(worst_gap >= (double)NEST_RHYTHM_LAYOUT_MIN_SPACING_PX,
          "spacing %.1f px collapses the galaxy", worst_gap);
    CHECK(worst_centre >= (double)NEST_RHYTHM_LAYOUT_MIN_CENTRE_PX,
          "centre distance %.1f px crowds the core butterfly", worst_centre);
}

/* Freeze / restore: leaving and coming back continues the same galaxy. */
static void test_snapshot_restore_is_exact(void)
{
    printf("test_snapshot_restore_is_exact\n");
    nest_rhythm_orbit_reset();
    nest_rhythm_orbit_input_t in = quiet_galaxy();
    nest_rhythm_orbit_context_t ctx = full_house();
    in.emotion = NEST_RHYTHM_EMOTION_FLOW;
    in.life_intensity = 150u;
    for (int i = 0; i < 300; ++i) {
        (void)nest_rhythm_orbit_step((uint32_t)(i * TICK_MS), &in, &ctx);
    }

    nest_rhythm_orbit_node_t before[NEST_RHYTHM_ORBIT_SLOT_COUNT];
    for (uint8_t s = 0; s < NEST_RHYTHM_ORBIT_SLOT_COUNT; ++s) {
        CHECK(nest_rhythm_orbit_node(s, &before[s]), "node unreadable");
    }
    const nest_rhythm_orbit_state_t state_before = nest_rhythm_orbit_state();
    const uint16_t form_before = nest_rhythm_orbit_form_permille();

    nest_rhythm_orbit_snapshot_t snap;
    nest_rhythm_orbit_snapshot(&snap);

    for (int i = 0; i < 300; ++i) {
        (void)nest_rhythm_orbit_step((uint32_t)((300 + i) * TICK_MS), &in, &ctx);
    }
    nest_rhythm_orbit_node_t moved;
    (void)nest_rhythm_orbit_node(0u, &moved);
    CHECK(moved.x != before[0].x || moved.y != before[0].y ||
              moved.breath_permille != before[0].breath_permille,
          "nothing changed - the restore would prove nothing");

    CHECK(nest_rhythm_orbit_restore(&snap), "restore failed");
    for (uint8_t s = 0; s < NEST_RHYTHM_ORBIT_SLOT_COUNT; ++s) {
        nest_rhythm_orbit_node_t after;
        CHECK(nest_rhythm_orbit_node(s, &after), "node unreadable");
        CHECK(after.x == before[s].x && after.y == before[s].y,
              "slot %02u moved across the freeze", (unsigned)(s + 1U));
        CHECK(after.breath_permille == before[s].breath_permille,
              "slot %02u breath drifted", (unsigned)(s + 1U));
        CHECK(after.bright_permille == before[s].bright_permille,
              "slot %02u brightness drifted", (unsigned)(s + 1U));
    }
    CHECK(nest_rhythm_orbit_state() == state_before, "state drifted");
    CHECK(nest_rhythm_orbit_form_permille() == form_before, "form drifted");
    printf("  snapshot -> 300 steps -> restore is field-exact\n");
}

static void test_argument_guards(void)
{
    printf("test_argument_guards\n");
    nest_rhythm_orbit_reset();
    nest_rhythm_orbit_input_t in = quiet_galaxy();
    nest_rhythm_orbit_context_t ctx = full_house();

    CHECK(!nest_rhythm_orbit_step(0u, NULL, &ctx), "NULL input accepted");
    /* A NULL context is legal: it keeps the last one the caller handed down. */
    CHECK(nest_rhythm_orbit_step(0u, &in, NULL), "NULL context rejected");

    nest_rhythm_orbit_node_t node;
    CHECK(!nest_rhythm_orbit_node(NEST_RHYTHM_ORBIT_SLOT_COUNT, &node),
          "out-of-range slot readable");
    CHECK(!nest_rhythm_orbit_node(0u, NULL), "NULL output accepted");

    nest_rhythm_orbit_snapshot_t snap;
    memset(&snap, 0, sizeof(snap));
    CHECK(!nest_rhythm_orbit_restore(&snap), "a zeroed snapshot restored");
    CHECK(!nest_rhythm_orbit_restore(NULL), "NULL snapshot restored");
}

int main(void)
{
    printf("nest_rhythm_orbit host test (T29 §5 Living Constellation)\n\n");
    test_argument_guards();
    test_music_cannot_move_a_white_butterfly();
    test_k_sync_is_capped_by_the_encoding();
    test_group_never_fully_aligns();
    test_states_follow_the_broadcast();
    test_form_follows_season_not_music();
    test_thinning_below_nine();
    test_day_long_run();
    test_snapshot_restore_is_exact();

    CHECK(nest_rhythm_orbit_selfcheck(), "module selfcheck returned FAIL");

    printf("\n%d checks, %d failures\n", s_checks, s_failures);
    return s_failures == 0 ? 0 : 1;
}
