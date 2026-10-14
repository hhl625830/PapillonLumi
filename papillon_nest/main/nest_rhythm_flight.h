#pragma once

/* L1 ALGORITHM: where the colour butterfly is (T29 §4, Flight Language V1.0).
 *
 * The colour butterfly is the music made visible. It is not a particle, a
 * light or a spectrum analyser: it has a home, a direction, an emotion and a
 * way back. Everything it does is computed here, in plain C, so the whole
 * parameter space can be swept on the host without LVGL and without a board -
 * trajectories are the one part of RHYTHM that has to be tuned by eye, and
 * tuning by eye against a 360x360 panel is how a number becomes a guess.
 *
 * Six states (T29 §4.3):
 *   HOME -> WAKE -> EXPLORE -> DANCE -> PEAK -> RETURN -> HOME
 *
 * Four trajectories (T29 §4.1). Selection is energy + bpm + confidence, never
 * a genre tag - the firmware has no genre recogniser - and it is gated by
 * hysteresis and a minimum dwell, because without both the trajectory changes
 * several times a second and the butterfly twitches.
 *
 * Two rules are hard rather than stylistic, and both are asserted in
 * scripts/test_nest_rhythm_flight.c:
 *   - the butterfly never leaves the safe circle (168 px to its far corner);
 *   - it never moves more than MAX_STEP_PX between two ticks, whatever the
 *     inputs say. "Do not fly fast" is a product sentence; this is its number.
 *
 * The emotion enum lives here rather than in the L2 arbiter because both the
 * arbiter and the two L1 executors need it and L1 is the lowest common layer.
 * nest_rhythm_phase.h (L2) includes this header for it - L2 -> L1 is a legal
 * downward dependency, the reverse would not be.
 *
 * Pure computation only: no LVGL, no ESP-IDF, C standard library only.
 */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Music emotion (T29 §7.2 Layer 2). Feeds trajectory choice only - it is not
 * rendered and it is not sent anywhere. */
typedef enum {
    NEST_RHYTHM_EMOTION_CALM = 0,
    NEST_RHYTHM_EMOTION_FLOW,
    NEST_RHYTHM_EMOTION_ACTIVE,
    NEST_RHYTHM_EMOTION_PEAK,
    NEST_RHYTHM_EMOTION_FADE,
} nest_rhythm_emotion_t;

typedef enum {
    NEST_RHYTHM_FLIGHT_HOME = 0,   /* at the home seat, breathing */
    NEST_RHYTHM_FLIGHT_WAKE,       /* wings open, first departure, 2-5 s */
    NEST_RHYTHM_FLIGHT_EXPLORE,    /* flying a trajectory */
    NEST_RHYTHM_FLIGHT_DANCE,      /* Rhythm Flight, not dancing */
    NEST_RHYTHM_FLIGHT_PEAK,       /* largest range */
    NEST_RHYTHM_FLIGHT_RETURN,     /* shrink, slow, come home */
} nest_rhythm_flight_state_t;

typedef enum {
    NEST_RHYTHM_FLIGHT_PATH_ORBIT = 0,  /* light music: circle the core */
    NEST_RHYTHM_FLIGHT_PATH_DRIFT,      /* no clear beat: air carries it */
    NEST_RHYTHM_FLIGHT_PATH_STAR_PATH,  /* spatial music: a hidden path */
    NEST_RHYTHM_FLIGHT_PATH_SPIRAL,     /* climax only: open out from the core */
} nest_rhythm_flight_path_t;

/* --- Geometry ----------------------------------------------------------- */

#define NEST_RHYTHM_FLIGHT_CENTER_X_PX 180
#define NEST_RHYTHM_FLIGHT_CENTER_Y_PX 180

/* The colour butterfly has its own envelope and must NOT reuse the white
 * butterflies' MIN_CENTRE_PX (95): it is allowed to sit next to the core and
 * it is allowed to cross the ring the whites occupy. What bounds it is the
 * far corner, and it is drawn smaller in flight than at home so that bound
 * has room: 112 px of radius plus the 72 px image's half diagonal (50.9 px)
 * is 162.9 px, inside the 168 px safe circle. */
#define NEST_RHYTHM_FLIGHT_IMAGE_SIZE_PX 72
#define NEST_RHYTHM_FLIGHT_MAX_RADIUS_PX 112
#define NEST_RHYTHM_FLIGHT_HOME_RADIUS_PX 0

/* Speed ceiling, in pixels per step. At the 80 ms world tick that is 125 px/s
 * across a 360 px panel - roughly a third of the screen per second, which is
 * the fastest thing on this page and still reads as flight rather than as a
 * cursor. */
#define NEST_RHYTHM_FLIGHT_MAX_STEP_PX 10

/* "No flickering" (T29 §4.3, PEAK) expressed as a number: opacity may not
 * change faster than this between two ticks. */
#define NEST_RHYTHM_FLIGHT_MAX_OPA_STEP 6

/* --- Timing (all UNVERIFIED, TODO(T29-06): real-room calibration) -------- */

#define NEST_RHYTHM_FLIGHT_WAKE_MIN_MS    2000u
#define NEST_RHYTHM_FLIGHT_WAKE_MAX_MS    5000u
#define NEST_RHYTHM_FLIGHT_EXPLORE_MS     10000u
#define NEST_RHYTHM_FLIGHT_PEAK_EXIT_MS   1500u
#define NEST_RHYTHM_FLIGHT_PATH_DWELL_MS  10000u  /* T29 §4.1: 8-15 s */
#define NEST_RHYTHM_FLIGHT_PATH_HYST_MS   2000u
#define NEST_RHYTHM_FLIGHT_SPIRAL_MS      6000u
#define NEST_RHYTHM_FLIGHT_SILENT_MS      8000u   /* no energy -> RETURN */

typedef struct {
    float    energy01;        /* 0..1, already AGC-normalised by L2 */
    bool     onset;
    float    bpm;             /* 0 = no tempo */
    float    confidence;      /* 0..1 */
    float    phase;           /* 0..1 within the beat */
    float    band_low01;      /* -1 = unavailable in V1 (T29 §12) */
    float    band_mid01;
    float    band_high01;
    uint16_t resonance_permille; /* 0..1000 from the L2 arbiter */
    nest_rhythm_emotion_t emotion;
    uint32_t dt_ms;
} nest_rhythm_flight_input_t;

typedef struct {
    int16_t x;
    int16_t y;
    int16_t angle_tenths;        /* LVGL units; changed on path change only */
    uint16_t zoom;               /* 256 = 1x */
    uint8_t  opa;
    uint16_t height_permille;    /* 0..1000; 2-D stand-in for "altitude" */
    int16_t  y_offset_px;        /* altitude as screen offset, +-12 px */
    nest_rhythm_flight_state_t state;
    nest_rhythm_flight_path_t  path;
    uint16_t resonance_permille;
} nest_rhythm_flight_pose_t;

/* Freeze / restore (T29 §7.5): leaving RHYTHM freezes the butterfly where it
 * is and coming back continues the same space. A snapshot is a plain struct
 * copy, so the assertion that matters - snapshot, move, restore, compare -
 * can be made field by field on the host. */
/* Sized to hold the module state; nest_rhythm_flight.c carries a static assert
 * so growing the internals without growing this fails at compile time rather
 * than silently truncating a snapshot - which would bring the butterfly back
 * somewhere it was never heading. */
typedef struct {
    uint32_t magic;
    uint32_t reserved_words[64];
} nest_rhythm_flight_snapshot_t;

void nest_rhythm_flight_reset(void);

/* One step. `dt_ms` is the elapsed time since the previous step; it is
 * accepted as-is (0 is legal) and folded internally, so a caller that hands
 * over a large value after a pause does not shift the phase.
 * Returns false only for a NULL argument. */
bool nest_rhythm_flight_step(const nest_rhythm_flight_input_t *in);

/* The pose resulting from the last step. False before the first step. */
bool nest_rhythm_flight_pose(nest_rhythm_flight_pose_t *out);

nest_rhythm_flight_state_t nest_rhythm_flight_state(void);
nest_rhythm_flight_path_t  nest_rhythm_flight_path(void);

void nest_rhythm_flight_snapshot(nest_rhythm_flight_snapshot_t *out);
bool nest_rhythm_flight_restore(const nest_rhythm_flight_snapshot_t *in);

const char *nest_rhythm_flight_state_name(nest_rhythm_flight_state_t state);
const char *nest_rhythm_flight_path_name(nest_rhythm_flight_path_t path);
const char *nest_rhythm_flight_emotion_name(nest_rhythm_emotion_t emotion);

/* A short sweep proving the envelope, the speed ceiling and the absence of
 * NaN. Called at boot alongside nest_rhythm_layout_selfcheck(). */
bool nest_rhythm_flight_selfcheck(void);

#ifdef __cplusplus
}
#endif
