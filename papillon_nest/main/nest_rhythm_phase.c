#include "nest_rhythm_phase.h"

#include <math.h>
#include <string.h>

/* L2 SERVICE: the RHYTHM phase arbiter (T29 §6, §7). See the header for why
 * there is exactly one of these.
 *
 * The numbers below are in two groups and the group matters:
 *   - the AGC constants are carried over from T28 H4-1, which derived them
 *     from a measured room (nightsight: real music energy is ~0.0015-0.019 of
 *     int16 full scale). They are the only tuned values here.
 *   - every threshold that decides a STATE is marked UNVERIFIED. T29 defers
 *     them to T29-06 (real-room calibration) and AGENTS.md §2 forbids writing
 *     an unmeasured value into the firmware as if it were a spec. They are
 *     named constants so that pass is a table edit.
 */

/* --- AGC (from T28 H4-1, measured) -------------------------------------- */
#define K_LISTEN 3.0f
#define AGC_PEAK_ALPHA_UP   0.0267f   /* 80 ms tick / 3000 ms attack */
#define AGC_PEAK_ALPHA_DOWN 0.0100f   /* 80 ms tick / 8000 ms release */
#define AGC_GAIN_MIN 0.5f
#define AGC_GAIN_MAX 64.0f
#define AGC_TARGET_PEAK 0.85f

/* --- Gates (UNVERIFIED, TODO(T29-06)) ----------------------------------- */

/* E_PEAK is deliberately high, and the reason is the AGC rather than taste.
 *
 * The AGC normalises the room to AGC_TARGET_PEAK, so steady music lands at
 * energy01 ~= sqrt(0.85) ~= 0.92 whatever its absolute level. A climax gate
 * anywhere below that reads every steady track as a climax and FLOW becomes
 * unreachable - which is what happened on the first pass, with E_PEAK 0.75.
 *
 * What survives the normalisation is the AGC's own LAG: its peak tracker rises
 * with a 3 s attack, so during a crescendo smoothed_energy is above the tracked
 * peak and nx goes past the target toward 1.0. Steady music sits at 0.92, a
 * rising passage reaches ~1.0. E_PEAK 0.95 therefore selects the passage, not
 * the track. This is the only "is it louder than a moment ago" signal the
 * normalised value still carries. */
#define E_PEAK 0.97f
#define E_AWAKE 0.12f
#define C_HI 0.60f
#define C_LO 0.40f

static struct {
    bool inited;

    nest_rhythm_audio_state_t audio;
    nest_rhythm_phase_state_t state;
    nest_rhythm_phase_state_t state_before_exit;
    nest_rhythm_emotion_t     emotion;
    nest_rhythm_mic_health_t  mic;

    /* AGC */
    float agc_running_peak;
    float agc_gain;
    bool  agc_init;

    float energy01;
    uint16_t resonance_permille;
    uint16_t peak_score_permille;

    uint32_t state_ms;
    uint32_t quiet_ms;
    uint32_t audio_ms;
    uint32_t emotion_ms;
    uint32_t peak_sustain_ms;
    bool     ever_awake;
    bool     exiting;
} s_phase;

static float clamp01(float v)
{
    if (!(v == v)) {
        return 0.0f;
    }
    if (v < 0.0f) {
        return 0.0f;
    }
    if (v > 1.0f) {
        return 1.0f;
    }
    return v;
}

/* --- AGC ----------------------------------------------------------------
 * "Is there sound" and "how loud" are different questions and the old
 * placeholder conflated them: a fixed 0.003 gate and a fixed 0.02 full scale
 * left a quiet room invisible and a loud room pinned. The gate is now relative
 * to the room's own noise floor and the gain to the room's own recent peak. */
static void update_agc(const nest_rhythm_phase_input_t *in)
{
    if (!in->have_stats) {
        return;
    }
    const float se = in->stats.smoothed_energy;
    if (!(se == se)) {
        return;
    }

    if (!s_phase.agc_init) {
        s_phase.agc_running_peak = (se > 1e-6f) ? se : 1e-6f;
        s_phase.agc_init = true;
    } else if (se > s_phase.agc_running_peak) {
        s_phase.agc_running_peak +=
            (se - s_phase.agc_running_peak) * AGC_PEAK_ALPHA_UP;
    } else {
        s_phase.agc_running_peak +=
            (se - s_phase.agc_running_peak) * AGC_PEAK_ALPHA_DOWN;
    }
    if (s_phase.agc_running_peak < 1e-6f) {
        s_phase.agc_running_peak = 1e-6f;
    }

    float gain = AGC_TARGET_PEAK / s_phase.agc_running_peak;
    if (gain < AGC_GAIN_MIN) {
        gain = AGC_GAIN_MIN;
    } else if (gain > AGC_GAIN_MAX) {
        gain = AGC_GAIN_MAX;
    }
    s_phase.agc_gain = gain;
}

static float activity01_from_energy(float energy)
{
    if (!(energy == energy) || energy <= 0.0f) {
        return 0.0f;
    }
    float nx = energy * s_phase.agc_gain;
    if (nx > 1.0f) {
        nx = 1.0f;
    }
    /* sqrt: the quiet end of the range is where the room actually lives, and a
     * linear map spends its resolution on loudness nobody reaches. */
    return sqrtf(nx);
}

static void set_audio(nest_rhythm_audio_state_t next)
{
    if (s_phase.audio == next) {
        return;
    }
    s_phase.audio = next;
    s_phase.audio_ms = 0u;
}

static void set_state(nest_rhythm_phase_state_t next)
{
    if (s_phase.state == next) {
        return;
    }
    s_phase.state = next;
    s_phase.state_ms = 0u;
}

static void set_emotion(nest_rhythm_emotion_t next)
{
    if (s_phase.emotion == next) {
        return;
    }
    s_phase.emotion = next;
    s_phase.emotion_ms = 0u;
}

/* --- the audio chain ---------------------------------------------------- */
static void advance_audio(const nest_rhythm_phase_input_t *in, float energy01,
                          float confidence, bool locked, bool audible)
{
    switch (s_phase.audio) {
    case NEST_RHYTHM_AUDIO_SILENCE:
        if (in->have_frame && energy01 >= E_AWAKE && audible) {
            set_audio(NEST_RHYTHM_AUDIO_DETECT);
        }
        break;

    case NEST_RHYTHM_AUDIO_DETECT:
        if (locked && confidence >= C_LO) {
            set_audio(NEST_RHYTHM_AUDIO_PLAYING);
        } else if (!audible || energy01 < E_AWAKE * 0.5f) {
            set_audio(NEST_RHYTHM_AUDIO_SILENCE);
        }
        break;

    case NEST_RHYTHM_AUDIO_PLAYING:
        /* Peak Score = Energy + Beat Stability + Frequency Balance + Duration
         * (T29 §11). Frequency balance is unavailable in V1, so it contributes
         * nothing rather than being faked. */
        if (energy01 >= E_PEAK && confidence >= C_HI) {
            s_phase.peak_sustain_ms += in->dt_ms;
            if (s_phase.peak_sustain_ms >= NEST_RHYTHM_PHASE_PEAK_SUSTAIN_MS) {
                set_audio(NEST_RHYTHM_AUDIO_PEAK);
            }
        } else {
            s_phase.peak_sustain_ms = 0u;
        }
        if (!locked || energy01 < E_AWAKE * 0.5f || !audible) {
            set_audio(NEST_RHYTHM_AUDIO_FADE);
        }
        break;

    case NEST_RHYTHM_AUDIO_PEAK:
        /* No hysteresis factor on the way out. The old E_PEAK * 0.8 exit sat
         * BELOW where steady music lands (0.92), so once a room reached the
         * climax it could never leave it. The AGC output is already smooth, so
         * the value crossing back down is not a flicker that needs damping. */
        if (energy01 < E_PEAK || confidence < C_LO || !locked) {
            set_audio(NEST_RHYTHM_AUDIO_FADE);
        }
        break;

    case NEST_RHYTHM_AUDIO_FADE:
    default:
        if (audible && energy01 >= E_AWAKE && locked && confidence >= C_LO) {
            set_audio(NEST_RHYTHM_AUDIO_PLAYING);
        } else if (!audible &&
                   s_phase.quiet_ms >= NEST_RHYTHM_PHASE_T_QUIET_MS) {
            /* A fade that never resolves is a state the page can sit in
             * forever. After T_QUIET the room is simply silent again. */
            set_audio(NEST_RHYTHM_AUDIO_SILENCE);
        }
        break;
    }

    /* The Fade Detection T29 §11 asks for: energy falling is not enough on its
     * own, it has to stay fallen.
     *
     * The gate is "audible above this room's own noise floor", NOT
     * energy01 < E_AWAKE. The AGC multiplies by up to 64, so an empty room
     * reads as energy01 0.24 and a threshold on the normalised value never
     * accumulates quiet time - the world sat in AWAKENING forever on a silent
     * board. Audibility is a ratio against the noise floor and survives the
     * gain. */
    if (s_phase.audio == NEST_RHYTHM_AUDIO_SILENCE ||
        s_phase.audio == NEST_RHYTHM_AUDIO_FADE) {
        if (!audible) {
            s_phase.quiet_ms += in->dt_ms;
        } else {
            s_phase.quiet_ms = 0u;
        }
    } else {
        s_phase.quiet_ms = 0u;
    }
}

/* --- the page chain ----------------------------------------------------- */
static void advance_state(void)
{
    switch (s_phase.state) {
    case NEST_RHYTHM_PHASE_IDLE:
        /* Only music wakes the room. FADE and SILENCE are both "not music" and
         * must not: a room left in FADE sent IDLE straight back to AWAKENING
         * and then parked there, because AWAKENING only leaves on SILENCE.
         * That is the bug this guard closes. */
        if (s_phase.audio == NEST_RHYTHM_AUDIO_DETECT ||
            s_phase.audio == NEST_RHYTHM_AUDIO_PLAYING ||
            s_phase.audio == NEST_RHYTHM_AUDIO_PEAK) {
            set_state(NEST_RHYTHM_PHASE_AWAKENING);
        }
        break;

    case NEST_RHYTHM_PHASE_CONNECTING:
        /* Connecting is entered on reset and left as soon as the world is
         * listening, or when it has waited long enough that nobody is coming.
         * It never blocks listening: a room with no butterfly paired still
         * hears music. */
        if (s_phase.state_ms >= NEST_RHYTHM_PHASE_CONNECTING_MS ||
            s_phase.audio != NEST_RHYTHM_AUDIO_SILENCE) {
            set_state(NEST_RHYTHM_PHASE_IDLE);
        }
        break;

    case NEST_RHYTHM_PHASE_AWAKENING:
        if (s_phase.audio == NEST_RHYTHM_AUDIO_PLAYING) {
            set_state(NEST_RHYTHM_PHASE_FLOW);
        } else if (s_phase.audio == NEST_RHYTHM_AUDIO_SILENCE &&
                   s_phase.quiet_ms >= NEST_RHYTHM_PHASE_FADE_HOLD_MS) {
            set_state(NEST_RHYTHM_PHASE_IDLE);
        }
        break;

    case NEST_RHYTHM_PHASE_FLOW:
        if (s_phase.audio == NEST_RHYTHM_AUDIO_PEAK) {
            set_state(NEST_RHYTHM_PHASE_RESONANCE);
        } else if (s_phase.audio == NEST_RHYTHM_AUDIO_FADE ||
                   s_phase.audio == NEST_RHYTHM_AUDIO_SILENCE) {
            set_state(NEST_RHYTHM_PHASE_FADE_OUT);
        }
        break;

    case NEST_RHYTHM_PHASE_RESONANCE:
        if (s_phase.audio != NEST_RHYTHM_AUDIO_PEAK) {
            /* Leaving the climax is a fade, never a jump back to IDLE - the
             * butterflies are still moving. */
            set_state(NEST_RHYTHM_PHASE_FADE_OUT);
        }
        break;

    case NEST_RHYTHM_PHASE_FADE_OUT:
        if (s_phase.audio == NEST_RHYTHM_AUDIO_PEAK) {
            set_state(NEST_RHYTHM_PHASE_RESONANCE);
        } else if (s_phase.audio == NEST_RHYTHM_AUDIO_PLAYING ||
                   s_phase.audio == NEST_RHYTHM_AUDIO_DETECT) {
            set_state(NEST_RHYTHM_PHASE_FLOW);
        } else if (s_phase.quiet_ms >= NEST_RHYTHM_PHASE_RETURN_HOLD_MS ||
                   s_phase.state_ms >= NEST_RHYTHM_PHASE_RETURN_HOLD_MS) {
            set_state(NEST_RHYTHM_PHASE_RETURN_HOME);
        }
        break;

    case NEST_RHYTHM_PHASE_RETURN_HOME:
        if (s_phase.audio != NEST_RHYTHM_AUDIO_SILENCE &&
            s_phase.audio != NEST_RHYTHM_AUDIO_FADE) {
            set_state(NEST_RHYTHM_PHASE_FLOW);
        } else if (s_phase.state_ms >= NEST_RHYTHM_PHASE_RETURN_HOLD_MS) {
            set_state(NEST_RHYTHM_PHASE_IDLE);
        }
        break;

    case NEST_RHYTHM_PHASE_EXIT:
    default:
        break;
    }
}

/* --- emotion (drives the colour butterfly's trajectory choice only) ------ */
static void advance_emotion(float energy01, float confidence, bool locked)
{
    nest_rhythm_emotion_t wanted;
    switch (s_phase.audio) {
    case NEST_RHYTHM_AUDIO_PEAK:
        wanted = NEST_RHYTHM_EMOTION_PEAK;
        break;
    case NEST_RHYTHM_AUDIO_FADE:
        wanted = NEST_RHYTHM_EMOTION_FADE;
        break;
    case NEST_RHYTHM_AUDIO_PLAYING:
        wanted = (energy01 >= 0.45f && locked && confidence >= C_LO)
                     ? NEST_RHYTHM_EMOTION_ACTIVE
                     : NEST_RHYTHM_EMOTION_FLOW;
        break;
    case NEST_RHYTHM_AUDIO_DETECT:
        wanted = NEST_RHYTHM_EMOTION_FLOW;
        break;
    case NEST_RHYTHM_AUDIO_SILENCE:
    default:
        wanted = NEST_RHYTHM_EMOTION_CALM;
        break;
    }

    /* Minimum dwell: without it a confidence hovering on the threshold
     * retargets the trajectory several times a second and the butterfly
     * twitches (T29 §4.1).
     *
     * The dwell is a guard for ONE case - FLOW <-> ACTIVE, the two emotions a
     * steady track wanders between. It is not a tax on reacting. Leaving
     * CALM (the room wakes) and leaving FADE (the music came back while the
     * room was still formally fading) must both be immediate: they are the
     * two moments the eye is on the seat, and holding them for 10 s reads as a
     * dead butterfly. Measured on 2026-10-21: resuming music 5 s after a stop
     * cost 4.96 s of stillness before the departure. */
    if (wanted == s_phase.emotion) {
        return;
    }
    const bool resting = (s_phase.emotion == NEST_RHYTHM_EMOTION_CALM ||
                          s_phase.emotion == NEST_RHYTHM_EMOTION_FADE);
    const bool urgent = (wanted == NEST_RHYTHM_EMOTION_PEAK ||
                         wanted == NEST_RHYTHM_EMOTION_FADE) || resting;
    if (urgent || s_phase.emotion_ms >= NEST_RHYTHM_PHASE_EMOTION_DWELL_MS) {
        set_emotion(wanted);
    }
}

/* --- public API --------------------------------------------------------- */

void nest_rhythm_phase_reset(void)
{
    memset(&s_phase, 0, sizeof(s_phase));
    s_phase.inited = true;
    s_phase.audio = NEST_RHYTHM_AUDIO_SILENCE;
    s_phase.state = NEST_RHYTHM_PHASE_CONNECTING;
    s_phase.state_before_exit = NEST_RHYTHM_PHASE_CONNECTING;
    s_phase.emotion = NEST_RHYTHM_EMOTION_CALM;
    s_phase.mic = NEST_RHYTHM_MIC_OK;
    s_phase.agc_running_peak = 1e-6f;
    s_phase.agc_gain = AGC_GAIN_MAX;
}

bool nest_rhythm_phase_step(const nest_rhythm_phase_input_t *in,
                            nest_rhythm_phase_output_t *out)
{
    if (in == NULL) {
        return false;
    }
    if (!s_phase.inited) {
        nest_rhythm_phase_reset();
    }

    const uint32_t dt_ms = in->dt_ms;
    s_phase.state_ms += dt_ms;
    s_phase.audio_ms += dt_ms;
    s_phase.emotion_ms += dt_ms;

    update_agc(in);

    const float energy01 =
        in->have_frame ? activity01_from_energy(in->frame.energy) : 0.0f;
    const float confidence =
        in->have_frame ? clamp01(in->frame.confidence) : 0.0f;
    const bool locked = in->have_frame && (in->frame.bpm > 0.0f);

    s_phase.energy01 = energy01;

    /* Resonance is the broadcast the executors read. It is a product of how
     * loud the room is and how sure the beat engine is, so a loud room with no
     * tempo cannot fake a climax. */
    const float resonance = energy01 * confidence;
    s_phase.resonance_permille = (uint16_t)(clamp01(resonance) * 1000.0f);
    s_phase.peak_score_permille =
        (uint16_t)(clamp01((energy01 + confidence) * 0.5f) * 1000.0f);

    /* REST vs BREATH for the core butterfly (T29 §7.3): has this room ever
     * had something in it? Same gate as the fade counter, and for the same
     * reason - on the AGC-normalised value an empty room would claim to have
     * been awake. */
    const float noise_floor = in->have_stats ? in->stats.noise_floor : 0.0f;
    const float smoothed = in->have_stats ? in->stats.smoothed_energy : 0.0f;
    const bool audible = in->have_frame && (smoothed == smoothed) &&
                         (noise_floor == noise_floor) &&
                         smoothed >= K_LISTEN * noise_floor;
    if (audible) {
        s_phase.ever_awake = true;
    }

    if (s_phase.mic == NEST_RHYTHM_MIC_UNAVAILABLE) {
        /* Orthogonal and overriding: no listening claim may be shown while the
         * microphone is down (manual §8.6 MIC_UNAVAILABLE). Everything else
         * keeps its own state so recovery does not have to rebuild it. */
        set_audio(NEST_RHYTHM_AUDIO_SILENCE);
        set_emotion(NEST_RHYTHM_EMOTION_CALM);
        if (s_phase.state != NEST_RHYTHM_PHASE_EXIT) {
            set_state(NEST_RHYTHM_PHASE_IDLE);
        }
    } else {
        advance_audio(in, energy01, confidence, locked, audible);
        if (!s_phase.exiting) {
            advance_state();
        } else {
            set_state(NEST_RHYTHM_PHASE_EXIT);
        }
        advance_emotion(energy01, confidence, locked);
    }

    if (out != NULL) {
        out->audio = s_phase.audio;
        out->state = s_phase.state;
        out->emotion = s_phase.emotion;
        out->mic = s_phase.mic;
        out->energy01 = s_phase.energy01;
        out->resonance_permille = s_phase.resonance_permille;
        out->peak_score_permille = s_phase.peak_score_permille;
        out->state_ms = s_phase.state_ms;
        out->quiet_ms = s_phase.quiet_ms;
        out->ever_awake = s_phase.ever_awake;
    }
    return true;
}

void nest_rhythm_phase_set_mic_health(nest_rhythm_mic_health_t health)
{
    s_phase.mic = health;
}

nest_rhythm_mic_health_t nest_rhythm_phase_mic_health(void)
{
    return s_phase.mic;
}

void nest_rhythm_phase_note_exit(bool exiting)
{
    if (exiting == s_phase.exiting) {
        return;
    }
    if (exiting) {
        s_phase.state_before_exit = s_phase.state;
        set_state(NEST_RHYTHM_PHASE_EXIT);
    } else {
        /* Coming back continues the same space (T29 §7.5): the state it had
         * on the way out, not a fresh IDLE. */
        set_state(s_phase.state_before_exit);
    }
    s_phase.exiting = exiting;
}

nest_rhythm_phase_state_t nest_rhythm_phase_state(void)
{
    return s_phase.state;
}

nest_rhythm_audio_state_t nest_rhythm_phase_audio(void)
{
    return s_phase.audio;
}

const char *nest_rhythm_phase_state_name(nest_rhythm_phase_state_t state)
{
    switch (state) {
    case NEST_RHYTHM_PHASE_IDLE:        return "IDLE";
    case NEST_RHYTHM_PHASE_CONNECTING:  return "CONNECTING";
    case NEST_RHYTHM_PHASE_AWAKENING:   return "AWAKENING";
    case NEST_RHYTHM_PHASE_FLOW:        return "FLOW";
    case NEST_RHYTHM_PHASE_RESONANCE:   return "RESONANCE";
    case NEST_RHYTHM_PHASE_FADE_OUT:    return "FADE_OUT";
    case NEST_RHYTHM_PHASE_RETURN_HOME: return "RETURN_HOME";
    case NEST_RHYTHM_PHASE_EXIT:        return "EXIT";
    default:                            return "UNKNOWN";
    }
}

const char *nest_rhythm_phase_audio_name(nest_rhythm_audio_state_t audio)
{
    switch (audio) {
    case NEST_RHYTHM_AUDIO_SILENCE: return "SILENCE";
    case NEST_RHYTHM_AUDIO_DETECT:  return "DETECT";
    case NEST_RHYTHM_AUDIO_PLAYING: return "PLAYING";
    case NEST_RHYTHM_AUDIO_PEAK:    return "PEAK";
    case NEST_RHYTHM_AUDIO_FADE:    return "FADE";
    default:                        return "UNKNOWN";
    }
}

const char *nest_rhythm_phase_mic_name(nest_rhythm_mic_health_t mic)
{
    switch (mic) {
    case NEST_RHYTHM_MIC_OK:          return "OK";
    case NEST_RHYTHM_MIC_DEGRADED:    return "DEGRADED";
    case NEST_RHYTHM_MIC_UNAVAILABLE: return "UNAVAILABLE";
    default:                          return "UNKNOWN";
    }
}

/* A scripted room, walked at the world's 80 ms tick. It proves the chain is
 * reachable end to end and that silence eventually goes home - the two things
 * that would otherwise only show up on a board at 11 pm. */
#define SELFCHECK_TICK_MS 80u

bool nest_rhythm_phase_selfcheck(void)
{
    nest_rhythm_phase_reset();
    nest_rhythm_phase_input_t in;
    memset(&in, 0, sizeof(in));
    in.dt_ms = SELFCHECK_TICK_MS;
    in.have_frame = true;
    in.have_stats = true;
    /* 0.0009 against a 0.0008 noise floor is BELOW the K_LISTEN gate (3x), so
     * this is a silent room. 0.006 is not - it is music, and an earlier draft
     * of this sweep used it and then asserted the room was silent. */
    in.stats.noise_floor = 0.0008f;
    in.stats.smoothed_energy = 0.0009f;
    in.frame.energy = 0.0009f;
    in.frame.bpm = 0.0f;
    in.frame.confidence = 0.0f;

    /* 4 s of a quiet room: silence, no state change. */
    for (int i = 0; i < 50; ++i) {
        (void)nest_rhythm_phase_step(&in, NULL);
    }
    if (s_phase.audio != NEST_RHYTHM_AUDIO_SILENCE) {
        return false;
    }

    /* Music arrives. */
    in.stats.smoothed_energy = 0.012f;
    in.frame.energy = 0.012f;
    in.frame.bpm = 120.0f;
    in.frame.confidence = 0.7f;
    for (int i = 0; i < 100; ++i) {
        (void)nest_rhythm_phase_step(&in, NULL);
    }
    if (s_phase.audio == NEST_RHYTHM_AUDIO_SILENCE) {
        return false;
    }
    /* Music arriving from silence is itself a crescendo, so RESONANCE is a
     * legitimate first stop - it is where a room with a beat in it lands before
     * the AGC settles. */
    if (s_phase.state != NEST_RHYTHM_PHASE_FLOW &&
        s_phase.state != NEST_RHYTHM_PHASE_AWAKENING &&
        s_phase.state != NEST_RHYTHM_PHASE_RESONANCE) {
        return false;
    }

    /* Silence again: it must find its way home, not sit in FLOW. */
    in.stats.smoothed_energy = 0.0009f;
    in.frame.energy = 0.0009f;
    in.frame.bpm = 0.0f;
    in.frame.confidence = 0.0f;
    bool went_home = false;
    for (int i = 0; i < 2000 && !went_home; ++i) {
        (void)nest_rhythm_phase_step(&in, NULL);
        if (s_phase.state == NEST_RHYTHM_PHASE_RETURN_HOME ||
            s_phase.state == NEST_RHYTHM_PHASE_IDLE) {
            went_home = true;
        }
    }

    nest_rhythm_phase_reset();
    return went_home;
}
