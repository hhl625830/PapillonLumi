#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Status packet revisions.
 *
 * v3 is the 15-byte packet this firmware originally spoke. The butterfly moved
 * to v4 (papillon_wing/main/papillon_ble.h: PAPILLON_BLE_STATUS_VERSION 4,
 * PAPILLON_BLE_STATUS_PACKET_LEN 20) by APPENDING five bytes - wifi_status,
 * fw major/minor/patch, battery_percent - leaving the first 15 untouched
 * (papillon_ble.c:200 encode_status()). One decoder therefore covers both: v4 is
 * read as v3 plus a tail, and older v3 peers keep working.
 *
 * Both are accepted. Requiring one exact length instead is what produced the
 * "unparsable notify - peer protocol revision mismatch" log: a v4 peer failed
 * the length check and the version check even though every field this side
 * reads sits in the shared prefix. */
#define NEST_PAPILLON_STATUS_VERSION_V3 3
#define NEST_PAPILLON_STATUS_VERSION_V4 4
#define NEST_PAPILLON_STATUS_PACKET_LEN_V3 15
#define NEST_PAPILLON_STATUS_PACKET_LEN_V4 20

/* Backwards-compatible aliases for existing callers. Prefer the explicit *_V3 /
 * *_V4 names in new code: the "current version" is now a set, not a value. */
#define NEST_PAPILLON_STATUS_VERSION NEST_PAPILLON_STATUS_VERSION_V3
#define NEST_PAPILLON_STATUS_PACKET_LEN NEST_PAPILLON_STATUS_PACKET_LEN_V3

/* The 14-byte ACK packet (papillon_wing/main/papillon_ble.h:
 * PAPILLON_BLE_ACK_PACKET_LEN). Layout:
 *     [0]      command_id being acknowledged
 *     [1]      ack status (papillon_ble_ack_status_t, 0 = OK)
 *     [2..3]   latency_ms, u16 LE
 *     [4]      status version - the snapshot below starts here
 *     [5]      mode
 *     [6]      brightness
 *     [7]      current_led_a
 *     [8]      current_led_b
 *     [9..10]  temperature_c_x100, i16 LE
 *     [11..12] humidity_percent_x100, u16 LE
 *     [13]     flags
 *
 * A butterfly sends this on its ack characteristic, and it is what a subscriber
 * actually sees after issuing CMD_REQUEST_STATUS - observed on PAPILLON-4319A6
 * as "07 00 06 00 04 12 ff ff ff 3c 04 6e 0a 1f" (cmd 0x07 REQUEST_STATUS,
 * ack 0x00 OK, 6 ms, v4, mode 18, brightness 255, 10.84 degC, 26.70 %RH).
 *
 * It carries NO calibration offsets, env_alert_flags or v4 tail - only the ten
 * bytes from [4]. Those fields stay zero and has_extended stays false. */
#define NEST_PAPILLON_ACK_PACKET_LEN 14
#define NEST_PAPILLON_ACK_STATUS_OFFSET 4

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

    /* v4 tail (bytes 15..19). Not sent by a v3 peer, so they are only
     * meaningful when has_extended is true - check it before reading, do not
     * assume the zeroes a v3 packet leaves behind are real readings. */
    uint8_t wifi_status;
    uint8_t fw_major;
    uint8_t fw_minor;
    uint8_t fw_patch;
    uint8_t battery_percent;
    bool has_extended;

    /* Set when this snapshot came from a 14-byte ACK rather than a status
     * packet. Callers that need a field the ACK does not carry (offsets,
     * env_alert_flags, the v4 tail) must not treat its zeroes as readings. */
    bool from_ack;
    uint8_t ack_command_id;   /* which command was acknowledged */
    uint8_t ack_status;       /* 0 = OK, else papillon_ble_ack_status_t */
    uint16_t ack_latency_ms;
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
