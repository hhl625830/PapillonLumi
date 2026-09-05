#pragma once

#include <stdbool.h>
#include <time.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t nest_rtc_init(void);
bool nest_rtc_available(void);
esp_err_t nest_rtc_get_time(time_t *now);
esp_err_t nest_rtc_set_time(time_t now);

#ifdef __cplusplus
}
#endif
