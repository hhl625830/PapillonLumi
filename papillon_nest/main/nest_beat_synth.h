#pragma once

/* L2 SERVICE: Synthetic PCM injection source for the RHYTHM beat chain.
 *
 * STEP 05 / T03. Why this is a shipping module and not a test scaffold:
 * the PRD (§7.6 decision 2) names three jobs for it -
 *   1. the quantitative input for T1 parameter tuning (a known BPM is the only
 *      way to say "the detector reads 118 when the room is 120");
 *   2. the acceptance channel for A3-2 / A3-3 when the microphone is absent
 *      (Q1 = C layered degradation: the chain is still verified, only the
 *      transducer is missing);
 *   3. the bridge that lets scripts/test_nest_beat_synth.c exercise on the
 *      host the exact code path the firmware runs.
 *
 * The invariant that makes those three work: it replaces the UPSTREAM-MOST
 * data source and nothing else. `nest_beat_capture` calls either
 * `i2s_channel_read()` or `nest_beat_synth_fill()`; everything downstream -
 * nest_beat_push_pcm -> pop -> nest_world_rhythm_set_frame - is byte-identical.
 * If the synth ever grows its own path to the world, all three jobs stop being
 * evidence of anything.
 *
 * Deliberately dependency-free, same as nest_beat: only the C standard library
 * plus <math.h>. No ESP-IDF, no LVGL, no HAL. That is what lets the host test
 * compile this very translation unit with no board.
 *
 * Determinism is a requirement, not a nicety. The PRNG is an explicit xorshift
 * in this file (never rand(), whose sequence libc is free to change), so a
 * failure reproduces bit-for-bit on the host and on the target.
 *
 * Threading: single producer, like nest_beat. One task calls fill().
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A click, in samples. 40 at 16 kHz is 2.5 ms: long enough to be a transient
 * rather than a tick, short enough that two never merge into one onset. */
#define NEST_BEAT_SYNTH_CLICK_SAMPLES 40

typedef struct {
    uint32_t sample_rate_hz; /* must be > 0 */
    uint16_t channels;       /* 1..8. 2 duplicates slot 0, as a mono mic in a
                              * 2-slot standard-I2S stream does */
    float    bpm;            /* 0 = no clicks at all (silence / noise floor only) */
    float    click_level;    /* 0..1, peak of the decaying burst  */
    float    noise_level;    /* 0..1, uniform white noise, the "room" */
    float    jitter_ms;      /* +/- uniform jitter per click, 0 = a metronome */
    uint32_t seed;           /* PRNG seed; same seed => same waveform */
} nest_beat_synth_config_t;

/* The defaults that reproduce the A3-2 acceptance input: a 120 BPM metronome
 * at 16 kHz mono, click only, no room noise, no jitter. */
#define NEST_BEAT_SYNTH_DEFAULT_BPM         120.0f
#define NEST_BEAT_SYNTH_DEFAULT_CLICK_LEVEL 0.43f /* 14000/32767, as in the T10 test */
#define NEST_BEAT_SYNTH_DEFAULT_SEED        0xDEADBEEFu

/*
 * Validate and adopt `cfg`, resetting the waveform to sample zero.
 * Returns false (changing nothing) for a NULL config, a zero sample rate,
 * channels outside 1..8, a negative bpm, or levels outside 0..1.
 *
 * A bpm above the beat detector's own 220 BPM ceiling is accepted: the synth
 * is allowed to generate input the detector is expected to reject.
 */
bool nest_beat_synth_start(const nest_beat_synth_config_t *cfg);

/* Stop generating. fill() then writes zeros and returns 0. */
void nest_beat_synth_stop(void);

bool nest_beat_synth_active(void);

/* The configuration currently in effect. False when not started. */
bool nest_beat_synth_config(nest_beat_synth_config_t *out);

/*
 * Write `frames` frames of interleaved 16-bit PCM - the same shape and units
 * i2s_channel_read() produces for the same slot count - and return how many
 * frames were written.
 *
 * Returns 0 (not an error, just nothing) when not started or for a NULL
 * buffer. Block boundaries are handled exactly as a read callback would: a
 * click that straddles one is continued into the next buffer rather than
 * restarted, which is the whole reason the click cursor lives in module state
 * instead of being a local inside this function.
 */
size_t nest_beat_synth_fill(int16_t *out, size_t frames);

/* Clicks generated since start(). Lets a test assert "12 s at 120 BPM placed
 * 24 clicks" - i.e. that the input really was the signal the test claims. */
uint32_t nest_beat_synth_clicks_emitted(void);

#ifdef __cplusplus
}
#endif
