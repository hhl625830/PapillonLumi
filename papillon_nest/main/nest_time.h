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

#ifdef __cplusplus
}
#endif
