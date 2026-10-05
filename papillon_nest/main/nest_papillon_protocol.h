#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NEST_PAPILLON_STATUS_VERSION 3
#define NEST_PAPILLON_STATUS_PACKET_LEN 15

/* nest_effect -> nest_radio is always expressed as one protocol-level effect
 * document. The command byte is kept separate from its bounded parameters so
 * the radio layer can serialize the same bytes for BLE and ESP-NOW. */
#define NEST_BUTTERFLY_EFFECT_PAYLOAD_MAX 8

#define NEST_PAPILLON_SERVICE_UUID_STR "9f7d0001-3d5a-4f6b-9f8d-8b6f3a2c0001"
#define NEST_PAPILLON_STATUS_UUID_STR "9f7d0002-3d5a-4f6b-9f8d-8b6f3a2c0001"
#define NEST_PAPILLON_COMMAND_UUID_STR "9f7d0003-3d5a-4f6b-9f8d-8b6f3a2c0001"

#define NEST_PAPILLON_ENV_ALERT_TEMPERATURE_ACTIVE (1u << 0)
#define NEST_PAPILLON_ENV_ALERT_HUMIDITY_ACTIVE (1u << 1)
#define NEST_PAPILLON_ENV_ALERT_FAST_FLASH (1u << 2)

/* Frame lengths and table size for the parameterised env commands (see the
 * encoders below). These are dictated by the receiver: papillon_ble_parse_command()
 * rejects any other length outright, and set_env_color_stop() rejects index >= 3. */
#define NEST_PAPILLON_ENV_OFFSET_CMD_LEN     3
#define NEST_PAPILLON_ENV_COLOR_STOP_CMD_LEN 7
#define NEST_PAPILLON_ENV_COLOR_STOP_COUNT   3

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
    /* These four carry parameters, so they deliberately stay OUT of
     * nest_papillon_encode_simple_command(): the butterfly rejects a 1-byte
     * frame with ACK_LEN_ERR because papillon_ble_parse_command() requires
     * them to be 3 bytes (offsets) or 7 bytes (colour stops).
     * The firmware does implement them - papillon_ble.h:107-110 and
     * app_main.c:368-423 - so use the parameterised encoders declared further
     * down (G-M, resolved in T15). "Fixing" this by adding them to the simple
     * encoder would emit frames the receiver throws away. */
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
    nest_papillon_command_id_t command_id;
    uint8_t payload[NEST_BUTTERFLY_EFFECT_PAYLOAD_MAX];
    size_t payload_len;
    uint8_t priority;
} nest_butterfly_effect_t;

/* T02-P0: the wire format of one effect document is a pure L1 function, so the
 * same bytes can be produced on the host (see scripts/test_nest_effect_encode.c)
 * and no transport needs to know any command semantics.
 *
 * Layout: out[0] = command id, out[1..] = payload bytes.
 * Returns the encoded length (1 + payload_len), or 0 when `effect` is NULL /
 * malformed or when `cap` is too small - the caller treats 0 as "not sendable". */
size_t nest_butterfly_effect_encode(const nest_butterfly_effect_t *effect,
                                    uint8_t *out, size_t cap);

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

/* Calibration offsets. `*_x100` is the signed value in units of 0.01
 * (0.01 degC / 0.01 %RH), matching the units reported in the status packet. */
size_t nest_papillon_encode_temperature_offset(int16_t offset_x100, uint8_t *out, size_t out_len);
size_t nest_papillon_encode_humidity_offset(int16_t offset_x100, uint8_t *out, size_t out_len);

/* Environment colour stops: the band whose upper bound is `upper_bound_x100`
 * takes colour (r,g,b). `index` must be < NEST_PAPILLON_ENV_COLOR_STOP_COUNT.
 *
 * CALLING CONVENTION (enforced by the receiver, not checked here): the
 * butterfly keeps the stop bounds sorted and rejects any write that would break
 * the ordering (set_env_color_stop(), papillon_effects.c:1380-1388). Write the
 * stops in ascending index order in one pass so each bound lands between the
 * already-written neighbour and the untouched default above it. */
size_t nest_papillon_encode_temperature_color_stop(uint8_t index, int16_t upper_bound_x100,
                                                   uint8_t r, uint8_t g, uint8_t b,
                                                   uint8_t *out, size_t out_len);
size_t nest_papillon_encode_humidity_color_stop(uint8_t index, int16_t upper_bound_x100,
                                                uint8_t r, uint8_t g, uint8_t b,
                                                uint8_t *out, size_t out_len);

#ifdef __cplusplus
}
#endif
