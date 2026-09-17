#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NEST_PAPILLON_STATUS_VERSION 3
#define NEST_PAPILLON_STATUS_PACKET_LEN 15

#define NEST_PAPILLON_SERVICE_UUID_STR "9f7d0001-3d5a-4f6b-9f8d-8b6f3a2c0001"
#define NEST_PAPILLON_STATUS_UUID_STR "9f7d0002-3d5a-4f6b-9f8d-8b6f3a2c0001"
#define NEST_PAPILLON_COMMAND_UUID_STR "9f7d0003-3d5a-4f6b-9f8d-8b6f3a2c0001"

#define NEST_PAPILLON_ENV_ALERT_TEMPERATURE_ACTIVE (1u << 0)
#define NEST_PAPILLON_ENV_ALERT_HUMIDITY_ACTIVE (1u << 1)
#define NEST_PAPILLON_ENV_ALERT_FAST_FLASH (1u << 2)

typedef enum {
    NEST_PAPILLON_CMD_OFF = 0x01,
    NEST_PAPILLON_CMD_FULL_WHITE = 0x02,
    NEST_PAPILLON_CMD_SCAN = 0x03,
    NEST_PAPILLON_CMD_RAINBOW = 0x04,
    NEST_PAPILLON_CMD_SET_COLOR = 0x05,
    NEST_PAPILLON_CMD_SET_BRIGHTNESS = 0x06,
    NEST_PAPILLON_CMD_REQUEST_STATUS = 0x07,
    NEST_PAPILLON_CMD_DEMO = 0x08,
    NEST_PAPILLON_CMD_DEFAULT = 0x09,
    /* TODO(G-M): these four carry parameters (offset / colour stop) and are NOT
     * handled by nest_papillon_encode_simple_command() - it only knows the
     * one-byte simple commands, so a call with one of these ids returns
     * command_len == 0 and fails silently. They are kept because they document
     * the butterfly-side command table; implement them together with a
     * parameterised encoder only after the butterfly firmware is confirmed to
     * accept them. Do not "fix" this by adding them to the simple encoder. */
    NEST_PAPILLON_CMD_SET_TEMPERATURE_OFFSET = 0x0a,
    NEST_PAPILLON_CMD_SET_HUMIDITY_OFFSET = 0x0b,
    NEST_PAPILLON_CMD_SET_TEMPERATURE_COLOR_STOP = 0x0c,
    NEST_PAPILLON_CMD_SET_HUMIDITY_COLOR_STOP = 0x0d,
    NEST_PAPILLON_CMD_PLANET_MERCURY = 0x0e,
    NEST_PAPILLON_CMD_PLANET_VENUS = 0x0f,
    NEST_PAPILLON_CMD_PLANET_EARTH = 0x10,
    NEST_PAPILLON_CMD_PLANET_MARS = 0x11,
    NEST_PAPILLON_CMD_PLANET_JUPITER = 0x12,
    NEST_PAPILLON_CMD_PLANET_SATURN = 0x13,
    NEST_PAPILLON_CMD_PLANET_URANUS = 0x14,
    NEST_PAPILLON_CMD_PLANET_NEPTUNE = 0x15,
    NEST_PAPILLON_CMD_PLANET_PLUTO = 0x16,
    NEST_PAPILLON_CMD_MUSIC_MODE = 0x1d,
    NEST_PAPILLON_CMD_MUSIC_ENERGY = 0x1e,
    NEST_PAPILLON_CMD_WAVE = 0x1f,
} nest_papillon_command_id_t;

typedef struct {
    uint8_t version;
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
} nest_papillon_status_t;

bool nest_papillon_decode_status(const uint8_t *data, size_t len, nest_papillon_status_t *status);
size_t nest_papillon_encode_simple_command(nest_papillon_command_id_t id, uint8_t *out, size_t out_len);
size_t nest_papillon_encode_brightness_command(uint8_t brightness, uint8_t *out, size_t out_len);
size_t nest_papillon_encode_color_command(uint8_t r, uint8_t g, uint8_t b, uint8_t *out, size_t out_len);
size_t nest_papillon_encode_music_energy(uint8_t energy, uint8_t *out, size_t out_len);

#ifdef __cplusplus
}
#endif
