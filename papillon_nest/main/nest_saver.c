#include "nest_saver.h"

#include <string.h>

/* Per-page idle timers. RHYTHM is initialised but never counted (S1/S2).
 * 5 x uint32 = 20 bytes static, no task, no allocation (AGENTS.md §7.4). */
static uint32_t s_elapsed_ms[NEST_PAGE_COUNT];
static nest_page_t s_page = NEST_PAGE_TIME;
static bool s_active;
static bool s_suspended;

static bool page_can_sleep(nest_page_t page)
{
    /* S1: RHYTHM is the single exception - it is collecting audio and a dark
     * screen would hide that fact. */
    return page < NEST_PAGE_COUNT && page != NEST_PAGE_RHYTHM;
}

void nest_saver_init(void)
{
    memset(s_elapsed_ms, 0, sizeof(s_elapsed_ms));
    s_page = NEST_PAGE_TIME;
    s_active = false;
    s_suspended = false;
}

void nest_saver_notify_page(nest_page_t page)
{
    if (page >= NEST_PAGE_COUNT) {
        return;
    }

    if (page != s_page) {
        /* S2: leaving a world clears its timer, the new one starts from zero. */
        s_elapsed_ms[s_page] = 0;
        s_page = page;
        s_elapsed_ms[page] = 0;
        /* A world switch is user activity: whatever was asleep wakes up. */
        s_active = false;
    }
}

void nest_saver_notify_input(void)
{
    s_elapsed_ms[s_page] = 0;
    s_active = false;
}

void nest_saver_suspend(bool suspended)
{
    s_suspended = suspended;
    if (suspended) {
        /* S4: provisioning must never be interrupted by a screensaver. */
        s_active = false;
        for (size_t i = 0; i < NEST_PAGE_COUNT; ++i) {
            s_elapsed_ms[i] = 0;
        }
    }
}

void nest_saver_wake(void)
{
    s_elapsed_ms[s_page] = 0;
    s_active = false;
}

bool nest_saver_tick(uint32_t dt_ms)
{
    const bool before = s_active;

    if (s_suspended || !page_can_sleep(s_page)) {
        /* Suspended or on RHYTHM: the timer does not advance at all. */
        if (before) {
            s_active = false;
        }
        return false;
    }

    if (s_active) {
        /* Already asleep: nothing to time until the user comes back. */
        return false;
    }

    if (s_elapsed_ms[s_page] + dt_ms < s_elapsed_ms[s_page]) {
        s_elapsed_ms[s_page] = NEST_SAVER_IDLE_MS; /* saturate, never wrap */
    } else {
        s_elapsed_ms[s_page] += dt_ms;
    }

    if (s_elapsed_ms[s_page] >= NEST_SAVER_IDLE_MS) {
        s_active = true;
    }
    return s_active != before;
}

bool nest_saver_active(void)
{
    return s_active;
}

bool nest_saver_suspended(void)
{
    return s_suspended;
}

uint32_t nest_saver_elapsed_ms(nest_page_t page)
{
    if (page >= NEST_PAGE_COUNT) {
        return 0;
    }
    return s_elapsed_ms[page];
}
