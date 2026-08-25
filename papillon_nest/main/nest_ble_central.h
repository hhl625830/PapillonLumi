#pragma once

#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t nest_ble_central_init(void);
esp_err_t nest_ble_central_start_scan(void);
esp_err_t nest_ble_central_request_current_status(void);
esp_err_t nest_ble_central_set_current_brightness(uint8_t brightness);

#ifdef __cplusplus
}
#endif
