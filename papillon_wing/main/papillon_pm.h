/* Papillon power management.
 *
 * Power management is a global trade: dropping the CPU frequency and sleeping
 * whenever possible saves current, but any peripheral whose timing is derived
 * from the APB clock breaks when that clock changes, and any peripheral
 * transfer breaks when the chip sleeps underneath it.
 *
 * On ESP32-C3 the APB clock follows the CPU clock, so dynamic frequency
 * scaling (DFS) silently changes both the RMT bit timing used by the WS2812
 * strips and the I2C SCL frequency. Every such transfer therefore takes a
 * lock for its whole duration. The rule for callers is simple:
 *
 *   acquire -> do the timing/flash sensitive work -> release
 *
 * Locks are cheap when power management is compiled in, and compile to
 * nothing when it is not, so the call sites never need #ifdefs. */

#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Call once from app_main, before any peripheral transfer happens.
 * Applies the esp_pm_configure() policy from
 * PAPILLON_POWER_SAVE_* and creates the lock handles. Returns ESP_OK when
 * power management is unavailable, so callers may ignore the result. */
esp_err_t papillon_pm_init(void);

/* WS2812 / RMT: needs a stable APB clock and must not sleep mid-frame,
 * otherwise the strip latches a truncated frame and flashes. */
void papillon_pm_rmt_acquire(void);
void papillon_pm_rmt_release(void);

/* HDC1080 I2C: same reasoning, plus the sensor would time out if the
 * controller stopped mid-transfer. */
void papillon_pm_i2c_acquire(void);
void papillon_pm_i2c_release(void);

/* NVS commit: a flash write disables the cache and cannot be interrupted by
 * a sleep that powers the flash down. */
void papillon_pm_flash_acquire(void);
void papillon_pm_flash_release(void);

/* OTA: holds the chip awake for the whole Wi-Fi + TLS + image write sequence.
 * Held for minutes, so it is a separate lock from the short flash one. */
void papillon_pm_ota_acquire(void);
void papillon_pm_ota_release(void);

/* Log every lock currently held. Answers "why did we not sleep?" during
 * power measurements. */
void papillon_pm_dump_locks(void);

#ifdef __cplusplus
}
#endif
