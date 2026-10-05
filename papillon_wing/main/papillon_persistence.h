/* Papillon persistent configuration.
 * Owns NVS load/save and debounce scheduling for sensor calibration.
 */
#pragma once
#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t papillon_persistence_init(void);
esp_err_t papillon_persistence_start(TaskHandle_t *task_handle);
void papillon_persistence_mark_dirty(void);

#ifdef __cplusplus
}
#endif
