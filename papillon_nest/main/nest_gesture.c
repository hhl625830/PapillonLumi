#include "nest_gesture.h"

#include <string.h>

/* Round screen: the galaxy rotates around its centre, so the tangent a Circular
 * Drag follows is defined by the same centre the layout module uses. */
#define NEST_GESTURE_CENTER_X 180
#define NEST_GESTURE_CENTER_Y 180

/* cos^2(35 deg) * 10000 = 6710. Comparing squared cosines keeps the whole
 * decision in integer arithmetic: no libm, identical results on host and on the
 * ESP32-S3. */
#define NEST_GESTURE_COS_SQ_35_PM 6710

static const nest_gesture_thresholds_t s_thresholds = {
    .recognize_min_px = 24,
    .arc_min_px = 60,
    .step_min_px = 48,
    .swipe_vertical_px = 48,
    .commit_width_px = 108, /* 30% of 360 px, N4 */
    .circular_tangent_max_deg = 35,
    .commit_velocity_px_s = 600,
};

static nest_gesture_event_t s_event;
static bool s_tracking;
static uint16_t s_last_x;
static uint16_t s_last_y;

/* HOLD ladder state. */
static bool s_hold_armed;
static nest_page_t s_hold_page;
static uint16_t s_hold_x;
static uint16_t s_hold_y;
static nest_gesture_verdict_t s_hold_level;
static uint32_t s_hold_last_ms;

static int32_t abs_i32(int32_t value)
{
    return value < 0 ? -value : value;
}

/* |a . b| >= cos(theta) * |a| * |b|, squared to stay integer. Sign of the dot
 * is dropped on purpose: the tangent direction flips with the rotation sense. */
static bool angle_within_deg(int32_t ax, int32_t ay, int32_t bx, int32_t by,
                             int32_t cos_sq_permille)
{
    const int64_t dot = (int64_t)ax * bx + (int64_t)ay * by;
    if (dot == 0) {
        return false;
    }
    const int64_t abs_dot = dot < 0 ? -dot : dot;
    const int64_t na = (int64_t)ax * ax + (int64_t)ay * ay;
    const int64_t nb = (int64_t)bx * bx + (int64_t)by * by;
    if (na == 0 || nb == 0) {
        return false;
    }
    return abs_dot * abs_dot * 10000 >= (int64_t)cos_sq_permille * na * nb;
}

static uint16_t dominant_displacement(int16_t dx, int16_t dy)
{
    const int32_t ax = abs_i32(dx);
    const int32_t ay = abs_i32(dy);
    return (uint16_t)(ax > ay ? ax : ay);
}

void nest_gesture_reset(void)
{
    memset(&s_event, 0, sizeof(s_event));
    s_event.verdict = NEST_GESTURE_NONE;
    s_event.direction = NEST_GESTURE_DIR_NONE;
    s_tracking = false;
    s_last_x = 0;
    s_last_y = 0;
}

const nest_gesture_thresholds_t *nest_gesture_thresholds(void)
{
    return &s_thresholds;
}

const nest_gesture_event_t *nest_gesture_last_event(void)
{
    return &s_event;
}

bool nest_gesture_committed(const nest_gesture_event_t *event)
{
    if (!event) {
        return false;
    }
    if (event->verdict != NEST_GESTURE_PAGE_STEP) {
        return false;
    }
    /* N4: commit on distance OR on flick speed. */
    if (event->displacement >= s_thresholds.commit_width_px) {
        return true;
    }
    return abs_i32(event->velocity_px_s) >= s_thresholds.commit_velocity_px_s;
}

static void begin_tracking(const nest_touch_event_t *event)
{
    s_tracking = true;
    s_event.verdict = NEST_GESTURE_NONE;
    s_event.direction = NEST_GESTURE_DIR_NONE;
    s_event.displacement = 0;
    s_event.arc_px = 0;
    s_event.dx = 0;
    s_event.dy = 0;
    s_event.velocity_px_s = 0;
    /* The driver reports both the origin and the current point; a swipe event
     * arrives with x/y already at the far end, so the origin must come from
     * start_x/start_y or every swipe would measure zero travel. */
    s_event.start_x = event->start_x;
    s_event.start_y = event->start_y;
    s_event.x = event->x;
    s_event.y = event->y;
    s_last_x = event->x;
    s_last_y = event->y;
}

static void refresh_geometry(const nest_touch_event_t *event)
{
    const int32_t dx = (int32_t)event->x - (int32_t)s_event.start_x;
    const int32_t dy = (int32_t)event->y - (int32_t)s_event.start_y;
    s_event.dx = (int16_t)dx;
    s_event.dy = (int16_t)dy;
    s_event.displacement = dominant_displacement(s_event.dx, s_event.dy);
    s_event.x = event->x;
    s_event.y = event->y;

    if (event->duration_ms > 0) {
        const int32_t signed_axis =
            abs_i32(dx) >= abs_i32(dy) ? dx : dy;
        s_event.velocity_px_s = signed_axis * 1000 / (int32_t)event->duration_ms;
    } else {
        s_event.velocity_px_s = 0;
    }

    /* Accumulated travel, not the chord: a Circular Drag can curl back on
     * itself and still have travelled a long way. */
    const int32_t seg_dx = (int32_t)event->x - (int32_t)s_last_x;
    const int32_t seg_dy = (int32_t)event->y - (int32_t)s_last_y;
    const uint32_t seg = (uint32_t)(abs_i32(seg_dx) + abs_i32(seg_dy));
    if (s_event.arc_px + seg > 0xffffu) {
        s_event.arc_px = 0xffffu;
    } else {
        s_event.arc_px = (uint16_t)(s_event.arc_px + seg);
    }
    s_last_x = event->x;
    s_last_y = event->y;
}

/* N1: is the movement close enough to the tangent of the circle it started on? */
static bool is_circular_drag(void)
{
    const int32_t rx = (int32_t)s_event.start_x - NEST_GESTURE_CENTER_X;
    const int32_t ry = (int32_t)s_event.start_y - NEST_GESTURE_CENTER_Y;
    if (rx == 0 && ry == 0) {
        /* Dead centre has no tangent; treat it as a plain swipe. */
        return false;
    }
    /* Tangent is the radius rotated by 90 degrees. */
    const int32_t tx = -ry;
    const int32_t ty = rx;
    return angle_within_deg(s_event.dx, s_event.dy, tx, ty,
                            NEST_GESTURE_COS_SQ_35_PM);
}

static nest_gesture_dir_t direction_from_dx(int16_t dx)
{
    return dx < 0 ? NEST_GESTURE_DIR_LEFT : NEST_GESTURE_DIR_RIGHT;
}

static nest_gesture_verdict_t decide(nest_page_t page)
{
    if (s_event.displacement < s_thresholds.recognize_min_px) {
        return NEST_GESTURE_NONE;
    }

    /* Circular Drag is a COSMOS-only gesture, and it wins over the horizontal
     * swipe because their start directions overlap on a round screen (N1). */
    if (page == NEST_PAGE_COSMOS && s_event.arc_px >= s_thresholds.arc_min_px &&
        is_circular_drag()) {
        return NEST_GESTURE_CIRCULAR_DRAG;
    }

    const int32_t ax = abs_i32(s_event.dx);
    const int32_t ay = abs_i32(s_event.dy);

    /* N1: |dx| >= 48 and clearly dominant over |dy| (1.5x). */
    if (ax >= (int32_t)s_thresholds.step_min_px &&
        ax * 10 >= ay * 15) {
        s_event.direction = direction_from_dx(s_event.dx);
        return NEST_GESTURE_PAGE_STEP;
    }

    /* N2: vertical travel. The verdict is reported for every page; which pages
     * bind meaning to it is the caller's decision, not this module's. */
    if (ay >= (int32_t)s_thresholds.swipe_vertical_px && ay > ax) {
        s_event.direction = s_event.dy < 0 ? NEST_GESTURE_DIR_UP
                                           : NEST_GESTURE_DIR_DOWN;
        return NEST_GESTURE_VERTICAL;
    }

    return NEST_GESTURE_NONE;
}

/* The driver recognises swipes of its own; feed() still has to normalise them
 * into the same event shape so N4 commit works for both paths. */
static void apply_driver_swipe(nest_page_t page, const nest_touch_event_t *event)
{
    s_event.verdict = NEST_GESTURE_NONE;
    s_event.direction = NEST_GESTURE_DIR_NONE;

    switch (event->type) {
    case NEST_TOUCH_EVENT_SWIPE_LEFT:
        s_event.direction = NEST_GESTURE_DIR_LEFT;
        break;
    case NEST_TOUCH_EVENT_SWIPE_RIGHT:
        s_event.direction = NEST_GESTURE_DIR_RIGHT;
        break;
    case NEST_TOUCH_EVENT_SWIPE_UP:
        s_event.direction = NEST_GESTURE_DIR_UP;
        break;
    case NEST_TOUCH_EVENT_SWIPE_DOWN:
        s_event.direction = NEST_GESTURE_DIR_DOWN;
        break;
    default:
        return;
    }

    refresh_geometry(event);

    if (s_event.direction == NEST_GESTURE_DIR_LEFT ||
        s_event.direction == NEST_GESTURE_DIR_RIGHT) {
        /* N5 is decided by the caller (the page manager owns the world list);
         * the geometry owner only reports the step. */
        s_event.verdict = NEST_GESTURE_PAGE_STEP;
        return;
    }

    if (s_event.displacement >= s_thresholds.swipe_vertical_px) {
        s_event.verdict = NEST_GESTURE_VERTICAL;
        return;
    }

    if (page == NEST_PAGE_COSMOS && s_event.arc_px >= s_thresholds.arc_min_px &&
        is_circular_drag()) {
        s_event.verdict = NEST_GESTURE_CIRCULAR_DRAG;
    }
}

nest_gesture_verdict_t nest_gesture_feed(nest_page_t page, const nest_touch_event_t *event)
{
    if (!event || event->type == NEST_TOUCH_EVENT_NONE) {
        return NEST_GESTURE_NONE;
    }

    switch (event->type) {
    case NEST_TOUCH_EVENT_DOWN:
        begin_tracking(event);
        return NEST_GESTURE_NONE;

    case NEST_TOUCH_EVENT_MOVE:
        if (!s_tracking) {
            begin_tracking(event);
        }
        refresh_geometry(event);
        /* Still moving: no verdict yet, the caller can read live geometry. */
        return NEST_GESTURE_NONE;

    case NEST_TOUCH_EVENT_UP:
        if (!s_tracking) {
            begin_tracking(event);
        }
        refresh_geometry(event);
        s_tracking = false;
        s_event.verdict = decide(page);
        return s_event.verdict;

    case NEST_TOUCH_EVENT_SWIPE_LEFT:
    case NEST_TOUCH_EVENT_SWIPE_RIGHT:
    case NEST_TOUCH_EVENT_SWIPE_UP:
    case NEST_TOUCH_EVENT_SWIPE_DOWN:
        if (!s_tracking) {
            begin_tracking(event);
        }
        apply_driver_swipe(page, event);
        s_tracking = false;
        return s_event.verdict;

    default:
        return NEST_GESTURE_NONE;
    }
}

/* ------------------------------------------------------------------ HOLD -- */

void nest_gesture_hold_begin(nest_page_t page, uint16_t x, uint16_t y)
{
    s_hold_armed = true;
    s_hold_page = page;
    s_hold_x = x;
    s_hold_y = y;
    s_hold_level = NEST_GESTURE_NONE;
    s_hold_last_ms = 0;
}

static nest_gesture_verdict_t level_for(nest_page_t page, uint32_t held_ms)
{
    if (held_ms < NEST_GESTURE_HOLD_NOTICE_MS) {
        return NEST_GESTURE_NONE;
    }
    if (held_ms < NEST_GESTURE_HOLD_INTENT_MS) {
        return NEST_GESTURE_HOLD_ARMED;
    }
    /* N3: only RHYTHM binds product meaning to a long press. Every other page
     * stops at INTENT and never produces an action. */
    if (page != NEST_PAGE_RHYTHM) {
        return NEST_GESTURE_HOLD_INTENT;
    }
    if (held_ms < NEST_GESTURE_HOLD_EXIT_MS) {
        return NEST_GESTURE_HOLD_INTENT;
    }
    if (held_ms < NEST_GESTURE_HOLD_DESTRUCTIVE_MS) {
        return NEST_GESTURE_HOLD_EXIT_ARMED;
    }
    return NEST_GESTURE_HOLD_DESTRUCTIVE;
}

bool nest_gesture_hold_poll(nest_page_t page, uint32_t held_ms,
                            nest_gesture_verdict_t *out)
{
    if (!s_hold_armed) {
        return false;
    }
    /* The page is captured at begin(): a hold that started on RHYTHM keeps its
     * 3 s / 5 s semantics even if the world is already on its way out. */
    const nest_gesture_verdict_t level = level_for(s_hold_page, held_ms);
    if (level == NEST_GESTURE_NONE || level == s_hold_level) {
        return false;
    }

    const bool escalated = level > s_hold_level;
    s_hold_level = level;
    s_hold_last_ms = held_ms;
    if (out) {
        *out = level;
    }
    (void)page;
    return escalated;
}

void nest_gesture_hold_end(void)
{
    s_hold_armed = false;
    s_hold_level = NEST_GESTURE_NONE;
    s_hold_last_ms = 0;
}

const char *nest_gesture_verdict_name(nest_gesture_verdict_t verdict)
{
    switch (verdict) {
    case NEST_GESTURE_NONE:
        return "NONE";
    case NEST_GESTURE_PAGE_STEP:
        return "PAGE_STEP";
    case NEST_GESTURE_CIRCULAR_DRAG:
        return "CIRCULAR_DRAG";
    case NEST_GESTURE_VERTICAL:
        return "VERTICAL";
    case NEST_GESTURE_EDGE_REBOUND:
        return "EDGE_REBOUND";
    case NEST_GESTURE_HOLD_ARMED:
        return "HOLD_ARMED";
    case NEST_GESTURE_HOLD_INTENT:
        return "HOLD_INTENT";
    case NEST_GESTURE_HOLD_EXIT_ARMED:
        return "HOLD_EXIT_ARMED";
    case NEST_GESTURE_HOLD_DESTRUCTIVE:
        return "HOLD_DESTRUCTIVE";
    case NEST_GESTURE_HOLD_COMMIT:
        return "HOLD_COMMIT";
    default:
        return "UNKNOWN";
    }
}
