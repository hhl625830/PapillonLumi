#include "nest_effect.h"

#include <stdlib.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "nest_radio.h"
#include "nest_season.h"

static const char *TAG = "nest_effect";

#define NEST_EFFECT_SOURCE_COUNT \
    ((size_t)BUTTERFLY_RESPONSE_SOURCE_RHYTHM + 1U)
#define NEST_EFFECT_WEIGHT_FULL_PERMILLE 1000U

/* Transition weights are tiny L2 state: five uint16 values plus five explicit
 * flags. Unset sources retain the pre-T02 behavior (full response); once T02
 * explicitly writes a source, zero has the required "do not send" meaning. */
static uint16_t s_response_weights[NEST_EFFECT_SOURCE_COUNT];
static bool s_response_weight_set[NEST_EFFECT_SOURCE_COUNT];

/* MUSIC_MODE is announced once per entry and whenever group transport changes;
 * energy then rides on the selected transport. */
static bool s_music_mode_on;
static butterfly_group_mode_t s_music_group_mode = BUTTERFLY_GROUP_MODE_SOLO;

/* NATURE moves at the speed of the seasons, so its colour command is throttled
 * hard: the derived RGB changes by single units per day. */
#define NATURE_MIN_SEND_INTERVAL_MS 30000
#define NATURE_COLOR_DELTA_MIN      3

static uint8_t s_nature_rgb[3];
static bool s_nature_sent;
static int64_t s_nature_last_send_us;

static bool source_is_valid(butterfly_response_source_t source)
{
    return source >= BUTTERFLY_RESPONSE_SOURCE_TIME &&
           source <= BUTTERFLY_RESPONSE_SOURCE_RHYTHM;
}

void nest_effect_set_response_weight(butterfly_response_source_t source,
                                     uint16_t permille)
{
    if (!source_is_valid(source)) {
        return;
    }

    uint32_t others = 0;
    for (size_t index = 0; index < NEST_EFFECT_SOURCE_COUNT; ++index) {
        if (index != (size_t)source) {
            others += s_response_weights[index];
        }
    }

    uint16_t bounded = permille;
    if (bounded > NEST_EFFECT_WEIGHT_FULL_PERMILLE) {
        bounded = NEST_EFFECT_WEIGHT_FULL_PERMILLE;
    }
    const uint16_t remaining =
        others >= NEST_EFFECT_WEIGHT_FULL_PERMILLE
            ? 0U
            : (uint16_t)(NEST_EFFECT_WEIGHT_FULL_PERMILLE - others);
    if (bounded > remaining) {
        bounded = remaining;
    }

    s_response_weights[source] = bounded;
    s_response_weight_set[source] = true;
}

uint16_t nest_effect_get_response_weight(butterfly_response_source_t source)
{
    if (!source_is_valid(source)) {
        return 0U;
    }
    return s_response_weights[source];
}

static uint16_t effective_response_weight(butterfly_response_source_t source)
{
    if (!source_is_valid(source)) {
        return 0U;
    }
    return s_response_weight_set[source]
               ? s_response_weights[source]
               : NEST_EFFECT_WEIGHT_FULL_PERMILLE;
}

static uint8_t scale_u8(uint8_t value, uint16_t weight)
{
    return (uint8_t)(((uint32_t)value * weight + 500U) /
                     NEST_EFFECT_WEIGHT_FULL_PERMILLE);
}

static int8_t scale_i8(int8_t value, uint16_t weight)
{
    const int32_t scaled = (int32_t)value * (int32_t)weight;
    return (int8_t)(scaled / (int32_t)NEST_EFFECT_WEIGHT_FULL_PERMILLE);
}

static butterfly_response_t weighted_response(const butterfly_response_t *input,
                                               uint16_t weight)
{
    butterfly_response_t output = *input;
    output.breath_amplitude = scale_u8(input->breath_amplitude, weight);
    output.wing_spread = scale_u8(input->wing_spread, weight);
    output.body_core = scale_u8(input->body_core, weight);
    output.edge_light = scale_u8(input->edge_light, weight);
    output.color_temperature = scale_u8(input->color_temperature, weight);
    output.clarity = scale_u8(input->clarity, weight);
    output.density = scale_u8(input->density, weight);
    output.activity = scale_u8(input->activity, weight);
    output.stillness = scale_u8(input->stillness, weight);
    output.flow_direction = scale_i8(input->flow_direction, weight);
    output.group_sync = scale_u8(input->group_sync, weight);
    output.warmth = scale_u8(input->warmth, weight);
    output.moisture = scale_u8(input->moisture, weight);
    output.growth = scale_u8(input->growth, weight);
    return output;
}

static nest_butterfly_effect_t make_simple_effect(
    nest_papillon_command_id_t command_id)
{
    const nest_butterfly_effect_t effect = {
        .command_id = command_id,
        .payload = {0},
        .payload_len = 0,
        .priority = 0,
    };
    return effect;
}

static nest_butterfly_effect_t make_energy_effect(uint8_t energy)
{
    const nest_butterfly_effect_t effect = {
        .command_id = NEST_PAPILLON_CMD_MUSIC_ENERGY,
        .payload = {energy},
        .payload_len = 1,
        .priority = 0,
    };
    return effect;
}

static nest_butterfly_effect_t make_color_effect(uint8_t r, uint8_t g,
                                                 uint8_t b)
{
    const nest_butterfly_effect_t effect = {
        .command_id = NEST_PAPILLON_CMD_SET_COLOR,
        .payload = {r, g, b},
        .payload_len = 3,
        .priority = 0,
    };
    return effect;
}

bool nest_effect_broadcast_ready(void)
{
    return nest_radio_broadcast_ready();
}

bool nest_effect_current_ready(void)
{
    return nest_radio_current_ready();
}

static bool response_transport_ready(butterfly_group_mode_t mode)
{
    if (mode == BUTTERFLY_GROUP_MODE_SOLO) {
        return nest_radio_current_ready();
    }
    if (mode == BUTTERFLY_GROUP_MODE_DUET ||
        mode == BUTTERFLY_GROUP_MODE_SWARM) {
        return nest_radio_broadcast_ready();
    }
    return false;
}

/* NATURE keeps its existing colour translation and 30-second throttle. */
static esp_err_t apply_nature_response(const butterfly_response_t *response)
{
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    nest_season_field_rgb(response->color_temperature, response->clarity,
                          response->moisture, &r, &g, &b);

    if (!response_transport_ready(response->group_mode)) {
        s_nature_sent = false;
        return ESP_ERR_INVALID_STATE;
    }

    if (s_nature_sent) {
        const int delta = abs((int)r - (int)s_nature_rgb[0]) +
                          abs((int)g - (int)s_nature_rgb[1]) +
                          abs((int)b - (int)s_nature_rgb[2]);
        if (delta < NATURE_COLOR_DELTA_MIN) {
            return ESP_ERR_INVALID_STATE;
        }
        const int64_t now_us = esp_timer_get_time();
        if ((now_us - s_nature_last_send_us) <
            (int64_t)NATURE_MIN_SEND_INTERVAL_MS * 1000) {
            return ESP_ERR_INVALID_STATE;
        }
    }

    const nest_butterfly_effect_t effect = make_color_effect(r, g, b);
    const esp_err_t ret = nest_radio_send_effect(&effect, response->group_mode);
    if (ret == ESP_OK) {
        s_nature_rgb[0] = r;
        s_nature_rgb[1] = g;
        s_nature_rgb[2] = b;
        s_nature_sent = true;
        s_nature_last_send_us = esp_timer_get_time();
        ESP_LOGI(TAG,
                 "nature response: colour %u,%u,%u (warmth=%u clarity=%u)",
                 r, g, b, response->color_temperature, response->clarity);
    }
    return ret;
}

/* MUSIC and RHYTHM both ask the butterflies to follow what the room is
 * playing, and on the wire that is one mode: a wing stores the energy byte but
 * only draws it after MUSIC_MODE has put it in that mode (wing app_main.c:334,
 * render_music_frame). Energy alone is received and then ignored - which is
 * why a healthy beat readout (bpm locked, energy moving) still produced three
 * motionless butterflies. Both worlds therefore have to enter the mode first.
 *
 * Re-entering when the group mode changes keeps SOLO/SWARM consistent with
 * what the transport already chose for the energy frames that follow. */
static esp_err_t ensure_music_mode(butterfly_group_mode_t mode)
{
    if (s_music_mode_on && s_music_group_mode == mode) {
        return ESP_OK;
    }

    const nest_butterfly_effect_t enter =
        make_simple_effect(NEST_PAPILLON_CMD_MUSIC_MODE);
    const esp_err_t ret = nest_radio_send_effect(&enter, mode);
    if (ret != ESP_OK) {
        s_music_mode_on = false;
        return ret;
    }
    s_music_mode_on = true;
    s_music_group_mode = mode;
    ESP_LOGI(TAG, "enter -> MUSIC_MODE (group=%d)", (int)mode);
    return ESP_OK;
}

/* RHYTHM deliberately serializes only activity through the already-supported
 * energy byte. BPM, phase, section and memory do not exist on this wire. */
static esp_err_t apply_rhythm_response(const butterfly_response_t *response)
{
    if (response->duration_ms == BUTTERFLY_RESPONSE_DURATION_RELEASE_MS) {
        const nest_butterfly_effect_t release =
            make_simple_effect(NEST_PAPILLON_CMD_DEFAULT);
        const esp_err_t ret = nest_radio_send_effect(&release, response->group_mode);
        if (ret == ESP_OK) {
            s_music_mode_on = false;
        }
        ESP_LOGI(TAG, "rhythm response: release -> DEFAULT");
        return ret;
    }

    const esp_err_t entered = ensure_music_mode(response->group_mode);
    if (entered != ESP_OK) {
        return entered;
    }

    const nest_butterfly_effect_t energy =
        make_energy_effect(response->activity);
    return nest_radio_send_effect(&energy, response->group_mode);
}

static esp_err_t apply_music_response(const butterfly_response_t *response)
{
    if (response->duration_ms == BUTTERFLY_RESPONSE_DURATION_RELEASE_MS) {
        const nest_butterfly_effect_t release =
            make_simple_effect(NEST_PAPILLON_CMD_DEFAULT);
        const esp_err_t ret =
            nest_radio_send_effect(&release, response->group_mode);
        if (ret == ESP_OK) {
            s_music_mode_on = false;
        }
        ESP_LOGI(TAG, "music response: release -> DEFAULT");
        return ret;
    }

    const esp_err_t entered = ensure_music_mode(response->group_mode);
    if (entered != ESP_OK) {
        return entered;
    }

    const nest_butterfly_effect_t energy =
        make_energy_effect(response->activity);
    return nest_radio_send_effect(&energy, response->group_mode);
}

esp_err_t nest_effect_apply_response(const butterfly_response_t *response)
{
    if (response == NULL || !source_is_valid(response->source)) {
        return ESP_ERR_INVALID_ARG;
    }

    if (response->source == BUTTERFLY_RESPONSE_SOURCE_TIME ||
        response->source == BUTTERFLY_RESPONSE_SOURCE_COSMOS) {
        ESP_LOGD(TAG, "response from %s not translatable yet",
                 butterfly_response_source_name(response->source));
        return ESP_ERR_NOT_SUPPORTED;
    }

    const uint16_t weight = effective_response_weight(response->source);
    if (weight == 0U) {
        return ESP_OK;
    }
    const butterfly_response_t weighted = weighted_response(response, weight);

    switch (weighted.source) {
    case BUTTERFLY_RESPONSE_SOURCE_NATURE:
        return apply_nature_response(&weighted);
    case BUTTERFLY_RESPONSE_SOURCE_MUSIC:
        return apply_music_response(&weighted);
    case BUTTERFLY_RESPONSE_SOURCE_RHYTHM:
        return apply_rhythm_response(&weighted);
    case BUTTERFLY_RESPONSE_SOURCE_TIME:
    case BUTTERFLY_RESPONSE_SOURCE_COSMOS:
    default:
        return ESP_ERR_NOT_SUPPORTED;
    }
}
