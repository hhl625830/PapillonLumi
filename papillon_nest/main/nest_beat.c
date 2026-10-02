#include "nest_beat.h"

/* Beat Engine implementation - task T10, batch 1 (algorithm boundary only).
 *
 * One function region per stage of manual §14, in the order the manual gives
 * them. The stages are kept separate rather than folded into each other
 * because §14 also says the parameters must be settled against real audio
 * before they are frozen: while that is still true, being able to look at the
 * noise floor, the adaptive threshold and the interval history separately is
 * the difference between tuning and guessing.
 *
 * What this file does NOT do, deliberately:
 *   - it does not open I2S, touch a GPIO, or know that a microphone exists
 *   - it does not read a clock; time is derived from the sample count
 *   - it does not allocate, lock, or create a task
 * so that scripts/test_nest_beat.c can run this exact translation unit on the
 * host against synthetic PCM.
 *
 * Known limitation of a v1 energy-flux detector, stated here rather than
 * discovered later: onset detection is driven by the *rise in RMS energy*, not
 * by a spectral flux over an FFT. That reliably finds the beat in percussive
 * material and in a rhythmic room, and it will under-report onsets that do not
 * raise the broadband level - a cymbal wash over a sustained pad, or a room
 * whose pulse sits inside a constant hum. Manual §14 explicitly declines to
 * lock a third-party beat library in v1 for exactly this reason, so this is a
 * known boundary, not a bug to be quietly tolerated. The fix, if device
 * measurement demands it, arrives as a new stage feeding the same Onset
 * output - not as a change to the frame contract.
 */

#include <math.h>
#include <string.h>

/* --- Stage 2/3: noise floor tracking ------------------------------------
 * Two rates, and the asymmetry is the whole point: the floor has to fall
 * quickly when the room goes quiet or a quiet passage stays masked by the
 * loud passage before it, and rise very slowly so a sustained sound does not
 * drag the floor up until it becomes the signal. */
#define NOISE_FALL_ALPHA 0.20f
#define NOISE_RISE_ALPHA 0.002f
/* Floor of the tracker itself. ~-51 dBFS: below the tone of a quiet room, but
 * well above zero, so numerical dust in a silent frame cannot become a
 * "signal" that everything else is then compared against. */
#define NOISE_FLOOR_MIN 0.0025f

/* --- Stage 4: smoothing --------------------------------------------------
 * Fast attack, slow release. The fast attack is what keeps an onset visible
 * after smoothing; the slow release stops the decay of one hit from reading as
 * a negative flux that cancels the next hit. */
#define SMOOTH_ATTACK  0.55f
#define SMOOTH_RELEASE 0.18f

/* --- Stage 5: adaptive onset threshold ----------------------------------
 * Running mean and variance of the positive energy flux, threshold at
 * mean + K * sddev. A fixed threshold was tried first and is the reason this
 * is adaptive: the distance between a finger tap on a desk and a kick drum in
 * a club is far larger than the distance between two quiet passages, so no
 * single number serves both. */
#define FLUX_MEAN_ALPHA 0.10f
#define FLUX_VAR_ALPHA  0.10f
#define FLUX_K          1.6f
/* Absolute floor under the adaptive threshold, so the very first frames - when
 * mean and variance are both still zero and the threshold would be 0 - cannot
 * be triggered by rounding alone. */
#define FLUX_ABS_MIN 0.0001f
/* Relative floor, as a fraction of the energy the frame rose FROM.
 *
 * This exists because of a measured failure. A steady 220 Hz tone at 16 kHz has
 * a period of 72.7 samples, so a 256-sample RMS window never holds a whole
 * number of cycles: the RMS ripples slightly from frame to frame. The adaptive
 * threshold, meanwhile, decays towards zero once the flux statistics settle,
 * so after about two seconds those ripples - around 0.05% of the signal -
 * were crossing a threshold of 1e-4 and being reported as six phantom beats in
 * four seconds.
 *
 * A transient is a *relative* rise, so the floor is relative too: a frame must
 * gain at least this fraction of the level it started from. It costs a click
 * train nothing, because a click out of silence rises from almost nothing, and
 * it rejects ripple with two orders of magnitude of margin. */
#define FLUX_REL_MIN 0.05f
/* The smoothed energy must also clear the noise floor by this factor before an
 * onset is allowed. Keeps the detector from reporting beats in a room that is
 * merely noisy rather than rhythmic. */
#define ONSET_GATE_RATIO 1.35f

/* --- Stage 7: confidence ------------------------------------------------
 * Above this the tempo is reported; below it BPM stays 0 so a consumer can
 * tell "no tempo yet" from "tempo of zero". */
#define CONFIDENCE_LOCK 0.35f

typedef struct {
    bool     configured;
    uint32_t sample_rate_hz;
    uint16_t channels;
    uint32_t hop;

    /* Stage 1 - energy. The window is buffered rather than accumulated as a
     * running sum of squares, because a hop almost never divides evenly into
     * the read size: 160 samples against a 256-sample hop leaves 96 samples of
     * remainder, and a running sum cannot give those back (squares cannot be
     * subtracted). A hop-sized buffer of int16 is 512 bytes and makes the RMS
     * window exact, which matters because the window length is what sets the
     * time resolution of every onset this module reports. */
    int16_t  window[NEST_BEAT_DEFAULT_HOP_SAMPLES];
    uint32_t window_count;
    uint32_t samples_seen;   /* lifetime, and the basis of elapsed_ms() */
    float    energy_raw;     /* pre-smoothing RMS of the latest hop */

    /* Stage 2/3 - noise floor */
    float noise_floor;

    /* Stage 4 - smoothing */
    float smoothed;
    float prev_smoothed;

    /* Stage 5 - onset */
    float    flux;              /* positive energy rise of the latest hop */
    float    flux_mean;
    float    flux_var;
    float    onset_threshold;
    uint32_t onset_count;
    bool     onset_now;         /* onset belonging to the hop being analysed */
    bool     has_last_onset;
    uint32_t last_onset_ms;

    /* Stage 6 - interval history */
    uint32_t intervals[NEST_BEAT_INTERVAL_HISTORY];
    uint8_t  interval_count;
    uint8_t  interval_head;

    /* Stage 7/8 - tempo and phase */
    float    bpm;
    float    confidence;
    bool     tempo_locked;
    float    period_ms;
    float    phase;

    /* Output queue */
    nest_beat_frame_t queue[NEST_BEAT_QUEUE_DEPTH];
    uint8_t           q_head;
    uint8_t           q_count;
    nest_beat_frame_t latest;
    bool              has_latest;
    uint32_t          seq;
    uint32_t          frames_emitted; /* lifetime counter, for the host test */
} nest_beat_ctx_t;

static nest_beat_ctx_t s;

static void     insertion_sort_u32(uint32_t *values, uint8_t count);
static void     analyse_hop(float energy);
static void     emit_frame(uint32_t now);

/* -------------------------------------------------------------------------
 * Time base - derived from the sample count, never from a wall clock.
 * The uint64 intermediate matters: samples_seen * 1000 overflows uint32 after
 * ~268 s at 16 kHz, which is inside a single long listening session.
 * ---------------------------------------------------------------------- */
static uint32_t elapsed_ms(void)
{
    return (uint32_t)(((uint64_t)s.samples_seen * 1000u) / (uint64_t)s.sample_rate_hz);
}

/* -------------------------------------------------------------------------
 * Stage 1 - PCM to energy
 *
 * RMS normalised to 0..1 over the int16 full scale. Not a loudness curve and
 * not A-weighted: a weighting curve is a second parameter set that §14 says
 * must be settled against real audio, and this stage exists to be measured
 * and adjusted, not to be right by construction.
 * ---------------------------------------------------------------------- */
static void stage_energy(const int16_t *pcm, size_t frames)
{
    /* One sample per frame: the channel stride is `channels` and we always
     * take slot 0 (see the "channel 0" note in nest_beat.h). Written as a
     * stride so the index arithmetic stays honest if that choice changes. */
    const size_t stride = (size_t)s.channels;

    s.samples_seen += (uint32_t)frames;

    for (size_t i = 0; i < frames; ++i) {
        s.window[s.window_count++] = pcm[i * stride];

        if (s.window_count >= s.hop) {
            uint64_t sum_sq = 0;
            for (uint32_t w = 0; w < s.hop; ++w) {
                const int32_t sample = s.window[w];
                sum_sq += (uint64_t)((int64_t)sample * (int64_t)sample);
            }

            const float mean_sq = (float)((double)sum_sq / (double)s.hop);
            s.energy_raw = sqrtf(mean_sq) / 32768.0f;
            s.window_count = 0;

            analyse_hop(s.energy_raw);
        }
    }
}

/* -------------------------------------------------------------------------
 * Stages 2 to 8 - one analysis hop at a time
 * ---------------------------------------------------------------------- */
static void analyse_hop(float energy)
{
    const uint32_t now = elapsed_ms();

    /* --- Stage 3: noise floor --- */
    if (energy < s.noise_floor) {
        s.noise_floor += (energy - s.noise_floor) * NOISE_FALL_ALPHA;
    } else {
        s.noise_floor += (energy - s.noise_floor) * NOISE_RISE_ALPHA;
    }
    if (s.noise_floor < NOISE_FLOOR_MIN) {
        s.noise_floor = NOISE_FLOOR_MIN;
    }

    /* --- Stage 4: asymmetric smoothing --- */
    if (energy > s.smoothed) {
        s.smoothed += (energy - s.smoothed) * SMOOTH_ATTACK;
    } else {
        s.smoothed += (energy - s.smoothed) * SMOOTH_RELEASE;
    }

    /* --- Stage 5: onset --- */
    /* Only the rising edge counts: a decaying hit must not be able to cancel
     * the flux of the next one. */
    /* s.smoothed has already been updated, so s.prev_smoothed is still the
     * level this frame rose FROM - exactly the reference the relative floor
     * wants. */
    const float rise       = s.smoothed - s.prev_smoothed;
    const float flux       = (rise > 0.0f) ? rise : 0.0f;
    const float gate       = s.noise_floor * ONSET_GATE_RATIO;
    const bool  refractory = s.has_last_onset &&
                             ((now - s.last_onset_ms) < NEST_BEAT_MIN_ONSET_INTERVAL_MS);

    /* Adaptive term from the running flux statistics, with an absolute floor
     * for the first frames. */
    float adaptive = s.flux_mean + FLUX_K * sqrtf(s.flux_var);
    if (adaptive < FLUX_ABS_MIN) {
        adaptive = FLUX_ABS_MIN;
    }

    /* The threshold actually applied is the larger of the adaptive term and
     * the relative floor, so the steady-tone ripple cannot cross it (see
     * FLUX_REL_MIN). Stored in s.onset_threshold because that is what a
     * person tuning this needs to see in nest_beat_stats_t - storing the
     * adaptive term alone would show a number that is not what the frame was
     * actually judged against. */
    const float relative_floor = s.prev_smoothed * FLUX_REL_MIN;
    s.onset_threshold = (adaptive > relative_floor) ? adaptive : relative_floor;

    s.onset_now = (flux > s.onset_threshold) && (s.smoothed > gate) && !refractory;

    /* Statistics are updated *after* the comparison, so a large onset raises
     * the bar for the following frames instead of masking itself. */
    s.flux = flux;
    const float dev = flux - s.flux_mean;
    s.flux_mean += dev * FLUX_MEAN_ALPHA;
    s.flux_var  += ((dev * dev) - s.flux_var) * FLUX_VAR_ALPHA;
    if (s.flux_var < 0.0f) {
        s.flux_var = 0.0f;
    }

    s.prev_smoothed = s.smoothed;

    if (s.onset_now) {
        ++s.onset_count;
        if (s.has_last_onset) {
            const uint32_t interval = now - s.last_onset_ms;
            if (interval >= NEST_BEAT_MIN_ONSET_INTERVAL_MS) {
                s.intervals[s.interval_head] = interval;
                s.interval_head = (uint8_t)((s.interval_head + 1u) % NEST_BEAT_INTERVAL_HISTORY);
                if (s.interval_count < NEST_BEAT_INTERVAL_HISTORY) {
                    ++s.interval_count;
                }
            }
        }
        s.has_last_onset  = true;
        s.last_onset_ms   = now;
    }

    /* --- Stages 6 to 8: tempo, confidence, phase --- */
    if (s.interval_count >= 2u) {
        uint32_t sorted[NEST_BEAT_INTERVAL_HISTORY];
        memcpy(sorted, s.intervals, sizeof(uint32_t) * s.interval_count);
        insertion_sort_u32(sorted, s.interval_count);

        /* Median rather than mean: one missed or doubled onset shifts a mean
         * noticeably and shifts a median of eight by nothing at all. */
        float median_ms;
        if ((s.interval_count & 1u) != 0u) {
            median_ms = (float)sorted[s.interval_count / 2u];
        } else {
            const float lo = (float)sorted[s.interval_count / 2u - 1u];
            const float hi = (float)sorted[s.interval_count / 2u];
            median_ms = (lo + hi) * 0.5f;
        }

        float bpm = (median_ms > 0.0f) ? (60000.0f / median_ms) : 0.0f;
        /* Octave correction. A detector that hears every other beat reports
         * half the tempo, and one that hears both a beat and its flam reports
         * double; folding by octaves is cheaper and far more stable than
         * trying to tell those two apart from the audio. */
        while (bpm > 0.0f && bpm < NEST_BEAT_MIN_BPM) {
            bpm *= 2.0f;
        }
        while (bpm > NEST_BEAT_MAX_BPM) {
            bpm *= 0.5f;
        }

        /* Consistency: 1 - (sddev / mean) over the intervals, so evenly
         * spaced onsets approach 1 and a scattered series approaches 0. */
        double sum = 0.0;
        for (uint8_t i = 0; i < s.interval_count; ++i) {
            sum += (double)s.intervals[i];
        }
        const double mean = sum / (double)s.interval_count;

        double var = 0.0;
        for (uint8_t i = 0; i < s.interval_count; ++i) {
            const double d = (double)s.intervals[i] - mean;
            var += d * d;
        }
        var /= (double)s.interval_count;

        double consistency = 1.0 - (sqrt(var) / mean);
        if (consistency < 0.0) {
            consistency = 0.0;
        } else if (consistency > 1.0) {
            consistency = 1.0;
        }

        /* Ramp with the amount of evidence: two intervals agreeing is
         * coincidence often enough to be worth discounting. */
        const double ramp = (s.interval_count < NEST_BEAT_CONFIDENCE_MIN_INTERVALS)
                                ? ((double)s.interval_count / (double)NEST_BEAT_CONFIDENCE_MIN_INTERVALS)
                                : 1.0;

        s.confidence   = (float)(consistency * ramp);
        s.tempo_locked = s.confidence >= CONFIDENCE_LOCK;
        s.bpm          = s.tempo_locked ? bpm : 0.0f;
        s.period_ms    = s.tempo_locked ? (60000.0f / s.bpm) : 0.0f;
    } else {
        s.confidence   = 0.0f;
        s.tempo_locked = false;
        s.bpm          = 0.0f;
        s.period_ms    = 0.0f;
    }

    /* --- Stage 9: phase --- */
    float phase = 0.0f;
    if (s.tempo_locked && s.period_ms > 0.0f && s.has_last_onset) {
        const uint32_t since = now - s.last_onset_ms;
        phase = (float)((double)since / (double)s.period_ms);
        phase -= floorf(phase);
    }
    s.phase = phase;

    emit_frame(now);
}

/* -------------------------------------------------------------------------
 * Stage 10 - BeatFrame (manual §8.3, field names and types as frozen)
 * ---------------------------------------------------------------------- */
static void emit_frame(uint32_t now)
{
    nest_beat_frame_t frame;
    memset(&frame, 0, sizeof(frame));

    frame.seq          = s.seq++;
    frame.timestamp_ms = now;
    /* The smoothed energy, not the raw one. This is the value the RHYTHM
     * world breathes with and the value a butterfly response is built from,
     * and both want the curve rather than the 62 Hz scatter around it. The
     * raw value stays available in nest_beat_stats_t for anyone tuning. */
    frame.energy       = s.smoothed;
    frame.onset        = s.onset_now;
    frame.bpm          = s.bpm;
    frame.confidence   = s.confidence;
    frame.phase        = s.phase;

    s.latest     = frame;
    s.has_latest = true;
    ++s.frames_emitted;

    if (s.q_count == NEST_BEAT_QUEUE_DEPTH) {
        /* Drop the oldest: a frame the consumer missed by a refresh cycle is
         * stale, and stalling the capture task to keep it would cost the
         * freshness that makes a beat visible at all. */
        s.q_head = (uint8_t)((s.q_head + 1u) % NEST_BEAT_QUEUE_DEPTH);
        --s.q_count;
    }
    const uint8_t tail = (uint8_t)((s.q_head + s.q_count) % NEST_BEAT_QUEUE_DEPTH);
    s.queue[tail] = frame;
    ++s.q_count;
}

/* -------------------------------------------------------------------------
 * Small helpers
 * ---------------------------------------------------------------------- */
static void insertion_sort_u32(uint32_t *values, uint8_t count)
{
    for (uint8_t i = 1; i < count; ++i) {
        const uint32_t key = values[i];
        int8_t         j   = (int8_t)(i - 1u);
        while (j >= 0 && values[j] > key) {
            values[j + 1] = values[j];
            --j;
        }
        values[j + 1] = key;
    }
}

static void clear_pipeline(void)
{
    s.window_count   = 0;
    s.samples_seen   = 0;
    s.energy_raw      = 0.0f;
    s.noise_floor     = NOISE_FLOOR_MIN;
    s.smoothed        = 0.0f;
    s.prev_smoothed   = 0.0f;
    s.flux            = 0.0f;
    s.flux_mean       = 0.0f;
    s.flux_var        = 0.0f;
    s.onset_threshold = FLUX_ABS_MIN;
    s.onset_count     = 0;
    s.onset_now       = false;
    s.has_last_onset  = false;
    s.last_onset_ms   = 0;
    s.interval_count  = 0;
    s.interval_head   = 0;
    s.bpm             = 0.0f;
    s.confidence      = 0.0f;
    s.tempo_locked    = false;
    s.period_ms       = 0.0f;
    s.phase           = 0.0f;
    s.q_head          = 0;
    s.q_count         = 0;
    s.has_latest      = false;
    s.seq             = 0;
    s.frames_emitted  = 0;
    memset(&s.latest, 0, sizeof(s.latest));
}

/* -------------------------------------------------------------------------
 * Public interface
 * ---------------------------------------------------------------------- */

bool nest_beat_configure(uint32_t sample_rate_hz, uint16_t channels)
{
    if (sample_rate_hz == 0u || channels == 0u || channels > 8u) {
        return false;
    }
    /* Refuse rather than reinterpret: a sample rate change makes every queued
     * frame's timestamp_ms wrong, and a consumer holding those frames would
     * silently see a jump in the beat. */
    if (s.configured && s.q_count > 0u) {
        return false;
    }

    clear_pipeline();
    s.configured     = true;
    s.sample_rate_hz = sample_rate_hz;
    s.channels       = channels;
    s.hop            = NEST_BEAT_DEFAULT_HOP_SAMPLES;
    return true;
}

bool nest_beat_configured(void)
{
    return s.configured;
}

uint32_t nest_beat_sample_rate(void)
{
    return s.sample_rate_hz;
}

uint16_t nest_beat_channels(void)
{
    return s.channels;
}

size_t nest_beat_push_pcm(const int16_t *pcm, size_t frames)
{
    if (pcm == NULL || frames == 0u || !s.configured) {
        return 0;
    }

    const uint32_t before = s.frames_emitted;
    stage_energy(pcm, frames);
    return (size_t)(s.frames_emitted - before);
}

void nest_beat_reset(void)
{
    if (!s.configured) {
        return;
    }
    clear_pipeline();
}

bool nest_beat_pop(nest_beat_frame_t *out)
{
    if (out == NULL || s.q_count == 0u) {
        return false;
    }
    *out = s.queue[s.q_head];
    s.q_head = (uint8_t)((s.q_head + 1u) % NEST_BEAT_QUEUE_DEPTH);
    --s.q_count;
    return true;
}

bool nest_beat_latest(nest_beat_frame_t *out)
{
    if (out == NULL || !s.has_latest) {
        return false;
    }
    *out = s.latest;
    return true;
}

size_t nest_beat_pending(void)
{
    return s.q_count;
}

bool nest_beat_stats(nest_beat_stats_t *out)
{
    if (out == NULL) {
        return false;
    }
    out->noise_floor     = s.noise_floor;
    out->smoothed_energy = s.smoothed;
    out->onset_threshold = s.onset_threshold;
    out->onset_count     = s.onset_count;
    out->samples_seen    = s.samples_seen;
    out->tempo_locked    = s.tempo_locked;
    out->bpm             = s.bpm;
    out->confidence      = s.confidence;
    out->phase           = s.phase;
    return true;
}

const char *nest_beat_state_name(void)
{
    if (!s.configured) {
        return "UNCONFIGURED";
    }
    return s.tempo_locked ? "LOCKED" : "SEARCHING";
}
