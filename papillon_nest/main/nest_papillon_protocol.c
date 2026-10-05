#include "nest_papillon_protocol.h"

#include <string.h>

static int16_t read_i16_le(const uint8_t *data)
{
    return (int16_t)((uint16_t)data[0] | ((uint16_t)data[1] << 8));
}

static uint16_t read_u16_le(const uint8_t *data)
{
    return (uint16_t)data[0] | ((uint16_t)data[1] << 8);
}

bool nest_papillon_decode_status(const uint8_t *data, size_t len, nest_papillon_status_t *status)
{
    if (!data || !status || len < NEST_PAPILLON_STATUS_PACKET_LEN || data[0] != NEST_PAPILLON_STATUS_VERSION) {
        return false;
    }

    memset(status, 0, sizeof(*status));
    status->version = data[0];
    status->mode = data[1];
    status->brightness = data[2];
    status->current_led_a = data[3];
    status->current_led_b = data[4];
    status->temperature_c_x100 = read_i16_le(&data[5]);
    status->humidity_percent_x100 = read_u16_le(&data[7]);
    status->flags = data[9];
    status->temperature_offset_x100 = read_i16_le(&data[10]);
    status->humidity_offset_x100 = read_i16_le(&data[12]);
    status->env_alert_flags = data[14];

    return true;
}

size_t nest_papillon_encode_simple_command(nest_papillon_command_id_t id, uint8_t *out, size_t out_len)
{
    if (!out || out_len < 1) {
        return 0;
    }

    switch (id) {
    case NEST_PAPILLON_CMD_OFF:
    case NEST_PAPILLON_CMD_FULL_WHITE:
    case NEST_PAPILLON_CMD_SCAN:
    case NEST_PAPILLON_CMD_RAINBOW:
    case NEST_PAPILLON_CMD_REQUEST_STATUS:
    case NEST_PAPILLON_CMD_DEMO:
    case NEST_PAPILLON_CMD_DEFAULT:
    case NEST_PAPILLON_CMD_PLANET_MERCURY:
    case NEST_PAPILLON_CMD_PLANET_VENUS:
    case NEST_PAPILLON_CMD_PLANET_EARTH:
    case NEST_PAPILLON_CMD_PLANET_MARS:
    case NEST_PAPILLON_CMD_PLANET_JUPITER:
    case NEST_PAPILLON_CMD_PLANET_SATURN:
    case NEST_PAPILLON_CMD_PLANET_URANUS:
    case NEST_PAPILLON_CMD_PLANET_NEPTUNE:
    case NEST_PAPILLON_CMD_PLANET_PLUTO:
    case NEST_PAPILLON_CMD_MUSIC_MODE:
    case NEST_PAPILLON_CMD_WAVE:
        out[0] = (uint8_t)id;
        return 1;

    default:
        return 0;
    }
}

size_t nest_papillon_encode_brightness_command(uint8_t brightness, uint8_t *out, size_t out_len)
{
    if (!out || out_len < 2) {
        return 0;
    }

    out[0] = NEST_PAPILLON_CMD_SET_BRIGHTNESS;
    out[1] = brightness;
    return 2;
}

size_t nest_papillon_encode_color_command(uint8_t r, uint8_t g, uint8_t b, uint8_t *out, size_t out_len)
{
    if (!out || out_len < 4) {
        return 0;
    }

    out[0] = NEST_PAPILLON_CMD_SET_COLOR;
    out[1] = r;
    out[2] = g;
    out[3] = b;
    return 4;
}

size_t nest_papillon_encode_music_energy(uint8_t energy, uint8_t *out, size_t out_len)
{
    if (!out || out_len < 2) {
        return 0;
    }

    out[0] = NEST_PAPILLON_CMD_MUSIC_ENERGY;
    out[1] = energy;
    return 2;
}

/* T02-P0: effect document -> wire bytes. Pure function, no SDK dependency.
 * Returns 0 for every "cannot encode" case so callers have a single failure
 * branch; see the header for the layout contract. */
size_t nest_butterfly_effect_encode(const nest_butterfly_effect_t *effect,
                                    uint8_t *out, size_t cap)
{
    if (effect == NULL || out == NULL) {
        return 0;
    }
    if (effect->payload_len > NEST_BUTTERFLY_EFFECT_PAYLOAD_MAX) {
        return 0;
    }

    /* The enum is checked through an int so the range test cannot be folded
     * away by the compiler's knowledge of the enumerator set. */
    const int command_id = (int)effect->command_id;
    if (command_id < 0 || command_id > 0xff) {
        return 0;
    }

    const size_t needed = effect->payload_len + 1U;
    if (cap < needed) {
        return 0;
    }

    out[0] = (uint8_t)command_id;
    if (effect->payload_len > 0U) {
        memcpy(&out[1], effect->payload, effect->payload_len);
    }
    return needed;
}

static void write_i16_le(uint8_t *data, int16_t value)
{
    data[0] = (uint8_t)((uint16_t)value & 0xffu);
    data[1] = (uint8_t)(((uint16_t)value >> 8) & 0xffu);
}

static size_t encode_env_offset(nest_papillon_command_id_t id, int16_t value_x100,
                                uint8_t *out, size_t out_len)
{
    if (!out || out_len < NEST_PAPILLON_ENV_OFFSET_CMD_LEN) {
        return 0;
    }

    out[0] = (uint8_t)id;
    write_i16_le(&out[1], value_x100);
    return NEST_PAPILLON_ENV_OFFSET_CMD_LEN;
}

static size_t encode_env_color_stop(nest_papillon_command_id_t id, uint8_t index,
                                    int16_t upper_bound_x100, uint8_t r, uint8_t g, uint8_t b,
                                    uint8_t *out, size_t out_len)
{
    if (!out || out_len < NEST_PAPILLON_ENV_COLOR_STOP_CMD_LEN) {
        return 0;
    }
    if (index >= NEST_PAPILLON_ENV_COLOR_STOP_COUNT) {
        return 0;
    }

    out[0] = (uint8_t)id;
    out[1] = index;
    write_i16_le(&out[2], upper_bound_x100);
    out[4] = r;
    out[5] = g;
    out[6] = b;
    return NEST_PAPILLON_ENV_COLOR_STOP_CMD_LEN;
}

size_t nest_papillon_encode_temperature_offset(int16_t offset_x100, uint8_t *out, size_t out_len)
{
    return encode_env_offset(NEST_PAPILLON_CMD_SET_TEMPERATURE_OFFSET, offset_x100, out, out_len);
}

size_t nest_papillon_encode_humidity_offset(int16_t offset_x100, uint8_t *out, size_t out_len)
{
    return encode_env_offset(NEST_PAPILLON_CMD_SET_HUMIDITY_OFFSET, offset_x100, out, out_len);
}

size_t nest_papillon_encode_temperature_color_stop(uint8_t index, int16_t upper_bound_x100,
                                                   uint8_t r, uint8_t g, uint8_t b,
                                                   uint8_t *out, size_t out_len)
{
    return encode_env_color_stop(NEST_PAPILLON_CMD_SET_TEMPERATURE_COLOR_STOP, index,
                                 upper_bound_x100, r, g, b, out, out_len);
}

size_t nest_papillon_encode_humidity_color_stop(uint8_t index, int16_t upper_bound_x100,
                                                uint8_t r, uint8_t g, uint8_t b,
                                                uint8_t *out, size_t out_len)
{
    return encode_env_color_stop(NEST_PAPILLON_CMD_SET_HUMIDITY_COLOR_STOP, index,
                                 upper_bound_x100, r, g, b, out, out_len);
}
