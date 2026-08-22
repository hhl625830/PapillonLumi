#pragma once

#include <stdbool.h>
#include <time.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t blue_leds_init(void);
void blue_leds_tick(bool time_valid, const struct tm *timeinfo);

#ifdef __cplusplus
}
#endif
