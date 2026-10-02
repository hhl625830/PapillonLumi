#pragma once

/* L2 SERVICE: Beat Engine - the data source behind the RHYTHM world.
 *
 * Deliberately dependency-free: the only includes are the C standard library.
 * No LVGL, no HAL, no ESP-IDF. This mirrors nest_season, and for the same
 * reason - manual SS14 asks for a pure algorithm module, and staying free of
 * the SDK is what lets scripts/test_nest_beat.c compile the *same*
 * translation unit on the host and check the detector against synthetic PCM
 * with no board and no microphone.
 *
 * Manual SS14, verbatim pipeline, one function per stage:
 *
 *   PCM -> Energy -> Noise Floor -> Smoothing -> Onset
 *       -> Interval History -> BPM -> Confidence -> Phase -> BeatFrame
 *
 * Why this is not blocked by H1
 * -----------------------------
 * H1 is an open hardware question: the schematic net I2S0DIN is on IO47 while
 * the firmware drives IO47 as playback DOUT, so the direction conflict has to
 * be settled with a logic analyser before anyone enables I2S RX
 * (docs/PLAN/H1_H2_硬件门禁结论_2026-09-19.md SS2). H2 has been downgraded to
 * a selection decision: Standard I2S, 16 kHz, 16 bit, mono.
 *
 * None of that changes what a beat detector *is*. So this module takes plain
 * interleaved PCM and never asks where the samples came from:
 *
 *   - The sample rate is a runtime argument, not a compile-time constant, so
 *     "16 kHz" is the documented default rather than a baked-in assumption.
 *     If H1 forces 32 kHz or a 4-slot TDM layout, only the call site changes.
 *   - Only channel 0 is read. ES7210 labels its outputs SDOUT1 and SDOUT2;
 *     under the default Standard I2S mono configuration SDOUT1 carries the
 *     microphone, and an interleaved stream therefore repeats the same sample
 *     in both slots - so slot 0 is right for mono, for 2-channel, and for the
 *     TDM layout H2 leaves open (where the first slot is still the first
 *     microphone). That is the single hardware assumption in this module, and
 *     it is a *choice of slot*, not a claim about a GPIO. Batch 2 is where it
 *     gets checked against a real waveform.
 *   - Timestamps are derived from the sample count, not from a wall clock, so
 *     there is no clock dependency and no drift against the audio.
 *
 * The result: when H1 closes, batch 2 is a wiring change (an I2S RX read
 * callback feeding nest_beat_push_pcm), not a rewrite. Nothing in this file
 * has to be reopened.
 *
 * Threading: single-writer. nest_beat_push_pcm() is meant to be called from
 * exactly one task (batch 2's capture task) and takes no lock, because the
 * ownership rule of the project already gives the capture path to one task.
 * The readers (nest_beat_pop / nest_beat_latest / nest_beat_stats) copy out a
 * frame; a torn read is possible on the other task, which is why the queue
 * exists - a UI that misses a frame will take the next one, and the frame it
 * takes is always a whole one, never a half-written struct.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* --------------------------------------------------------------------------
 * The frame (manual SS8.3, frozen - field names and types are not ours)
 * -------------------------------------------------------------------------- */

typedef struct {
    uint32_t seq;
    uint32_t timestamp_ms;
    float    energy;
    bool     onset;
    float    bpm;
    float    confidence;
    float    phase;
} nest_beat_frame_t;

/* --------------------------------------------------------------------------
 * Configuration
 * -------------------------------------------------------------------------- */

/* Manual SS8.2 names MIC-L / MIC-R into a single ES7210, and H2 settled on
 * 16 kHz / 16 bit / mono. These are the defaults the arbiter will request; they
 * are defaults, not requirements. */
#define NEST_BEAT_DEFAULT_SAMPLE_RATE_HZ 16000
#define NEST_BEAT_DEFAULT_CHANNELS       1

/* Analysis hop. 256 samples at 16 kHz is 16 ms, i.e. ~62 frames per second:
 * fast enough to place an onset, slow enough that the detector is not the
 * most expensive thing on the core. Frames are produced at sample_rate/hop. */
#define NEST_BEAT_DEFAULT_HOP_SAMPLES 256

/* --- Tempo window ------------------------------------------------------- */

/* Manual SS8.3 does not fix a range. These bounds exist so a stray onset
 * cannot report a tempo no one can dance to: 40 BPM is 1.5 s per beat,
 * 220 BPM is 0.27 s. Anything outside is folded back in by octave correction
 * (see NEST_BEAT_MIN_BPM / MAX below) rather than clamped away silently. */
#define NEST_BEAT_MIN_BPM 40.0f
#define NEST_BEAT_MAX_BPM 220.0f

/* Onsets closer together than this are treated as one beat, not two. 0.27 s is
 * exactly the 220 BPM floor; a real double-trigger inside a single beat
 * (percussion flam, a click) is shorter than the fastest tempo we report. */
#define NEST_BEAT_MIN_ONSET_INTERVAL_MS 250

/* How many onset intervals feed the tempo estimate. Eight is about four bars
 * of 4/4 - long enough to average out a flam or a missed onset, short enough
 * that a tempo change is followed within a few beats. */
#define NEST_BEAT_INTERVAL_HISTORY 8

/* Confidence is zero until this many intervals are known. Two intervals can
 * agree by coincidence; four cannot. */
#define NEST_BEAT_CONFIDENCE_MIN_INTERVALS 4

/* How many produced frames may sit unread before the oldest is dropped.
 * 8 frames is ~128 ms at the default hop - about one and a half beats. */
#define NEST_BEAT_QUEUE_DEPTH 8

/* --------------------------------------------------------------------------
 * Configuration
 * -------------------------------------------------------------------------- */

/*
 * Set the stream shape. Must be called before the first push; changing it
 * mid-stream would make the frame timestamps meaningless, so it is refused
 * while frames are queued rather than silently reinterpreting the backlog.
 *
 * `sample_rate_hz` must be non-zero and `channels` must be 1..8. Returns false
 * (and changes nothing) for anything else.
 */
bool nest_beat_configure(uint32_t sample_rate_hz, uint16_t channels);

/* True once nest_beat_configure() has succeeded. */
bool nest_beat_configured(void);

/* The stream shape currently in effect. Returns 0 / 0 before configuration. */
uint32_t nest_beat_sample_rate(void);
uint16_t nest_beat_channels(void);

/* --------------------------------------------------------------------------
 * Input - the PCM side
 * -------------------------------------------------------------------------- */

/*
 * Feed `frames` frames of interleaved 16-bit PCM and drain whatever analysis
 * frames came out.
 *
 * Returns the number of frames written to the output queue, which may exceed
 * `frames` only in the sense of a partial frame carried to the next call
 * (never more than one per call in practice). A return of 0 is normal, not an
 * error: at 16 kHz with a 256-sample hop a 64-frame buffer produces a frame
 * only one call in four.
 *
 * Dropping to the oldest when the queue is full is deliberate. A beat the UI
 * missed by one refresh cycle is stale by definition, and blocking the capture
 * task to preserve it would cost far more than it saves.
 *
 * `pcm` is read-only. NULL is a no-op returning 0.
 */
size_t nest_beat_push_pcm(const int16_t *pcm, size_t frames);

/*
 * Clear every stage of the pipeline: noise floor, smoothing, onset statistics,
 * interval history, tempo lock, phase origin and the frame queue. The
 * configuration survives, so batch 2 can re-enter RHYTHM without reconfiguring.
 *
 * This is what manual SS8.8 HOLD 3s calls "Beat OFF".
 */
void nest_beat_reset(void);

/* --------------------------------------------------------------------------
 * Output - the consumers
 * -------------------------------------------------------------------------- */

/*
 * Take the oldest unconsumed frame. False when the queue is empty, which is
 * the normal case for a UI that polls faster than 62 Hz.
 */
bool nest_beat_pop(nest_beat_frame_t *out);

/* The newest frame, kept in sync with the pop path. False before the first
 * frame exists. Cheaper than pop() for a poller that does not care about
 * ordering. */
bool nest_beat_latest(nest_beat_frame_t *out);

/* Frames waiting to be read. */
size_t nest_beat_pending(void);

/* --------------------------------------------------------------------------
 * Introspection - for the serial log and for the RHYTHM world
 * -------------------------------------------------------------------------- */

/* Everything the intermediate stages hold, so a reviewer can see *why* a
 * frame looks the way it does instead of inferring it from bpm alone. The
 * manual freezes the outputs, not the internals, which is exactly why these
 * are worth surfacing while the parameters are still being tuned on real
 * audio. */
typedef struct {
    float    noise_floor;     /* stage 3: the ambient level energy is measured against */
    float    smoothed_energy; /* stage 4: after asymmetric smoothing */
    float    onset_threshold; /* adaptive, mean + k * stddev of recent energy flux */
    uint32_t onset_count;     /* lifetime onsets, including suppressed ones */
    uint32_t samples_seen;
    bool     tempo_locked;
    float    bpm;             /* 0 until the confidence floor is reached */
    float    confidence;      /* 0..1 */
    float    phase;           /* 0..1 within the current beat */
} nest_beat_stats_t;

/* Snapshot of the internal stages. False only for a NULL `out`. */
bool nest_beat_stats(nest_beat_stats_t *out);

/* "no beat" is expressed as zero BPM, and this is the name for the log. */
const char *nest_beat_state_name(void);

#ifdef __cplusplus
}
#endif
