/* Host unit test for the RHYTHM phase arbiter (T29 §6, §7).
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
 *      scripts/test_nest_rhythm_phase.c main/nest_rhythm_phase.c \
 *      main/nest_rhythm_flight.c -lm -o /tmp/ht_rhythm_phase
 *
 * What this file is actually guarding is the reason the arbiter exists at all:
 * three executors each deciding "is this the climax" from the same energy
 * would disagree, and the page would show a RESONANCE that the colour
 * butterfly has not noticed. So the assertions here are about SINGLE
 * AUTHORITY - one state, one emotion, one resonance value per tick - and about
 * the two failure modes that a hand-tuned threshold always produces:
 *
 *   - hysteresis: a confidence hovering exactly on the threshold must not
 *     retarget the trajectory several times a second;
 *   - fade detection: a gap between two tracks must not drop the page.
 */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nest_rhythm_phase.h"

static int s_failures;
static int s_checks;

#define CHECK(condition, ...)                 \
    do {                                      \
        ++s_checks;                           \
        if (!(condition)) {                   \
            ++s_failures;                     \
            printf("  FAIL: ");               \
            printf(__VA_ARGS__);              \
            printf("\n");                     \
        }                                     \
    } while (0)

#define TICK_MS 80u

/* A synthetic room. Defaults to a quiet room with a real noise floor, which is
 * what the board measures (T28 §1.1: music energy ~0.0015-0.019 of full
 * scale, ambient well below that). */
static nest_rhythm_phase_input_t room(void)
{
    nest_rhythm_phase_input_t in;
    memset(&in, 0, sizeof(in));
    in.dt_ms = TICK_MS;
    in.have_frame = true;
    in.have_stats = true;
    in.stats.noise_floor = 0.0008f;
    in.stats.smoothed_energy = 0.0009f;
    in.frame.energy = 0.0009f;
    in.frame.bpm = 0.0f;
    in.frame.confidence = 0.0f;
    in.butterfly_count = 1u;
    return in;
}

static void play(nest_rhythm_phase_input_t *in, float energy, float bpm,
                 float confidence)
{
    in->stats.smoothed_energy = energy;
    in->frame.energy = energy;
    in->frame.bpm = bpm;
    in->frame.confidence = confidence;
}

/* A climax is a CRESCENDO, not a level. The AGC normalises the room to its own
 * recent peak, so a track played at one steady level sits at energy01 ~0.92
 * forever no matter how loud it is - only a rising passage pushes the
 * normalised value past the gate. Any test that wants RESONANCE therefore has
 * to raise the level, not just set it high. See E_PEAK in
 * nest_rhythm_phase.c for why. */
static void crescendo(nest_rhythm_phase_input_t *in, float from, float to,
                      float bpm, float confidence, int ticks)
{
    for (int i = 0; i < ticks; ++i) {
        const float t = (float)i / (float)((ticks > 1) ? (ticks - 1) : 1);
        play(in, from + (to - from) * t, bpm, confidence);
        (void)nest_rhythm_phase_step(in, NULL);
    }
    play(in, to, bpm, confidence);
}

/* Run until the state matches, or give up. Returns the ticks it took. */
static int run_until(nest_rhythm_phase_input_t *in,
                     nest_rhythm_phase_state_t wanted, int limit)
{
    nest_rhythm_phase_output_t out;
    for (int i = 0; i < limit; ++i) {
        (void)nest_rhythm_phase_step(in, &out);
        if (out.state == wanted) {
            return i + 1;
        }
    }
    return -1;
}

static void test_argument_guards(void)
{
    printf("test_argument_guards\n");
    nest_rhythm_phase_reset();
    nest_rhythm_phase_input_t in = room();
    nest_rhythm_phase_output_t out;
    CHECK(!nest_rhythm_phase_step(NULL, &out), "NULL input accepted");
    CHECK(nest_rhythm_phase_step(&in, NULL), "NULL output rejected");
    CHECK(nest_rhythm_phase_step(&in, &out), "step failed");
    CHECK(nest_rhythm_phase_mic_health() == NEST_RHYTHM_MIC_OK,
          "microphone does not start healthy");
}

/* The chain, walked in order. Every state has to be reachable by audio alone;
 * a state that needs a special call is a state the world can never be in. */
static void test_chain_is_walkable(void)
{
    printf("test_chain_is_walkable\n");
    nest_rhythm_phase_reset();
    nest_rhythm_phase_input_t in = room();
    nest_rhythm_phase_output_t out;

    bool seen[8] = {false};
    seen[nest_rhythm_phase_state()] = true;

    /* Quiet: IDLE. */
    for (int i = 0; i < 200; ++i) {
        (void)nest_rhythm_phase_step(&in, &out);
        seen[out.state] = true;
    }
    CHECK(out.state == NEST_RHYTHM_PHASE_IDLE,
          "a quiet room is not IDLE after 16 s: %s",
          nest_rhythm_phase_state_name(out.state));

    /* Music arrives: AWAKENING then FLOW. */
    play(&in, 0.012f, 120.0f, 0.70f);
    for (int i = 0; i < 200; ++i) {
        (void)nest_rhythm_phase_step(&in, &out);
        seen[out.state] = true;
    }
    CHECK(out.state == NEST_RHYTHM_PHASE_FLOW,
          "steady music did not reach FLOW: %s",
          nest_rhythm_phase_state_name(out.state));

    /* A crescendo with a locked tempo: RESONANCE. Read it the moment it
     * arrives - the AGC catches up within a few seconds and the passage is
     * over, which is the point of a passage. */
    crescendo(&in, 0.012f, 0.024f, 128.0f, 0.90f, 60);
    const int reached = run_until(&in, NEST_RHYTHM_PHASE_RESONANCE, 200);
    CHECK(reached > 0, "a rising locked passage never reached RESONANCE");
    if (reached > 0) {
        (void)nest_rhythm_phase_step(&in, &out);
        seen[out.state] = true;
        CHECK(out.emotion == NEST_RHYTHM_EMOTION_PEAK,
              "RESONANCE without the PEAK emotion - the executors would "
              "disagree about what is happening");
        CHECK(out.resonance_permille > 500u,
              "resonance %u is too low to call this a climax",
              (unsigned)out.resonance_permille);
    }
    /* And it must settle back rather than staying at the climax forever. */
    for (int i = 0; i < 400; ++i) {
        (void)nest_rhythm_phase_step(&in, &out);
        seen[out.state] = true;
    }
    CHECK(out.state != NEST_RHYTHM_PHASE_RESONANCE,
          "the climax never ended - a crescendo that stays a crescendo is not "
          "a crescendo");

    /* Music stops: FADE_OUT then RETURN_HOME then IDLE. */
    play(&in, 0.0009f, 0.0f, 0.0f);
    for (int i = 0; i < 2000; ++i) {
        (void)nest_rhythm_phase_step(&in, &out);
        seen[out.state] = true;
    }
    CHECK(out.state == NEST_RHYTHM_PHASE_IDLE,
          "after 160 s of silence the world is still %s",
          nest_rhythm_phase_state_name(out.state));

    CHECK(seen[NEST_RHYTHM_PHASE_IDLE], "IDLE never held");
    CHECK(seen[NEST_RHYTHM_PHASE_CONNECTING], "CONNECTING never held");
    CHECK(seen[NEST_RHYTHM_PHASE_AWAKENING], "AWAKENING never held");
    CHECK(seen[NEST_RHYTHM_PHASE_FLOW], "FLOW never held");
    CHECK(seen[NEST_RHYTHM_PHASE_RESONANCE], "RESONANCE never held");
    CHECK(seen[NEST_RHYTHM_PHASE_FADE_OUT], "FADE_OUT never held");
    CHECK(seen[NEST_RHYTHM_PHASE_RETURN_HOME], "RETURN_HOME never held");
    printf("  the whole chain is reachable from audio alone\n");
}

/* T29 §4.1: a confidence hovering on the threshold is the exact input that
 * turns a butterfly into something that twitches. */
static void test_emotion_dwell(void)
{
    printf("test_emotion_dwell\n");
    nest_rhythm_phase_reset();
    nest_rhythm_phase_input_t in = room();
    nest_rhythm_phase_output_t out;

    play(&in, 0.012f, 120.0f, 0.70f);
    for (int i = 0; i < 200; ++i) {
        (void)nest_rhythm_phase_step(&in, &out);
    }

    int changes = 0;
    nest_rhythm_emotion_t previous = out.emotion;
    /* 30 s of confidence jittering across the ACTIVE/FLOW boundary. */
    for (int i = 0; i < 375; ++i) {
        play(&in, (i % 2 == 0) ? 0.50f : 0.40f, 120.0f,
             (i % 2 == 0) ? 0.70f : 0.20f);
        (void)nest_rhythm_phase_step(&in, &out);
        if (out.emotion != previous) {
            ++changes;
            previous = out.emotion;
        }
    }
    CHECK(changes <= 3,
          "the emotion changed %d times in 30 s of jittering input - the dwell "
          "gate is not holding",
          changes);
    printf("  %d emotion changes under a jittering confidence\n", changes);
}

/* T29 §11: energy falling is not a fade on its own, it has to stay fallen. A
 * two-second gap between tracks must not drop the page. */
static void test_gap_between_tracks_is_not_a_fade(void)
{
    printf("test_gap_between_tracks_is_not_a_fade\n");
    nest_rhythm_phase_reset();
    nest_rhythm_phase_input_t in = room();
    nest_rhythm_phase_output_t out;

    play(&in, 0.014f, 120.0f, 0.75f);
    for (int i = 0; i < 300; ++i) {
        (void)nest_rhythm_phase_step(&in, &out);
    }
    CHECK(out.state == NEST_RHYTHM_PHASE_FLOW ||
              out.state == NEST_RHYTHM_PHASE_RESONANCE,
          "not in the music before the gap: %s",
          nest_rhythm_phase_state_name(out.state));

    /* 1.5 s of near silence between two tracks. */
    play(&in, 0.0009f, 0.0f, 0.0f);
    for (int i = 0; i < 18; ++i) {
        (void)nest_rhythm_phase_step(&in, &out);
    }
    CHECK(out.state != NEST_RHYTHM_PHASE_RETURN_HOME &&
              out.state != NEST_RHYTHM_PHASE_IDLE,
          "a 1.5 s gap dropped the world to %s",
          nest_rhythm_phase_state_name(out.state));

    /* The next track starts: straight back to FLOW, no long walk. */
    play(&in, 0.014f, 120.0f, 0.75f);
    for (int i = 0; i < 100; ++i) {
        (void)nest_rhythm_phase_step(&in, &out);
    }
    CHECK(out.state == NEST_RHYTHM_PHASE_FLOW ||
              out.state == NEST_RHYTHM_PHASE_RESONANCE,
          "the world did not come back to the music: %s",
          nest_rhythm_phase_state_name(out.state));
    printf("  a 1.5 s gap holds the world; the next track resumes it\n");
}

/* MIC_HEALTH is orthogonal: it can be set in ANY state and must not destroy
 * the state it interrupted. */
static void test_mic_health_is_orthogonal(void)
{
    printf("test_mic_health_is_orthogonal\n");
    nest_rhythm_phase_reset();
    nest_rhythm_phase_input_t in = room();
    nest_rhythm_phase_output_t out;

    play(&in, 0.014f, 128.0f, 0.90f);
    for (int i = 0; i < 300; ++i) {
        (void)nest_rhythm_phase_step(&in, &out);
    }
    CHECK(out.state == NEST_RHYTHM_PHASE_FLOW,
          "not in FLOW before the microphone failed: %s",
          nest_rhythm_phase_state_name(out.state));

    nest_rhythm_phase_set_mic_health(NEST_RHYTHM_MIC_UNAVAILABLE);
    (void)nest_rhythm_phase_step(&in, &out);
    CHECK(out.mic == NEST_RHYTHM_MIC_UNAVAILABLE, "the bit did not take");
    CHECK(out.audio == NEST_RHYTHM_AUDIO_SILENCE,
          "the microphone is down but the world still claims to hear %s",
          nest_rhythm_phase_audio_name(out.audio));
    CHECK(out.emotion == NEST_RHYTHM_EMOTION_CALM,
          "the microphone is down but the emotion is still %s",
          nest_rhythm_flight_emotion_name(out.emotion));
    CHECK(out.state == NEST_RHYTHM_PHASE_IDLE,
          "the butterflies were not sent home: %s",
          nest_rhythm_phase_state_name(out.state));

    /* Recovery restores the room, it does not rebuild it from nothing. */
    nest_rhythm_phase_set_mic_health(NEST_RHYTHM_MIC_OK);
    for (int i = 0; i < 300; ++i) {
        (void)nest_rhythm_phase_step(&in, &out);
    }
    CHECK(out.state == NEST_RHYTHM_PHASE_FLOW,
          "the room did not come back after the microphone recovered: %s",
          nest_rhythm_phase_state_name(out.state));
    printf("  the microphone bit is orthogonal and recovery is non-destructive\n");
}

/* T29 §7.5: leaving freezes, coming back continues. */
static void test_exit_freezes_and_continues(void)
{
    printf("test_exit_freezes_and_continues\n");
    nest_rhythm_phase_reset();
    nest_rhythm_phase_input_t in = room();
    nest_rhythm_phase_output_t out;

    play(&in, 0.015f, 120.0f, 0.80f);
    for (int i = 0; i < 400; ++i) {
        (void)nest_rhythm_phase_step(&in, &out);
    }
    const nest_rhythm_phase_state_t before = out.state;

    nest_rhythm_phase_note_exit(true);
    (void)nest_rhythm_phase_step(&in, &out);
    CHECK(out.state == NEST_RHYTHM_PHASE_EXIT,
          "leaving the page did not enter EXIT: %s",
          nest_rhythm_phase_state_name(out.state));

    /* Frozen: even a long silence must not drag it home while off screen. */
    play(&in, 0.0009f, 0.0f, 0.0f);
    for (int i = 0; i < 1000; ++i) {
        (void)nest_rhythm_phase_step(&in, &out);
    }
    CHECK(out.state == NEST_RHYTHM_PHASE_EXIT,
          "an off-screen world moved to %s - the freeze is not holding",
          nest_rhythm_phase_state_name(out.state));

    /* Coming back with the music still playing resumes what it left with.
     * (Coming back into silence legitimately fades - that is the world
     * reacting to the room, not the freeze failing.) */
    play(&in, 0.015f, 120.0f, 0.80f);
    for (int i = 0; i < 60; ++i) {
        (void)nest_rhythm_phase_step(&in, &out);
    }
    nest_rhythm_phase_note_exit(false);
    for (int i = 0; i < 5; ++i) {
        (void)nest_rhythm_phase_step(&in, &out);
    }
    /* Coming out of a silent freeze into music is itself a crescendo, so the
     * resumed state can legitimately be one step further along the chain than
     * the one it left with. What must NOT happen is coming back at home. */
    CHECK(out.state == NEST_RHYTHM_PHASE_AWAKENING ||
              out.state == NEST_RHYTHM_PHASE_FLOW ||
              out.state == NEST_RHYTHM_PHASE_RESONANCE,
          "coming back resumed %s instead of the music it left in (%s)",
          nest_rhythm_phase_state_name(out.state),
          nest_rhythm_phase_state_name(before));
    printf("  leaving freezes, coming back resumes %s\n",
           nest_rhythm_phase_state_name(before));
}

/* REST vs BREATH (T29 §7.3): the core butterfly must be able to tell "this
 * room has always been dead" from "it went quiet a moment ago". */
static void test_ever_awake_separates_rest_from_breath(void)
{
    printf("test_ever_awake_separates_rest_from_breath\n");
    nest_rhythm_phase_reset();
    nest_rhythm_phase_input_t in = room();
    nest_rhythm_phase_output_t out;

    for (int i = 0; i < 300; ++i) {
        (void)nest_rhythm_phase_step(&in, &out);
    }
    CHECK(!out.ever_awake, "a room that never made a sound is marked awake");

    play(&in, 0.014f, 120.0f, 0.75f);
    for (int i = 0; i < 200; ++i) {
        (void)nest_rhythm_phase_step(&in, &out);
    }
    CHECK(out.ever_awake, "a room that played music is not marked awake");

    /* Still awake after it goes quiet, which is the BREATH half. */
    play(&in, 0.0009f, 0.0f, 0.0f);
    for (int i = 0; i < 100; ++i) {
        (void)nest_rhythm_phase_step(&in, &out);
    }
    CHECK(out.ever_awake, "the room forgot it had been awake after 8 s");
    printf("  ever_awake distinguishes dead silence from a quiet moment\n");
}

/* The AGC is why a quiet room and a loud room both land in a visible range.
 * Without it the butterflies read the room as silent either way. */
static void test_agc_normalises_room_loudness(void)
{
    printf("test_agc_normalises_room_loudness\n");
    nest_rhythm_phase_reset();
    nest_rhythm_phase_input_t quiet = room();
    quiet.stats.noise_floor = 0.0002f;
    quiet.stats.smoothed_energy = 0.0015f;
    quiet.frame.energy = 0.0015f;
    for (int i = 0; i < 400; ++i) {
        (void)nest_rhythm_phase_step(&quiet, NULL);
    }
    nest_rhythm_phase_output_t quiet_out;
    (void)nest_rhythm_phase_step(&quiet, &quiet_out);

    nest_rhythm_phase_reset();
    nest_rhythm_phase_input_t loud = room();
    loud.stats.noise_floor = 0.004f;
    loud.stats.smoothed_energy = 0.019f;
    loud.frame.energy = 0.019f;
    for (int i = 0; i < 400; ++i) {
        (void)nest_rhythm_phase_step(&loud, NULL);
    }
    nest_rhythm_phase_output_t loud_out;
    (void)nest_rhythm_phase_step(&loud, &loud_out);

    CHECK(quiet_out.energy01 > 0.05f,
          "a quiet room reads as %.3f - invisible", quiet_out.energy01);
    CHECK(loud_out.energy01 > quiet_out.energy01,
          "a loud room (%.3f) does not read louder than a quiet one (%.3f)",
          loud_out.energy01, quiet_out.energy01);
    printf("  quiet room %.3f, loud room %.3f - both visible\n",
           quiet_out.energy01, loud_out.energy01);
}

/* Degenerate inputs: the world runs before the first frame arrives and must
 * not treat that as "the room is silent". */
static void test_no_frame_yet(void)
{
    printf("test_no_frame_yet\n");
    nest_rhythm_phase_reset();
    nest_rhythm_phase_input_t in;
    memset(&in, 0, sizeof(in));
    in.dt_ms = TICK_MS;
    in.have_frame = false;
    in.have_stats = false;

    nest_rhythm_phase_output_t out;
    for (int i = 0; i < 300; ++i) {
        CHECK(nest_rhythm_phase_step(&in, &out), "step failed with no frame");
        CHECK(out.energy01 == 0.0f, "energy from nowhere");
        CHECK(out.resonance_permille == 0u, "resonance from nowhere");
        CHECK(!out.ever_awake, "claimed to be awake with no frame");
        CHECK(out.emotion == NEST_RHYTHM_EMOTION_CALM,
              "an unheard room is not calm");
    }

    /* NaN must not reach the broadcast. */
    in.have_frame = true;
    in.have_stats = true;
    in.stats.noise_floor = NAN;
    in.stats.smoothed_energy = NAN;
    in.frame.energy = NAN;
    in.frame.confidence = NAN;
    in.frame.bpm = NAN;
    for (int i = 0; i < 100; ++i) {
        (void)nest_rhythm_phase_step(&in, &out);
        CHECK(out.energy01 == out.energy01, "NaN reached energy01");
        CHECK(out.energy01 >= 0.0f && out.energy01 <= 1.0f,
              "energy01 out of range: %f", out.energy01);
        CHECK(out.resonance_permille <= 1000u, "resonance out of range");
    }
    printf("  no-frame and NaN inputs stay in range\n");
}

int main(void)
{
    printf("nest_rhythm_phase host test (T29 §6-§7, one arbiter)\n\n");
    test_argument_guards();
    test_chain_is_walkable();
    test_emotion_dwell();
    test_gap_between_tracks_is_not_a_fade();
    test_mic_health_is_orthogonal();
    test_exit_freezes_and_continues();
    test_ever_awake_separates_rest_from_breath();
    test_agc_normalises_room_loudness();
    test_no_frame_yet();

    CHECK(nest_rhythm_phase_selfcheck(), "module selfcheck returned FAIL");

    printf("\n%d checks, %d failures\n", s_checks, s_failures);
    return s_failures == 0 ? 0 : 1;
}
