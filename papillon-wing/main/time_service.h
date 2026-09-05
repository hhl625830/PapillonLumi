#pragma once

#include <stdbool.h>
#include <time.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t time_service_start(void);
bool time_service_wait_for_sync(void);
bool time_service_get_local_time(struct tm *timeinfo);

#ifdef __cplusplus
}
#endif
