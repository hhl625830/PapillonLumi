#pragma once

/* L4 APP: gesture geometry (N1-N4) and the HOLD state machine (§10.4).
 *
 * Every threshold lives here. nest_touch (L0) only reports raw events and must
 * never learn that COSMOS exists; the worlds only receive an already-decided
 * verdict. This module depends on nothing but the C standard library and the
 * touch event type, so the whole decision table is host-testable
 * (scripts/test_nest_gesture.c).
 *
 * Source of truth: manual §10.1-§10.4, §10.6 (N1-N5), §10.9 (T1-T6).
 */

#include <stdbool.h>
#include <stdint.h>

#include "nest_page_state.h"
#include "nest_touch.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NEST_GESTURE_NONE = 0,
    NEST_GESTURE_PAGE_STEP,           /* horizontal swipe -> world switch */
    NEST_GESTURE_CIRCULAR_DRAG,       /* COSMOS only: rotate the galaxy */
    NEST_GESTURE_VERTICAL,            /* COSMOS Focus only: life state (N2) */
    NEST_GESTURE_EDGE_REBOUND,        /* N5: linear list, no wrap */
    NEST_GESTURE_HOLD_ARMED,          /* >= NOTICE */
    NEST_GESTURE_HOLD_INTENT,         /* ~1 s */
    NEST_GESTURE_HOLD_EXIT_ARMED,     /* RHYTHM 3 s */
    NEST_GESTURE_HOLD_DESTRUCTIVE,    /* RHYTHM 5 s */
    NEST_GESTURE_HOLD_COMMIT,
} nest_gesture_verdict_t;

typedef enum {
    NEST_GESTURE_DIR_NONE = 0,
    NEST_GESTURE_DIR_LEFT,
    NEST_GESTURE_DIR_RIGHT,
    NEST_GESTURE_DIR_UP,
    NEST_GESTURE_DIR_DOWN,
} nest_gesture_dir_t;

/* Everything a consumer needs to act on a gesture. `displacement` is the
 * absolute travel along the dominant axis in px - N3 (HOLD slop), N4 (commit)
 * and the RHYTHM HOLD exit (§8.8) all read it, so it is part of the event and
 * not something every caller has to recompute from x/start_x. */
typedef struct {
    nest_gesture_verdict_t verdict;
    nest_gesture_dir_t direction;
    uint16_t displacement;      /* px, dominant axis */
    uint16_t arc_px;            /* accumulated travel, for Circular Drag */
    int16_t dx;
    int16_t dy;
    int32_t velocity_px_s;      /* signed, dominant axis */
    uint16_t x;
    uint16_t y;
    uint16_t start_x;
    uint16_t start_y;
} nest_gesture_event_t;

/* N1 thresholds, in one place (§10.6). */
typedef struct {
    uint16_t recognize_min_px;      /* below this, nothing is a gesture */
    uint16_t arc_min_px;            /* Circular Drag needs this much travel */
    uint16_t step_min_px;           /* |dx| for a world step */
    uint16_t swipe_vertical_px;     /* |dy| for a vertical swipe (N2) */
    uint16_t commit_width_px;       /* N4: 30% of the 360 px round screen */
    uint16_t circular_tangent_max_deg;
    int32_t commit_velocity_px_s;   /* N4: flick speed */
} nest_gesture_thresholds_t;

/* HOLD ladder (§10.4). NOTICE is deliberately below INTENT: it only arms the
 * machine, it never produces an action. */
#define NEST_GESTURE_HOLD_NOTICE_MS      350
#define NEST_GESTURE_HOLD_INTENT_MS     1000
#define NEST_GESTURE_HOLD_EXIT_MS       3000   /* RHYTHM: leave to MUSIC */
#define NEST_GESTURE_HOLD_DESTRUCTIVE_MS 5000  /* RHYTHM: closing ritual */

void nest_gesture_reset(void);
const nest_gesture_thresholds_t *nest_gesture_thresholds(void);

/* Feed one raw touch event. Returns the verdict for this event; NEST_GESTURE_NONE
 * means "no gesture" (or "still tracking"). The full geometry is available
 * through nest_gesture_last_event(). */
nest_gesture_verdict_t nest_gesture_feed(nest_page_t page, const nest_touch_event_t *event);

/* Geometry of the last recognised gesture. Never NULL. */
const nest_gesture_event_t *nest_gesture_last_event(void);

/* N4: is the gesture decisive enough to commit (or did it fall back)? */
bool nest_gesture_committed(const nest_gesture_event_t *event);

/* §10.4 HOLD ladder. begin() arms on a press, poll() reports each new rung once
 * (returns true only on an escalation), end() disarms. Only RHYTHM binds the
 * 3 s / 5 s semantics; every other page escalates to HOLD_INTENT and no further
 * (N3), which is why poll() also needs the page. */
void nest_gesture_hold_begin(nest_page_t page, uint16_t x, uint16_t y);
bool nest_gesture_hold_poll(nest_page_t page, uint32_t held_ms, nest_gesture_verdict_t *out);
void nest_gesture_hold_end(void);

const char *nest_gesture_verdict_name(nest_gesture_verdict_t verdict);

#ifdef __cplusplus
}
#endif
