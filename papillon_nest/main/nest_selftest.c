#include "nest_selftest.h"

#include <string.h>

#ifdef ESP_PLATFORM

#include "esp_log.h"
#include "nest_audio_source.h"
#include "nest_i2c.h"
#include "nest_rtc.h"
#include "nest_sd.h"

static const char *TAG = "nest_selftest";

/* E3: the main bus is shared by the touch expander, the RTC and the IMU. One
 * probe of a device that is known to be fitted is enough to decide whether the
 * bus is alive; AGENTS.md §7 forbids calling a single missing device a dead
 * bus, so the probe target is the expander that carries the touch reset. */
#define NEST_SELFTEST_I2C_PROBE_ADDR 0x20 /* TCA9554 */
#define NEST_SELFTEST_I2C_PROBE_TIMEOUT_MS 20

#else /* !ESP_PLATFORM: host build of the pure arbitration only - no log TAG,
       * because nothing here logs. */

#endif

static nest_selftest_result_t s_result;

void nest_selftest_result_init(nest_selftest_result_t *result)
{
    if (!result) {
        return;
    }
    memset(result, 0, sizeof(*result));
}

void nest_selftest_result_apply(nest_selftest_result_t *result,
                                nest_selftest_cap_t cap, bool ok)
{
    if (!result || (int)cap < 0 || cap >= NEST_SELFTEST_CAP_COUNT) {
        return;
    }
    result->checked[cap] = true;
    result->ok[cap] = ok;
}

bool nest_selftest_result_fatal(const nest_selftest_result_t *result)
{
    /* E3: only a dead I2C bus is fatal. Everything else degrades. */
    if (!result) {
        return false;
    }
    return result->checked[NEST_SELFTEST_CAP_I2C_BUS] &&
           !result->ok[NEST_SELFTEST_CAP_I2C_BUS];
}

bool nest_selftest_result_degraded(const nest_selftest_result_t *result,
                                   nest_selftest_cap_t cap)
{
    if (!result || (int)cap < 0 || cap >= NEST_SELFTEST_CAP_COUNT) {
        return false;
    }
    /* Unchecked means "not part of this boot", which is not a degradation. */
    return result->checked[cap] && !result->ok[cap];
}

const char *nest_selftest_cap_name(nest_selftest_cap_t cap)
{
    switch (cap) {
    case NEST_SELFTEST_CAP_I2C_BUS:
        return "i2c_bus";
    case NEST_SELFTEST_CAP_RTC:
        return "rtc";
    case NEST_SELFTEST_CAP_SD:
        return "sd";
    case NEST_SELFTEST_CAP_AUDIO_OUT:
        return "audio_out";
    default:
        return "unknown";
    }
}

#ifdef ESP_PLATFORM

static bool probe_i2c_bus(void)
{
    const esp_err_t ret = nest_i2c_probe(NEST_I2C_BUS_MAIN,
                                         NEST_SELFTEST_I2C_PROBE_ADDR,
                                         NEST_SELFTEST_I2C_PROBE_TIMEOUT_MS);
    return ret == ESP_OK;
}

void nest_selftest_run(void)
{
    nest_selftest_result_init(&s_result);

    const bool i2c_ok = probe_i2c_bus();
    nest_selftest_result_apply(&s_result, NEST_SELFTEST_CAP_I2C_BUS, i2c_ok);

    /* E2: no RTC -> keep running from the last NVS time, no error UI. */
    nest_selftest_result_apply(&s_result, NEST_SELFTEST_CAP_RTC,
                               nest_rtc_available());

    nest_selftest_result_apply(&s_result, NEST_SELFTEST_CAP_SD, nest_sd_is_ready());

    /* §7.11 / P4-a: audio output availability is decided by the arbiter, not by
     * this module re-reading the HAL. */
    nest_selftest_result_apply(&s_result, NEST_SELFTEST_CAP_AUDIO_OUT,
                               nest_audio_source_is_available(NEST_AUDIO_SOURCE_SD));

    /* E6: silent. WARN only - no popup, no blocking, no skipped BOOT. */
    for (int cap = 0; cap < NEST_SELFTEST_CAP_COUNT; ++cap) {
        if (!s_result.checked[cap]) {
            continue;
        }
        if (!s_result.ok[cap]) {
            ESP_LOGW(TAG, "%s unavailable - degraded%s",
                     nest_selftest_cap_name((nest_selftest_cap_t)cap),
                     cap == NEST_SELFTEST_CAP_I2C_BUS ? " (FATAL, E3)" : "");
        }
    }
}

#else

void nest_selftest_run(void)
{
    /* Host build: no HAL to probe. Keep the result empty so every predicate
     * reports "not checked" rather than a fake pass. */
    nest_selftest_result_init(&s_result);
}

#endif

bool nest_selftest_fatal(void)
{
    return nest_selftest_result_fatal(&s_result);
}

bool nest_selftest_degraded(nest_selftest_cap_t cap)
{
    return nest_selftest_result_degraded(&s_result, cap);
}

const nest_selftest_result_t *nest_selftest_result(void)
{
    return &s_result;
}
