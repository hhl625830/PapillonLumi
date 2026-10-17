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

/* --------------------------------------------------------------------------
 * Spectrum (T29 §12, task T29-02)
 * ------------------------------------------------------------------------ */

/*
 * A deliberately coarse three-band view of the signal, plus one scalar for
 * "heavy or light".
 *
 * It is a separate struct on purpose: nest_beat_frame_t (7 fields) and
 * nest_beat_stats_t (9 fields) are frozen contracts that the RHYTHM world,
 * the serial log and the host tests all read, so T29 §12.1 rules that the
 * bands must NOT be folded into either of them.
 *
 * What the numbers mean
 * ---------------------
 *   band_<x>01    share of the frame's energy in that band, 0..1. The three
 *                 sum to 1 whenever `valid` is true. Negative means
 *                 "unavailable" (see `valid`).
 *   centroid01    spectral centre of mass, 0..1 on a log-frequency axis from
 *                 NEST_BEAT_SPECTRUM_F_MIN_HZ to F_MAX_HZ. Low = heavy.
 *   spectral_balance  -1 (heavy / low-end) .. +1 (light / airy). Derived from
 *                 centroid01, so the two can never disagree.
 *   band_<x>_rms  absolute RMS per band, same 0..1 full-scale basis as
 *                 `energy`. Kept separate from the shares because the shares
 *                 are dimensionless: a whisper and a shout have the same
 *                 balance, and only the RMS can tell them apart.
 *
 * Why not a real FFT (T29 §12)
 * ----------------------------
 * RHYTHM uses "frequency" for exactly three things: a three-way coarse
 * classification, a heavy/light scalar, and a direction cue for the star-path
 * trajectory. All three are coarse. Spectral centre of mass is a weighted
 * mean, and a weighted mean over 1024 bins differs from one over 3 bands by
 * far less than the band edges themselves are uncertain. A full FFT would
 * cost several percent of a core and would drag in esp-dsp, which AGENTS
 * §10.8 forbids introducing without approval.
 */
typedef struct {
    float band_low01;
    float band_mid01;
    float band_high01;
    float centroid01;
    float spectral_balance;
    float band_low_rms;
    float band_mid_rms;
    float band_high_rms;
    bool  valid;
} nest_beat_spectrum_t;

/* Lower / upper edge of the log-frequency axis `centroid01` is normalised
 * against, and the two crossover points that split the bands.
 *
 * UNVERIFIED (TODO(T29-06)): 250 Hz and 2 kHz are the usual speech/music
 * split and are what the host sweep tests against, but they have not been
 * tuned on this board's microphone. Do not treat them as frozen.
 */
#define NEST_BEAT_SPECTRUM_F_MIN_HZ 40.0f
#define NEST_BEAT_SPECTRUM_F_MAX_HZ 8000.0f
#define NEST_BEAT_SPECTRUM_LOW_EDGE_HZ  250.0f
#define NEST_BEAT_SPECTRUM_MID_EDGE_HZ  2000.0f

/*
 * The latest spectrum. False for a NULL `out`; `valid` inside the struct is
 * false before the first analysed hop and whenever the configured sample rate
 * is too low to place the 2 kHz crossover below Nyquist.
 */
bool nest_beat_spectrum(nest_beat_spectrum_t *out);

/* "no beat" is expressed as zero BPM, and this is the name for the log. */
const char *nest_beat_state_name(void);

#ifdef __cplusplus
}
#endif
