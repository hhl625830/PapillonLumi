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

    /* Output queue.
     *
     * A single-producer / single-consumer ring, and the split of indices is
     * the whole point: emit_frame() (capture task) writes q_tail and nothing
     * else, nest_beat_pop() (LVGL task) writes q_head and nothing else, and
     * the depth is derived as (q_tail - q_head).
     *
     * This used to be q_head + q_count, with both sides doing
     * read-modify-write on q_count from two cores. A lost update there is not
     * a benign torn read - a count that lands too high makes
     * nest_beat_configure() refuse for good, and one that underflows past zero
     * wraps a uint8_t to 255, which does the same thing. Keeping one writer
     * per index removes the shared RMW entirely without needing a lock, which
     * matters here: this module is L1 and stays free of FreeRTOS so the host
     * tests can build it. */
    nest_beat_frame_t queue[NEST_BEAT_QUEUE_DEPTH];
    volatile uint8_t  q_head;
    volatile uint8_t  q_tail;
    nest_beat_frame_t latest;
    bool              has_latest;
    uint32_t          seq;
    uint32_t          frames_emitted; /* lifetime counter, for the host test */

    /* --- Spectrum (T29 §12, task T29-02) -------------------------------
     *
     * Three independent biquads, one per band:
     *
     *     low   = lowpass(250 Hz)
     *     mid   = bandpass(sqrt(250*2000) = 707 Hz, Q = 707/(2000-250))
     *     high  = highpass(2000 Hz)
     *
     * Why not the cheaper trick of subtracting two low-pass outputs
     * (low = lp1, mid = lp2 - lp1, high = x - lp2)?
     *
     * Because that subtraction is in the TIME domain and the two sections have
     * different phase responses, so the difference is not the band. Measured
     * at the 250 Hz crossover: lp1 sits at -90 deg and lp2 at about -14 deg,
     * and |lp2 - lp1| comes out at 1.076 instead of the 0.707 the amplitude
     * response predicts - a +6 dB error that pushed the measured shares to
     * 0.28 / 0.71 instead of 0.5 / 0.5 and broke the +/-10% crossover gate in
     * T29 §12.1. Independent sections cost one extra biquad and make each
     * band's RMS actually be that band's energy, which is the whole point.
     *
     * Transposed Direct Form II: two states per section, and the least
     * sensitive of the common forms to coefficient quantisation, which matters
     * because these run at audio rate on a float path that is never reset.
     *
     * Coefficients depend on the sample rate and are computed in configure(),
     * not hard-coded: this module takes 16 kHz as a default, not as a
     * constant, and a caller asking for 48 kHz must get matching filters. */
    float    sp_b0[3], sp_b1[3], sp_b2[3], sp_a1[3], sp_a2[3];
    float    sp_z1[3], sp_z2[3];
    bool     spectrum_valid_cfg;  /* false when Nyquist <= the mid edge */
    double   band_sq[3];          /* accumulator, per band, this hop */
    float    band_rms[3];
    float    centroid01;
    float    spectral_balance;
    bool     spectrum_valid;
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
 * Spectrum (T29 §12, task T29-02) - three bands and a heavy/light scalar
 *
 * Runs at sample rate inside stage_energy(), because that is already the one
 * place that walks every sample of the hop; a separate pass would mean walking
 * the PCM twice or buffering it again.
 *
 * The bands are formed by subtracting two low-pass outputs, so the design work
 * is two RBJ low-pass sections (Butterworth, Q = 1/sqrt(2)) whose coefficients
 * depend on the sample rate and are therefore computed in configure(), not
 * hard-coded. At 16 kHz the mid edge sits at 2 kHz, an eighth of Nyquist -
 * comfortably inside the region where the bilinear-warped RBJ design is
 * accurate.
 * ---------------------------------------------------------------------- */
#define SPECTRUM_Q 0.70710678f   /* Butterworth: maximally flat passband */

/*
 * Design the three sections for this sample rate (RBJ cookbook).
 *
 * The band-pass Q is not a free parameter: it is fixed by the two edges once
 * the centre is their geometric mean, because Q = f0 / bandwidth. Choosing it
 * by ear is how the mid band ends up overlapping its neighbours and double
 * counting energy.
 */
static void spectrum_design(uint32_t sample_rate_hz)
{
    const float nyquist = 0.5f * (float)sample_rate_hz;

    /* A crossover at or above Nyquist leaves no band above it, so the whole
     * spectrum is meaningless rather than merely degraded. Say so instead of
     * producing numbers that look plausible. */
    if (!(nyquist > NEST_BEAT_SPECTRUM_MID_EDGE_HZ)) {
        s.spectrum_valid_cfg = false;
        return;
    }

    const float fs     = (float)sample_rate_hz;
    const float f_low  = NEST_BEAT_SPECTRUM_LOW_EDGE_HZ;
    const float f_mid  = NEST_BEAT_SPECTRUM_MID_EDGE_HZ;
    const float f_bp   = sqrtf(f_low * f_mid);
    const float q_bp   = f_bp / (f_mid - f_low);

    /* k = 0 low-pass, 1 band-pass, 2 high-pass. */
    const float f0[3] = { f_low, f_bp,  f_mid };
    const float q[3]  = { SPECTRUM_Q, q_bp, SPECTRUM_Q };

    for (int k = 0; k < 3; ++k) {
        const float w0    = 2.0f * (float)M_PI * f0[k] / fs;
        const float cw    = cosf(w0);
        const float sw    = sinf(w0);
        const float alpha = sw / (2.0f * q[k]);
        const float a0    = 1.0f + alpha;

        if (k == 0) {              /* low-pass */
            s.sp_b0[k] = ((1.0f - cw) * 0.5f) / a0;
            s.sp_b1[k] = (1.0f - cw) / a0;
            s.sp_b2[k] = ((1.0f - cw) * 0.5f) / a0;
        } else if (k == 1) {       /* band-pass, 0 dB peak gain */
            s.sp_b0[k] = alpha / a0;
            s.sp_b1[k] = 0.0f;
            s.sp_b2[k] = -alpha / a0;
        } else {                   /* high-pass */
            s.sp_b0[k] = ((1.0f + cw) * 0.5f) / a0;
            s.sp_b1[k] = -(1.0f + cw) / a0;
            s.sp_b2[k] = ((1.0f + cw) * 0.5f) / a0;
        }
        s.sp_a1[k] = (-2.0f * cw) / a0;
        s.sp_a2[k] = (1.0f - alpha) / a0;
    }
    s.spectrum_valid_cfg = true;
}

static void spectrum_reset(void)
{
    for (int k = 0; k < 3; ++k) {
        s.sp_z1[k] = 0.0f;
        s.sp_z2[k] = 0.0f;
    }
    s.band_sq[0] = s.band_sq[1] = s.band_sq[2] = 0.0;
    s.band_rms[0] = s.band_rms[1] = s.band_rms[2] = 0.0f;
    s.centroid01       = 0.0f;
    s.spectral_balance = 0.0f;
    s.spectrum_valid   = false;
}

/* One sample in. x is normalised to the same 0..1 full scale as `energy`. */
static void spectrum_push_sample(float x)
{
    for (int k = 0; k < 3; ++k) {
        /* Transposed Direct Form II. */
        const float y = s.sp_b0[k] * x + s.sp_z1[k];
        s.sp_z1[k] = s.sp_b1[k] * x - s.sp_a1[k] * y + s.sp_z2[k];
        s.sp_z2[k] = s.sp_b2[k] * x - s.sp_a2[k] * y;
        s.band_sq[k] += (double)y * (double)y;
    }
}

/*
 * Close out the hop: turn the three accumulators into shares, a centroid and a
 * balance scalar.
 *
 * The centroid is taken on a LOG frequency axis. On a linear axis the high
 * band (2 kHz..8 kHz) is three quarters of the span and would dominate any
 * weighted mean, so a signal with a little air in it would read as bright even
 * when all the energy is in the bass - which is exactly the "balance flips
 * when the level changes" failure T29 §12.1 warns about. Log spacing gives
 * each octave equal weight, which is also how the ear trades them off.
 *
 * The representative frequency of a band is its geometric centre, not its
 * arithmetic one: the geometric centre of 40..250 Hz is 100 Hz, and using
 * 145 Hz instead would pull every bass-heavy frame up by half an octave.
 */
static void spectrum_finish_hop(uint32_t samples_in_hop)
{
    /* Snapshot the accumulators and clear them before any of the exits below.
     *
     * Only the success path used to clear band_sq[], so every early return - a
     * hop of silence, or one that never filled the window - left the totals in
     * place for the next hop to keep adding to. In a quiet room that lets the
     * running sum creep back over the 1e-12 silence threshold, and the frame
     * then reports a valid spectrum built out of the last real sound it
     * heard: butterflies change height with nobody in the room. */
    const double band_sq[3] = { s.band_sq[0], s.band_sq[1], s.band_sq[2] };
    s.band_sq[0] = s.band_sq[1] = s.band_sq[2] = 0.0;

    if (!s.spectrum_valid_cfg || samples_in_hop == 0u) {
        s.spectrum_valid = false;
        return;
    }

    const double inv = 1.0 / (double)samples_in_hop;
    for (int b = 0; b < 3; ++b) {
        s.band_rms[b] = (float)sqrt(band_sq[b] * inv);
    }

    const double e_low  = band_sq[0];
    const double e_mid  = band_sq[1];
    const double e_high = band_sq[2];
    const double e_sum  = e_low + e_mid + e_high;

    /* A hop of digital silence has no spectrum. Reporting shares of 1/3 would
     * be a lie that the trajectory picker then acts on, so refuse. */
    if (!(e_sum > 1e-12)) {
        s.centroid01       = 0.0f;
        s.spectral_balance = 0.0f;
        s.spectrum_valid   = false;
        return;
    }

    /* Non-static on purpose: these are geometric means of the band edges, and
     * a static initialiser would have to be a compile-time constant, which
     * sqrt() is not. Recomputing three square roots per hop costs nothing
     * against the 256 filter evaluations the hop already did. */
    const double f_centre[3] = {
        sqrt((double)NEST_BEAT_SPECTRUM_F_MIN_HZ * (double)NEST_BEAT_SPECTRUM_LOW_EDGE_HZ),
        sqrt((double)NEST_BEAT_SPECTRUM_LOW_EDGE_HZ * (double)NEST_BEAT_SPECTRUM_MID_EDGE_HZ),
        sqrt((double)NEST_BEAT_SPECTRUM_MID_EDGE_HZ * (double)NEST_BEAT_SPECTRUM_F_MAX_HZ),
    };

    double log_sum = 0.0;
    log_sum += e_low  * log2(f_centre[0]);
    log_sum += e_mid  * log2(f_centre[1]);
    log_sum += e_high * log2(f_centre[2]);
    const double centroid_hz = pow(2.0, log_sum / e_sum);

    const double lo = log2((double)NEST_BEAT_SPECTRUM_F_MIN_HZ);
    const double hi = log2((double)NEST_BEAT_SPECTRUM_F_MAX_HZ);
    double c01 = (log2(centroid_hz) - lo) / (hi - lo);
    if (c01 < 0.0) { c01 = 0.0; }
    if (c01 > 1.0) { c01 = 1.0; }

    s.centroid01       = (float)c01;
    s.spectral_balance = (float)(2.0 * c01 - 1.0);
    s.spectrum_valid   = true;
    /* band_sq[] was cleared on the way in; nothing to do here. */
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

        /* Spectrum runs on the same sample walk. Normalised to the full scale
         * here so band_rms is directly comparable with `energy`. */
        if (s.spectrum_valid_cfg) {
            spectrum_push_sample((float)pcm[i * stride] / 32768.0f);
        }

        if (s.window_count >= s.hop) {
            uint64_t sum_sq = 0;
            for (uint32_t w = 0; w < s.hop; ++w) {
                const int32_t sample = s.window[w];
                sum_sq += (uint64_t)((int64_t)sample * (int64_t)sample);
            }

            const float mean_sq = (float)((double)sum_sq / (double)s.hop);
            s.energy_raw = sqrtf(mean_sq) / 32768.0f;
            s.window_count = 0;

            spectrum_finish_hop(s.hop);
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

    /* Push, if there is room. On a full ring the new frame is dropped rather
     * than the old one evicted: evicting means advancing q_head, which is the
     * consumer's index, and writing it from here is exactly the shared
     * read-modify-write this ring is shaped to avoid. One dropped hop costs
     * 16 ms of resolution on a display that refreshes every 80 ms and drains
     * the whole queue when it does; a corrupted count cost reconfiguration
     * for the rest of the session. s.latest is still updated above, so the
     * newest frame is never actually lost to a poller. */
    /* Full is "the difference has reached DEPTH", not the more common
     * "(tail + 1) % DEPTH == head". That idiom is the usual way to tell full
     * from empty without a counter, but it holds one slot back, so a ring
     * declared as DEPTH only ever holds DEPTH-1 - which the host test asserts
     * against. Keeping the difference as the count fills all DEPTH slots and
     * keeps the one-writer-per-index property that makes this safe at all: the
     * indices run freely (they wrap on their own at 256) and the slot is the
     * index modulo the depth. */
    if ((uint8_t)(s.q_tail - s.q_head) == NEST_BEAT_QUEUE_DEPTH) {
        return;
    }
    s.queue[s.q_tail % NEST_BEAT_QUEUE_DEPTH] = frame;
    s.q_tail = (uint8_t)(s.q_tail + 1u);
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
    s.q_tail          = 0;
    s.has_latest      = false;
    s.seq             = 0;
    s.frames_emitted  = 0;
    memset(&s.latest, 0, sizeof(s.latest));

    /* The filter states belong to the pipeline, not to the configuration: a
     * reset between two listening sessions must not leave the second one
     * inheriting the first one's ringing. */
    spectrum_reset();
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
    if (s.configured && nest_beat_pending() > 0u) {
        return false;
    }

    clear_pipeline();
    s.configured     = true;
    s.sample_rate_hz = sample_rate_hz;
    s.channels       = channels;
    s.hop            = NEST_BEAT_DEFAULT_HOP_SAMPLES;
    /* Coefficients depend on the rate, so they are designed here rather than
     * at compile time: this module takes 16 kHz as a default, not as a
     * constant, and a caller that asks for 48 kHz must get filters that match
     * rather than filters that merely run. */
    spectrum_design(sample_rate_hz);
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
    if (out == NULL) {
        return false;
    }
    /* Only this function advances q_head and only emit_frame() advances
     * q_tail, so comparing them is safe from both cores. */
    if (s.q_head == s.q_tail) {
        return false;
    }
    *out = s.queue[s.q_head % NEST_BEAT_QUEUE_DEPTH];
    s.q_head = (uint8_t)(s.q_head + 1u);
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
    /* Derived, never stored: a stored count would be written by both sides.
     * The indices run freely and wrap at 256, and the difference can never
     * exceed DEPTH, so the subtraction gives the occupancy directly. */
    return (size_t)(uint8_t)(s.q_tail - s.q_head);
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

bool nest_beat_spectrum(nest_beat_spectrum_t *out)
{
    if (out == NULL) {
        return false;
    }
    if (!s.spectrum_valid) {
        /* Negative shares are the documented "unavailable" marker, so a
         * consumer that forgets to check `valid` sees something obviously
         * wrong rather than a plausible-looking third of everything. */
        out->band_low01 = out->band_mid01 = out->band_high01 = -1.0f;
        out->centroid01       = -1.0f;
        out->spectral_balance = 0.0f;
        out->band_low_rms = out->band_mid_rms = out->band_high_rms = 0.0f;
        out->valid = false;
        return true;
    }

    /* finish_hop() clears the accumulators once it has turned them into RMS,
     * so the shares have to be recomputed from the RMS values: shares are
     * ratios of power, and RMS squared is that power. */
    const double nl = (double)s.band_rms[0] * (double)s.band_rms[0];
    const double nm = (double)s.band_rms[1] * (double)s.band_rms[1];
    const double nh = (double)s.band_rms[2] * (double)s.band_rms[2];
    const double n_sum = nl + nm + nh;

    if (n_sum > 0.0) {
        out->band_low01  = (float)(nl / n_sum);
        out->band_mid01  = (float)(nm / n_sum);
        out->band_high01 = (float)(nh / n_sum);
    } else {
        out->band_low01 = out->band_mid01 = out->band_high01 = -1.0f;
    }

    out->centroid01       = s.centroid01;
    out->spectral_balance = s.spectral_balance;
    out->band_low_rms     = s.band_rms[0];
    out->band_mid_rms     = s.band_rms[1];
    out->band_high_rms    = s.band_rms[2];
    out->valid            = true;
    return true;
}

const char *nest_beat_state_name(void)
{
    if (!s.configured) {
        return "UNCONFIGURED";
    }
    return s.tempo_locked ? "LOCKED" : "SEARCHING";
}
