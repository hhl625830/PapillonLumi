/* Host unit test for the page / world identity contract (L1 DOMAIN, header-only).
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
 *      scripts/test_nest_page_state.c -o /tmp/t_page_state
 *
 * No translation unit is compiled alongside it: nest_page_state.h is types and
 * constants only, which is exactly why it belongs in L1 and why it is cheap to
 * pin. These assertions are the contract the rest of the firmware silently
 * relies on - page ids are indexed and persisted by number, and the velocity
 * field's width is a fix for a real overflow (int16_t could not hold a slow,
 * large drag), so widening it back would be an invisible regression. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nest_page_state.h"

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

/* ------------------------------------------------------------------- tests */

static void test_page_identity(void)
{
    printf("test_page_identity\n");
    /* Page ids are used as array indices and are persisted, so the numeric
     * order is part of the contract - not an implementation detail. */
    check_eq((long)NEST_PAGE_TIME, 0L, "TIME is 0");
    check_eq((long)NEST_PAGE_COSMOS, 1L, "COSMOS is 1");
    check_eq((long)NEST_PAGE_NATURE, 2L, "NATURE is 2");
    check_eq((long)NEST_PAGE_MUSIC, 3L, "MUSIC is 3");
    check_eq((long)NEST_PAGE_RHYTHM, 4L, "RHYTHM is 4");
    check_eq((long)NEST_PAGE_COUNT, 5L, "there are exactly 5 worlds");
    check(NEST_PAGE_COUNT > NEST_PAGE_RHYTHM, "COUNT is a sentinel, not a world");
}

static void test_transition_phase_and_direction(void)
{
    printf("test_transition_phase_and_direction\n");
    check_eq((long)NEST_TRANSITION_PHASE_IDLE, 0L, "IDLE is 0");
    check(NEST_TRANSITION_PHASE_COMMITTED != NEST_TRANSITION_PHASE_CANCELLED,
          "COMMITTED and CANCELLED are distinct outcomes");
    check_eq((long)NEST_TRANSITION_DIR_LEFT, -1L, "LEFT is -1");
    check_eq((long)NEST_TRANSITION_DIR_NONE, 0L, "NONE is 0");
    check_eq((long)NEST_TRANSITION_DIR_RIGHT, 1L, "RIGHT is +1");
}

static void test_progress_constants(void)
{
    printf("test_progress_constants\n");
    check_eq((long)NEST_PAGE_PROGRESS_PERMILLE_FULL, 1000L, "full progress is 1000 permille");
    check_eq((long)NEST_TRANSITION_REVERSE_BOUNDARY_PERMILLE, 500L, "reverse boundary is 500");
    check(NEST_TRANSITION_REVERSE_BOUNDARY_PERMILLE < NEST_PAGE_PROGRESS_PERMILLE_FULL,
          "the reverse boundary sits inside the full range");
}

static void test_velocity_width_is_an_overflow_fix(void)
{
    printf("test_velocity_width_is_an_overflow_fix\n");
    transition_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));

    /* The header comment records that this field used to be int16_t and
     * overflowed on slow, large drags. Hold it to 32-bit and to a value that
     * int16_t could not represent. */
    check_eq((long)sizeof(ctx.velocity_px_s), 4L, "velocity_px_s is 32-bit wide");
    ctx.velocity_px_s = 100000;
    check_eq((long)ctx.velocity_px_s, 100000L, "holds +100000 px/s (int16_t would wrap)");
    ctx.velocity_px_s = -100000;
    check_eq((long)ctx.velocity_px_s, -100000L, "holds -100000 px/s (int16_t would wrap)");

    ctx.progress_permille = -1000;
    check_eq((long)ctx.progress_permille, -1000L, "progress_permille holds the negative extreme");
    ctx.progress_permille = 1000;
    check_eq((long)ctx.progress_permille, 1000L, "progress_permille holds the positive extreme");
}

static void test_zeroed_context_is_idle(void)
{
    printf("test_zeroed_context_is_idle\n");
    transition_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    /* A zeroed context must read as "nothing is transitioning": every layer
     * that copies the struct around relies on 0 meaning idle. */
    check_eq((long)ctx.phase, (long)NEST_TRANSITION_PHASE_IDLE, "zeroed phase is IDLE");
    check_eq((long)ctx.direction, (long)NEST_TRANSITION_DIR_NONE, "zeroed direction is NONE");
    check_eq((long)ctx.from_page, (long)NEST_PAGE_TIME, "zeroed from_page is TIME");
    check_eq((long)ctx.progress_permille, 0L, "zeroed progress is 0");
    check(!ctx.interruptible, "zeroed context is not interruptible");
}

int main(void)
{
    test_page_identity();
    test_transition_phase_and_direction();
    test_progress_constants();
    test_velocity_width_is_an_overflow_fix();
    test_zeroed_context_is_idle();

    printf("page_state: %d checks, %d failures\n", s_checks, s_failures);
    return s_failures == 0 ? 0 : 1;
}
