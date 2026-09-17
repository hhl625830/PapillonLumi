#include "nest_page_manager.h"

#include "esp_log.h"
#include "nest_ui.h"

static const char *TAG = "nest_page_mgr";

static nest_page_t s_page = NEST_PAGE_TIME;
static transition_context_t s_context = {
    .from = NEST_PAGE_TIME,
    .to = NEST_PAGE_TIME,
    .progress_permille = NEST_PAGE_PROGRESS_PERMILLE_FULL,
    .velocity_px_s = 0,
    .interrupted = false,
    .reversed = false,
};
/* Last stepping direction, used to flag a gesture that turns back. */
static int8_t s_last_direction = 0;

void nest_page_manager_init(void)
{
    s_page = nest_ui_get_page();
    s_context.from = s_page;
    s_context.to = s_page;
    s_context.progress_permille = NEST_PAGE_PROGRESS_PERMILLE_FULL;
    s_context.velocity_px_s = 0;
    s_context.interrupted = false;
    s_context.reversed = false;
    s_last_direction = 0;
    ESP_LOGI(TAG, "page manager ready on %s", nest_page_name(s_page));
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

/* Commits `to` and records the context.
 *
 * The commit is still instantaneous - exactly what the old in-UI paging helper
 * did before this module existed. That is deliberate: this batch moves the
 * *ownership* of paging, not the animation. An interruptible transition engine
 * will later read s_context and interpolate instead of cutting, but until it
 * lands, paging must stay as reliable as it is today. */
static void commit_page(nest_page_t to, const transition_context_t *gesture, int8_t direction)
{
    s_context.from = s_page;
    s_context.to = to;
    s_context.progress_permille = gesture ? gesture->progress_permille : NEST_PAGE_PROGRESS_PERMILLE_FULL;
    s_context.velocity_px_s = gesture ? gesture->velocity_px_s : 0;
    s_context.interrupted = gesture ? gesture->interrupted : false;
    /* Reversed either by the caller's own flag or by stepping back against the
     * direction of the previous gesture. */
    s_context.reversed = (gesture && gesture->reversed) ||
                         (s_last_direction != 0 && direction != 0 && direction == -s_last_direction);

    s_page = to;
    if (direction != 0) {
        s_last_direction = direction;
    }

    ESP_LOGI(TAG, "%s -> %s (progress=%d velocity=%d interrupted=%d reversed=%d)", nest_page_name(s_context.from),
             nest_page_name(s_context.to), s_context.progress_permille, s_context.velocity_px_s,
             (int)s_context.interrupted, (int)s_context.reversed);

    nest_ui_set_page(to);
}

bool nest_page_manager_request_next_ex(int8_t direction, const transition_context_t *gesture)
{
    if (direction == 0) {
        return false;
    }

    int16_t index = (int16_t)s_page + (direction > 0 ? 1 : -1);
    if (index < 0) {
        index = (int16_t)NEST_PAGE_COUNT - 1;
    } else if (index >= (int16_t)NEST_PAGE_COUNT) {
        index = 0;
    }

    commit_page((nest_page_t)index, gesture, direction);
    return true;
}

bool nest_page_manager_request_next(int8_t direction)
{
    return nest_page_manager_request_next_ex(direction, NULL);
}

bool nest_page_manager_request_page(nest_page_t page)
{
    if (page >= NEST_PAGE_COUNT) {
        ESP_LOGW(TAG, "request page out of range: %d", (int)page);
        return false;
    }

    /* A direct jump carries no gesture and is never a reversal. */
    commit_page(page, NULL, 0);
    return true;
}

const transition_context_t *nest_page_manager_context(void)
{
    return &s_context;
}
