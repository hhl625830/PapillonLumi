#include "nest_effect.h"

#include "esp_err.h"
#include "esp_log.h"

#include "nest_radio.h"

static const char *TAG = "nest_effect";

/* Music mode is announced once per entry and released once per exit; the
 * energy stream then rides on top of it. */
static bool s_music_mode_on;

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

/* Semantic -> protocol. This batch only implements MUSIC, and it does so by
 * reusing the existing command path, so the broadcast behaviour is bit-for-bit
 * what nest_player used to drive directly:
 *   release (duration_ms == 0)  -> DEFAULT, once
 *   first frame of a playing run -> MUSIC_MODE once, then the energy frame
 *   every subsequent frame      -> MUSIC_ENERGY
 *
 * TODO(T08/T11): TIME / COSMOS / NATURE / RHYTHM sources arrive with their own
 * worlds; until then they return ESP_ERR_NOT_SUPPORTED instead of guessing. */
esp_err_t nest_effect_apply_response(const butterfly_response_t *response)
{
    if (!response) {
        return ESP_ERR_INVALID_ARG;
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
