#pragma once

/* L2 SERVICE: the RHYTHM phase arbiter (T29 §6, §7).
 *
 * One arbiter, three executors. Three state machines each deciding "is this
 * the climax?" from the same energy would disagree, because each would have
 * its own hysteresis and its own dwell - and the page would show a RESONANCE
 * that the colour butterfly has not noticed yet. So this module is the ONLY
 * place that decides what is happening, and it broadcasts the answer downward:
 *
 *   AUDIO_STATE (5)  ->  RHYTHM_STATE (7)  ->  emotion (5)
 *        |                     |                    |
 *        |                     +-- resonance_permille -+--> L1 flight (colour)
 *        |                     +-- MIC_HEALTH ---------+--> L3 (all butterflies)
 *        +-----------------------------------------------> L1 orbit (whites)
 *
 * Executors never decide global semantics. They read the broadcast and their
 * own input. That is what keeps "global RESONANCE while the colour butterfly
 * is still EXPLORE" from being possible for more than a catch-up moment.
 *
 * The audio_mapper is merged in rather than living in its own file (T29 §14):
 * it consumes exactly the same frame and stats the state machine does, so
 * splitting them would compute energy01 twice and let the two copies drift.
 * The AGC lives here for the same reason - it was previously duplicated in
 * nest_world_rhythm.c, and "how loud is this room" is a judgement about audio,
 * not about drawing.
 *
 * MIC_HEALTH is an ORTHOGONAL bit, not an eighth state (T29 §7.4). A
 * microphone can fail in any state, and putting it on the chain would need a
 * transition from every state into it and back - state explosion for a
 * condition that has nothing to do with where the music is.
 *
 * Pure C + nest_beat types only: host-testable without LVGL or a board.
 */

#include <stdbool.h>
#include <stdint.h>

#include "nest_beat.h"
#include "nest_rhythm_flight.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Layer 1: what the microphone is hearing (T29 §7.2). Drives the chain. */
typedef enum {
    NEST_RHYTHM_AUDIO_SILENCE = 0,
    NEST_RHYTHM_AUDIO_DETECT,
    NEST_RHYTHM_AUDIO_PLAYING,
    NEST_RHYTHM_AUDIO_PEAK,
    NEST_RHYTHM_AUDIO_FADE,
} nest_rhythm_audio_state_t;

/* Layer 2: the page's state (T29 §7.1). Seven states.
 *
 * EXIT is the eighth enumerator but is NOT part of the chain: it is the
 * page-leave transition the old §8.6 machine already had (T29 §7.5 rules that
 * it stays separate, because leaving the page and the music stopping are
 * different triggers and must not be merged). */
typedef enum {
    NEST_RHYTHM_PHASE_IDLE = 0,
    NEST_RHYTHM_PHASE_CONNECTING,
    NEST_RHYTHM_PHASE_AWAKENING,
    NEST_RHYTHM_PHASE_FLOW,
    NEST_RHYTHM_PHASE_RESONANCE,
    NEST_RHYTHM_PHASE_FADE_OUT,
    NEST_RHYTHM_PHASE_RETURN_HOME,
    NEST_RHYTHM_PHASE_EXIT,
} nest_rhythm_phase_state_t;

/* Orthogonal: the microphone's health (T29 §7.4). */
typedef enum {
    NEST_RHYTHM_MIC_OK = 0,
    NEST_RHYTHM_MIC_DEGRADED,
    NEST_RHYTHM_MIC_UNAVAILABLE,
} nest_rhythm_mic_health_t;

/* --- Timing (UNVERIFIED, TODO(T29-06): real-room calibration) ------------ */

/* How long the room must be quiet before the world goes home (T29 §6.3,
 * PM ruling: T_quiet = 30 s). */
#define NEST_RHYTHM_PHASE_T_QUIET_MS 30000u
/* Silence -> FADE needs a shorter window than "go home": a gap between two
 * tracks must not drop the whole page. */
#define NEST_RHYTHM_PHASE_FADE_HOLD_MS 2000u
/* Emotion dwell (T29 §4.1: 8-15 s). */
#define NEST_RHYTHM_PHASE_EMOTION_DWELL_MS 10000u
/* Climax sustain: energy and confidence must both hold for this long. */
#define NEST_RHYTHM_PHASE_PEAK_SUSTAIN_MS 3000u
/* How long FADE_OUT runs before RETURN_HOME. */
#define NEST_RHYTHM_PHASE_RETURN_HOLD_MS 4000u
/* How long the world waits for a butterfly before dropping out of CONNECTING. */
#define NEST_RHYTHM_PHASE_CONNECTING_MS 4000u

typedef struct {
    nest_beat_frame_t frame;      /* latest beat frame */
    bool              have_frame;
    nest_beat_stats_t stats;      /* nest_beat_stats() snapshot */
    bool              have_stats;
    uint8_t           butterfly_count;
    uint32_t          dt_ms;
} nest_rhythm_phase_input_t;

typedef struct {
    nest_rhythm_audio_state_t audio;
    nest_rhythm_phase_state_t state;
    nest_rhythm_emotion_t     emotion;
    nest_rhythm_mic_health_t  mic;

    float    energy01;              /* 0..1, AGC-normalised */
    uint16_t resonance_permille;    /* 0..1000 */
    uint16_t peak_score_permille;   /* 0..1000, diagnostic */
    uint32_t state_ms;              /* dwell in the current state */
    uint32_t quiet_ms;              /* consecutive silence */
    bool     ever_awake;            /* REST vs BREATH for the core butterfly */
} nest_rhythm_phase_output_t;

void nest_rhythm_phase_reset(void);

/* One step. Returns false only for a NULL argument. */
bool nest_rhythm_phase_step(const nest_rhythm_phase_input_t *in,
                            nest_rhythm_phase_output_t *out);

/* The orthogonal microphone bit. Owned by whoever can actually tell - the L0
 * capture path - and read by everyone. Defaults to OK. */
void nest_rhythm_phase_set_mic_health(nest_rhythm_mic_health_t health);
nest_rhythm_mic_health_t nest_rhythm_phase_mic_health(void);

/* Page-leave transition (T29 §7.5). Entering it freezes the executors; it is
 * NOT a return-home request. */
void nest_rhythm_phase_note_exit(bool exiting);

nest_rhythm_phase_state_t nest_rhythm_phase_state(void);
nest_rhythm_audio_state_t nest_rhythm_phase_audio(void);

const char *nest_rhythm_phase_state_name(nest_rhythm_phase_state_t state);
const char *nest_rhythm_phase_audio_name(nest_rhythm_audio_state_t audio);
const char *nest_rhythm_phase_mic_name(nest_rhythm_mic_health_t mic);

bool nest_rhythm_phase_selfcheck(void);

#ifdef __cplusplus
}
#endif
