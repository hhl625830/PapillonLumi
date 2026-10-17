/* Host test for the RHYTHM spectrum stage - task T29-02 (T29 §12).
 *
 * Compiles the *same* translation unit that ships in the firmware:
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
 *      scripts/test_nest_beat_spectrum.c main/nest_beat.c -lm -o /tmp/ht_beat_spectrum
 *
 * This is the first of the two gates T29 §12.1 puts in front of "the bands may
 * drive a trajectory":
 *
 *   1. a host sweep from 100 Hz to 6 kHz must move the energy from the low
 *      band to the mid band to the high band, monotonically, with the
 *      crossovers landing within +/-10%;
 *   2. two real recordings must give a spectral_balance whose SIGN is right
 *      and does not flip when only the level changes.
 *
 * Gate 2 needs a board and real audio, so it is not here. Gate 1 is, and it is
 * the one that catches the failure mode this design exists to avoid: a filter
 * bank whose "bands" are really just three differently-scaled copies of the
 * broadband level. Such a bank passes a test that only checks the bands are
 * populated, and then silently reports a bass-heavy frame as bright.
 *
 * The sweep therefore asserts on the SHARES, which are level-independent by
 * construction, and separately asserts that the balance scalar moves
 * monotonically with frequency. A bank that only tracked level would fail the
 * first and cannot pass the second.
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

#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        ++checks;                                                              \
        if (!(cond)) {                                                         \
            ++failures;                                                        \
            printf("  FAIL: ");                                                \
            printf(__VA_ARGS__);                                               \
            printf("\n");                                                      \
        }                                                                      \
    } while (0)

#define RATE 16000
#define HOP  NEST_BEAT_DEFAULT_HOP_SAMPLES

/* Feed enough hops for the biquad states to settle. A 2nd-order Butterworth at
 * 250 Hz and 16 kHz has a decay time of a few tens of samples, but a whole hop
 * is cheap and removes any doubt about the transient. */
#define SETTLE_HOPS 8

/* Analyse one pure tone and return the resulting spectrum.
 *
 * Amplitude is a fraction of int16 full scale. `cycles_per_hop` is derived
 * from the requested frequency so the tone is continuous across the hop
 * boundary - a discontinuity would spray broadband energy into every band and
 * make the shares meaningless. */
static bool analyse_tone(float freq_hz, float amplitude, nest_beat_spectrum_t *out)
{
    static int16_t buf[HOP];
    static double phase;

    /* Drain first. nest_beat_configure() refuses to change the stream shape
     * while frames are queued, and a previous tone will have left some; without
     * this every call after the first would fail. */
    nest_beat_frame_t drained;
    while (nest_beat_pop(&drained)) {
        /* discarded: this test cares about the spectrum, not the beat */
    }

    if (!nest_beat_configure(RATE, 1)) {
        return false;
    }
    nest_beat_reset();
    phase = 0.0;

    const double w = 2.0 * M_PI * (double)freq_hz / (double)RATE;
    const float  a = amplitude * 32767.0f;

    for (int h = 0; h < SETTLE_HOPS; ++h) {
        for (uint32_t i = 0; i < HOP; ++i) {
            buf[i] = (int16_t)(a * sin(phase));
            phase += w;
        }
        (void)nest_beat_push_pcm(buf, HOP);
    }
    return nest_beat_spectrum(out);
}

static bool sane(const nest_beat_spectrum_t *s, const char *what)
{
    CHECK(s->valid, "%s: spectrum invalid", what);
    CHECK(isfinite(s->band_low01) && isfinite(s->band_mid01) && isfinite(s->band_high01),
          "%s: non-finite share", what);
    CHECK(isfinite(s->centroid01) && isfinite(s->spectral_balance),
          "%s: non-finite centroid/balance", what);
    CHECK(s->band_low01 >= 0.0f && s->band_low01 <= 1.0f, "%s: low01=%f out of range",
          what, (double)s->band_low01);
    CHECK(s->band_mid01 >= 0.0f && s->band_mid01 <= 1.0f, "%s: mid01=%f out of range",
          what, (double)s->band_mid01);
    CHECK(s->band_high01 >= 0.0f && s->band_high01 <= 1.0f, "%s: high01=%f out of range",
          what, (double)s->band_high01);
    CHECK(s->centroid01 >= 0.0f && s->centroid01 <= 1.0f, "%s: centroid01=%f out of range",
          what, (double)s->centroid01);
    CHECK(s->spectral_balance >= -1.0f && s->spectral_balance <= 1.0f,
          "%s: balance=%f out of range", what, (double)s->spectral_balance);
    if (!s->valid) {
        return false;
    }
    /* The three bands partition the signal, so the shares must sum to 1. This
     * is the assertion that would catch someone replacing the subtractive
     * bank with three independent filters. */
    const float sum = s->band_low01 + s->band_mid01 + s->band_high01;
    CHECK(fabsf(sum - 1.0f) < 0.01f, "%s: shares sum to %f, not 1", what, (double)sum);
    return true;
}

static void test_sweep(void)
{
    static const float freqs[] = { 100.0f, 175.0f, 250.0f, 400.0f, 700.0f,
                                   1200.0f, 2000.0f, 3000.0f, 4500.0f, 6000.0f };
    const int n = (int)(sizeof(freqs) / sizeof(freqs[0]));

    printf("sweep @ %d Hz, hop %d:\n", RATE, HOP);
    printf("   %6s  %7s %7s %7s  %8s %8s\n",
           "f/Hz", "low", "mid", "high", "centroid", "balance");

    float prev_low = 2.0f, prev_high = -1.0f, prev_centroid = -1.0f;
    nest_beat_spectrum_t s;

    for (int i = 0; i < n; ++i) {
        const float f = freqs[i];
        if (!analyse_tone(f, 0.5f, &s)) {
            CHECK(false, "%g Hz: analyse failed", (double)f);
            continue;
        }
        if (!sane(&s, "sweep")) {
            continue;
        }
        printf("   %6.0f  %7.3f %7.3f %7.3f  %8.3f %8.3f\n", (double)f,
               (double)s.band_low01, (double)s.band_mid01, (double)s.band_high01,
               (double)s.centroid01, (double)s.spectral_balance);

        /* Monotonic hand-off: as the tone rises, the low share can only fall
         * and the high share can only rise. Allow a small epsilon because a
         * Butterworth knee is flat to within a fraction of a percent. */
        CHECK(s.band_low01 <= prev_low + 0.02f,
              "%g Hz: low share rose (%f -> %f)", (double)f,
              (double)prev_low, (double)s.band_low01);
        CHECK(s.band_high01 >= prev_high - 0.02f,
              "%g Hz: high share fell (%f -> %f)", (double)f,
              (double)prev_high, (double)s.band_high01);
        CHECK(s.centroid01 >= prev_centroid - 0.02f,
              "%g Hz: centroid went backwards (%f -> %f)", (double)f,
              (double)prev_centroid, (double)s.centroid01);
        prev_low = s.band_low01;
        prev_high = s.band_high01;
        prev_centroid = s.centroid01;
    }

    /* --- Endpoint dominance ------------------------------------------- */
    if (analyse_tone(100.0f, 0.5f, &s)) {
        CHECK(s.band_low01 > 0.80f, "100 Hz should be low-dominant, low01=%f",
              (double)s.band_low01);
        CHECK(s.spectral_balance < 0.0f, "100 Hz should read heavy, balance=%f",
              (double)s.spectral_balance);
    }
    if (analyse_tone(700.0f, 0.5f, &s)) {
        CHECK(s.band_mid01 > 0.80f, "700 Hz should be mid-dominant, mid01=%f",
              (double)s.band_mid01);
    }
    if (analyse_tone(6000.0f, 0.5f, &s)) {
        CHECK(s.band_high01 > 0.80f, "6 kHz should be high-dominant, high01=%f",
              (double)s.band_high01);
        CHECK(s.spectral_balance > 0.0f, "6 kHz should read light, balance=%f",
              (double)s.spectral_balance);
    }

    /* --- Crossover within +/-10% --------------------------------------
     * At each design edge the two adjacent bands should be splitting the
     * energy roughly evenly. A share of 0.5 +/- 0.10 is the T29 §12.1 gate.
     * These are -3 dB points, so "even" means equal POWER, which is what the
     * shares are computed from. */
    if (analyse_tone(NEST_BEAT_SPECTRUM_LOW_EDGE_HZ, 0.5f, &s)) {
        CHECK(fabsf(s.band_low01 - 0.5f) < 0.10f,
              "low edge %g Hz: low01=%f, want 0.5 +/- 0.10",
              (double)NEST_BEAT_SPECTRUM_LOW_EDGE_HZ, (double)s.band_low01);
        CHECK(fabsf(s.band_mid01 - 0.5f) < 0.10f,
              "low edge %g Hz: mid01=%f, want 0.5 +/- 0.10",
              (double)NEST_BEAT_SPECTRUM_LOW_EDGE_HZ, (double)s.band_mid01);
    }
    if (analyse_tone(NEST_BEAT_SPECTRUM_MID_EDGE_HZ, 0.5f, &s)) {
        CHECK(fabsf(s.band_mid01 - 0.5f) < 0.10f,
              "mid edge %g Hz: mid01=%f, want 0.5 +/- 0.10",
              (double)NEST_BEAT_SPECTRUM_MID_EDGE_HZ, (double)s.band_mid01);
        CHECK(fabsf(s.band_high01 - 0.5f) < 0.10f,
              "mid edge %g Hz: high01=%f, want 0.5 +/- 0.10",
              (double)NEST_BEAT_SPECTRUM_MID_EDGE_HZ, (double)s.band_high01);
    }
}

/* The whole point of the shares being level-independent: the same tone at
 * three very different amplitudes must give the same shares and the same
 * balance. If the balance moved with level, the trajectory picker would change
 * the butterfly's path when someone turned the volume up. */
static void test_level_independence(void)
{
    nest_beat_spectrum_t a, b, c;
    if (!analyse_tone(150.0f, 0.05f, &a) || !analyse_tone(150.0f, 0.5f, &b) ||
        !analyse_tone(150.0f, 0.95f, &c)) {
        CHECK(false, "level sweep: analyse failed");
        return;
    }

    CHECK(fabsf(a.band_low01 - b.band_low01) < 0.02f,
          "low share moved with level: %f vs %f", (double)a.band_low01, (double)b.band_low01);
    CHECK(fabsf(b.band_low01 - c.band_low01) < 0.02f,
          "low share moved with level: %f vs %f", (double)b.band_low01, (double)c.band_low01);
    CHECK(fabsf(a.spectral_balance - c.spectral_balance) < 0.02f,
          "balance moved with level: %f vs %f",
          (double)a.spectral_balance, (double)c.spectral_balance);

    /* The absolute RMS still has to track level, or there is no way to tell a
     * whisper from a shout. */
    CHECK(b.band_low_rms > a.band_low_rms * 5.0f,
          "band RMS did not track level: %f vs %f",
          (double)a.band_low_rms, (double)b.band_low_rms);
    CHECK(c.band_low_rms > b.band_low_rms, "band RMS did not track level: %f vs %f",
          (double)b.band_low_rms, (double)c.band_low_rms);
}

static void test_invalid_states(void)
{
    nest_beat_spectrum_t s;

    /* Digital silence: no spectrum to report. */
    static int16_t silence[HOP];
    memset(silence, 0, sizeof(silence));
    if (nest_beat_configure(RATE, 1)) {
        nest_beat_reset();
        for (int h = 0; h < SETTLE_HOPS; ++h) {
            (void)nest_beat_push_pcm(silence, HOP);
        }
        (void)nest_beat_spectrum(&s);
        CHECK(!s.valid, "silence should report invalid, got valid=%d", (int)s.valid);
        CHECK(s.band_low01 < 0.0f, "silence should report negative shares, got %f",
              (double)s.band_low01);
    }

    /* Nyquist at or below the 2 kHz mid edge: the high band does not exist. */
    if (nest_beat_configure(4000u, 1)) {
        nest_beat_reset();
        for (int h = 0; h < SETTLE_HOPS; ++h) {
            (void)nest_beat_push_pcm(silence, HOP);
        }
        (void)nest_beat_spectrum(&s);
        CHECK(!s.valid, "4 kHz rate should report invalid (Nyquist==mid edge)");
    }

    /* NULL must be rejected, not dereferenced. */
    CHECK(!nest_beat_spectrum(NULL), "NULL out should return false");

    (void)nest_beat_configure(RATE, 1);
}

int main(void)
{
    test_sweep();
    test_level_independence();
    test_invalid_states();

    printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
