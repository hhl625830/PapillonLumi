/* Host unit test for the self-test arbitration (E1-E6, manual §10.8).
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
 *      scripts/test_nest_selftest.c main/nest_selftest.c -o /tmp/t_selftest
 *
 * The probes live behind ESP_PLATFORM, so the host build exercises the part
 * that must never be wrong: which failures are fatal and which only degrade.
 */

#include <stdbool.h>
#include <stdio.h>

#include "nest_selftest.h"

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

static void test_unchecked_is_not_degraded(void)
{
    printf("test_unchecked_is_not_degraded\n");
    nest_selftest_result_t r;
    nest_selftest_result_init(&r);

    check(!nest_selftest_result_fatal(&r), "nothing checked -> not fatal");
    for (int cap = 0; cap < NEST_SELFTEST_CAP_COUNT; ++cap) {
        check(!nest_selftest_result_degraded(&r, (nest_selftest_cap_t)cap),
              "an unchecked capability is not a degradation");
    }
}

static void test_i2c_bus_is_the_only_fatal(void)
{
    printf("test_i2c_bus_is_the_only_fatal\n");
    nest_selftest_result_t r;
    nest_selftest_result_init(&r);

    /* E2: RTC missing -> keep running from NVS, no error UI. */
    nest_selftest_result_apply(&r, NEST_SELFTEST_CAP_RTC, false);
    check(!nest_selftest_result_fatal(&r), "E2: RTC absent is not fatal");
    check(nest_selftest_result_degraded(&r, NEST_SELFTEST_CAP_RTC), "RTC degraded");

    nest_selftest_result_apply(&r, NEST_SELFTEST_CAP_SD, false);
    nest_selftest_result_apply(&r, NEST_SELFTEST_CAP_AUDIO_OUT, false);
    check(!nest_selftest_result_fatal(&r), "SD + audio absent is still not fatal");

    /* E3: the shared bus is gone -> fatal, and it stays fatal. */
    nest_selftest_result_apply(&r, NEST_SELFTEST_CAP_I2C_BUS, false);
    check(nest_selftest_result_fatal(&r), "E3: dead I2C bus is fatal");
}

static void test_recovery_clears_bits(void)
{
    printf("test_recovery_clears_bits\n");
    nest_selftest_result_t r;
    nest_selftest_result_init(&r);
    nest_selftest_result_apply(&r, NEST_SELFTEST_CAP_I2C_BUS, false);
    check(nest_selftest_result_fatal(&r), "fatal while the bus is down");

    nest_selftest_result_apply(&r, NEST_SELFTEST_CAP_I2C_BUS, true);
    check(!nest_selftest_result_fatal(&r), "a later pass clears the fatal bit");
    check(!nest_selftest_result_degraded(&r, NEST_SELFTEST_CAP_I2C_BUS),
          "and clears the degrade bit");
}

static void test_all_ok(void)
{
    printf("test_all_ok\n");
    nest_selftest_result_t r;
    nest_selftest_result_init(&r);
    for (int cap = 0; cap < NEST_SELFTEST_CAP_COUNT; ++cap) {
        nest_selftest_result_apply(&r, (nest_selftest_cap_t)cap, true);
    }
    check(!nest_selftest_result_fatal(&r), "healthy device is not fatal");
    for (int cap = 0; cap < NEST_SELFTEST_CAP_COUNT; ++cap) {
        check(!nest_selftest_result_degraded(&r, (nest_selftest_cap_t)cap),
              "healthy device has no degrade bits");
    }
}

static void test_out_of_range_is_ignored(void)
{
    printf("test_out_of_range_is_ignored\n");
    nest_selftest_result_t r;
    nest_selftest_result_init(&r);
    nest_selftest_result_apply(&r, (nest_selftest_cap_t)99, false);
    nest_selftest_result_apply(&r, (nest_selftest_cap_t)-1, false);
    check(!nest_selftest_result_fatal(&r), "garbage capability ignored");
    check(!nest_selftest_result_degraded(&r, (nest_selftest_cap_t)99),
          "out-of-range query is not degraded");
    nest_selftest_result_apply(NULL, NEST_SELFTEST_CAP_SD, false);
    check(!nest_selftest_result_fatal(NULL), "NULL result is not fatal");
}

static void test_module_accessors_on_host(void)
{
    printf("test_module_accessors_on_host\n");
    /* No HAL is linked here, so run() must leave everything unchecked instead
     * of pretending the device is healthy. */
    nest_selftest_run();
    check(!nest_selftest_fatal(), "host run() leaves the result unchecked");
    for (int cap = 0; cap < NEST_SELFTEST_CAP_COUNT; ++cap) {
        check(!nest_selftest_degraded((nest_selftest_cap_t)cap),
              "no fake degrade bits without probes");
    }
    check(nest_selftest_result() != NULL, "result accessor never returns NULL");
}

static void test_capability_names(void)
{
    printf("test_capability_names\n");
    check_eq((long)(nest_selftest_cap_name(NEST_SELFTEST_CAP_I2C_BUS)[0]), (long)'i',
             "i2c_bus name");
    check(nest_selftest_cap_name((nest_selftest_cap_t)99)[0] == 'u',
          "unknown capability name");
}

int main(void)
{
    test_unchecked_is_not_degraded();
    test_i2c_bus_is_the_only_fatal();
    test_recovery_clears_bits();
    test_all_ok();
    test_out_of_range_is_ignored();
    test_module_accessors_on_host();
    test_capability_names();

    printf("\n%d checks, %d failures\n", s_checks, s_failures);
    if (s_failures == 0) {
        printf("PASS\n");
        return 0;
    }
    printf("FAIL\n");
    return 1;
}
