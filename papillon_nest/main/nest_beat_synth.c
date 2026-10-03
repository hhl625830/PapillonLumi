/* nest_beat_synth - synthetic PCM injection source (STEP 05 / T03).
 *
 * See nest_beat_synth.h for why this ships. The one rule worth repeating here:
 * this file is the UPSTREAM-MOST source and nothing else. It must not learn
 * about nest_beat, the RHYTHM world, or any transport - it hands back PCM and
 * stops.
 */

#include "nest_beat_synth.h"

#include <math.h>

/* Click shape. 1800 Hz with an exp(-4 * n / len) envelope, matching the
 * source used by scripts/test_nest_beat.c so the two agree on what "a click"
 * is. A rectangular pulse would not be a transient, and a detector that only
 * handles rectangles is not a detector. */
#define SYNTH_CLICK_HZ      1800.0
#define SYNTH_CLICK_DECAY   4.0

static nest_beat_synth_config_t s_cfg;
static bool     s_active;
static uint64_t s_sample_index; /* frames since start() */
static double   s_ideal_next;   /* unjittered sample index of the next click */
static double   s_next_click;   /* jittered sample index actually used */
static uint32_t s_click_pos;    /* 0..CLICK_SAMPLES, == CLICK_SAMPLES when idle */
static uint32_t s_clicks;
static uint32_t s_rng;

/* xorshift32. Explicit rather than rand(): the sequence must be identical on
 * the host and on the target, or a test that passes here says nothing there. */
static double prng_unit(void)
{
    s_rng ^= s_rng << 13u;
    s_rng ^= s_rng >> 17u;
    s_rng ^= s_rng << 5u;
    return (double)s_rng / 4294967296.0; /* [0, 1) */
}

static int16_t clamp_i16(double v)
{
    if (v > 32767.0) {
        return 32767;
    }
    if (v < -32768.0) {
        return -32768;
    }
    return (int16_t)v;
}

bool nest_beat_synth_start(const nest_beat_synth_config_t *cfg)
{
    if (cfg == NULL || cfg->sample_rate_hz == 0 || cfg->channels < 1 || cfg->channels > 8) {
        return false;
    }
    if (cfg->bpm < 0.0f || cfg->click_level < 0.0f || cfg->click_level > 1.0f) {
        return false;
    }
    if (cfg->noise_level < 0.0f || cfg->noise_level > 1.0f || cfg->jitter_ms < 0.0f) {
        return false;
    }

    s_cfg           = *cfg;
    s_active        = true;
    s_sample_index  = 0;
    s_ideal_next    = 0.0;
    s_next_click    = 0.0;
    s_click_pos     = NEST_BEAT_SYNTH_CLICK_SAMPLES; /* idle, so click 0 fires at once */
    s_clicks        = 0;
    /* A zero seed would freeze xorshift at zero forever, which would silently
     * turn "deterministic" into "constant". Any non-zero seed is fine. */
    s_rng           = cfg->seed != 0u ? cfg->seed : 0x9E3779B9u;
    return true;
}

void nest_beat_synth_stop(void)
{
    s_active = false;
}

bool nest_beat_synth_active(void)
{
    return s_active;
}

bool nest_beat_synth_config(nest_beat_synth_config_t *out)
{
    if (out == NULL || !s_active) {
        return false;
    }
    *out = s_cfg;
    return true;
}

uint32_t nest_beat_synth_clicks_emitted(void)
{
    return s_clicks;
}

static int16_t next_sample(void)
{
    double v = 0.0;

    /* Schedule against the ideal grid, not against where the last click
     * actually landed - otherwise jitter accumulates and a "120 BPM +/- 60 ms"
     * signal drifts into a slower one, which would quietly corrupt A3-4. */
    if (s_cfg.bpm > 0.0f && s_click_pos >= NEST_BEAT_SYNTH_CLICK_SAMPLES &&
        (double)s_sample_index >= s_next_click) {
        s_click_pos = 0;
        s_clicks++;
        s_ideal_next += (double)s_cfg.sample_rate_hz * 60.0 / (double)s_cfg.bpm;
        double next = s_ideal_next;
        if (s_cfg.jitter_ms > 0.0f) {
            const double spread = (double)s_cfg.sample_rate_hz * (double)s_cfg.jitter_ms / 1000.0;
            next += (prng_unit() * 2.0 - 1.0) * spread;
        }
        s_next_click = next;
    }

    if (s_click_pos < NEST_BEAT_SYNTH_CLICK_SAMPLES) {
        const double rel = (double)s_click_pos;
        const double env = exp(-SYNTH_CLICK_DECAY * rel / (double)NEST_BEAT_SYNTH_CLICK_SAMPLES);
        const double t   = rel / (double)s_cfg.sample_rate_hz;
        v += (double)s_cfg.click_level * 32767.0 * env *
             sin(2.0 * M_PI * SYNTH_CLICK_HZ * t);
        s_click_pos++;
    }

    if (s_cfg.noise_level > 0.0f) {
        v += (double)s_cfg.noise_level * 32767.0 * (prng_unit() * 2.0 - 1.0);
    }

    s_sample_index++;
    return clamp_i16(v);
}

size_t nest_beat_synth_fill(int16_t *out, size_t frames)
{
    if (!s_active || out == NULL) {
        return 0;
    }
    for (size_t f = 0; f < frames; ++f) {
        const int16_t v = next_sample();
        /* A mono microphone in a 2-slot standard-I2S stream repeats the same
         * sample in both slots; nest_beat reads slot 0. Duplicating is what
         * makes the channels=2 case a real test of that assumption rather
         * than a different signal. */
        for (uint16_t c = 0; c < s_cfg.channels; ++c) {
            out[f * s_cfg.channels + c] = v;
        }
    }
    return frames;
}
