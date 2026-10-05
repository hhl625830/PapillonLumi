/* Host unit test for the screensaver arbitration (S1-S6, manual §10.7).
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
 *      scripts/test_nest_saver.c main/nest_saver.c -o /tmp/t_saver
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "nest_saver.h"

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

static void tick_seconds(uint32_t seconds)
{
    /* 20 ms steps: the main loop period is 5 ms, 20 ms keeps the test short. */
    for (uint32_t i = 0; i < seconds * 50u; ++i) {
        (void)nest_saver_tick(20);
    }
}

/* ------------------------------------------------------------------- tests */

static void test_idle_timeout_per_page(void)
{
    printf("test_idle_timeout_per_page\n");
    /* S1: TIME, COSMOS, NATURE and MUSIC all sleep after 5 minutes. */
    const nest_page_t pages[4] = {NEST_PAGE_TIME, NEST_PAGE_COSMOS,
                                  NEST_PAGE_NATURE, NEST_PAGE_MUSIC};
    for (size_t i = 0; i < 4; ++i) {
        nest_saver_init();
        nest_saver_notify_page(pages[i]);
        tick_seconds(200);
        check(!nest_saver_active(), "200 s is not yet idle");
        tick_seconds(101);
        check(nest_saver_active(), "301 s without input -> asleep");
    }
}

static void test_rhythm_never_sleeps(void)
{
    printf("test_rhythm_never_sleeps\n");
    nest_saver_init();
    nest_saver_notify_page(NEST_PAGE_RHYTHM);
    tick_seconds(900); /* 15 minutes */
    check(!nest_saver_active(), "S1: RHYTHM never enters the screensaver");
    check_eq((long)nest_saver_elapsed_ms(NEST_PAGE_RHYTHM), 0,
             "S2: RHYTHM is not timed at all");
}

static void test_switch_resets_and_input_resets(void)
{
    printf("test_switch_resets_and_input_resets\n");
    nest_saver_init();
    nest_saver_notify_page(NEST_PAGE_TIME);
    tick_seconds(200);
    check_eq((long)nest_saver_elapsed_ms(NEST_PAGE_TIME), 200000,
             "TIME counted 200 s");

    /* S2: leaving a world clears its timer. */
    nest_saver_notify_page(NEST_PAGE_NATURE);
    check_eq((long)nest_saver_elapsed_ms(NEST_PAGE_TIME), 0, "old page cleared");
    check_eq((long)nest_saver_elapsed_ms(NEST_PAGE_NATURE), 0, "new page starts at 0");

    tick_seconds(100);
    check_eq((long)nest_saver_elapsed_ms(NEST_PAGE_NATURE), 100000,
             "NATURE counted 100 s");

    /* S2: any input resets the current page. */
    nest_saver_notify_input();
    check_eq((long)nest_saver_elapsed_ms(NEST_PAGE_NATURE), 0, "input resets");
}

static void test_wake_and_change_edge(void)
{
    printf("test_wake_and_change_edge\n");
    nest_saver_init();
    nest_saver_notify_page(NEST_PAGE_MUSIC);
    tick_seconds(301);
    check(nest_saver_active(), "asleep");

    /* tick() only reports an edge; while asleep it stays quiet. */
    check(!nest_saver_tick(20), "no edge while nothing changes");

    nest_saver_wake();
    check(!nest_saver_active(), "S4: wake() clears the asleep state");
    check_eq((long)nest_saver_elapsed_ms(NEST_PAGE_MUSIC), 0, "wake resets the timer");
}

static void test_suspend_freezes(void)
{
    printf("test_suspend_freezes\n");
    nest_saver_init();
    nest_saver_notify_page(NEST_PAGE_TIME);
    nest_saver_suspend(true);
    check(nest_saver_suspended(), "suspended");
    tick_seconds(600);
    check(!nest_saver_active(), "S4: no screensaver while suspended");
    check_eq((long)nest_saver_elapsed_ms(NEST_PAGE_TIME), 0,
             "suspended timers do not advance");

    nest_saver_suspend(false);
    tick_seconds(301);
    check(nest_saver_active(), "after resume the timer runs again");
}

static void test_suspend_wakes_immediately(void)
{
    printf("test_suspend_wakes_immediately\n");
    nest_saver_init();
    nest_saver_notify_page(NEST_PAGE_COSMOS);
    tick_seconds(301);
    check(nest_saver_active(), "asleep before provisioning starts");
    nest_saver_suspend(true);
    check(!nest_saver_active(), "S4: provisioning wakes the screen");
}

static void test_page_switch_wakes(void)
{
    printf("test_page_switch_wakes\n");
    nest_saver_init();
    nest_saver_notify_page(NEST_PAGE_TIME);
    tick_seconds(301);
    check(nest_saver_active(), "asleep on TIME");
    nest_saver_notify_page(NEST_PAGE_NATURE);
    check(!nest_saver_active(), "switching worlds wakes the screen");
}

int main(void)
{
    test_idle_timeout_per_page();
    test_rhythm_never_sleeps();
    test_switch_resets_and_input_resets();
    test_wake_and_change_edge();
    test_suspend_freezes();
    test_suspend_wakes_immediately();
    test_page_switch_wakes();

    printf("\n%d checks, %d failures\n", s_checks, s_failures);
    if (s_failures == 0) {
        printf("PASS\n");
        return 0;
    }
    printf("FAIL\n");
    return 1;
}
