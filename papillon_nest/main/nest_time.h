#pragma once

#include <stdbool.h>
#include <time.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t nest_time_init(void);
bool nest_time_is_synced(void);
bool nest_time_has_rtc(void);
void nest_time_get_local(struct tm *timeinfo);

/* Monotonic count of successful SNTP synchronisations this boot.
 *
 * nest_time_is_synced() answers "has the clock EVER been set", which stays true
 * forever after the first success. A sync window needs the other question -
 * "did THIS window set it" - or every later window reports success on entry and
 * closes as "sync ok" even when the association failed and no packet was
 * exchanged (measured 2026-10-12: auth failed, yet "sync ok, next window in
 * 24 h"). Callers snapshot this before opening a window and compare after. */
uint32_t nest_time_sync_generation(void);

#ifdef __cplusplus
}
#endif
