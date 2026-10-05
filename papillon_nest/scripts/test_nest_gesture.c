/* Host unit test for the gesture decision table (N1-N4) and the HOLD ladder
 * (§10.4). Pure C11, no ESP-IDF, no LVGL.
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I scripts/host_stubs -I main \
 *      scripts/test_nest_gesture.c main/nest_gesture.c -o /tmp/t_gesture
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nest_gesture.h"

static int s_checks;
static int s_failures;

static void check(bool condition, const char *what)
{
    ++s_checks;
    if (!condition) {
        ++s_failures;
        printf("  FAIL: %s\n", what);
    } else {
        printf("  ok  : %s\n", what);
    }
}

static void check_eq(long got, long want, const char *what)
{
    ++s_checks;
    if (got != want) {
        ++s_failures;
        printf("  FAIL: %s (got %ld, want %ld)\n", what, got, want);
    } else {
        printf("  ok  : %s = %ld\n", what, got);
    }
}

/* Returns a pointer to a rotating static slot so tests can keep the compact
 * feed(page, &ev(...)) call shape without taking the address of an rvalue. */
#define NEST_GESTURE_TEST_EVENT_SLOTS 8
static nest_touch_event_t s_events[NEST_GESTURE_TEST_EVENT_SLOTS];
static size_t s_event_slot;

static nest_touch_event_t *ev(nest_touch_event_type_t type, uint16_t x, uint16_t y,
                              uint16_t sx, uint16_t sy, uint32_t duration_ms)
{
    nest_touch_event_t *e = &s_events[s_event_slot % NEST_GESTURE_TEST_EVENT_SLOTS];
    ++s_event_slot;
    memset(e, 0, sizeof(*e));
    e->type = type;
    e->x = x;
    e->y = y;
    e->start_x = sx;
    e->start_y = sy;
    e->duration_ms = duration_ms;
    e->points = 1;
    return e;
}

/* ------------------------------------------------------------------- tests */

static void test_below_recognition_is_no_gesture(void)
{
    printf("test_below_recognition_is_no_gesture\n");
    nest_gesture_reset();
    /* V-10: 20 px of travel is not a gesture. */
    nest_gesture_feed(NEST_PAGE_TIME, ev(NEST_TOUCH_EVENT_DOWN, 180, 180, 180, 180, 0));
    nest_gesture_feed(NEST_PAGE_TIME, ev(NEST_TOUCH_EVENT_MOVE, 200, 180, 180, 180, 40));
    const nest_gesture_verdict_t verdict =
        nest_gesture_feed(NEST_PAGE_TIME, ev(NEST_TOUCH_EVENT_UP, 200, 180, 180, 180, 60));
    check_eq((long)verdict, (long)NEST_GESTURE_NONE, "20 px displacement -> NONE");
}

static void test_horizontal_step(void)
{
    printf("test_horizontal_step\n");
    nest_gesture_reset();
    /* V-10: dx=50, dy=10 -> PAGE_STEP (dx >= 48 and > 1.5x dy). */
    nest_gesture_feed(NEST_PAGE_COSMOS, ev(NEST_TOUCH_EVENT_DOWN, 180, 180, 180, 180, 0));
    nest_gesture_feed(NEST_PAGE_COSMOS, ev(NEST_TOUCH_EVENT_MOVE, 230, 190, 180, 180, 30));
    const nest_gesture_verdict_t verdict =
        nest_gesture_feed(NEST_PAGE_COSMOS, ev(NEST_TOUCH_EVENT_UP, 230, 190, 180, 180, 60));

    check_eq((long)verdict, (long)NEST_GESTURE_PAGE_STEP, "dx=50 dy=10 -> PAGE_STEP");
    const nest_gesture_event_t *g = nest_gesture_last_event();
    check_eq((long)g->displacement, 50, "displacement is exposed (N3/N4)");
    check_eq((long)g->direction, (long)NEST_GESTURE_DIR_RIGHT, "direction = RIGHT");
    /* 50 px at 60 ms = 833 px/s, above the 600 px/s flick threshold. */
    check(nest_gesture_committed(g), "N4: committed by velocity");
}

static void test_short_step_needs_velocity(void)
{
    printf("test_short_step_needs_velocity\n");
    nest_gesture_reset();
    /* dx=50 but slow: 50 px in 500 ms = 100 px/s, and 50 px < 108 px. */
    nest_gesture_feed(NEST_PAGE_TIME, ev(NEST_TOUCH_EVENT_DOWN, 180, 180, 180, 180, 0));
    nest_gesture_feed(NEST_PAGE_TIME, ev(NEST_TOUCH_EVENT_MOVE, 230, 180, 180, 180, 300));
    const nest_gesture_verdict_t verdict =
        nest_gesture_feed(NEST_PAGE_TIME, ev(NEST_TOUCH_EVENT_UP, 230, 180, 180, 180, 500));

    check_eq((long)verdict, (long)NEST_GESTURE_PAGE_STEP, "still reported as a step");
    const nest_gesture_event_t *g = nest_gesture_last_event();
    check(!nest_gesture_committed(g), "N4: 50 px @100 px/s rebounds");
    check_eq((long)g->velocity_px_s, 100, "velocity is signed px/s on the dominant axis");
}

static void test_wide_step_commits_on_distance(void)
{
    printf("test_wide_step_commits_on_distance\n");
    nest_gesture_reset();
    nest_gesture_feed(NEST_PAGE_TIME, ev(NEST_TOUCH_EVENT_DOWN, 180, 180, 180, 180, 0));
    nest_gesture_feed(NEST_PAGE_TIME, ev(NEST_TOUCH_EVENT_MOVE, 60, 180, 180, 180, 600));
    const nest_gesture_verdict_t verdict =
        nest_gesture_feed(NEST_PAGE_TIME, ev(NEST_TOUCH_EVENT_UP, 60, 180, 180, 180, 1200));

    check_eq((long)verdict, (long)NEST_GESTURE_PAGE_STEP, "dx=120 -> PAGE_STEP");
    const nest_gesture_event_t *g = nest_gesture_last_event();
    check_eq((long)g->displacement, 120, "displacement >= 108 px (30% of 360)");
    check(nest_gesture_committed(g), "N4: committed by distance despite slow speed");
    check_eq((long)g->direction, (long)NEST_GESTURE_DIR_LEFT, "direction = LEFT");
}

static void test_circular_drag_wins_on_cosmos(void)
{
    printf("test_circular_drag_wins_on_cosmos\n");
    nest_gesture_reset();
    /* V-10: start on the circle at (240,180) - radial +x, tangent +y - and
     * travel 60 px along that tangent. */
    nest_gesture_feed(NEST_PAGE_COSMOS, ev(NEST_TOUCH_EVENT_DOWN, 240, 180, 240, 180, 0));
    nest_gesture_feed(NEST_PAGE_COSMOS, ev(NEST_TOUCH_EVENT_MOVE, 240, 240, 240, 180, 40));
    const nest_gesture_verdict_t verdict =
        nest_gesture_feed(NEST_PAGE_COSMOS, ev(NEST_TOUCH_EVENT_UP, 240, 240, 240, 180, 80));

    check_eq((long)verdict, (long)NEST_GESTURE_CIRCULAR_DRAG,
             "60 px along the tangent -> CIRCULAR_DRAG");
    check_eq((long)nest_gesture_last_event()->arc_px, 60, "arc length accumulated");

    /* The very same gesture outside COSMOS is not a circular drag (N1). */
    nest_gesture_reset();
    nest_gesture_feed(NEST_PAGE_TIME, ev(NEST_TOUCH_EVENT_DOWN, 240, 180, 240, 180, 0));
    nest_gesture_feed(NEST_PAGE_TIME, ev(NEST_TOUCH_EVENT_MOVE, 240, 240, 240, 180, 40));
    const nest_gesture_verdict_t other =
        nest_gesture_feed(NEST_PAGE_TIME, ev(NEST_TOUCH_EVENT_UP, 240, 240, 240, 180, 80));
    check_eq((long)other, (long)NEST_GESTURE_VERTICAL,
             "same travel on TIME is a vertical swipe, not a drag");
}

static void test_circular_drag_needs_arc(void)
{
    printf("test_circular_drag_needs_arc\n");
    nest_gesture_reset();
    /* Tangential but only 30 px: below the 60 px arc threshold. */
    nest_gesture_feed(NEST_PAGE_COSMOS, ev(NEST_TOUCH_EVENT_DOWN, 240, 180, 240, 180, 0));
    nest_gesture_feed(NEST_PAGE_COSMOS, ev(NEST_TOUCH_EVENT_MOVE, 240, 210, 240, 180, 30));
    const nest_gesture_verdict_t verdict =
        nest_gesture_feed(NEST_PAGE_COSMOS, ev(NEST_TOUCH_EVENT_UP, 240, 210, 240, 180, 60));
    /* 30 px is above "recognised" but below every binding: N1 ends in
     * "rebound, no action". */
    check_eq((long)verdict, (long)NEST_GESTURE_NONE,
             "30 px arc: tangential but too short -> NONE (rebound)");
}

static void test_vertical_threshold(void)
{
    printf("test_vertical_threshold\n");
    const nest_gesture_thresholds_t *t = nest_gesture_thresholds();

    nest_gesture_reset();
    nest_gesture_feed(NEST_PAGE_COSMOS, ev(NEST_TOUCH_EVENT_DOWN, 180, 180, 180, 180, 0));
    nest_gesture_feed(NEST_PAGE_COSMOS, ev(NEST_TOUCH_EVENT_MOVE, 180, 228, 180, 180, 40));
    const nest_gesture_verdict_t verdict =
        nest_gesture_feed(NEST_PAGE_COSMOS, ev(NEST_TOUCH_EVENT_UP, 180, 228, 180, 180, 80));
    check_eq((long)verdict, (long)NEST_GESTURE_VERTICAL, "|dy| = 48 -> VERTICAL");
    check(nest_gesture_last_event()->displacement >= t->swipe_vertical_px,
          "vertical judged against threshold.swipe_vertical");
    check_eq((long)nest_gesture_last_event()->direction, (long)NEST_GESTURE_DIR_DOWN,
             "downwards");

    /* Below the threshold: nothing. */
    nest_gesture_reset();
    nest_gesture_feed(NEST_PAGE_COSMOS, ev(NEST_TOUCH_EVENT_DOWN, 180, 180, 180, 180, 0));
    nest_gesture_feed(NEST_PAGE_COSMOS, ev(NEST_TOUCH_EVENT_MOVE, 180, 200, 180, 180, 30));
    const nest_gesture_verdict_t small =
        nest_gesture_feed(NEST_PAGE_COSMOS, ev(NEST_TOUCH_EVENT_UP, 180, 200, 180, 180, 60));
    check_eq((long)small, (long)NEST_GESTURE_NONE, "|dy| = 20 -> NONE (below 24 px)");
}

static void test_driver_swipe_events(void)
{
    printf("test_driver_swipe_events\n");
    nest_gesture_reset();
    const nest_gesture_verdict_t left =
        nest_gesture_feed(NEST_PAGE_TIME, ev(NEST_TOUCH_EVENT_SWIPE_LEFT, 120, 180, 180, 180, 200));
    check_eq((long)left, (long)NEST_GESTURE_PAGE_STEP, "driver SWIPE_LEFT -> PAGE_STEP");
    check(!nest_gesture_committed(nest_gesture_last_event()),
          "60 px @300 px/s rebounds: below both the 108 px and the 600 px/s gate");
    check_eq((long)nest_gesture_last_event()->direction, (long)NEST_GESTURE_DIR_LEFT,
             "direction from the driver event");

    nest_gesture_reset();
    const nest_gesture_verdict_t up =
        nest_gesture_feed(NEST_PAGE_MUSIC, ev(NEST_TOUCH_EVENT_SWIPE_UP, 180, 100, 180, 180, 150));
    check_eq((long)up, (long)NEST_GESTURE_VERTICAL, "driver SWIPE_UP -> VERTICAL");
}

static void test_hold_ladder_rhythm(void)
{
    printf("test_hold_ladder_rhythm\n");
    nest_gesture_reset();
    nest_gesture_hold_begin(NEST_PAGE_RHYTHM, 180, 180);

    nest_gesture_verdict_t out = NEST_GESTURE_NONE;
    check(!nest_gesture_hold_poll(NEST_PAGE_RHYTHM, 200, &out),
          "200 ms: no rung yet");
    check(nest_gesture_hold_poll(NEST_PAGE_RHYTHM, 400, &out), "400 ms: ARMED");
    check_eq((long)out, (long)NEST_GESTURE_HOLD_ARMED, "rung = HOLD_ARMED");
    check(!nest_gesture_hold_poll(NEST_PAGE_RHYTHM, 800, &out),
          "same rung does not re-fire");
    check(nest_gesture_hold_poll(NEST_PAGE_RHYTHM, 1200, &out), "1.2 s: INTENT");
    check_eq((long)out, (long)NEST_GESTURE_HOLD_INTENT, "rung = HOLD_INTENT");
    check(nest_gesture_hold_poll(NEST_PAGE_RHYTHM, 3200, &out), "3.2 s: EXIT_ARMED");
    check_eq((long)out, (long)NEST_GESTURE_HOLD_EXIT_ARMED, "rung = HOLD_EXIT_ARMED");
    check(nest_gesture_hold_poll(NEST_PAGE_RHYTHM, 5100, &out), "5.1 s: DESTRUCTIVE");
    check_eq((long)out, (long)NEST_GESTURE_HOLD_DESTRUCTIVE, "rung = HOLD_DESTRUCTIVE");
    nest_gesture_hold_end();
    check(!nest_gesture_hold_poll(NEST_PAGE_RHYTHM, 6000, &out), "end() disarms");
}

static void test_hold_other_pages_stop_at_intent(void)
{
    printf("test_hold_other_pages_stop_at_intent\n");
    nest_gesture_reset();
    nest_gesture_hold_begin(NEST_PAGE_MUSIC, 180, 180);

    nest_gesture_verdict_t out = NEST_GESTURE_NONE;
    check(nest_gesture_hold_poll(NEST_PAGE_MUSIC, 1200, &out), "1.2 s: INTENT fires once");
    check_eq((long)out, (long)NEST_GESTURE_HOLD_INTENT, "rung = HOLD_INTENT");
    /* V-12: 5 s on a non-RHYTHM page must not escalate further. */
    check(!nest_gesture_hold_poll(NEST_PAGE_MUSIC, 3000, &out), "3 s: no new rung");
    check(!nest_gesture_hold_poll(NEST_PAGE_MUSIC, 5000, &out), "5 s: still no new rung");
    check_eq((long)out, (long)NEST_GESTURE_HOLD_INTENT, "never reaches EXIT_ARMED");
    nest_gesture_hold_end();
}

static void test_thresholds_are_the_frozen_values(void)
{
    printf("test_thresholds_are_the_frozen_values\n");
    const nest_gesture_thresholds_t *t = nest_gesture_thresholds();
    check_eq((long)t->recognize_min_px, 24, "N1 recognize 24 px");
    check_eq((long)t->arc_min_px, 60, "N1 arc 60 px");
    check_eq((long)t->step_min_px, 48, "N1 step 48 px");
    check_eq((long)t->circular_tangent_max_deg, 35, "N1 tangent 35 deg");
    check_eq((long)t->commit_width_px, 108, "N4 30% of 360 px");
    check_eq((long)t->commit_velocity_px_s, 600, "N4 600 px/s");
}

int main(void)
{
    test_below_recognition_is_no_gesture();
    test_horizontal_step();
    test_short_step_needs_velocity();
    test_wide_step_commits_on_distance();
    test_circular_drag_wins_on_cosmos();
    test_circular_drag_needs_arc();
    test_vertical_threshold();
    test_driver_swipe_events();
    test_hold_ladder_rhythm();
    test_hold_other_pages_stop_at_intent();
    test_thresholds_are_the_frozen_values();

    printf("\n%d checks, %d failures\n", s_checks, s_failures);
    if (s_failures == 0) {
        printf("PASS\n");
        return 0;
    }
    printf("FAIL\n");
    return 1;
}
