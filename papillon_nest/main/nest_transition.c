#include "nest_transition.h"

#include <string.h>

/* Two tasks touch this clock. nest_page_manager's commit_page() arms it from
 * the LVGL task - touch_dispatch_timer_cb runs inside lv_timer_handler - while
 * the app task advances it from the main loop. begin() writes five fields at
 * once, so a tick landing in the middle would advance a half-armed transition
 * and paint a frame from mixed state.
 *
 * The writers therefore share one short critical section. Nothing inside it
 * blocks (ease_out_permille is integer arithmetic), and ESP-IDF's portMUX is
 * the SMP-correct primitive for the two cores.
 *
 * The readers are deliberately left alone: active/weight/zoom/opacity each
 * read a single naturally aligned scalar, so the worst case is one frame drawn
 * from the previous value - invisible next to a 260 ms animation, and cheaper
 * than taking the lock every frame.
 *
 * Host builds compile the section out. scripts/test_nest_transition.c links
 * this file with no FreeRTOS and drives everything from one thread, where there
 * is nothing to race - and the module stays testable because of it. */
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"

static portMUX_TYPE s_clock_lock = portMUX_INITIALIZER_UNLOCKED;
#define CLOCK_LOCK()   taskENTER_CRITICAL(&s_clock_lock)
#define CLOCK_UNLOCK() taskEXIT_CRITICAL(&s_clock_lock)
#else
#define CLOCK_LOCK()   do { } while (0)
#define CLOCK_UNLOCK() do { } while (0)
#endif

/* Cubic ease-out on a permille scale: e(t) = 1 - (1-t)^3. Integer only, so the
 * host test and the firmware produce the same curve to the last permille. */
static int32_t ease_out_permille(uint32_t elapsed_ms, uint32_t total_ms)
{
    if (total_ms == 0U) {
        return NEST_PAGE_PROGRESS_PERMILLE_FULL;
    }
    if (elapsed_ms >= total_ms) {
        return NEST_PAGE_PROGRESS_PERMILLE_FULL;
    }

    const int64_t remaining = (int64_t)(total_ms - elapsed_ms);
    int64_t eased = remaining * remaining * remaining; /* (1-t)^3 * total^3 */
    const int64_t total_cube = (int64_t)total_ms * total_ms * total_ms;
    eased = (eased * NEST_PAGE_PROGRESS_PERMILLE_FULL + total_cube / 2) / total_cube;
    return NEST_PAGE_PROGRESS_PERMILLE_FULL - (int32_t)eased;
}

static transition_context_t s_context;
static bool s_active;
/* T3: the clock is unwinding towards where it started rather than advancing. */
static bool s_rewinding;
static uint32_t s_elapsed_ms;
static uint32_t s_cooldown_ms;
/* Which way the pages physically travel.
 *
 * This is NOT s_context.direction, and it must not be: nest_transition_reverse
 * flips that one, because after a cancel the switch it describes now runs the
 * other way. But the clock does not run the other way - it retraces. A slide
 * keyed on s_context.direction would therefore teleport both pages to the
 * opposite side of the panel in the single frame the cancel lands in (-141 px
 * jumping to +141 px), which is the exact discontinuity T3 exists to avoid.
 * The zoom it replaced never read direction at all, which is why this only
 * became visible now. */
static bool s_slide_forward;

void nest_transition_init(void)
{
    CLOCK_LOCK();
    memset(&s_context, 0, sizeof(s_context));
    s_context.phase = NEST_TRANSITION_PHASE_IDLE;
    s_context.direction = NEST_TRANSITION_DIR_NONE;
    s_active = false;
    s_rewinding = false;
    s_elapsed_ms = 0;
    s_cooldown_ms = 0;
    s_slide_forward = true;
    CLOCK_UNLOCK();
}

void nest_transition_begin(nest_page_t from, nest_page_t to,
                           nest_transition_direction_t direction)
{
    CLOCK_LOCK();
    s_slide_forward = direction == NEST_TRANSITION_DIR_LEFT;
    s_context.from_page = from;
    s_context.to_page = to;
    s_context.direction = direction;
    s_context.progress_permille = 0;
    s_context.velocity_px_s = 0;
    s_context.phase = NEST_TRANSITION_PHASE_SETTLING;
    s_context.interruptible = true;
    s_active = true;
    s_rewinding = false;
    s_elapsed_ms = 0;
    s_cooldown_ms = 0;
    CLOCK_UNLOCK();
}

bool nest_transition_tick(uint32_t dt_ms)
{
    bool running;

    CLOCK_LOCK();
    if (s_cooldown_ms > 0U) {
        s_cooldown_ms = dt_ms >= s_cooldown_ms ? 0U : s_cooldown_ms - dt_ms;
    }

    if (!s_active) {
        running = false;
    } else if (s_rewinding) {
        /* T3 cancel. The clock unwinds at the speed it was wound up, so a
         * cancelled switch takes as long going back as it had come forward.
         * progress and zoom are read off this one number, which is why
         * retracing elapsed keeps both continuous: restarting
         * the run in the other direction would snap every one of them in the
         * frame it happened, and re-seating elapsed by mirroring it would do the
         * same thing more subtly. */
        s_elapsed_ms = dt_ms >= s_elapsed_ms ? 0U : s_elapsed_ms - dt_ms;
        s_context.progress_permille =
            (int16_t)ease_out_permille(s_elapsed_ms, NEST_TRANSITION_DURATION_MS);

        if (s_elapsed_ms == 0U) {
            /* Back where it started, so the origin page is the one on screen.
             * The phase was already marked CANCELLED when the cancel was
             * accepted - weight() and opacity() read it to decide which page
             * the idle state belongs to. */
            s_active = false;
            s_rewinding = false;
            s_cooldown_ms = NEST_TRANSITION_COOLDOWN_MS;
            running = false;
        } else {
            running = true;
        }
    } else {
        s_elapsed_ms += dt_ms;
        s_context.progress_permille =
            (int16_t)ease_out_permille(s_elapsed_ms, NEST_TRANSITION_DURATION_MS);

        if (s_elapsed_ms >= NEST_TRANSITION_DURATION_MS) {
            s_context.progress_permille = NEST_PAGE_PROGRESS_PERMILLE_FULL;
            s_context.phase = s_context.phase == NEST_TRANSITION_PHASE_CANCELLED
                                  ? NEST_TRANSITION_PHASE_CANCELLED
                                  : NEST_TRANSITION_PHASE_COMMITTED;
            s_active = false;
            s_cooldown_ms = NEST_TRANSITION_COOLDOWN_MS;
            running = false;
        } else {
            running = true;
        }
    }
    CLOCK_UNLOCK();

    return running;
}

bool nest_transition_active(void)
{
    return s_active;
}

bool nest_transition_reverse(void)
{
    bool accepted = false;

    CLOCK_LOCK();
    /* Unwinding an unwind is not a thing: a second reverse during the rewind
     * would only start re-running the switch the user just asked to undo. The
     * window is the first half of the run, counted in *elapsed time* rather than
     * in eased progress - ease-out is front-loaded and crosses half its travel
     * 54 ms into the 260 ms, and a reverse gesture cannot arrive inside that
     * (nest_gesture only emits a step on release), so keying on progress would
     * make the whole feature unreachable. Half the time is 130 ms. */
    if (s_active && !s_rewinding && s_context.interruptible &&
        s_elapsed_ms * NEST_PAGE_PROGRESS_PERMILLE_FULL <
            NEST_TRANSITION_DURATION_MS *
                NEST_TRANSITION_REVERSE_BOUNDARY_PERMILLE) {
        /* from and to deliberately keep their roles. Swapping them would ask
         * zoom to start a fresh animation with the origin page cast as the
         * arriving one, which is exactly the flash this design avoids. */
        s_context.phase = NEST_TRANSITION_PHASE_CANCELLED;
        s_context.direction = s_context.direction == NEST_TRANSITION_DIR_LEFT
                                  ? NEST_TRANSITION_DIR_RIGHT
                                  : NEST_TRANSITION_DIR_LEFT;
        s_rewinding = true;
        accepted = true;
    }
    CLOCK_UNLOCK();

    return accepted;
}

bool nest_transition_input_locked(void)
{
    /* T4: the whole SETTLING phase plus the 80 ms that follow. */
    return s_active || s_cooldown_ms > 0U;
}

/* The world the idle state belongs to. A switch that ran to completion rests on
 * its target; one cancelled under T3 rests on the page it started from, because
 * the clock unwound back to the beginning instead of arriving. Without this the
 * idle state would still name to_page and hand full strength to the world the
 * user just asked to stay away from. */
static nest_page_t idle_page(void)
{
    return s_context.phase == NEST_TRANSITION_PHASE_CANCELLED ? s_context.from_page
                                                              : s_context.to_page;
}

uint16_t nest_transition_weight(nest_page_t page)
{
    if (!s_active) {
        return page == idle_page() ? NEST_PAGE_PROGRESS_PERMILLE_FULL : 0;
    }
    if (page == s_context.from_page) {
        return (uint16_t)(NEST_PAGE_PROGRESS_PERMILLE_FULL -
                          s_context.progress_permille);
    }
    if (page == s_context.to_page) {
        return (uint16_t)s_context.progress_permille;
    }
    return 0;
}

int16_t nest_transition_progress_permille(void)
{
    return s_context.progress_permille;
}

const transition_context_t *nest_transition_context(void)
{
    return &s_context;
}

int16_t nest_transition_offset_x(nest_page_t page)
{
    if (!s_active) {
        return 0;
    }
    /* One number drives both pages, so they cannot drift apart and leave a
     * seam: the leaving page reaches the far edge in the same frame the
     * arriving one reaches 0. */
    const int32_t travel = (int32_t)NEST_TRANSITION_SLIDE_PX *
                           s_context.progress_permille / NEST_PAGE_PROGRESS_PERMILLE_FULL;

    if (page == s_context.from_page) {
        /* A forward (leftward) step: the old page leaves to the left. */
        return (int16_t)(s_slide_forward ? -travel : travel);
    }
    if (page == s_context.to_page) {
        /* The arriving page enters from the opposite side, one screen away. */
        const int32_t enter = (int32_t)NEST_TRANSITION_SLIDE_PX - travel;
        return (int16_t)(s_slide_forward ? enter : -enter);
    }
    return 0;
}

uint8_t nest_transition_opacity(nest_page_t page)
{
    if (!s_active) {
        return page == idle_page() ? 255 : 0;
    }
    /* Keep both page layers opaque during the zoom. Fading one full-screen
     * page over another blends two different scenes and reads as a transient
     * shadow/ghost; T19 records the product-approved change to T6. */
    return (page == s_context.from_page || page == s_context.to_page) ? 255 : 0;
}
