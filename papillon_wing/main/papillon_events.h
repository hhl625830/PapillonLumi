/* Papillon event bus — lets modules decouple from each other.
 * Modules post events here when state changes; subscribers react on
 * FreeRTOS tasks instead of reading shared globals. */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_event.h"

#ifdef __cplusplus
extern "C" {
#endif

ESP_EVENT_DECLARE_BASE(PAPILLON_EVENT_BASE);

typedef enum {
    PAPILLON_EVENT_MODE_CHANGED = 0,
    PAPILLON_EVENT_BRIGHTNESS_CHANGED,
    PAPILLON_EVENT_COLOR_CHANGED,
    PAPILLON_EVENT_SENSOR_READY,
    PAPILLON_EVENT_CALIBRATION_CHANGED,
    PAPILLON_EVENT_ENV_ALERT_CHANGED,
    PAPILLON_EVENT_STATUS_NOTIFY_DUE,
} papillon_event_id_t;

typedef struct {
    uint8_t mode;
} papillon_mode_changed_t;

typedef struct {
    uint8_t brightness;
} papillon_brightness_changed_t;

typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} papillon_color_changed_t;

typedef struct {
    int16_t temperature_c_x100;
    uint16_t humidity_percent_x100;
    bool filter_ready;
} papillon_sensor_ready_t;

typedef struct {
    int16_t temperature_offset_x100;
    int16_t humidity_offset_x100;
    uint8_t temperature_warn_c;
    uint8_t humidity_warn_pct;
} papillon_calibration_changed_t;

typedef struct {
    bool temperature_active;
    bool humidity_active;
    bool fast_flash;
} papillon_env_alert_changed_t;

esp_err_t papillon_events_init(void);

#ifdef __cplusplus
}
#endif