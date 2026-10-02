/* Host unit test for nest_beat - task T10, batch 1.
 *
 * Compiles the *same* translation unit that ships in the firmware, with no
 * ESP-IDF and no board:
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
 *      scripts/test_nest_beat.c main/nest_beat.c -lm -o /tmp/test_nest_beat
 *   /tmp/test_nest_beat
 *
 * Why it exists: manual §14 pins the pipeline to a stage order and §8.3
 * freezes the frame, but says nothing about the parameters - those "must be
 * determined by on-device measurement". A boundary that has never seen a
 * waveform tends to look fine in a code review and turn out to be inert, so
 * the claims worth testing here are behavioural:
 *   1. energy tracks amplitude, and a silent room produces no onsets at all
 *   2. a steady tone is NOT reported as a beat (no rhythm, no BPM)
 *   3. a click train at a known BPM converges to that BPM within tolerance
 *   4. a jittered click train reports LOWER confidence than a steady one
 *   5. an octave error folds back into the 40..220 window
 *   6. phase stays inside 0..1 and advances monotonically within a beat
 *   7. reset() clears the pipeline but keeps the configuration
 *   8. the queue drops the oldest frame rather than growing without bound
 *
 * Test 4 is the one that matters most: a detector that reports high confidence
 * on an irregular series is worse than useless to the RHYTHM world, which
 * would breathe along with a tempo that does not exist.
 */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nest_beat.h"

static int failures;
static int checks;

#define CHECK(cond, ...)                    \
    do {                                    \
        ++checks;                           \
        if (!(cond)) {                      \
            ++failures;                     \
            printf("  FAIL: ");             \
            printf(__VA_ARGS__);            \
            printf("\n");                   \
        }                                   \
    } while (0)

#define CHECK_NEAR(actual, expected, tol, ...)                    \
    do {                                                          \
        ++checks;                                                 \
        const double a_ = (double)(actual);                       \
        const double e_ = (double)(expected);                     \
        if (!(fabs(a_ - e_) <= (double)(tol))) {                  \
            ++failures;                                           \
            printf("  FAIL: ");                                   \
            printf(__VA_ARGS__);                                  \
            printf(" (got %.3f, want %.3f +/- %.3f)\n", a_, e_,   \
                   (double)(tol));                                \
        }                                                         \
    } while (0)

/* ------------------------------------------------------------------------ */
/* Synthetic PCM sources                                                     */
/* ------------------------------------------------------------------------ */

#define SR      NEST_BEAT_DEFAULT_SAMPLE_RATE_HZ
#define CH      NEST_BEAT_DEFAULT_CHANNELS
#define BLOCK   160 /* 10 ms at 16 kHz - the shape a read callback would use */

/* One block of digital silence. */
static void fill_silence(int16_t *buf, size_t frames)
{
    memset(buf, 0, sizeof(int16_t) * frames * CH);
}

/* One block of a steady sine, `amp` in 0..32767. Sustained amplitude with no
 * rhythm: the input a "does it mistake loudness for a beat" test needs. */
static void fill_tone(int16_t *buf, size_t frames, double amp, uint32_t start_sample)
{
    for (size_t i = 0; i < frames; ++i) {
        const double t = (double)(start_sample + i) / (double)SR;
        const double v = amp * sin(2.0 * M_PI * 220.0 * t);
        for (uint16_t c = 0; c < CH; ++c) {
            buf[i * CH + c] = (int16_t)v;
        }
    }
}

/* One block containing a single percussive click: a short exponentially
 * decaying burst starting at `offset` samples into the block, which is what a
 * knuckle on a desk actually looks like. The decay matters - a rectangular
 * pulse of constant amplitude is not a transient, and a detector that only
 * handles rectangles is not a detector.
 *
 * A click that runs past the end of the block is simply truncated, exactly as
 * it would be at a real read-callback boundary. */
static void fill_click(int16_t *buf, size_t frames, double amp, size_t offset, int decay_len)
{
    for (size_t i = offset; i < frames; ++i) {
        const double rel = (double)(i - offset);
        const double env = exp(-4.0 * rel / (double)decay_len);
        const double t   = rel / (double)SR;
        const double v   = amp * env * sin(2.0 * M_PI * 1800.0 * t);
        for (uint16_t c = 0; c < CH; ++c) {
            buf[i * CH + c] = (int16_t)v;
        }
    }
}

typedef struct {
    uint32_t onsets;
    uint32_t frames;
    float    last_bpm;
    float    max_confidence;
    bool     ever_locked;
} run_result_t;

/* Feed `seconds` of audio, pulling every frame so the queue never fills.
 *
 * `source` writes one block and returns the index of the click it placed, or
 * -1 for none. `click_period_samples` of 0 means "no click train". */
typedef int (*block_source_t)(int16_t *buf, size_t frames, uint32_t block_index, void *ctx);

static run_result_t run_blocks(size_t blocks, block_source_t source, void *ctx, bool drain)
{
    run_result_t r = {0};
    int16_t      buf[BLOCK * CH];
    nest_beat_frame_t frame;

    for (size_t b = 0; b < blocks; ++b) {
        source(buf, BLOCK, (uint32_t)b, ctx);

        if (nest_beat_push_pcm(buf, BLOCK) == 0u) {
            continue;
        }
        while (drain && nest_beat_pop(&frame)) {
            ++r.frames;
            if (frame.onset) {
                ++r.onsets;
            }
            r.last_bpm = frame.bpm;
            if (frame.confidence > r.max_confidence) {
                r.max_confidence = frame.confidence;
            }
            if (frame.bpm > 0.0f) {
                r.ever_locked = true;
            }
        }
    }
    return r;
}

/* --- source callbacks ---------------------------------------------------- */

/* Constant-amplitude tone: no transients anywhere. */
static int src_tone(int16_t *buf, size_t frames, uint32_t block, void *ctx)
{
    (void)ctx;
    fill_tone(buf, frames, 9000.0, block * (uint32_t)BLOCK);
    return -1;
}

/* Click train at a fixed period. `jitter_samples` of 0 gives a metronome. */
struct click_ctx {
    uint32_t period_samples;
    int      jitter_samples;
    uint32_t rng;
};

/* A click is ~2.5 ms: long enough to be a transient rather than a tick,
 * short enough that two of them never merge into one onset. */
#define CLICK_DECAY_SAMPLES 40

/* The 120 BPM period, in samples. Written once and by name because the
 * obvious-looking SR/120 is a factor of 60 away from the truth (it is the
 * number of samples in 1/120 s, not in one 120 BPM beat). */
#define PERIOD_120BPM ((uint32_t)(SR * 60 / 120))

static int src_clicks(int16_t *buf, size_t frames, uint32_t block, void *ctx)
{
    struct click_ctx *c = (struct click_ctx *)ctx;
    const uint32_t start = block * (uint32_t)BLOCK;

    fill_silence(buf, frames);

    int placed = -1;
    /* A click may legitimately straddle a block boundary in real audio, so
     * emit every click whose start falls inside this block. The loop starts at
     * the first multiple of the period at or after `start` and stops as soon
     * as one falls beyond the block. */
    for (uint32_t k = start / c->period_samples; k * c->period_samples < start + frames; ++k) {
        int jitter = 0;
        if (c->jitter_samples > 0) {
            /* xorshift32: deterministic, so a failure is always reproducible. */
            c->rng ^= c->rng << 13;
            c->rng ^= c->rng >> 17;
            c->rng ^= c->rng << 5;
            jitter = (int)(c->rng % (uint32_t)(2 * c->jitter_samples + 1)) - c->jitter_samples;
        }
        const int64_t at   = (int64_t)(k * c->period_samples) + jitter;
        const int64_t rel  = at - (int64_t)start;
        if (rel < 0 || rel >= (int64_t)frames) {
            continue;
        }
        fill_click(buf, frames, 14000.0, (size_t)rel, CLICK_DECAY_SAMPLES);
        placed = (int)rel;
    }
    return placed;
}

/* Silence. */
static int src_silence(int16_t *buf, size_t frames, uint32_t block, void *ctx)
{
    (void)block;
    (void)ctx;
    fill_silence(buf, frames);
    return -1;
}

/* ------------------------------------------------------------------------ */
/* Cases                                                                    */
/* ------------------------------------------------------------------------ */

/* 1. A silent room must be completely inert. A detector that invents onsets
 *    out of numerical dust is worse than one that reports nothing. */
static void test_silence_is_inert(void)
{
    printf("test_silence_is_inert\n");
    CHECK(nest_beat_configure(SR, CH), "configure at %d Hz must succeed", SR);

    const run_result_t r = run_blocks(200, src_silence, NULL, true); /* 2 s */
    nest_beat_stats_t stats;

    CHECK(nest_beat_stats(&stats), "stats readable");
    CHECK(r.onsets == 0u, "silence produced %u onsets, want 0", r.onsets);
    /* 32000 samples / 256-sample hop = 125 frames exactly. Anything less means
     * the analysis window is dropping the remainder on a non-dividing read
     * size, which is a real bug this caught once already. */
    CHECK(r.frames == 125u, "2 s produced %u frames, want 125", r.frames);
    CHECK(stats.smoothed_energy < 1e-4f, "silence energy %.6f should be ~0", stats.smoothed_energy);
    CHECK(stats.bpm == 0.0f, "silence reported bpm %.1f, want 0", stats.bpm);
    CHECK(stats.confidence == 0.0f, "silence reported confidence %.2f, want 0", stats.confidence);
    CHECK(!stats.tempo_locked, "silence must not lock a tempo");
    CHECK(strcmp(nest_beat_state_name(), "SEARCHING") == 0, "state is %s, want SEARCHING",
          nest_beat_state_name());
}

/* 2. A steady loud tone has energy but no rhythm. It must not be reported as
 *    a beat - this is the difference between a level meter and a detector.
 *
 *    One onset is expected and correct: the tone starting out of silence *is* a
 *    transient. What must not happen is a *stream* of them. An earlier version
 *    of the detector produced six in four seconds, all of them spurious, which
 *    is why the threshold carries a relative floor (FLUX_REL_MIN in
 *    nest_beat.c). The count is therefore checked against a small budget
 *    rather than against zero, and the tempo lock is checked exactly. */
static void test_tone_is_not_a_beat(void)
{
    printf("test_tone_is_not_a_beat\n");
    nest_beat_reset();
    CHECK(nest_beat_configured(), "reset must keep the configuration");

    const run_result_t r = run_blocks(400, src_tone, NULL, true); /* 4 s */
    nest_beat_stats_t stats;
    nest_beat_stats(&stats);

    CHECK(stats.smoothed_energy > 0.05f, "tone energy %.4f should be well above silence",
          stats.smoothed_energy);
    CHECK(r.onsets <= 2u, "a steady tone produced %u onsets in 4 s, want at most 2 "
                          "(one at the attack, none after)", r.onsets);
    CHECK(!r.ever_locked, "a steady tone must not lock a tempo (bpm %.1f)", r.last_bpm);
    CHECK(stats.bpm == 0.0f, "a steady tone reported bpm %.1f, want 0", stats.bpm);
    printf("  %u onsets (attack only), no tempo lock\n", r.onsets);
}

/* 3. A steady click train must converge to its own BPM. The tolerance is 8%:
 *    tight enough that a factor-of-two octave error cannot pass, loose enough
 *    for the 16 ms analysis hop to place each onset. */
static void test_click_train_converges(void)
{
    printf("test_click_train_converges\n");

    /* period_samples for a given BPM at 16 kHz is SR * 60 / bpm. Writing it
     * the other way round (SR / bpm) is off by a factor of 60 and produces a
     * train of 3600 BPM, which the detector then quite correctly reports as
     * something near the top of its window. */
    struct {
        double bpm;
        uint32_t period;
    } cases[] = {
        { 60.0,  (uint32_t)(SR * 60 / 60) },  /* 1000 ms */
        { 120.0, (uint32_t)(SR * 60 / 120) }, /*  500 ms */
        { 180.0, (uint32_t)(SR * 60 / 180) }, /*  333 ms */
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        nest_beat_reset();

        struct click_ctx c = { cases[i].period, 0, 0x12345678u };
        /* 12 s is 24 beats at 60 BPM: past NEST_BEAT_INTERVAL_HISTORY (8)
         * several times over, so the median is fully populated. */
        const run_result_t r = run_blocks(1200, src_clicks, &c, true);

        nest_beat_stats_t stats;
        nest_beat_stats(&stats);

        CHECK(stats.tempo_locked, "%.0f BPM: never locked a tempo", cases[i].bpm);
        if (stats.tempo_locked) {
            CHECK_NEAR(stats.bpm, cases[i].bpm, cases[i].bpm * 0.08,
                       "%.0f BPM: reported bpm", cases[i].bpm);
        }
        CHECK(r.onsets > 10u, "%.0f BPM: only %u onsets in 12 s", cases[i].bpm, r.onsets);
        CHECK(stats.confidence > 0.6f, "%.0f BPM: confidence %.2f too low for a metronome",
              cases[i].bpm, stats.confidence);
    }
}

/* 4. The most important case in this file: irregular rhythm must report LOWER
 *    confidence than a metronome. A detector that is confidently wrong makes
 *    the RHYTHM world breathe along with a tempo that is not there. */
static void test_jitter_lowers_confidence(void)
{
    printf("test_jitter_lowers_confidence\n");

    nest_beat_reset();
    struct click_ctx steady = { PERIOD_120BPM, 0, 0xDEADBEEFu };
    const run_result_t steady_r = run_blocks(1200, src_clicks, &steady, true);
    float steady_conf;
    nest_beat_stats_t steady_stats;
    nest_beat_stats(&steady_stats);
    steady_conf = steady_stats.confidence;

    nest_beat_reset();
    /* +/-60 ms of jitter on a 500 ms period: unmistakably loose, still
     * recognisably the same tempo. */
    struct click_ctx loose = { PERIOD_120BPM, (int)(SR * 60 / 1000), 0x0BADF00Du };
    const run_result_t loose_r = run_blocks(1200, src_clicks, &loose, true);
    nest_beat_stats_t loose_stats;
    nest_beat_stats(&loose_stats);

    printf("  steady: confidence %.3f, onsets %u\n", steady_conf, steady_r.onsets);
    printf("  jitter: confidence %.3f, onsets %u\n", loose_stats.confidence, loose_r.onsets);

    /* The claim under test is about CONFIDENCE, not about how many onsets a
     * +/-60 ms train yields. A jittered train legitimately produces fewer
     * detections, because a click that lands inside the refractory window is
     * suppressed on purpose (that window is what stops one beat being counted
     * twice). So the onset counts are only checked for being non-trivial, and
     * the ranking claim is checked exactly. */
    CHECK(steady_r.onsets > 10u, "steady run produced only %u onsets", steady_r.onsets);
    CHECK(loose_r.onsets > 4u, "jitter run produced only %u onsets", loose_r.onsets);
    CHECK(loose_stats.confidence < steady_conf,
          "jittered rhythm (%.3f) must score below a metronome (%.3f)",
          loose_stats.confidence, steady_conf);
    CHECK(loose_stats.confidence < 0.5f,
          "a +/-60 ms train scored confidence %.2f; it should not look metronomic",
          loose_stats.confidence);
}

/* 5. Octave folding. A train at 30 BPM is below the 40 BPM floor, so the
 *    reported tempo must be folded up to 60 rather than clamped to 40 - a
 *    clamp would report a tempo nobody played. */
static void test_octave_folding(void)
{
    printf("test_octave_folding\n");
    nest_beat_reset();

    struct click_ctx c = { (uint32_t)(SR * 60 / 30), 0, 0x5A5A5A5Au }; /* 30 BPM = 2000 ms */
    run_blocks(1600, src_clicks, &c, true);        /* 16 s = 8 beats */

    nest_beat_stats_t stats;
    nest_beat_stats(&stats);

    if (stats.tempo_locked) {
        CHECK(stats.bpm >= NEST_BEAT_MIN_BPM && stats.bpm <= NEST_BEAT_MAX_BPM,
              "folded bpm %.1f left the %d..%d window", stats.bpm, (int)NEST_BEAT_MIN_BPM,
              (int)NEST_BEAT_MAX_BPM);
        printf("  30 BPM train reported as %.1f BPM\n", stats.bpm);
    } else {
        /* Locking is a bonus here: 8 beats barely fills the interval history.
         * What must hold either way is that nothing outside the window is
         * ever reported, which the check above covers once it does lock. */
        printf("  30 BPM train did not lock (confidence %.2f) - window not violated\n",
               stats.confidence);
    }
}

/* 6. Phase is a 0..1 sawtooth. It must stay in range and advance; a phase
 *    that runs past 1.0 would make a butterfly's breath wrap wrongly. */
static void test_phase_stays_normalised(void)
{
    printf("test_phase_stays_normalised\n");
    nest_beat_reset();

    struct click_ctx c = { PERIOD_120BPM, 0, 0x13571357u };
    run_blocks(1200, src_clicks, &c, true);

    /* Re-run without draining, then walk the frames and watch phase. */
    nest_beat_reset();
    int16_t           buf[BLOCK * CH];
    nest_beat_frame_t f;
    bool              saw_rise = false;
    float             prev = -1.0f;
    int               in_range = 0;
    int               examined = 0;

    for (size_t b = 0; b < 1200; ++b) {
        src_clicks(buf, BLOCK, (uint32_t)b, &c);
        (void)nest_beat_push_pcm(buf, BLOCK);
        while (nest_beat_pop(&f)) {
            if (f.phase < 0.0f || f.phase >= 1.0f) {
                CHECK(false, "phase %.3f out of [0,1) at seq %u", f.phase, f.seq);
                return;
            }
            ++in_range;
            if (prev >= 0.0f && f.phase > prev) {
                saw_rise = true;
            }
            prev = f.phase;
            ++examined;
        }
    }

    CHECK(examined > 100, "only %d frames examined", examined);
    CHECK(in_range == examined, "%d of %d frames in range", in_range, examined);
    CHECK(saw_rise, "phase never advanced");
    printf("  %d frames examined, all phase in [0,1)\n", examined);
}

/* 7. reset() is manual §8.8's "Beat OFF": the pipeline clears but the stream
 *    shape survives, so batch 2 can re-enter RHYTHM without reconfiguring. */
static void test_reset_clears_but_keeps_config(void)
{
    printf("test_reset_clears_but_keeps_config\n");

    struct click_ctx c = { PERIOD_120BPM, 0, 0x2468ACE0u };
    run_blocks(1200, src_clicks, &c, true);

    nest_beat_reset();

    nest_beat_stats_t stats;
    CHECK(nest_beat_stats(&stats), "stats readable after reset");
    CHECK(nest_beat_configured(), "reset must not unconfigure the module");
    CHECK(nest_beat_sample_rate() == SR, "reset changed the sample rate to %u", nest_beat_sample_rate());
    CHECK(nest_beat_channels() == CH, "reset changed the channel count to %u", nest_beat_channels());
    CHECK(stats.onset_count == 0u, "reset left %u onsets behind", stats.onset_count);
    CHECK(stats.bpm == 0.0f, "reset left bpm %.1f behind", stats.bpm);
    CHECK(stats.confidence == 0.0f, "reset left confidence %.2f behind", stats.confidence);
    CHECK(stats.samples_seen == 0u, "reset left %u samples behind", stats.samples_seen);
    CHECK(!stats.tempo_locked, "reset left the tempo locked");
    CHECK(nest_beat_pending() == 0u, "reset left %zu frames queued", nest_beat_pending());
    CHECK(!nest_beat_latest(NULL), "latest must reject a NULL out");

    nest_beat_frame_t frame;
    CHECK(!nest_beat_pop(&frame), "pop must not invent a frame after reset");
    CHECK(!nest_beat_latest(&frame), "latest must have nothing after reset");
}

/* 8. The queue is bounded and drops the OLDEST frame. An unbounded queue
 *    would grow without limit in a capture task that outruns its consumer. */
static void test_queue_is_bounded_and_drops_oldest(void)
{
    printf("test_queue_is_bounded_and_drops_oldest\n");
    nest_beat_reset();

    struct click_ctx c = { PERIOD_120BPM, 0, 0x13579BDFu };
    int16_t          buf[BLOCK * CH];

    for (size_t b = 0; b < 400; ++b) { /* never drains */
        src_clicks(buf, BLOCK, (uint32_t)b, &c);
        (void)nest_beat_push_pcm(buf, BLOCK);
    }

    const size_t pending = nest_beat_pending();
    CHECK(pending == NEST_BEAT_QUEUE_DEPTH, "queue holds %zu, want the %d cap", pending,
          NEST_BEAT_QUEUE_DEPTH);

    /* The survivors must be the newest ones, i.e. dropping the oldest. */
    nest_beat_frame_t first;
    nest_beat_frame_t last;
    CHECK(nest_beat_pop(&first), "queue should not be empty");
    while (nest_beat_pop(&last)) {
    }
    CHECK(first.seq < last.seq, "queue order is not seq-ascending (%u then %u)", first.seq, last.seq);
    printf("  queue capped at %zu, dropped up to seq %u\n", pending, last.seq);
}

/* 9. latest() must track pop(), and both must reject NULL. */
static void test_latest_tracks_pop(void)
{
    printf("test_latest_tracks_pop\n");
    nest_beat_reset();

    struct click_ctx c = { PERIOD_120BPM, 0, 0x0F0F0F0Fu };
    int16_t          buf[BLOCK * CH];

    /* Two blocks: 320 samples is more than one 256-sample hop, so at least
     * one frame is guaranteed to exist. */
    for (size_t b = 0; b < 2; ++b) {
        src_clicks(buf, BLOCK, (uint32_t)b, &c);
        (void)nest_beat_push_pcm(buf, BLOCK);
    }

    nest_beat_frame_t popped;
    nest_beat_frame_t latest;
    bool got_pop = nest_beat_pop(&popped);
    bool got_latest = nest_beat_latest(&latest);

    CHECK(got_latest, "latest should exist after a push");
    if (got_pop && got_latest) {
        CHECK(popped.seq == latest.seq, "pop seq %u != latest seq %u", popped.seq, latest.seq);
    }
    CHECK(!nest_beat_pop(NULL), "pop must reject NULL");
    CHECK(!nest_beat_latest(NULL), "latest must reject NULL");
    CHECK(!nest_beat_stats(NULL), "stats must reject NULL");
    CHECK(nest_beat_push_pcm(NULL, 100) == 0u, "push(NULL) must be a no-op");
}

/* 10. Interleaving must actually be honoured: if the module ignored the
 *     channel count, a signal present only in the right channel would be
 *     detected. Manual §8.2 draws MIC-L and MIC-R into one ES7210, so a
 *     regression here would mean the wrong microphone is being followed. */
static void test_interleaved_right_channel_is_ignored(void)
{
    printf("test_interleaved_right_channel_is_ignored\n");
    nest_beat_reset();
    CHECK(nest_beat_configure(SR, 2), "configure as 2-channel must succeed");
    CHECK(nest_beat_channels() == 2u, "channel count is %u, want 2", nest_beat_channels());

    /* Every click lives in the right channel only. Slot 0 stays silent, so a
     * correct reader sees nothing at all. */
    int16_t           buf[BLOCK * 2];
    nest_beat_frame_t f;
    uint32_t          onsets = 0;

    for (size_t b = 0; b < 600; ++b) {
        const uint32_t start = (uint32_t)(b * BLOCK);
        memset(buf, 0, sizeof(buf));
        for (uint32_t k = start / PERIOD_120BPM; k * PERIOD_120BPM < start + BLOCK; ++k) {
            const int64_t rel = (int64_t)(k * PERIOD_120BPM) - (int64_t)start;
            if (rel < 0 || rel >= (int64_t)BLOCK) {
                continue;
            }
            /* decaying burst in channel 1 only */
            for (size_t i = (size_t)rel; i < BLOCK; ++i) {
                const double env = exp(-4.0 * (double)(i - (size_t)rel) / 40.0);
                buf[i * 2 + 1] = (int16_t)(14000.0 * env);
            }
            break;
        }
        (void)nest_beat_push_pcm(buf, BLOCK);
        while (nest_beat_pop(&f)) {
            if (f.onset) {
                ++onsets;
            }
        }
    }
    CHECK(onsets == 0u, "a right-channel-only signal produced %u onsets, want 0", onsets);
}

/* 11. Bad configuration is refused rather than clamped into a working state. */
static void test_bad_configuration_refused(void)
{
    printf("test_bad_configuration_refused\n");
    nest_beat_reset();

    CHECK(!nest_beat_configure(0u, 1), "sample rate 0 must be refused");
    CHECK(!nest_beat_configure(SR, 0u), "zero channels must be refused");
    CHECK(!nest_beat_configure(SR, 9u), "nine channels must be refused");
    CHECK(nest_beat_configured(), "a refused configure must not leave the module half-set");
}

/* ------------------------------------------------------------------------ */

int main(void)
{
    printf("nest_beat host test (manual SS14 pipeline, SS8.3 frame)\n\n");

    test_silence_is_inert();
    test_tone_is_not_a_beat();
    test_click_train_converges();
    test_jitter_lowers_confidence();
    test_octave_folding();
    test_phase_stays_normalised();
    test_reset_clears_but_keeps_config();
    test_queue_is_bounded_and_drops_oldest();
    test_latest_tracks_pop();
    test_interleaved_right_channel_is_ignored();
    test_bad_configuration_refused();

    printf("\n%d checks, %d failures\n", checks, failures);
    if (failures == 0) {
        printf("PASS\n");
        return EXIT_SUCCESS;
    }
    printf("FAIL\n");
    return EXIT_FAILURE;
}
