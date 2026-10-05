#pragma once

/* L2 SERVICE: silent boot self-test and the degrade bits (E1-E6, §10.8).
 *
 * The test runs once at boot and is *silent*: results only move degrade bits,
 * never a BOOT-time popup (E6). One case is fatal - the I2C bus carries touch
 * reset (EXIO1), RTC and IMU, so if it is gone the device cannot be trusted at
 * all (E3) and the app shows "device abnormal" once, after the BOOT animation,
 * and never enters a world.
 *
 * The arbitration over a result struct is pure and host-testable
 * (scripts/test_nest_selftest.c); the actual probes only exist on ESP_PLATFORM.
 */

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NEST_SELFTEST_CAP_I2C_BUS = 0,
    NEST_SELFTEST_CAP_RTC,
    NEST_SELFTEST_CAP_SD,
    NEST_SELFTEST_CAP_AUDIO_OUT,
    NEST_SELFTEST_CAP_COUNT,
} nest_selftest_cap_t;

typedef struct {
    bool checked[NEST_SELFTEST_CAP_COUNT];
    bool ok[NEST_SELFTEST_CAP_COUNT];
} nest_selftest_result_t;

/* Pure arbitration - usable on the host, no HAL involved. */
void nest_selftest_result_init(nest_selftest_result_t *result);
void nest_selftest_result_apply(nest_selftest_result_t *result,
                                nest_selftest_cap_t cap, bool ok);
bool nest_selftest_result_fatal(const nest_selftest_result_t *result);
bool nest_selftest_result_degraded(const nest_selftest_result_t *result,
                                   nest_selftest_cap_t cap);

/* Firmware side: probes every capability once and keeps the result. */
void nest_selftest_run(void);
bool nest_selftest_fatal(void);
bool nest_selftest_degraded(nest_selftest_cap_t cap);
const nest_selftest_result_t *nest_selftest_result(void);

const char *nest_selftest_cap_name(nest_selftest_cap_t cap);

#ifdef __cplusplus
}
#endif
