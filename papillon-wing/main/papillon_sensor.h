/* Papillon sensor domain.
 * Owns HDC1080 acquisition, filtering, calibration and sensor health state.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hdc1080.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int16_t temperature_offset_x100;
    int16_t humidity_offset_x100;
    uint8_t temperature_warn_c;
    uint8_t humidity_warn_pct;
} papillon_sensor_calibration_t;

typedef struct {
    bool available;
    bool read_ok;
    bool filter_ready;
    hdc1080_sample_t raw;
    hdc1080_sample_t filtered;
    hdc1080_sample_t calibrated;
    papillon_sensor_calibration_t calibration;
} papillon_sensor_snapshot_t;

esp_err_t papillon_sensor_init(void);
esp_err_t papillon_sensor_start(TaskHandle_t *task_handle);
void papillon_sensor_snapshot(papillon_sensor_snapshot_t *out);
void papillon_sensor_get_calibration(papillon_sensor_calibration_t *out);
esp_err_t papillon_sensor_set_temperature_offset_x100(int16_t value);
esp_err_t papillon_sensor_set_humidity_offset_x100(int16_t value);
esp_err_t papillon_sensor_set_temperature_warn_c(uint8_t value);
esp_err_t papillon_sensor_set_humidity_warn_pct(uint8_t value);
int16_t papillon_sensor_temperature_x100(void);
uint16_t papillon_sensor_humidity_x100(void);
bool papillon_sensor_temperature_warning_active(void);
bool papillon_sensor_humidity_warning_active(void);
uint32_t papillon_sensor_failure_count(void);
bool papillon_sensor_is_available(void);
bool papillon_sensor_is_healthy(void);
bool papillon_sensor_is_filter_ready(void);
void papillon_sensor_poll_once(void);
void papillon_sensor_publish_ready(void);

#ifdef __cplusplus
}
#endif
