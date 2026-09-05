#pragma once

#include <stdbool.h>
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

#ifdef __cplusplus
}
#endif
