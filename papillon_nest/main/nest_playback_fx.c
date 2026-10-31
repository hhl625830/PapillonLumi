/*
 * nest_playback_fx - playback-chain audio effects (L2 SERVICE).
 * See nest_playback_fx.h for the design and layer rules.
 */

#include "nest_playback_fx.h"

#include "esp_log.h"

#include "esp_ae_fade.h"

static const char *TAG = "nest_playback_fx";

/* 30 ms ramp: long enough to remove the pop, short enough that a track
 * switch still feels immediate (about 1-2 MP3 frames / 2-3 WAV steps). */
#define NEST_PLAYBACK_FX_FADE_MS 30u

typedef enum {
    FX_OFF = 0,
    FX_FADEIN,   /* ramping weight 0 -> 1 */
    FX_RUN,      /* ramp done: pass-through, no esp_ae call */
    FX_FADEOUT,  /* ramping weight 1 -> 0; caller counts the exit frames */
} fx_mode_t;

static esp_ae_fade_handle_t s_fade = NULL;
static fx_mode_t            s_mode = FX_OFF;
static uint32_t             s_rate = 0;
static size_t               s_fadein_left = 0; /* frames left in the fade-in ramp */
static bool                 s_warned = false;

static size_t fade_frames(uint32_t rate)
{
    /* Number of stereo frames that roughly span the ramp time. */
    return (size_t)((uint64_t)rate * NEST_PLAYBACK_FX_FADE_MS / 1000u);
}

/* Close any existing handle and open a fresh one in `mode`. Re-opening keeps
 * the semantics unambiguous (weight starts exactly at the mode's initial
 * value) instead of relying on reset() remembering the original config. */
static esp_err_t open_fade(esp_ae_fade_mode_t mode)
{
    if (s_fade) {
        esp_ae_fade_close(s_fade);
        s_fade = NULL;
    }

    esp_ae_fade_cfg_t cfg = {
        .mode            = mode,
        .curve           = ESP_AE_FADE_CURVE_LINE,
        .transit_time    = NEST_PLAYBACK_FX_FADE_MS,
        .sample_rate     = s_rate,
        .channel         = 2,
        .bits_per_sample = 16,
    };
    esp_ae_err_t err = esp_ae_fade_open(&cfg, &s_fade);
    if (err != ESP_AE_ERR_OK || !s_fade) {
        ESP_LOGE(TAG, "fade_open(mode=%d) failed: %d", (int)mode, (int)err);
        s_fade = NULL;
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t nest_playback_fx_begin(uint32_t sample_rate)
{
    s_rate   = sample_rate;
    s_warned = false;
    if (open_fade(ESP_AE_FADE_MODE_FADE_IN) != ESP_OK) {
        s_mode = FX_OFF;
        return ESP_FAIL;
    }
    s_mode         = FX_FADEIN;
    s_fadein_left  = fade_frames(s_rate);
    return ESP_OK;
}

void nest_playback_fx_process(int16_t *pcm, size_t frames)
{
    if (!s_fade || !pcm || frames == 0) {
        return;
    }
    /* FX_RUN is a deliberate no-op: once the fade-in ramp is complete we stop
     * touching the stream entirely, so steady playback has zero cost and the
     * fade weight can never wrap back to 0. */
    if (s_mode == FX_RUN || s_mode == FX_OFF) {
        return;
    }

    esp_ae_err_t err = esp_ae_fade_process(s_fade, (uint32_t)frames, pcm, pcm);
    if (err != ESP_AE_ERR_OK) {
        if (!s_warned) {
            ESP_LOGW(TAG, "fade_process err=%d, passing through", (int)err);
            s_warned = true;
        }
        return; /* buffer left untouched on error */
    }

    if (s_mode == FX_FADEIN) {
        if (frames >= s_fadein_left) {
            s_fadein_left = 0;
            s_mode        = FX_RUN; /* ramp finished */
        } else {
            s_fadein_left -= frames;
        }
    }
    /* FX_FADEOUT: exit is driven by the caller's frame budget, not here. */
}

size_t nest_playback_fx_begin_fadeout(void)
{
    if (open_fade(ESP_AE_FADE_MODE_FADE_OUT) != ESP_OK) {
        s_mode = FX_OFF;
        return 0; /* caller closes immediately; no ramp possible */
    }
    s_mode = FX_FADEOUT;
    return fade_frames(s_rate);
}

void nest_playback_fx_end(void)
{
    if (s_fade) {
        esp_ae_fade_close(s_fade);
        s_fade = NULL;
    }
    s_mode        = FX_OFF;
    s_fadein_left = 0;
    s_rate        = 0;
}
