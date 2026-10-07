#include "nest_page_manager.h"

#include <stddef.h>

/* The clock is neither LVGL nor ESP-specific, so it is available on the host
 * as well - which is what lets test_nest_transition drive the manager's own
 * cancel logic instead of hand-arming a clock to test it against. */
#include "nest_transition.h"

#ifdef ESP_PLATFORM
#include "esp_log.h"
#include "nest_ui.h"
#endif

#ifdef ESP_PLATFORM
static const char *TAG = "nest_page_mgr";
#endif

static nest_page_t s_page = NEST_PAGE_TIME;
static transition_context_t s_context = {
    .from_page = NEST_PAGE_TIME,
    .to_page = NEST_PAGE_TIME,
    .direction = NEST_TRANSITION_DIR_NONE,
    .progress_permille = 0,
    .velocity_px_s = 0,
    .phase = NEST_TRANSITION_PHASE_IDLE,
    .interruptible = false,
};

static nest_transition_direction_t transition_direction_from_step(int8_t step)
{
    if (step > 0) {
        return NEST_TRANSITION_DIR_LEFT;
    }
    if (step < 0) {
        return NEST_TRANSITION_DIR_RIGHT;
    }
    return NEST_TRANSITION_DIR_NONE;
}

static int16_t normalize_progress(nest_transition_direction_t direction,
                                  int16_t progress_permille)
{
    int32_t magnitude = progress_permille;
    if (magnitude < 0) {
        magnitude = -magnitude;
    }
    if (magnitude > NEST_PAGE_PROGRESS_PERMILLE_FULL) {
        magnitude = NEST_PAGE_PROGRESS_PERMILLE_FULL;
    }

    if (direction == NEST_TRANSITION_DIR_LEFT) {
        return (int16_t)-magnitude;
    }
    if (direction == NEST_TRANSITION_DIR_RIGHT) {
        return (int16_t)magnitude;
    }
    return 0;
}

void nest_page_manager_init(void)
{
#ifdef ESP_PLATFORM
    s_page = nest_ui_get_page();
#else
    s_page = NEST_PAGE_TIME;
#endif
    s_context.from_page = s_page;
    s_context.to_page = s_page;
    s_context.direction = NEST_TRANSITION_DIR_NONE;
    s_context.progress_permille = 0;
    s_context.velocity_px_s = 0;
    s_context.phase = NEST_TRANSITION_PHASE_IDLE;
    s_context.interruptible = false;
#ifdef ESP_PLATFORM
    ESP_LOGI(TAG, "page manager ready on %s", nest_page_name(s_page));
#endif
}

nest_page_t nest_page_manager_get_page(void)
{
    return s_page;
}

const char *nest_page_name(nest_page_t page)
{
    switch (page) {
    case NEST_PAGE_TIME:
        return "TIME";
    case NEST_PAGE_COSMOS:
        return "COSMOS";
    case NEST_PAGE_NATURE:
        return "NATURE";
    case NEST_PAGE_MUSIC:
        return "MUSIC";
    case NEST_PAGE_RHYTHM:
        return "RHYTHM";
    default:
        return "UNKNOWN";
    }
}

/* T01 migrated the context contract; T02 now installs the clock. The commit is
 * no longer instantaneous: nest_transition_begin() arms the 260 ms engine and
 * nest_ui_set_page() raises the entering page *without* hiding the one being
 * left, so nest_ui_apply_transition() has two live pages to cross-fade. Order
 * matters - the clock must be running before the UI decides what is visible. */
static void commit_page(nest_page_t to, const transition_context_t *gesture,
                        int8_t step)
{
    nest_transition_direction_t direction = transition_direction_from_step(step);
    if (gesture != NULL && gesture->direction != NEST_TRANSITION_DIR_NONE) {
        direction = gesture->direction;
    }

    s_context.from_page = s_page;
    s_context.to_page = to;
    s_context.direction = direction;
    s_context.progress_permille = gesture != NULL
                                      ? normalize_progress(direction,
                                                           gesture->progress_permille)
                                      : normalize_progress(direction,
                                                           NEST_PAGE_PROGRESS_PERMILLE_FULL);
    s_context.velocity_px_s = gesture != NULL ? gesture->velocity_px_s : 0;
    s_context.phase = gesture != NULL &&
                              gesture->phase == NEST_TRANSITION_PHASE_CANCELLED
                          ? NEST_TRANSITION_PHASE_CANCELLED
                          : NEST_TRANSITION_PHASE_COMMITTED;
    s_context.interruptible = gesture != NULL && gesture->interruptible;

    s_page = to;

    /* Every real switch animates, whether a swipe or a programmatic request
     * (RHYTHM's HOLD-3s exit). A same-page commit is a no-op for the clock -
     * arming it with from == to would leave the UI cross-fading a page against
     * itself. s_context.from_page still holds the page being left: it was
     * captured above, before s_page moved on.
     *
     * Deliberately outside the platform guard. The clock is pure computation,
     * and keeping it in there meant no host test could see the manager arm it -
     * the switch contract was only ever exercised on hardware. */
    if (s_context.from_page != to) {
        nest_transition_begin(s_context.from_page, to, direction);
    }

#ifdef ESP_PLATFORM
    ESP_LOGI(TAG,
             "%s -> %s (direction=%d progress=%d velocity=%ld phase=%d interruptible=%d)",
             nest_page_name(s_context.from_page), nest_page_name(s_context.to_page),
             (int)s_context.direction, (int)s_context.progress_permille,
             (long)s_context.velocity_px_s, (int)s_context.phase,
             (int)s_context.interruptible);
    nest_ui_set_page(to);
#endif
}

/* N5 (§10.6): the world list is linear, TIME <-> COSMOS <-> NATURE <-> MUSIC
 * <-> RHYTHM, and it does not wrap. Stepping past either end is not a page
 * change - the caller gives one edge rebound instead. */
bool nest_page_manager_can_step(int8_t direction)
{
    if (direction == 0) {
        return false;
    }
    const int16_t index = (int16_t)s_page + (direction > 0 ? 1 : -1);
    return index >= 0 && index < (int16_t)NEST_PAGE_COUNT;
}

bool nest_page_manager_request_next_ex(int8_t direction,
                                       const transition_context_t *gesture)
{
    if (!nest_page_manager_can_step(direction)) {
#ifdef ESP_PLATFORM
        ESP_LOGD(TAG, "edge of the world list (%s, step=%d): rebound, no page change",
                 nest_page_name(s_page), (int)direction);
#endif
        return false;
    }

    const int16_t index = (int16_t)s_page + (direction > 0 ? 1 : -1);
    commit_page((nest_page_t)index, gesture, direction);
    return true;
}

bool nest_page_manager_request_next(int8_t direction)
{
    return nest_page_manager_request_next_ex(direction, NULL);
}

bool nest_page_manager_request_page(nest_page_t page)
{
    if (page < NEST_PAGE_TIME || page >= NEST_PAGE_COUNT) {
#ifdef ESP_PLATFORM
        ESP_LOGW(TAG, "request page out of range: %d", (int)page);
#endif
        return false;
    }

    commit_page(page, NULL, 0);
    return true;
}

bool nest_page_manager_reverse(void)
{
    if (!nest_transition_reverse()) {
#ifdef ESP_PLATFORM
        ESP_LOGD(TAG, "cancel ignored: nothing running, or past the window");
#endif
        return false;
    }

    const transition_context_t *clock = nest_transition_context();

    /* The clock is unwinding to the page it started from, so that is the world
     * the app layer reports again. nest_ui keeps both participants on screen for
     * the duration and lands on this one when the rewind finishes. */
    s_page = clock->from_page;

    /* Mirror the record so nest_page_manager_context() tells the same story as
     * the clock it was copied from. */
    s_context.from_page = clock->from_page;
    s_context.to_page = clock->to_page;
    s_context.direction = clock->direction;
    s_context.progress_permille = clock->progress_permille;
    s_context.phase = NEST_TRANSITION_PHASE_CANCELLED;
    s_context.interruptible = false;

#ifdef ESP_PLATFORM
    ESP_LOGI(TAG, "cancelled: rewinding to %s", nest_page_name(s_page));
    /* Routed through nest_ui_set_page rather than poking flags, so the world
     * enter/exit hooks still run - a cancelled visit to NATURE or RHYTHM has to
     * stop its timer just as a completed one would. */
    nest_ui_set_page(s_page);
#endif
    return true;
}

const transition_context_t *nest_page_manager_context(void)
{
    return &s_context;
}
