#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PAPILLON_BLE_DEVICE_NAME "PAPILLON"
#define PAPILLON_BLE_STATUS_VERSION 3
#define PAPILLON_BLE_STATUS_PACKET_LEN 15

typedef enum {
    PAPILLON_BLE_MODE_OFF = 0,
    PAPILLON_BLE_MODE_FULL = 1,
    PAPILLON_BLE_MODE_SCAN = 2,
    PAPILLON_BLE_MODE_RAINBOW = 3,
    PAPILLON_BLE_MODE_DEMO = 4,
    PAPILLON_BLE_MODE_DEFAULT = 5,
    PAPILLON_BLE_MODE_PLANET_MERCURY = 6,
    PAPILLON_BLE_MODE_PLANET_VENUS = 7,
    PAPILLON_BLE_MODE_PLANET_EARTH = 8,
    PAPILLON_BLE_MODE_PLANET_MARS = 9,
    PAPILLON_BLE_MODE_PLANET_JUPITER = 10,
    PAPILLON_BLE_MODE_PLANET_SATURN = 11,
    PAPILLON_BLE_MODE_PLANET_URANUS = 12,
    PAPILLON_BLE_MODE_PLANET_NEPTUNE = 13,
    PAPILLON_BLE_MODE_PLANET_PLUTO = 14,
} papillon_ble_mode_t;

typedef enum {
    PAPILLON_BLE_CMD_OFF = 0x01,
    PAPILLON_BLE_CMD_FULL_WHITE = 0x02,
    PAPILLON_BLE_CMD_SCAN = 0x03,
    PAPILLON_BLE_CMD_RAINBOW = 0x04,
    PAPILLON_BLE_CMD_SET_COLOR = 0x05,
    PAPILLON_BLE_CMD_SET_BRIGHTNESS = 0x06,
    PAPILLON_BLE_CMD_REQUEST_STATUS = 0x07,
    PAPILLON_BLE_CMD_DEMO = 0x08,
    PAPILLON_BLE_CMD_DEFAULT = 0x09,
    PAPILLON_BLE_CMD_SET_TEMPERATURE_OFFSET = 0x0a,
    PAPILLON_BLE_CMD_SET_HUMIDITY_OFFSET = 0x0b,
    PAPILLON_BLE_CMD_SET_TEMPERATURE_COLOR_STOP = 0x0c,
    PAPILLON_BLE_CMD_SET_HUMIDITY_COLOR_STOP = 0x0d,
    PAPILLON_BLE_CMD_PLANET_MERCURY = 0x0e,
    PAPILLON_BLE_CMD_PLANET_VENUS = 0x0f,
    PAPILLON_BLE_CMD_PLANET_EARTH = 0x10,
    PAPILLON_BLE_CMD_PLANET_MARS = 0x11,
    PAPILLON_BLE_CMD_PLANET_JUPITER = 0x12,
    PAPILLON_BLE_CMD_PLANET_SATURN = 0x13,
    PAPILLON_BLE_CMD_PLANET_URANUS = 0x14,
    PAPILLON_BLE_CMD_PLANET_NEPTUNE = 0x15,
    PAPILLON_BLE_CMD_PLANET_PLUTO = 0x16,
} papillon_ble_command_id_t;

typedef struct {
    uint8_t id;
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t brightness;
    uint8_t index;
    int16_t upper_bound_x100;
    int16_t value_x100;
} papillon_ble_command_t;

typedef struct {
    uint8_t mode;
    uint8_t brightness;
    uint8_t current_led_a;
    uint8_t current_led_b;
    int16_t temperature_c_x100;
    uint16_t humidity_percent_x100;
    uint8_t flags;
    int16_t temperature_offset_x100;
    int16_t humidity_offset_x100;
    uint8_t env_alert_flags;
} papillon_ble_status_t;

typedef void (*papillon_ble_command_cb_t)(const papillon_ble_command_t *command, void *ctx);

esp_err_t papillon_ble_init(papillon_ble_command_cb_t command_cb, void *command_ctx);
esp_err_t papillon_ble_notify_status(const papillon_ble_status_t *status);
bool papillon_ble_is_connected(void);
bool papillon_ble_is_notify_enabled(void);

#ifdef __cplusplus
}
#endif
