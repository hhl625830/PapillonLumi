#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float temperature_c;
    float humidity_percent;
} hdc1080_sample_t;

esp_err_t hdc1080_init(void);
esp_err_t hdc1080_read(hdc1080_sample_t *sample);
bool hdc1080_is_ready(void);

/* False once HDC1080_MAX_CONSECUTIVE_FAILURES read cycles in a row have
 * failed and a bus rebuild has not brought the sensor back. The app surfaces
 * this to the phone through the environment alert flags, so a broken sensor
 * becomes visible instead of silently freezing the last good reading. */
bool hdc1080_is_healthy(void);

/* Failed read cycles since the last success. 0 when healthy. */
uint32_t hdc1080_failure_count(void);

#ifdef __cplusplus
}
#endif
