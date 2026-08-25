#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t nest_ble_central_init(void);
esp_err_t nest_ble_central_start_scan(void);
esp_err_t nest_ble_central_request_current_status(void);

#ifdef __cplusplus
}
#endif
