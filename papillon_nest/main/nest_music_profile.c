#include "nest_music_profile.h"

#include "esp_err.h"
#include "esp_log.h"
#include "nest_device_store.h"
#include "nest_effect.h"
#include "nest_response.h"

static const char *TAG = "nest_music_profile";

/* One energy frame is held slightly longer than the 80 ms sync period so a
 * single dropped tick never looks like the music stopped. */
#define NEST_MUSIC_PROFILE_FRAME_HOLD_MS 250
/* Mode entry is announced once; the butterflies ramp in over this window. */
#define NEST_MUSIC_PROFILE_MODE_TRANSITION_MS 200
#define NEST_MUSIC_PROFILE_BREATH_PERIOD_SLOW_MS 1400
#define NEST_MUSIC_PROFILE_BREATH_PERIOD_FAST_MS 320

/* Latched playback state: the transition into / out of music mode is derived
 * from it, so the caller can just report the state on every tick. */
static bool s_playing = false;

static butterfly_group_mode_t group_mode_from_device_count(uint8_t count)
{
    if (count >= 3) {
        return BUTTERFLY_GROUP_MODE_SWARM;
    }
    if (count == 2) {
        return BUTTERFLY_GROUP_MODE_DUET;
    }
    return BUTTERFLY_GROUP_MODE_SOLO;
}

/* Louder passage -> shorter breath cycle. Monotonic in energy. */
static uint16_t breath_period_for_energy(uint8_t energy)
{
    uint32_t span = NEST_MUSIC_PROFILE_BREATH_PERIOD_SLOW_MS - NEST_MUSIC_PROFILE_BREATH_PERIOD_FAST_MS;
    uint32_t period = NEST_MUSIC_PROFILE_BREATH_PERIOD_SLOW_MS - (span * (uint32_t)energy / 255u);
    if (period > NEST_MUSIC_PROFILE_BREATH_PERIOD_SLOW_MS) {
        period = NEST_MUSIC_PROFILE_BREATH_PERIOD_SLOW_MS;
    }
    return (uint16_t)period;
}

static void fill_music_frame(butterfly_response_t *response, uint8_t energy)
{
    response->duration_ms = NEST_MUSIC_PROFILE_FRAME_HOLD_MS;
    response->activity = energy;
    response->breath_amplitude = energy;
    response->breath_period_ms = breath_period_for_energy(energy);
    /* Loud passages leave no room for stillness. */
    response->stillness = (uint8_t)(255u - (uint32_t)energy);
    /* warmth / moisture / growth stay 0: MUSIC drives motion, not the nature
     * perception axes - those belong to NATURE (T08). */
}

esp_err_t nest_music_profile_feed(uint8_t energy, bool playing)
{
    esp_err_t ret = ESP_OK;
    butterfly_response_t response;
    butterfly_response_init(&response, BUTTERFLY_RESPONSE_SOURCE_MUSIC);
    response.group_mode = group_mode_from_device_count(nest_device_store_connection_count());

    if (playing != s_playing) {
        /* Build the frame for the state we are moving *to*. The latch only
         * moves if the response actually went out: a transition that was
         * dropped (transport down) is retried on the next tick instead of being
         * swallowed, which is what the player's old readiness gate achieved. */
        if (playing) {
            fill_music_frame(&response, energy);
            response.transition_ms = NEST_MUSIC_PROFILE_MODE_TRANSITION_MS;
            ret = nest_effect_apply_response(&response);
            if (ret == ESP_OK) {
                s_playing = true;
                ESP_LOGI(TAG, "music mode on: energy=%u", (unsigned)energy);
            }
            return ret;
        }

        response.stillness = 255;
        ret = nest_effect_apply_response(&response);
        if (ret == ESP_OK) {
            s_playing = false;
            ESP_LOGI(TAG, "music %s: release", butterfly_response_source_name(response.source));
        }
        return ret;
    }

    if (!playing) {
        /* Already idle and nothing changed: nothing to emit. */
        return ESP_ERR_INVALID_STATE;
    }

    fill_music_frame(&response, energy);
    return nest_effect_apply_response(&response);
}

void nest_music_profile_reset(void)
{
    s_playing = false;
}
