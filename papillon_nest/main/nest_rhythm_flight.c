#include "nest_rhythm_flight.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* L1 ALGORITHM: the colour butterfly's flight (T29 §4, Flight Language V1.0).
 *
 * Everything here is deterministic. There is no rand(), no wall clock and no
 * hidden input: given the same sequence of inputs the butterfly traces the
 * same path, which is what makes the host test able to assert an envelope
 * instead of hoping for one. The "irregular" trajectory (DRIFT) is a sum of
 * sines with incommensurable periods - it never repeats within a session and
 * it needs no randomness to do it.
 *
 * One internal clock, folded. RHYTHM is the world that never sleeps (S1), so
 * time_ms has no upper bound and a float cannot resolve 2*pi*300000 rad well
 * enough to know where in a cycle it is. Every sine below therefore takes an
 * INTEGER remainder first - the same discipline nest_rhythm_layout.c documents,
 * and the same failure it protects against: a butterfly that is correct for
 * the first hour and quietly wrong by the evening.
 */

#define PI_F 3.14159265358979323846f

/* The clock folds at 24 h. Nothing below has a period longer than that, and
 * folding keeps the sine arguments small forever. */
#define CLOCK_FOLD_MS 86400000u

/* Trajectory periods, in ms. Deliberately not multiples of each other. */
#define PERIOD_ORBIT_MS       21000u
#define PERIOD_DRIFT_A_MS     37000u
#define PERIOD_DRIFT_B_MS     53000u
#define PERIOD_STAR_MS        43000u
#define PERIOD_WANDER_MS      29000u

/* --- Trajectory selection thresholds (UNVERIFIED, TODO(T29-06)) ----------
 * T29 §4.1: energy + bpm + confidence, with hysteresis and a minimum dwell.
 * These are the numbers T29 marks UNVERIFIED; they are here so the real-room
 * calibration pass is a table edit. */
#define CONF_HI 0.60f   /* enter ORBIT / STAR_PATH */
#define CONF_LO 0.40f   /* leave them again - the hysteresis gap */
#define E_MID   0.55f   /* below this ORBIT, above it STAR_PATH territory */
#define BPM_SLOW_LO 40.0f
#define BPM_SLOW_HI 90.0f

/* --- Energy gates ------------------------------------------------------- */
#define WAKE_ENERGY  0.12f
#define SILENT_ENERGY 0.05f

/* --- Zoom ---------------------------------------------------------------
 * The source artwork is 200 px. The flyer's size is EFFECT-DRIVEN (T29 §18,
 * restored 2026-10-16): louder music, larger wing. The floor is the seat size
 * (ZOOM_MIN 154 = 120 px, the same as CENTER_ZOOM in nest_world_rhythm.c) so the
 * flyer never shrinks below the empty-seat white, which is drawn at the flyer's
 * own size. The old 82..102 range drew the flyer BELOW the seat size (64-80 px),
 * which is what made it read as a smaller, different creature.
 *
 * Trade-off (T30 §2.1): a moving object invalidates two boxes per frame, so a
 * larger flyer is a heavier repaint. The flight box is pinned at 136 px (in
 * nest_world_rhythm.c) to cover this range; the cost is watched on-glass. */
#define ZOOM_BASE 154.0f
#define ZOOM_MIN  154.0f
#define ZOOM_MAX  163.0f

/* --- Altitude (T29 §18: brightness + Y offset, zoom belongs to energy) --- */
#define ALT_Y_OFFSET_PX 12

/* --- Home geometry ------------------------------------------------------
 * 4 px, not 0: the pose is integer pixels, so "at the centre" has to be a
 * tolerance rather than an equality. It is smaller than one wing beat of the
 * breathing animation, so it is invisible. */
#define HOME_EPS_PX 4

/* --- Radius floor -------------------------------------------------------
 * ...and why it is not 20.
 *
 * The colour butterfly and the empty-seat white carry the SAME artwork (see the
 * asset note in nest_world_rhythm.c), so at equal zoom they are the same size on
 * glass: ~72 px, i.e. +/-36 px from their own centre. A radius floor of 20 px
 * therefore puts the flyer's centre INSIDE the white's footprint - it circles
 * on top of the very thing it is supposed to have handed the seat to, and the
 * two read as one tangled object. That is the "一直在白蝶附近画圈" report of
 * 2026-10-21.
 *
 * The floor is the seat's radius plus a gap, so the flyer is always visibly
 * outside the core it left. Energy still opens it out towards the ceiling. */
#define NEST_RHYTHM_FLIGHT_MIN_RADIUS_PX 80

static struct {
    bool inited;

    nest_rhythm_flight_state_t state;
    nest_rhythm_flight_path_t  path;
    nest_rhythm_flight_pose_t  pose;

    uint32_t clock_ms;      /* folded */
    uint32_t state_ms;      /* dwell in the current state */
    uint32_t path_ms;       /* dwell in the current trajectory */
    uint32_t pending_ms;    /* how long a different trajectory has been wanted */
    nest_rhythm_flight_path_t pending_path;
    uint32_t wake_ms;       /* planned length of this WAKE */
    uint32_t silent_ms;     /* consecutive time below SILENT_ENERGY */
    uint32_t peak_exit_ms;  /* time the emotion has stayed off PEAK */

    /* Polar state. The pose is derived from these, so freezing and restoring
     * them freezes the butterfly exactly where it is. */
    float theta_deg;
    float radius_px;

    uint32_t spiral_ms;     /* progress through the one-shot spiral */
    int16_t  last_angle_tenths;
    uint16_t last_zoom;
    uint8_t  last_opa;
    uint16_t last_height;
} s_flight;

/* A snapshot is a byte copy of this struct, so the reserved area in the public
 * type has to be big enough. Without the assert, growing the internals would
 * still compile and would restore a truncated butterfly. */
_Static_assert(sizeof(s_flight) <= sizeof(nest_rhythm_flight_snapshot_t) -
                                       sizeof(uint32_t),
               "nest_rhythm_flight_snapshot_t is too small for the module state");

/* --- helpers ------------------------------------------------------------ */

/* Sine of a folded clock: integer remainder first, then the fraction. */
static float cycle_sine(uint32_t clock_ms, uint32_t period_ms, float phase)
{
    const uint32_t remainder = clock_ms % period_ms;
    const float cycles = (float)remainder / (float)period_ms;
    return sinf(2.0f * PI_F * cycles + phase);
}

static float clamp01(float v)
{
    if (!(v == v)) {          /* NaN */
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

static void clamp_point_to_envelope(float *x, float *y)
{
    /* The far corner of a square image is what has to stay inside the safe
     * circle, not its centre: a 72 px butterfly at r = 112 reaches 162.9 px.
     * Scaling the whole radius by the ratio is the cheapest correction that
     * cannot introduce a discontinuity - it only ever shortens. */
    const float half_diagonal =
        sqrtf(2.0f) * ((float)NEST_RHYTHM_FLIGHT_IMAGE_SIZE_PX / 2.0f);
    const float dx = *x - (float)NEST_RHYTHM_FLIGHT_CENTER_X_PX;
    const float dy = *y - (float)NEST_RHYTHM_FLIGHT_CENTER_Y_PX;
    const float r = sqrtf(dx * dx + dy * dy);
    const float limit = 168.0f - half_diagonal;
    if (r > limit && r > 0.0001f) {
        const float k = limit / r;
        *x = (float)NEST_RHYTHM_FLIGHT_CENTER_X_PX + dx * k;
        *y = (float)NEST_RHYTHM_FLIGHT_CENTER_Y_PX + dy * k;
    }
}

/* Move the pose toward a target with the speed ceiling applied. This is the
 * ONLY place the butterfly's position changes, which is what makes the
 * "never moves more than MAX_STEP_PX per tick" promise provable: no trajectory
 * can teleport it, because no trajectory writes the position directly. */
static void move_toward(float target_x, float target_y)
{
    float dx = target_x - (float)s_flight.pose.x;
    float dy = target_y - (float)s_flight.pose.y;
    const float distance = sqrtf(dx * dx + dy * dy);
    if (distance > (float)NEST_RHYTHM_FLIGHT_MAX_STEP_PX) {
        const float k = (float)NEST_RHYTHM_FLIGHT_MAX_STEP_PX / distance;
        dx *= k;
        dy *= k;
    }
    float nx = (float)s_flight.pose.x + dx;
    float ny = (float)s_flight.pose.y + dy;
    clamp_point_to_envelope(&nx, &ny);
    s_flight.pose.x = (int16_t)lroundf(nx);
    s_flight.pose.y = (int16_t)lroundf(ny);
}

static void set_state(nest_rhythm_flight_state_t next)
{
    if (s_flight.state == next) {
        return;
    }
    s_flight.state = next;
    s_flight.state_ms = 0u;
    /* The resting angle is re-chosen on every state change and on every
     * trajectory change, and never per frame: rotating an image is a resample,
     * and resampling a 72 px ARGB image every 80 ms is the single most
     * expensive thing this page could do (T30 §2.1 mitigation 1). */
    s_flight.last_angle_tenths =
        (int16_t)(s_flight.theta_deg * 10.0f) % 3600;
}

static void set_path(nest_rhythm_flight_path_t next)
{
    if (s_flight.path == next) {
        return;
    }
    s_flight.path = next;
    s_flight.path_ms = 0u;
    s_flight.pending_ms = 0u;
    s_flight.spiral_ms = 0u;
    s_flight.last_angle_tenths =
        (int16_t)(s_flight.theta_deg * 10.0f) % 3600;
}

/* Which trajectory the inputs ask for. Called every tick; the caller decides
 * whether the answer is allowed to take effect yet. */
static nest_rhythm_flight_path_t desired_path(float energy01, float bpm,
                                              float confidence, bool locked,
                                              nest_rhythm_emotion_t emotion)
{
    if (emotion == NEST_RHYTHM_EMOTION_PEAK) {
        return NEST_RHYTHM_FLIGHT_PATH_SPIRAL;
    }
    if (locked && confidence >= CONF_HI) {
        if (bpm >= BPM_SLOW_LO && bpm <= BPM_SLOW_HI && energy01 >= E_MID) {
            return NEST_RHYTHM_FLIGHT_PATH_STAR_PATH;
        }
        if (energy01 < E_MID) {
            return NEST_RHYTHM_FLIGHT_PATH_ORBIT;
        }
        return NEST_RHYTHM_FLIGHT_PATH_STAR_PATH;
    }
    if (locked && confidence >= CONF_LO) {
        /* Between the two thresholds: keep whatever it was doing. Callers pass
         * hysteresis by only switching when the change has persisted. */
        return s_flight.path;
    }
    return NEST_RHYTHM_FLIGHT_PATH_DRIFT;
}

/* --- The one handle for "how fast is this butterfly?" -------------------
 *
 * The whole flight is a real butterfly SLOWED DOWN by this factor, and it is
 * the only number to touch when the motion reads too fast or too slow.
 *
 * Why a slowdown is necessary at all (T46 §11.2): a real butterfly cruises at
 * ~1.5 m/s with a 60 mm wingspan, i.e. ~25 wingspans per second. On this panel
 * one wingspan is 73 px, so the honest translation is ~1825 px/s - across a
 * 360 px panel, and 15x the speed ceiling the pose can be moved at.
 *
 * The base turn rate: at 1.5 m/s on a 0.5 m curvature radius a butterfly turns
 * at 172 deg/s; divided by the same factor that is ~14 deg/s. Every trajectory
 * below is a multiple of that base, so changing FLIGHT_TIME_SCALE rescales the
 * entire flight coherently instead of leaving three independent magic numbers
 * to drift apart.
 *
 * UNVERIFIED (T29-06): the 0.5 m curvature radius is a plausible cruising
 * value, not a measurement of this product's butterfly. */
#define FLIGHT_TIME_SCALE 12
#define REAL_TURN_DPS 172.0f
#define TURN_DPS (REAL_TURN_DPS / (float)FLIGHT_TIME_SCALE)

/* Advance an angle by a RATE, not by a per-step constant.
 *
 * This is the bug behind "一直在白蝶附近画圈" (2026-10-21). The trajectories
 * were written with a per-frame angular step and then had the step either
 * zeroed or left as-is:
 *   - ORBIT's whole rate term was multiplied by 0.0f, so the butterfly never
 *     orbited at all - it just swayed +/-14 deg and breathed +/-8 px in place;
 *   - SPIRAL added (18 + 12*resonance) degrees *per tick*, which at the 80 ms
 *     world tick is ~330 deg/s - roughly a revolution per second.
 *
 * Meanwhile move_toward() caps the pose at MAX_STEP_PX per tick (125 px/s), and
 * one lap at the outer radius is ~590 px, i.e. ~4.7 s of travel at best. Chasing a
 * target that goes round 5-13 times faster than it can move simply drags the
 * butterfly into a tight spiral around the core - which is exactly what "打转"
 * looks like on the glass.
 *
 * Expressed as deg/s the numbers are what they were always meant to be: a lap
 * takes ~15-30 s, and the tangential speed at the outer radius (~13-43 px/s)
 * stays well inside the speed ceiling. */
static float advance_theta(float theta_deg, float deg_per_second, uint32_t dt_ms)
{
    return theta_deg + deg_per_second * ((float)dt_ms / 1000.0f);
}

/* Target polar coordinates for the current trajectory. */
static void trajectory_target(float energy01, float bpm,
                              uint16_t resonance_permille, uint32_t dt_ms,
                              float *out_theta_deg, float *out_radius_px)
{
    const float resonance = (float)resonance_permille / 1000.0f;
    /* Radius ceiling: PEAK owns the whole annulus, everything else stays
     * inside the white butterflies' ring so the two roles stay readable. */
    const float ceiling = (s_flight.state == NEST_RHYTHM_FLIGHT_PEAK)
                              ? (float)NEST_RHYTHM_FLIGHT_MAX_RADIUS_PX
                              : 96.0f;
    const float floor_px = (float)NEST_RHYTHM_FLIGHT_MIN_RADIUS_PX;
    const float base = floor_px + energy01 * (ceiling - floor_px);

    switch (s_flight.path) {
    case NEST_RHYTHM_FLIGHT_PATH_ORBIT:
        /* Calm: a wide, slow circle whose radius breathes. */
        *out_theta_deg =
            advance_theta(s_flight.theta_deg,
                          TURN_DPS * (0.55f + 0.95f * clamp01(bpm / 150.0f)),
                          dt_ms) +
            cycle_sine(s_flight.clock_ms, PERIOD_ORBIT_MS, 0.0f) * 14.0f;
        *out_radius_px = base +
                         cycle_sine(s_flight.clock_ms, PERIOD_WANDER_MS, 1.1f) *
                             8.0f;
        break;

    case NEST_RHYTHM_FLIGHT_PATH_DRIFT:
        /* No tempo: two slow sines with periods that share no divisor, so the
         * path never repeats and never looks like it is being steered. */
        *out_theta_deg = s_flight.theta_deg +
                         cycle_sine(s_flight.clock_ms, PERIOD_DRIFT_A_MS, 0.0f) *
                             26.0f +
                         cycle_sine(s_flight.clock_ms, PERIOD_DRIFT_B_MS, 2.3f) *
                             11.0f;
        *out_radius_px = base +
                         cycle_sine(s_flight.clock_ms, PERIOD_DRIFT_B_MS, 0.7f) *
                             14.0f;
        break;

    case NEST_RHYTHM_FLIGHT_PATH_STAR_PATH:
        /* Spatial music: a five-lobe rose. The lobes are the "hidden path" -
         * the butterfly crosses the same five points again and again without
         * ever tracing a circle, which is the COSMOS echo the product asks
         * for. */
        /* A rose needs theta to keep going round: r = base + 18*cos(5*theta)
         * only traces five lobes if theta accumulates. The old code
         * oscillated theta about a fixed base, which is why it wobbled. */
        *out_theta_deg = advance_theta(
            s_flight.theta_deg,
            TURN_DPS * (0.70f + 1.10f * clamp01(bpm / 150.0f)), dt_ms);
        *out_radius_px = base + 18.0f * cosf(5.0f * (*out_theta_deg) *
                                                  PI_F / 180.0f);
        break;

    case NEST_RHYTHM_FLIGHT_PATH_SPIRAL:
    default:
        /* Climax: open out from near the core once, then hold the widest
         * circle. One-shot, not looping - a looping spiral is a screensaver. */
        if (s_flight.spiral_ms < NEST_RHYTHM_FLIGHT_SPIRAL_MS) {
            const float t = (float)s_flight.spiral_ms /
                            (float)NEST_RHYTHM_FLIGHT_SPIRAL_MS;
            *out_radius_px = floor_px + t * ((float)NEST_RHYTHM_FLIGHT_MAX_RADIUS_PX -
                                              floor_px);
        } else {
            *out_radius_px = (float)NEST_RHYTHM_FLIGHT_MAX_RADIUS_PX -
                             8.0f * cycle_sine(s_flight.clock_ms,
                                               PERIOD_WANDER_MS, 0.4f);
        }
        *out_theta_deg =
            advance_theta(s_flight.theta_deg,
                          TURN_DPS * (1.25f + 0.85f * resonance), dt_ms);
        break;
    }

    if (*out_radius_px < 0.0f) {
        *out_radius_px = 0.0f;
    }
    if (*out_radius_px > (float)NEST_RHYTHM_FLIGHT_MAX_RADIUS_PX) {
        *out_radius_px = (float)NEST_RHYTHM_FLIGHT_MAX_RADIUS_PX;
    }
}

/* --- public API --------------------------------------------------------- */

void nest_rhythm_flight_reset(void)
{
    memset(&s_flight, 0, sizeof(s_flight));
    s_flight.inited = true;
    s_flight.state = NEST_RHYTHM_FLIGHT_HOME;
    s_flight.path = NEST_RHYTHM_FLIGHT_PATH_ORBIT;
    s_flight.theta_deg = -90.0f;
    s_flight.radius_px = 0.0f;
    s_flight.pose.x = NEST_RHYTHM_FLIGHT_CENTER_X_PX;
    s_flight.pose.y = NEST_RHYTHM_FLIGHT_CENTER_Y_PX;
    s_flight.pose.zoom = (uint16_t)ZOOM_BASE;
    s_flight.pose.opa = 255u;
    s_flight.pose.height_permille = 500u;
    s_flight.pose.state = NEST_RHYTHM_FLIGHT_HOME;
    s_flight.pose.path = NEST_RHYTHM_FLIGHT_PATH_ORBIT;
    s_flight.last_zoom = s_flight.pose.zoom;
    s_flight.last_opa = s_flight.pose.opa;
    s_flight.last_height = s_flight.pose.height_permille;
}

bool nest_rhythm_flight_step(const nest_rhythm_flight_input_t *in)
{
    if (in == NULL) {
        return false;
    }
    if (!s_flight.inited) {
        nest_rhythm_flight_reset();
    }

    /* --- sanitise: a NaN from upstream would otherwise propagate into the
     * pose and then into LVGL coordinates, and it would look like a rendering
     * bug rather than an arithmetic one. */
    const float energy01 = clamp01(in->energy01);
    const float confidence = clamp01(in->confidence);
    const float bpm = (in->bpm > 0.0f && in->bpm == in->bpm) ? in->bpm : 0.0f;
    const bool locked = (bpm > 0.0f);
    const uint32_t dt_ms = in->dt_ms;

    s_flight.clock_ms = (s_flight.clock_ms + dt_ms) % CLOCK_FOLD_MS;
    s_flight.state_ms += dt_ms;
    s_flight.path_ms += dt_ms;

    if (energy01 < SILENT_ENERGY) {
        s_flight.silent_ms += dt_ms;
    } else {
        s_flight.silent_ms = 0u;
    }

    /* --- state machine ------------------------------------------------- */
    switch (s_flight.state) {
    case NEST_RHYTHM_FLIGHT_HOME:
        /* FADE is excluded on purpose, and the reason is the AGC rather than
         * taste. After the music stops the audio chain sits in FADE for the
         * whole T_QUIET window (30 s), while the AGC-normalised energy01 of an
         * empty room never drops below WAKE_ENERGY (it hovers around 0.24 --
         * see the E_AWAKE note in nest_rhythm_phase.c). Waking on FADE there
         * meant HOME -> WAKE -> EXPLORE -> RETURN looping for half a minute:
         * the colour butterfly never settled back onto the seat and the core
         * white kept flashing in to hold it. FADE is "the music is leaving",
         * and leaving is what RETURN already handles. */
        if (in->emotion != NEST_RHYTHM_EMOTION_CALM &&
            in->emotion != NEST_RHYTHM_EMOTION_FADE &&
            energy01 >= WAKE_ENERGY) {
            /* WAKE is 2-5 s: loud music wakes it faster, which is the "it
             * heard something" beat the product asks for. */
            s_flight.wake_ms = NEST_RHYTHM_FLIGHT_WAKE_MIN_MS +
                               (uint32_t)((NEST_RHYTHM_FLIGHT_WAKE_MAX_MS -
                                           NEST_RHYTHM_FLIGHT_WAKE_MIN_MS) *
                                          energy01);
            set_state(NEST_RHYTHM_FLIGHT_WAKE);
        }
        break;

    case NEST_RHYTHM_FLIGHT_WAKE:
        if (s_flight.state_ms >= s_flight.wake_ms) {
            set_state(NEST_RHYTHM_FLIGHT_EXPLORE);
            set_path(desired_path(energy01, bpm, confidence, locked,
                                  in->emotion));
        } else if (in->emotion == NEST_RHYTHM_EMOTION_CALM ||
                   s_flight.silent_ms >= NEST_RHYTHM_FLIGHT_SILENT_MS) {
            set_state(NEST_RHYTHM_FLIGHT_RETURN);
        }
        break;

    case NEST_RHYTHM_FLIGHT_EXPLORE:
        if (in->emotion == NEST_RHYTHM_EMOTION_FADE ||
            s_flight.silent_ms >= NEST_RHYTHM_FLIGHT_SILENT_MS) {
            set_state(NEST_RHYTHM_FLIGHT_RETURN);
        } else if ((in->emotion == NEST_RHYTHM_EMOTION_ACTIVE ||
                    in->emotion == NEST_RHYTHM_EMOTION_PEAK) &&
                   s_flight.state_ms >= NEST_RHYTHM_FLIGHT_EXPLORE_MS) {
            set_state(NEST_RHYTHM_FLIGHT_DANCE);
        }
        break;

    case NEST_RHYTHM_FLIGHT_DANCE:
        if (in->emotion == NEST_RHYTHM_EMOTION_FADE ||
            s_flight.silent_ms >= NEST_RHYTHM_FLIGHT_SILENT_MS) {
            set_state(NEST_RHYTHM_FLIGHT_RETURN);
        } else if (in->emotion == NEST_RHYTHM_EMOTION_PEAK &&
                   in->resonance_permille >= 700u) {
            set_state(NEST_RHYTHM_FLIGHT_PEAK);
            set_path(NEST_RHYTHM_FLIGHT_PATH_SPIRAL);
        }
        break;

    case NEST_RHYTHM_FLIGHT_PEAK:
        if (in->emotion == NEST_RHYTHM_EMOTION_FADE ||
            s_flight.silent_ms >= NEST_RHYTHM_FLIGHT_SILENT_MS) {
            set_state(NEST_RHYTHM_FLIGHT_RETURN);
        } else if (in->emotion != NEST_RHYTHM_EMOTION_PEAK) {
            s_flight.peak_exit_ms += dt_ms;
            /* Leave the climax slowly rather than snapping out of it: a
             * butterfly that drops from the widest circle to a small one in
             * one frame reads as a glitch. */
            if (s_flight.peak_exit_ms >= NEST_RHYTHM_FLIGHT_PEAK_EXIT_MS) {
                s_flight.peak_exit_ms = 0u;
                set_state(NEST_RHYTHM_FLIGHT_DANCE);
            }
        } else {
            s_flight.peak_exit_ms = 0u;
        }
        break;

    case NEST_RHYTHM_FLIGHT_RETURN:
    default:
        if (in->emotion != NEST_RHYTHM_EMOTION_CALM &&
            in->emotion != NEST_RHYTHM_EMOTION_FADE &&
            energy01 >= WAKE_ENERGY && s_flight.silent_ms == 0u) {
            /* Music came back mid-return: continue from here rather than
             * restarting the whole arc. */
            set_state(NEST_RHYTHM_FLIGHT_EXPLORE);
        }
        break;
    }

    /* --- trajectory selection (hysteresis + minimum dwell) -------------- */
    if (s_flight.state == NEST_RHYTHM_FLIGHT_EXPLORE ||
        s_flight.state == NEST_RHYTHM_FLIGHT_DANCE) {
        const nest_rhythm_flight_path_t wanted =
            desired_path(energy01, bpm, confidence, locked, in->emotion);
        if (wanted != s_flight.path) {
            if (s_flight.pending_path != wanted) {
                s_flight.pending_path = wanted;
                s_flight.pending_ms = 0u;
            } else {
                s_flight.pending_ms += dt_ms;
            }
            /* Two gates, because either alone misbehaves: dwell alone lets a
             * genuine change wait 10 s, and hysteresis alone lets a noisy
             * confidence flick the trajectory every few seconds. */
            if (s_flight.path_ms >= NEST_RHYTHM_FLIGHT_PATH_DWELL_MS &&
                s_flight.pending_ms >= NEST_RHYTHM_FLIGHT_PATH_HYST_MS) {
                set_path(wanted);
            }
        } else {
            s_flight.pending_ms = 0u;
        }
    }

    if (s_flight.state == NEST_RHYTHM_FLIGHT_PEAK) {
        s_flight.spiral_ms += dt_ms;
    }

    /* --- geometry ------------------------------------------------------- */
    float target_theta = s_flight.theta_deg;
    float target_radius = s_flight.radius_px;

    if (s_flight.state == NEST_RHYTHM_FLIGHT_HOME) {
        /* At home it breathes on the seat instead of orbiting: radius stays at
         * zero and the pose's zoom does the breathing (L3 applies it). */
        target_radius = 0.0f;
    } else if (s_flight.state == NEST_RHYTHM_FLIGHT_RETURN) {
        /* Trajectory shrinks, THEN speed drops, THEN it settles - in that
         * order, which is the product's Stage 06 sentence.
         *
         * The shrink is partly absolute on purpose. A purely proportional
         * shrink (r * 0.94) stalls near the centre: the pose is stored as
         * lroundf'd integer pixels, so once the step to the next radius is
         * under half a pixel the butterfly rounds back onto the pixel it was
         * already on and RETURN never completes. 1.5 px/tick floor keeps it
         * moving through the last few pixels. */
        const float proportional = s_flight.radius_px * 0.06f;
        const float shrink = (proportional > 1.5f) ? proportional : 1.5f;
        target_radius = s_flight.radius_px - shrink;
        if (target_radius < 0.0f) {
            target_radius = 0.0f;
        }
    } else {
        trajectory_target(energy01, bpm, in->resonance_permille, dt_ms,
                          &target_theta, &target_radius);
    }

    /* Keep the angle bounded: it is an unbounded accumulator otherwise, and a
     * float theta in the thousands of degrees loses the resolution that makes
     * small movements smooth. */
    while (target_theta >= 360.0f) {
        target_theta -= 360.0f;
    }
    while (target_theta < 0.0f) {
        target_theta += 360.0f;
    }
    s_flight.theta_deg = target_theta;

    const float radians = target_theta * PI_F / 180.0f;
    const float target_x = (float)NEST_RHYTHM_FLIGHT_CENTER_X_PX +
                           cosf(radians) * target_radius;
    const float target_y = (float)NEST_RHYTHM_FLIGHT_CENTER_Y_PX +
                           sinf(radians) * target_radius;
    move_toward(target_x, target_y);

    /* Recover the radius the ceiling actually allowed, so RETURN and the
     * trajectory targets shrink from where the butterfly really is rather
     * than from where it was asked to be. */
    const float dx = (float)s_flight.pose.x -
                     (float)NEST_RHYTHM_FLIGHT_CENTER_X_PX;
    const float dy = (float)s_flight.pose.y -
                     (float)NEST_RHYTHM_FLIGHT_CENTER_Y_PX;
    s_flight.radius_px = sqrtf(dx * dx + dy * dy);

    if (s_flight.state == NEST_RHYTHM_FLIGHT_RETURN &&
        s_flight.radius_px <= (float)HOME_EPS_PX) {
        set_state(NEST_RHYTHM_FLIGHT_HOME);
    }

    /* --- pose: zoom, opacity, altitude ---------------------------------- */
    float zoom = ZOOM_MIN + (ZOOM_MAX - ZOOM_MIN) * energy01;
    if (s_flight.state == NEST_RHYTHM_FLIGHT_HOME ||
        s_flight.state == NEST_RHYTHM_FLIGHT_RETURN) {
        /* At home and on the way back the butterfly is the large, calm one:
         * the small size is a flight-cost mitigation for the moving object,
         * and a stationary object can afford to be drawn properly. */
        zoom = ZOOM_BASE * (1.0f + 0.06f * energy01);
    }
    /* Wing response: the beat modulates the wings, it does not move the
     * butterfly. A per-onset jump is what turns a butterfly into a VU meter. */
    zoom *= 1.0f + 0.03f * sinf(2.0f * PI_F * clamp01(in->phase));

    uint16_t next_zoom = (uint16_t)lroundf(zoom);
    if (next_zoom < 40u) {
        next_zoom = 40u;
    }
    s_flight.pose.zoom = next_zoom;

    /* Opacity: the butterfly is never absent (Stage 06: "the butterfly does
     * not disappear"), so this stays at full cover. It is still rate-limited
     * on the way to the value, so a future fade-in cannot produce the
     * flicker T29 §4.3 forbids. */
    int32_t opa_delta = 255 - (int32_t)s_flight.pose.opa;
    if (opa_delta > (int32_t)NEST_RHYTHM_FLIGHT_MAX_OPA_STEP) {
        opa_delta = (int32_t)NEST_RHYTHM_FLIGHT_MAX_OPA_STEP;
    } else if (opa_delta < -(int32_t)NEST_RHYTHM_FLIGHT_MAX_OPA_STEP) {
        opa_delta = -(int32_t)NEST_RHYTHM_FLIGHT_MAX_OPA_STEP;
    }
    s_flight.pose.opa =
        (uint8_t)((int32_t)s_flight.pose.opa + opa_delta);

    /* Altitude. Bass-heavy music flies low and heavy, airy music flies high:
     * the balance is simply "how much more of the frame is in the top band
     * than the bottom one", which is the whole of what T29 §10 asks of
     * frequency here - a coarse heavy/light character, not a spectrum display.
     *
     * The energy fallback is not dead code. The bands are only available once
     * a hop has been analysed AND the sample rate puts the 2 kHz crossover
     * below Nyquist, so a freshly opened microphone still flies by energy for
     * the first hop, and a caller with no spectrum at all (every host test,
     * and any future consumer outside RHYTHM) gets the old behaviour. */
    uint16_t height = 500u;
    if (in->band_low01 >= 0.0f && in->band_high01 >= 0.0f) {
        const float balance = clamp01(in->band_high01) - clamp01(in->band_low01);
        height = (uint16_t)lroundf(500.0f + 400.0f * balance);
    } else {
        height = (uint16_t)lroundf(300.0f + 400.0f * energy01);
    }
    if (height > 1000u) {
        height = 1000u;
    }
    s_flight.pose.height_permille = height;
    s_flight.pose.y_offset_px =
        (int16_t)lroundf(((float)height - 500.0f) / 500.0f *
                         (float)ALT_Y_OFFSET_PX);

    s_flight.pose.angle_tenths = s_flight.last_angle_tenths;
    s_flight.pose.state = s_flight.state;
    s_flight.pose.path = s_flight.path;
    s_flight.pose.resonance_permille = in->resonance_permille;

    return true;
}

bool nest_rhythm_flight_pose(nest_rhythm_flight_pose_t *out)
{
    if (out == NULL || !s_flight.inited) {
        return false;
    }
    *out = s_flight.pose;
    return true;
}

nest_rhythm_flight_state_t nest_rhythm_flight_state(void)
{
    return s_flight.state;
}

nest_rhythm_flight_path_t nest_rhythm_flight_path(void)
{
    return s_flight.path;
}

void nest_rhythm_flight_snapshot(nest_rhythm_flight_snapshot_t *out)
{
    if (out == NULL) {
        return;
    }
    out->magic = 0x464C5947u; /* 'FLYG' */
    /* The internal struct is smaller than the reserved area by construction;
     * the static assert in the test is what keeps that true. */
    memcpy(out->reserved_words, &s_flight, sizeof(s_flight));
}

bool nest_rhythm_flight_restore(const nest_rhythm_flight_snapshot_t *in)
{
    if (in == NULL || in->magic != 0x464C5947u) {
        return false;
    }
    memcpy(&s_flight, in->reserved_words, sizeof(s_flight));
    s_flight.inited = true;
    return true;
}

const char *nest_rhythm_flight_state_name(nest_rhythm_flight_state_t state)
{
    switch (state) {
    case NEST_RHYTHM_FLIGHT_HOME:    return "HOME";
    case NEST_RHYTHM_FLIGHT_WAKE:    return "WAKE";
    case NEST_RHYTHM_FLIGHT_EXPLORE: return "EXPLORE";
    case NEST_RHYTHM_FLIGHT_DANCE:   return "DANCE";
    case NEST_RHYTHM_FLIGHT_PEAK:    return "PEAK";
    case NEST_RHYTHM_FLIGHT_RETURN:  return "RETURN";
    default:                         return "UNKNOWN";
    }
}

const char *nest_rhythm_flight_path_name(nest_rhythm_flight_path_t path)
{
    switch (path) {
    case NEST_RHYTHM_FLIGHT_PATH_ORBIT:     return "ORBIT";
    case NEST_RHYTHM_FLIGHT_PATH_DRIFT:     return "DRIFT";
    case NEST_RHYTHM_FLIGHT_PATH_STAR_PATH: return "STAR_PATH";
    case NEST_RHYTHM_FLIGHT_PATH_SPIRAL:    return "SPIRAL";
    default:                                return "UNKNOWN";
    }
}

const char *nest_rhythm_flight_emotion_name(nest_rhythm_emotion_t emotion)
{
    switch (emotion) {
    case NEST_RHYTHM_EMOTION_CALM:   return "CALM";
    case NEST_RHYTHM_EMOTION_FLOW:   return "FLOW";
    case NEST_RHYTHM_EMOTION_ACTIVE: return "ACTIVE";
    case NEST_RHYTHM_EMOTION_PEAK:   return "PEAK";
    case NEST_RHYTHM_EMOTION_FADE:   return "FADE";
    default:                         return "UNKNOWN";
    }
}

/* The boot sweep. Short: it covers the envelope and the speed ceiling, which
 * are the two promises that can be broken by a constant someone edits later.
 * The host test sweeps the parameter space properly. */
#define SELFCHECK_STEPS 900u

bool nest_rhythm_flight_selfcheck(void)
{
    nest_rhythm_flight_snapshot_t keep;
    nest_rhythm_flight_snapshot(&keep);

    nest_rhythm_flight_reset();
    nest_rhythm_flight_input_t in;
    memset(&in, 0, sizeof(in));
    in.dt_ms = 80u;
    in.energy01 = 0.7f;
    in.bpm = 110.0f;
    in.confidence = 0.8f;
    in.band_low01 = -1.0f;
    in.band_mid01 = -1.0f;
    in.band_high01 = -1.0f;
    in.resonance_permille = 800u;
    in.emotion = NEST_RHYTHM_EMOTION_PEAK;

    int16_t previous_x = 0;
    int16_t previous_y = 0;
    bool ok = true;
    for (uint32_t i = 0; i < SELFCHECK_STEPS && ok; ++i) {
        if (!nest_rhythm_flight_step(&in)) {
            ok = false;
            break;
        }
        nest_rhythm_flight_pose_t pose;
        if (!nest_rhythm_flight_pose(&pose)) {
            ok = false;
            break;
        }
        const float dx = (float)pose.x - (float)NEST_RHYTHM_FLIGHT_CENTER_X_PX;
        const float dy = (float)pose.y - (float)NEST_RHYTHM_FLIGHT_CENTER_Y_PX;
        const float half_diagonal =
            sqrtf(2.0f) * ((float)NEST_RHYTHM_FLIGHT_IMAGE_SIZE_PX / 2.0f);
        if (sqrtf(dx * dx + dy * dy) + half_diagonal > 168.0f) {
            ok = false;
            break;
        }
        if (i > 0u) {
            /* Euclidean, and +1 for the lroundf on both endpoints: the module
             * guarantees 10 px of travel, and a Manhattan measurement would
             * report up to 14 px for the same diagonal move. */
            const float ex = (float)pose.x - (float)previous_x;
            const float ey = (float)pose.y - (float)previous_y;
            if (sqrtf(ex * ex + ey * ey) >
                (float)NEST_RHYTHM_FLIGHT_MAX_STEP_PX + 1.0f) {
                ok = false;
                break;
            }
        }
        previous_x = pose.x;
        previous_y = pose.y;
    }

    (void)nest_rhythm_flight_restore(&keep);
    return ok;
}
