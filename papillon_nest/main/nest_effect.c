#include "nest_effect.h"

#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "nest_radio.h"
#include "nest_season.h"

static const char *TAG = "nest_effect";

/* Music mode is announced once per entry and released once per exit; the
 * energy stream then rides on top of it. */
static bool s_music_mode_on;

/* NATURE moves at the speed of the seasons, so its colour command is throttled
 * hard: the derived RGB changes by single units per day. Re-sending an
 * unchanged colour would be pure radio traffic on a shared antenna. */
#define NATURE_MIN_SEND_INTERVAL_MS 30000
#define NATURE_COLOR_DELTA_MIN      3

static uint8_t s_nature_rgb[3];
static bool    s_nature_sent;
static int64_t s_nature_last_send_us;

static void request_status_after_current_send(void)
{
    esp_err_t ret = nest_radio_request_current_status();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "request current status failed: %s", esp_err_to_name(ret));
    }
}

/* G-C: the old name promised "the group is ready" but really only reported the
 * ESP-NOW path. Split in two so callers stop guessing. */
bool nest_effect_broadcast_ready(void)
{
    return nest_radio_broadcast_ready();
}

bool nest_effect_current_ready(void)
{
    return nest_radio_current_ready();
}

esp_err_t nest_effect_apply_simple(nest_papillon_command_id_t id)
{
    esp_err_t ret = nest_radio_send_current_simple(id);
    if (ret == ESP_OK) {
        request_status_after_current_send();
    }
    return ret;
}

esp_err_t nest_effect_apply_brightness(uint8_t brightness)
{
    esp_err_t ret = nest_radio_send_current_brightness(brightness);
    if (ret == ESP_OK) {
        request_status_after_current_send();
    }
    return ret;
}

esp_err_t nest_effect_apply_color(uint8_t r, uint8_t g, uint8_t b)
{
    esp_err_t ret = nest_radio_send_current_color(r, g, b);
    if (ret == ESP_OK) {
        request_status_after_current_send();
    }
    return ret;
}

/* Semantic -> protocol, NATURE branch.
 *
 * The response carries ten perception fields; the current butterfly protocol can
 * only express colour, brightness and the fixed effect ids. Of those, colour is
 * the one manual SS6.6 actually names for the wings ("colour temperature drifts
 * slowly, never a literal season palette"), so that is what gets sent - through
 * the same shared colour mapping the NATURE screen uses, so screen and wings
 * cannot disagree.
 *
 * Brightness is deliberately NOT touched: the user owns it (R6/SS6.6 - the
 * solstice is not "brighter"), and breath/flow/spread have no command yet. That
 * gap is protocol debt G15; carrying the full response waits for it. */
static esp_err_t apply_nature_response(const butterfly_response_t *response)
{
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    nest_season_field_rgb(response->color_temperature, response->clarity, response->moisture, &r, &g, &b);

    if (!nest_radio_current_ready()) {
        s_nature_sent = false;
        return ESP_ERR_INVALID_STATE;
    }

    if (s_nature_sent) {
        const int delta = abs((int)r - (int)s_nature_rgb[0]) + abs((int)g - (int)s_nature_rgb[1])
                        + abs((int)b - (int)s_nature_rgb[2]);
        if (delta < NATURE_COLOR_DELTA_MIN) {
            return ESP_ERR_INVALID_STATE; /* the season has not moved yet */
        }
        const int64_t now_us = esp_timer_get_time();
        if ((now_us - s_nature_last_send_us) < (int64_t)NATURE_MIN_SEND_INTERVAL_MS * 1000) {
            return ESP_ERR_INVALID_STATE;
        }
    }

    const esp_err_t ret = nest_radio_send_current_color(r, g, b);
    if (ret == ESP_OK) {
        s_nature_rgb[0] = r;
        s_nature_rgb[1] = g;
        s_nature_rgb[2] = b;
        s_nature_sent = true;
        s_nature_last_send_us = esp_timer_get_time();
        ESP_LOGI(TAG, "nature response: colour %d,%d,%d (warmth=%d clarity=%d)", r, g, b,
                 response->color_temperature, response->clarity);
    }
    return ret;
}

/* Semantic -> protocol, RHYTHM branch.
 *
 * Manual §8.1 item 7 is "butterflies follow the room together", so this is a
 * group stream, exactly like MUSIC's: a beat is a property of the room, not of
 * one butterfly, and a unicast would leave eight of them behind.
 *
 * Only energy has a command today. breath_period / group_sync have no protocol
 * field - that is the same gap T07 noted for MUSIC (protocol debt G15) - so
 * they are carried in the response and dropped here rather than approximated
 * into something the wire cannot express. */
static esp_err_t apply_rhythm_response(const butterfly_response_t *response)
{
    if (!nest_radio_broadcast_ready()) {
        return ESP_ERR_INVALID_STATE;
    }

    /* Reuse the energy command rather than adding a second one: on the wire it
     * is "follow this level", and the level is what a beat is. */
    return nest_radio_broadcast_music_energy(response->activity);
}

/* Semantic -> protocol. MUSIC reuses the existing command path so its broadcast
 * behaviour is bit-for-bit what nest_player used to drive directly:
 *   release (duration_ms == 0)  -> DEFAULT, once
 *   first frame of a playing run -> MUSIC_MODE once, then the energy frame
 *   every subsequent frame      -> MUSIC_ENERGY
 *
 * TODO(T11): TIME / COSMOS sources arrive with their own worlds; until then
 * they return ESP_ERR_NOT_SUPPORTED instead of guessing. */
esp_err_t nest_effect_apply_response(const butterfly_response_t *response)
{
    if (!response) {
        return ESP_ERR_INVALID_ARG;
    }

    if (response->source == BUTTERFLY_RESPONSE_SOURCE_NATURE) {
        return apply_nature_response(response);
    }

    if (response->source == BUTTERFLY_RESPONSE_SOURCE_RHYTHM) {
        if (response->duration_ms == BUTTERFLY_RESPONSE_DURATION_RELEASE_MS) {
            /* §8.8 HOLD 3 s: the rhythm radio goes off with everything else. */
            ESP_LOGI(TAG, "rhythm response: release -> DEFAULT");
            return nest_effect_apply_music_active(false);
        }
        return apply_rhythm_response(response);
    }

    if (response->source != BUTTERFLY_RESPONSE_SOURCE_MUSIC) {
        ESP_LOGD(TAG, "response from %s not translatable yet", butterfly_response_source_name(response->source));
        return ESP_ERR_NOT_SUPPORTED;
    }

    /* The MUSIC stream is a group broadcast; without ESP-NOW there is nowhere
     * to send it. Same gate the player used to apply around every call. */
    if (!nest_radio_broadcast_ready()) {
        s_music_mode_on = false;
        return ESP_ERR_INVALID_STATE;
    }

    if (response->duration_ms == BUTTERFLY_RESPONSE_DURATION_RELEASE_MS) {
        s_music_mode_on = false;
        ESP_LOGI(TAG, "music response: release -> DEFAULT");
        return nest_effect_apply_music_active(false);
    }

    if (!s_music_mode_on) {
        s_music_mode_on = true;
        ESP_LOGI(TAG, "music response: enter -> MUSIC_MODE");
        (void)nest_effect_apply_music_active(true);
    }

    return nest_effect_apply_music_energy(response->activity);
}

esp_err_t nest_effect_apply_music_active(bool active)
{
    return nest_radio_broadcast_simple(active ? NEST_PAPILLON_CMD_MUSIC_MODE : NEST_PAPILLON_CMD_DEFAULT);
}

esp_err_t nest_effect_apply_music_energy(uint8_t energy)
{
    return nest_radio_broadcast_music_energy(energy);
}
