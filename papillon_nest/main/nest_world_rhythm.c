#include "nest_world_rhythm.h"

/* L3 UI / WORLD - RHYTHM (manual §8, product V3.1 per T29).
 *
 * This file draws. It does not decide. Everything that used to be judged here -
 * is there music, is this the climax, how loud is this room - moved to
 * nest_rhythm_phase (L2), and everything that computes where a butterfly is
 * moved to nest_rhythm_flight and nest_rhythm_orbit (L1). What is left is the
 * mapping from their outputs to LVGL styles, and that is the only thing this
 * file should ever grow.
 *
 * Timing: a private 80 ms lv_timer, paused while the world is off screen.
 * Faster than NATURE's 100 ms because a beat is a shorter event than a season,
 * and slower than the 10 ms display refresh because nothing here changes
 * faster than a frame of breathing.
 */

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "nest_audio_source.h"
#include "nest_beat.h"
#include "nest_device_store.h"
#include "nest_effect.h"
#include "nest_player.h"
#include "nest_rhythm_layout.h"
#include "nest_rtc.h"
#include "nest_season.h"
#include "nest_time.h"

#define TAG "nest_rhythm"

#define PI_F 3.14159265358979323846f

/* ------------------------------------------------------------------
 * The composition (T29 §2.1)
 *
 * The centre is ONE SEAT with TWO OCCUPANTS:
 *   no music  -> the colour butterfly sits there (the room, the thing that is
 *                listening);
 *   music     -> the colour butterfly flies out and the CORE WHITE holds the
 *                seat until it comes back.
 *
 * The core white is therefore not a permanent resident and not a second
 * mascot: it is what is left in the seat when the listener leaves to go and
 * look at the music.
 *
 * What this deliberately does NOT do, because the manual rules it out:
 *   - no numbers. §5.4: "01-09 is a system identity, not default UI
 *     information". The numbers exist in the protocol, not on the glass.
 *   - no state caption. §8.6 freezes the technical states as states and says
 *     their visual form is verified later. The one exception is the
 *     microphone-failure line, which §8.6 explicitly asks to be shown - it is
 *     an error message, not the state machine's vocabulary.
 * ------------------------------------------------------------------ */

/* Source pixel sizes of the two assets the seat swaps between. The CANVASES
 * differ (colour 200 px, white 128 px) but the ARTWORK does not: measured from
 * the alpha channels (2026-10-21), both carry the same 121x117 butterfly, the
 * colour one floating in transparent margin (60 % of its canvas) and the white
 * one filling 95 % of its canvas. Equal on-glass size therefore means EQUAL
 * zoom - the old white_zoom = colour_zoom * 200/128 scaled the canvases to the
 * same box and so drew the white butterfly 1.56x larger than the colour one,
 * which is exactly the "占位比彩蝶大" report of 2026-10-21. */

/* The colour butterfly at home: 200 px of canvas shown at 154 zoom (the
 * butterfly artwork inside it measures ~73 px on glass). */
#define CENTER_ZOOM 154
#define CENTER_SIZE_PX 120

/* Box sizes, pinned to the largest size each object is ever drawn at so that
 * render() never resizes a moving object - a per-frame layout pass is exactly
 * what cost T30 its frame budget. The colour butterfly's flight size is
 * energy-driven (T29 §18) up to ZOOM_MAX 163 plus a 5 % tap shimmer, i.e. a
 * ~134 px canvas; the empty-seat white's largest canvas is ~86 px (128 px
 * asset at the same zoom), so 136 px covers every case. */
#define FLY_SIZE_PX 136
#define CORE_SIZE_PX 136

/* The core white's resting zoom. Same zoom as the colour butterfly, per the
 * asset note above: the two artworks are the same 121x117 butterfly, so equal
 * zoom is what makes the seat hand-over read as one object changing colour.
 * (The old 240 drew the white 1.56x larger than the colour butterfly it was
 * guarding the seat for.) */
#define CORE_ZOOM 154

/* How long the core takes to appear and to yield. Instant swapping would read
 * as two objects blinking; the seat has to look handed over. */
#define CORE_FADE_MS 600

/* The white butterflies: 128 px of artwork shown at 32 px. */
#define SLOT_ZOOM 64
#define SLOT_SIZE_PX 32

/* Both SIZE_PX values are handed to lv_obj_set_size(), and that is load-bearing
 * rather than cosmetic. lv_image declares LV_SIZE_CONTENT and its self-size
 * callback reports the SOURCE size, so lv_image_set_scale() changes what gets
 * drawn without changing the box: a 128 px source at 0.25 scale still owns a
 * 128x128 box. Nine of those boxes on a ring overlap into more than the whole
 * 360x360 glass, and since render() moves all nine every frame, the panel was
 * repainting itself end to end at 7.5 fps. Pinning each box to what is actually
 * drawn cuts the invalidated area by 16x for the slots. */

/* Row ④: how each butterfly is tilted where it rests. Tenths of a degree for
 * lv_img_set_angle(). A butterfly at rest is not square to the screen, and
 * giving each one a different tilt is most of what makes the group read as
 * alive rather than as a row of pins. Set once at creation and never again:
 * rotating an image is a resample, and resampling is the most expensive thing
 * the software renderer does. */
static const int16_t s_roost_tilt[NEST_RHYTHM_NUMBER_MAX] = {
    -140,  /* 01 */
     120,  /* 02 */
     220,  /* 03 */
    -180,  /* 04 */
      80,  /* 05 */
    -100,  /* 06 */
     160,  /* 07 */
    -220,  /* 08 */
      30,  /* 09 */
};

/* An unconnected butterfly is present but withheld: 32 % opacity, desaturated.
 * Faded to nothing it would be gone, and drawn grey at full opacity it would
 * look like a control. This is the only encoding of connection state on the
 * glass. */
#define SLOT_IDLE_OPA 120 /* LV_OPA_COVER is 255; 120/255 ~= 0.47 (P1, 2026-10-15) */
#define SLOT_IDLE_RECOLOR_OPA 200

/* --- Breathing (T29 §6.3, §7.3) ----------------------------------------
 * REST and BREATH are different things: REST is a room that has never had
 * anything in it, BREATH is a room that went quiet a moment ago. REST must
 * still breathe - a still butterfly reads as a crashed device.
 *
 * The core white's five states are DERIVED (§7.3), not a state machine of
 * their own, and they are the only thing that sets these three channels. */
#define CORE_AMP_REST 0.02f
#define CORE_AMP_BREATH_BASE 0.04f
#define CORE_AMP_BREATH_GAIN 0.18f
#define CORE_AMP_LISTEN_BASE 0.07f
#define CORE_AMP_LISTEN_GAIN 0.14f
#define CORE_AMP_RESONANCE 0.22f
#define BREATH_EASE_PER_TICK 0.10f

/* Period when there is no tempo to follow. §7.3 asks LISTEN for a faster
 * breath and RESONANCE for the largest, so they cannot all share one
 * fallback. REST keeps the slowest: a dead room with no tempo must not be
 * handed an invented pulse. */
#define BREATH_PERIOD_REST_MS     4000.0f
#define BREATH_PERIOD_BREATH_MS   3600.0f
#define BREATH_PERIOD_LISTEN_MS   2400.0f
#define BREATH_PERIOD_RECOVER_MS  3200.0f

/* How far the core's presence opens out - "光扩散增加" and "光场扩大" in
 * §7.3. There is no second asset to fade in (§18 reuses butterfly_white), so
 * the light spreads by the artwork simply occupying more of the seat. The
 * ceiling is CORE_ZOOM * (1 + spread) <= 256, LVGL's 1:1 zoom: the core is
 * already drawn above its native 128 px and pushing past 256 is a resample
 * the software renderer will charge for. */
#define CORE_SPREAD_REST       0.00f
#define CORE_SPREAD_BREATH     0.00f
#define CORE_SPREAD_LISTEN     0.03f
#define CORE_SPREAD_RESONANCE  0.06f
#define CORE_SPREAD_RECOVER    0.02f

/* A tap's visible echo (T29 §23.2). */
#define TAP_SHIMMER_MS 400
#define CORE_PULSE_MS 1000

#define TICK_PERIOD_MS 80

/* 40 -> 80: nine white butterflies are drawn through LVGL's transform path
 * (resting tilt + source zoom), so a frame costs ~87 ms on the software
 * renderer even with the box fix. Demanding 25 fps only saturated the LVGL
 * task - delivered a jittery 11 fps - and starved BLE. 12.5 fps is a regular
 * cadence for a slow drift, frees half the CPU, and reads the same. */
#define RHYTHM_DIAG_PERIOD_MS 2000u

/* ------------------------------------------------------------------
 * Objects
 * ------------------------------------------------------------------ */

typedef struct {
    lv_obj_t *root;
    lv_obj_t *center_butterfly;   /* the colour butterfly: home seat + flight */
    lv_obj_t *core_butterfly;     /* the core white: holds the seat in flight */
    lv_obj_t *slots[NEST_RHYTHM_NUMBER_MAX];
    lv_obj_t *mic_label;          /* only ever visible when the mic is down */
    lv_timer_t *timer;
} rhythm_ui_t;

static rhythm_ui_t s_ui;

/* ------------------------------------------------------------------
 * Dirty-check cache (T37 follow-up): only push a style to LVGL when the
 * quantized value actually changed. render() runs on the 80 ms tick and used
 * to call lv_obj_set_style_* / lv_image_set_scale unconditionally on every
 * object, which invalidates (and so re-renders) it even when the value was
 * identical - the centre butterfly at rest was re-pushed LV_OPA_COVER every
 * tick for a value that never moved. Caching the last-pushed int kills those
 * redundant redraws; the breath still moves things, but only on the ticks where
 * the rounded value crosses a step.
 * ------------------------------------------------------------------ */
typedef struct {
    int32_t scale;       /* image zoom; -1 = uninitialised */
    int32_t opa;         /* LV_OPA */
    int32_t recolor_opa;
    int32_t tx;          /* translate_x */
    int32_t ty;          /* translate_y */
    int32_t hidden;      /* -1 uninit, 0 shown, 1 hidden */
} rhythm_rdc_t;

static rhythm_rdc_t s_core_rdc;
static rhythm_rdc_t s_center_rdc;
static rhythm_rdc_t s_slot_rdc[NEST_RHYTHM_NUMBER_MAX];
static rhythm_rdc_t s_mic_rdc;

/* ------------------------------------------------------------------
 * State
 * ------------------------------------------------------------------ */

/* ------------------------------------------------------------------
 * The core white's five states (T29 §7.3)
 *
 * Derived, never stored as a machine of their own. The manual is explicit
 * that this is not a fourth module: five states that are a pure function of
 * the global state plus one bit of history would otherwise be a second state
 * machine that has to be kept in step with the first, and the two would
 * disagree about whether this is the climax.
 *
 * The prefix follows §7.3's naming rule - four families of states live on
 * this page and three of them have a RESONANCE - and the enumeration is
 * private because nothing outside this file has any business reading it.
 * ------------------------------------------------------------------ */

typedef enum {
    NEST_RHYTHM_CORE_REST = 0,       /* never awake since the page opened */
    NEST_RHYTHM_CORE_BREATH,         /* was awake, quiet within T_quiet */
    NEST_RHYTHM_CORE_LISTEN,         /* AWAKENING|FLOW, colour off the seat */
    NEST_RHYTHM_CORE_RESONANCE,      /* the climax; the flight's centre */
    NEST_RHYTHM_CORE_RECOVER,        /* FADE_OUT|RETURN_HOME */
} nest_rhythm_core_state_t;

static nest_rhythm_state_t s_state = NEST_RHYTHM_STATE_IDLE;

static nest_beat_frame_t s_incoming;
static bool              s_have_frame;
static nest_beat_frame_t s_frame;
static bool              s_have_consumed;
static uint32_t          s_beat_frames_total;

/* §8.1: this world owns connection state for the butterflies. Counted from the
 * device store rather than tracked separately, so there is one truth. */
static uint8_t s_butterfly_count;

/* Whether each slot has been seen as connected, so the 900 ms fly-in runs once
 * per arrival rather than every frame (T29 §2.2: grey -> arriving -> white). */
static bool     s_slot_connected[NEST_RHYTHM_NUMBER_MAX];
static int64_t  s_slot_flyin_start_ms[NEST_RHYTHM_NUMBER_MAX];

/* Row ⑧ drift clock. Set ONCE, on the first visit, and kept across page
 * changes: T29 §7.5 wants coming back to continue the same space, and a clock
 * that restarts on entry is a galaxy that restarts on entry. */
static int64_t  s_layout_origin_ms;
static bool     s_layout_origin_set;

/* The core butterfly's breath. */
static float    s_breath_period_ms;
static float    s_breath_amplitude;
static int32_t  s_breath_phase;

/* Tap echoes. */
static int64_t  s_tap_shimmer_ms;
static int64_t  s_core_pulse_ms;

/* The core's fade, so the seat is handed over rather than switched. */
static int64_t  s_core_since_ms;
static bool     s_core_visible;

/* The derived core state and the one channel it owns that is eased rather
 * than assigned (§7.3's 光扩散). Kept across ticks so the spread opens and
 * closes instead of stepping. */
static nest_rhythm_core_state_t s_core_state = NEST_RHYTHM_CORE_REST;
static float                    s_core_spread;

/* The L2 arbiter's last broadcast. */
static nest_rhythm_phase_output_t s_phase_out;
static bool                       s_have_phase;

/* MIC_HEALTH retry bookkeeping (§8.6: an active retry must exist). */
static int64_t  s_mic_retry_ms;

static int64_t now_ms(void);

static void set_state(nest_rhythm_state_t next);
static nest_rhythm_core_state_t derive_core_state(bool colour_away);
static void render(void);

/* ------------------------------------------------------------------
 * Small helpers
 * ------------------------------------------------------------------ */

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

const char *nest_world_rhythm_state_name(void)
{
    switch (s_state) {
    case NEST_RHYTHM_STATE_IDLE:
        return "IDLE";
    case NEST_RHYTHM_STATE_LISTENING:
        return "LISTENING";
    case NEST_RHYTHM_STATE_BEAT:
        return "BEAT";
    case NEST_RHYTHM_STATE_RESONANCE:
        return "RESONANCE";
    case NEST_RHYTHM_STATE_EXIT:
        return "EXIT";
    default:
        return "UNKNOWN";
    }
}

nest_rhythm_state_t nest_world_rhythm_state(void)
{
    return s_state;
}

nest_rhythm_phase_state_t nest_world_rhythm_phase_state(void)
{
    return s_have_phase ? s_phase_out.state : NEST_RHYTHM_PHASE_IDLE;
}

void nest_world_rhythm_format_number(uint8_t number_1_based, char *out, size_t out_size)
{
    if (!out || out_size == 0u) {
        return;
    }
    if (number_1_based < NEST_RHYTHM_NUMBER_MIN) {
        number_1_based = NEST_RHYTHM_NUMBER_MIN;
    } else if (number_1_based > NEST_RHYTHM_NUMBER_MAX) {
        number_1_based = NEST_RHYTHM_NUMBER_MAX;
    }
    /* §8.5 writes the numbers as 01..09, so the leading zero is part of the
     * spec rather than a formatting preference. */
    (void)snprintf(out, out_size, "%02u", (unsigned)number_1_based);
}

static uint8_t count_butterflies(void)
{
    uint8_t total = 0;
    for (uint8_t slot = 0; slot < CONFIG_PAPILLON_NEST_MAX_DEVICES; ++slot) {
        const nest_device_t *device = nest_device_store_get_slot(slot);
        if (device && (device->state == NEST_DEVICE_STATE_CONNECTED ||
                       device->state == NEST_DEVICE_STATE_READY)) {
            ++total;
        }
    }
    return total;
}

/* ------------------------------------------------------------------
 * Legacy state, kept for the serial log and for anything that still greps it
 * ------------------------------------------------------------------ */

static void set_state(nest_rhythm_state_t next)
{
    if (s_state == next) {
        return;
    }
    const char *from_name = nest_world_rhythm_state_name();
    s_state = next;
    ESP_LOGI(TAG, "state %s -> %s (phase %s)", from_name,
             nest_world_rhythm_state_name(),
             s_have_phase ? nest_rhythm_phase_state_name(s_phase_out.state)
                          : "-");
}

/* The V3.1 arbiter's seven states map onto the manual's five. The manual's list
 * is frozen and the serial scripts that grep it are older than V3.1, so both
 * are logged rather than one being renamed. */
static void mirror_phase_state(void)
{
    if (!s_have_phase) {
        return;
    }
    nest_rhythm_state_t legacy;
    switch (s_phase_out.state) {
    case NEST_RHYTHM_PHASE_AWAKENING:
    case NEST_RHYTHM_PHASE_CONNECTING:
        legacy = NEST_RHYTHM_STATE_LISTENING;
        break;
    case NEST_RHYTHM_PHASE_FLOW:
        legacy = NEST_RHYTHM_STATE_BEAT;
        break;
    case NEST_RHYTHM_PHASE_RESONANCE:
        legacy = NEST_RHYTHM_STATE_RESONANCE;
        break;
    case NEST_RHYTHM_PHASE_FADE_OUT:
    case NEST_RHYTHM_PHASE_RETURN_HOME:
        legacy = NEST_RHYTHM_STATE_LISTENING;
        break;
    case NEST_RHYTHM_PHASE_EXIT:
        legacy = NEST_RHYTHM_STATE_EXIT;
        break;
    case NEST_RHYTHM_PHASE_IDLE:
    default:
        legacy = NEST_RHYTHM_STATE_IDLE;
        break;
    }
    set_state(legacy);
}

/* ------------------------------------------------------------------
 * Which of the five the core white is in (T29 §7.3)
 *
 * Pure: the global state, the microphone bit and whether the colour butterfly
 * has left the seat. `colour_away` only matters for LISTEN, which §7.3 words
 * as "AWAKENING|FLOW and the colour butterfly has left HOME" - while it is
 * still sitting there is no core on the glass at all, and what the room's
 * breath is doing is the colour butterfly's business, not the guardian's.
 * ------------------------------------------------------------------ */
static nest_rhythm_core_state_t derive_core_state(bool colour_away)
{
    if (!s_have_phase) {
        return NEST_RHYTHM_CORE_REST;
    }

    /* §7.4: a dead microphone forces the whole page to the resting end of the
     * range. A guardian breathing hard while the room is deaf would be
     * claiming to hear something, which is exactly what the error line on the
     * glass is there to deny. The arbiter has already forced its own state to
     * IDLE by now, but `ever_awake` is history and would survive that, so the
     * microphone has to be tested here rather than left to the default arm. */
    if (s_phase_out.mic == NEST_RHYTHM_MIC_UNAVAILABLE) {
        return NEST_RHYTHM_CORE_REST;
    }

    switch (s_phase_out.state) {
    case NEST_RHYTHM_PHASE_RESONANCE:
        return NEST_RHYTHM_CORE_RESONANCE;
    case NEST_RHYTHM_PHASE_FADE_OUT:
    case NEST_RHYTHM_PHASE_RETURN_HOME:
        return NEST_RHYTHM_CORE_RECOVER;
    case NEST_RHYTHM_PHASE_AWAKENING:
    case NEST_RHYTHM_PHASE_FLOW:
        return colour_away ? NEST_RHYTHM_CORE_LISTEN
                           : (s_phase_out.ever_awake ? NEST_RHYTHM_CORE_BREATH
                                                     : NEST_RHYTHM_CORE_REST);
    case NEST_RHYTHM_PHASE_CONNECTING:
    case NEST_RHYTHM_PHASE_EXIT:
    case NEST_RHYTHM_PHASE_IDLE:
    default:
        return s_phase_out.ever_awake ? NEST_RHYTHM_CORE_BREATH
                                      : NEST_RHYTHM_CORE_REST;
    }
}

static const char *core_state_name(nest_rhythm_core_state_t state)
{
    switch (state) {
    case NEST_RHYTHM_CORE_REST:       return "REST";
    case NEST_RHYTHM_CORE_BREATH:     return "BREATH";
    case NEST_RHYTHM_CORE_LISTEN:     return "LISTEN";
    case NEST_RHYTHM_CORE_RESONANCE:  return "RESONANCE";
    case NEST_RHYTHM_CORE_RECOVER:    return "RECOVER";
    default:                          return "?";
    }
}

/* ------------------------------------------------------------------
 * The long-term inputs: read here, handed down to L1
 *
 * L1 must not call L2 (nest_season) or L0 (the RTC), and L2 must not call L3 -
 * so the world reads them and injects them. Nothing below asks a lower layer
 * for the time of day.
 * ------------------------------------------------------------------ */
static void read_context(nest_rhythm_orbit_context_t *out)
{
    out->day_phase_permille = 0xFFFFu;
    out->season_spread = 128u;
    out->butterfly_count = s_butterfly_count;

    if (!nest_time_has_rtc() && !nest_time_is_synced()) {
        /* No clock: the galaxy keeps its neutral form rather than inventing a
         * time of day. 0xFFFF is how L1 learns the day term is unavailable. */
        return;
    }

    struct tm local;
    nest_time_get_local(&local);
    const uint32_t minutes = (uint32_t)local.tm_hour * 60u +
                             (uint32_t)local.tm_min;
    out->day_phase_permille =
        (uint16_t)((minutes * 1000u) / (24u * 60u)) % 1000u;

    time_t utc_now = 0;
    if (nest_rtc_available() && nest_rtc_get_time(&utc_now) == ESP_OK) {
        nest_season_state_t season;
        if (nest_season_state_at(utc_now, &season) && season.valid) {
            out->season_spread = season.spread;
        }
    }
}

/* ------------------------------------------------------------------
 * Rendering
 * ------------------------------------------------------------------ */

static void rdc_scale(lv_obj_t *o, rhythm_rdc_t *c, int32_t v)
{
    if (c->scale == v) {
        return;
    }
    c->scale = v;
    lv_image_set_scale(o, v);
}

static void rdc_opa(lv_obj_t *o, rhythm_rdc_t *c, lv_opa_t v)
{
    const int32_t iv = (int32_t)v;
    if (c->opa == iv) {
        return;
    }
    c->opa = iv;
    lv_obj_set_style_img_opa(o, v, 0);
}

static void rdc_recolor_opa(lv_obj_t *o, rhythm_rdc_t *c, lv_opa_t v)
{
    const int32_t iv = (int32_t)v;
    if (c->recolor_opa == iv) {
        return;
    }
    c->recolor_opa = iv;
    lv_obj_set_style_img_recolor_opa(o, v, 0);
}

static void rdc_translate(lv_obj_t *o, rhythm_rdc_t *c, int32_t tx, int32_t ty)
{
    if (c->tx == tx && c->ty == ty) {
        return;
    }
    c->tx = tx;
    c->ty = ty;
    lv_obj_set_style_translate_x(o, tx, 0);
    lv_obj_set_style_translate_y(o, ty, 0);
}

static void rdc_hidden(lv_obj_t *o, rhythm_rdc_t *c, bool hidden)
{
    const int32_t h = hidden ? 1 : 0;
    if (c->hidden == h) {
        return;
    }
    c->hidden = h;
    if (hidden) {
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}

/* Ease-out for the 900 ms fly-in: fast off the mark, slow into the roost. */
static float ease_out(float t)
{
    if (t < 0.0f) {
        t = 0.0f;
    } else if (t > 1.0f) {
        t = 1.0f;
    }
    return 1.0f - (1.0f - t) * (1.0f - t);
}

/* --- T42 tilt play (2026-10-17) ---------------------------------------
 * With no wing peripheral connected the board's own IMU becomes the play
 * surface: lean the terminal and the colour butterfly drifts the same way,
 * like a bubble in a spirit level.
 *
 * The offset is applied ON TOP of the flight pose here at render time rather
 * than fed into nest_rhythm_flight (L1): the trajectory model and every host
 * test that pins it stay untouched, and - more to the point - the butterfly
 * can be nudged both while it is away AND while it sits at home, which is
 * what "往哪边动它就往哪边飞" actually asks for.
 *
 * 110 px at full scale: 80 px read as "drifting", not flying - the flyer only
 * reached ~40 px at the lean angles a hand actually uses. The clamp below and
 * the 168 px safe circle still bound the sum, and the round panel clips past
 * that, so this is as far as the offset can usefully go. */
#define TILT_MAX_OFFSET_PX 110
#define TILT_SMOOTH_DIV    3  /* approach the target 1/3 per render tick:
                               * at 8 it took ~1.8 s to arrive, which read as
                               * sluggish; at 3 it lands in ~0.3 s and feels
                               * attached to the hand. */

static int16_t s_tilt_in_x; /* permille - written by the app task, read here */
static int16_t s_tilt_in_y;
static int32_t s_tilt_px_x; /* smoothed, in pixels */
static int32_t s_tilt_px_y;

/* Newton integer sqrt. Only the clamp below needs it, and this file must not
 * grow a libm dependency for one call. */
static int32_t tilt_isqrt(int32_t v)
{
    if (v <= 0) {
        return 0;
    }
    int32_t x = v;
    int32_t y = (x + 1) / 2;
    while (y < x) {
        x = y;
        y = (x + v / x) / 2;
    }
    return x;
}

/* The tilt is added to a position the L1 flight model has already bounded, so
 * the SUM has to be re-bounded: a hard lean on top of a PEAK trajectory would
 * otherwise push the butterfly past the 168 px safe circle. Being clamped is
 * the right feel here anyway - a bubble meeting the wall of its vial. */
static void clamp_to_safe_circle(int32_t *tx, int32_t *ty)
{
    const int32_t max = NEST_RHYTHM_FLIGHT_MAX_RADIUS_PX;
    const int32_t d2 = (*tx) * (*tx) + (*ty) * (*ty);
    if (d2 <= max * max) {
        return;
    }
    const int32_t d = tilt_isqrt(d2);
    if (d == 0) {
        return;
    }
    *tx = (*tx) * max / d;
    *ty = (*ty) * max / d;
}

void nest_world_rhythm_set_tilt(int16_t x_permille, int16_t y_permille)
{
    s_tilt_in_x = x_permille;
    s_tilt_in_y = y_permille;
}

/* The IMU samples at 20 Hz while the world ticks at ~12.5 Hz, so without a
 * follow the butterfly would step rather than glide.
 *
 * The rounding is deliberate: a plain "/ 8" truncates toward zero, so a
 * residual of 3 px would divide down to 0 and the butterfly would never
 * actually reach level. Rounding away from zero makes the last few pixels
 * converge and then stop. */
static void tilt_follow(void)
{
    const int32_t tx = (int32_t)s_tilt_in_x * TILT_MAX_OFFSET_PX / 1000;
    const int32_t ty = (int32_t)s_tilt_in_y * TILT_MAX_OFFSET_PX / 1000;

    int32_t dx = tx - s_tilt_px_x;
    if (dx > 0) {
        s_tilt_px_x += (dx + TILT_SMOOTH_DIV - 1) / TILT_SMOOTH_DIV;
    } else if (dx < 0) {
        s_tilt_px_x -= ((-dx) + TILT_SMOOTH_DIV - 1) / TILT_SMOOTH_DIV;
    }
    int32_t dy = ty - s_tilt_px_y;
    if (dy > 0) {
        s_tilt_px_y += (dy + TILT_SMOOTH_DIV - 1) / TILT_SMOOTH_DIV;
    } else if (dy < 0) {
        s_tilt_px_y -= ((-dy) + TILT_SMOOTH_DIV - 1) / TILT_SMOOTH_DIV;
    }
}

static void render(void)
{
    if (!s_ui.center_butterfly) {
        return;
    }
    tilt_follow();

    const int64_t now = now_ms();
    const bool mic_down = s_have_phase &&
                          (s_phase_out.mic == NEST_RHYTHM_MIC_UNAVAILABLE);

    /* --- connection (§8.1 items 4, 5, 6) -------------------------------- */
    s_butterfly_count = count_butterflies();

    /* --- the three V3.1 engines ---------------------------------------- */
    nest_rhythm_phase_input_t phase_in;
    memset(&phase_in, 0, sizeof(phase_in));
    phase_in.have_frame = s_have_consumed;
    phase_in.frame = s_frame;
    if (nest_beat_stats(&phase_in.stats)) {
        phase_in.have_stats = true;
    }
    phase_in.butterfly_count = s_butterfly_count;
    phase_in.dt_ms = TICK_PERIOD_MS;
    (void)nest_rhythm_phase_step(&phase_in, &s_phase_out);
    s_have_phase = true;
    mirror_phase_state();

    /* T48/RHYTHM: the colour butterfly no longer leaves its seat. Per the
     * product decision it stays at the centre and breathes in place, instead
     * of flying out following the rhythm. The flight module
     * (nest_rhythm_flight) is kept intact - it is still exercised by the host
     * bench - but the page no longer steps it, so its pose is frozen at the
     * HOME it was reset to on entry. Everything else (phase, the nine orbit
     * butterflies, the breathing, the dormant core-white) is unchanged. */
    nest_rhythm_flight_pose_t pose;
    if (!nest_rhythm_flight_pose(&pose)) {
        return;
    }

    nest_rhythm_orbit_input_t orbit_in;
    memset(&orbit_in, 0, sizeof(orbit_in));
    /* group_sync on the wire is the room's cohesion; L1 re-encodes it so 255
     * can never mean "fully aligned". */
    orbit_in.group_sync_permille =
        (uint16_t)(s_phase_out.resonance_permille);
    orbit_in.life_intensity =
        (uint8_t)(s_phase_out.energy01 * 255.0f);
    orbit_in.emotion = s_phase_out.emotion;
    orbit_in.dt_ms = TICK_PERIOD_MS;

    nest_rhythm_orbit_context_t ctx;
    read_context(&ctx);

    /* Elapsed drift, from a clock that is NOT reset on entry. */
    if (!s_layout_origin_set) {
        s_layout_origin_ms = now;
        s_layout_origin_set = true;
    }
    const uint32_t drift_ms = (uint32_t)(now - s_layout_origin_ms);
    (void)nest_rhythm_orbit_step(drift_ms, &orbit_in, &ctx);

    /* --- the centre seat: who is in it ---------------------------------- */
    /* T48/RHYTHM: the colour butterfly is pinned to its seat - it never flies
     * out following the rhythm, it only breathes here. The flight module is no
     * longer stepped (see above), so pose.state stays HOME regardless; this is
     * stated explicitly rather than read from pose to document intent. */
    const bool colour_at_home = true;
    if (colour_at_home == s_core_visible) {
        /* Cross-fade either way; a hard swap reads as two objects blinking. */
        s_core_visible = !colour_at_home;
        s_core_since_ms = now;
    }
    const float core_fade = (float)(now - s_core_since_ms) /
                            (float)CORE_FADE_MS;
    const float core_alpha = s_core_visible
                                 ? ease_out(core_fade)
                                 : (1.0f - ease_out(core_fade));

    /* --- the room's breath ----------------------------------------------
     * Shared by the seat's occupant and by the core, so the room and the
     * butterflies breathe on one clock. How deep, how often and how far the
     * light spreads are set entirely by the core's derived state - that is
     * the one thing §7.3's five states exist to differ about. */
    s_core_state = derive_core_state(!colour_at_home);

    float period_target_ms;
    float amplitude_target;
    float spread_target;
    switch (s_core_state) {
    case NEST_RHYTHM_CORE_LISTEN:
        period_target_ms = BREATH_PERIOD_LISTEN_MS;
        amplitude_target = CORE_AMP_LISTEN_BASE +
                           CORE_AMP_LISTEN_GAIN * s_phase_out.energy01;
        spread_target    = CORE_SPREAD_LISTEN;
        break;
    case NEST_RHYTHM_CORE_RESONANCE:
        /* The largest breath of the five, and the seat it is breathing in is
         * the centre the colour butterfly is flying around. */
        period_target_ms = BREATH_PERIOD_LISTEN_MS;
        amplitude_target = CORE_AMP_RESONANCE;
        spread_target    = CORE_SPREAD_RESONANCE;
        break;
    case NEST_RHYTHM_CORE_RECOVER:
        period_target_ms = BREATH_PERIOD_RECOVER_MS;
        amplitude_target = CORE_AMP_BREATH_BASE +
                           CORE_AMP_BREATH_GAIN * s_phase_out.energy01;
        spread_target    = CORE_SPREAD_RECOVER;
        break;
    case NEST_RHYTHM_CORE_BREATH:
        period_target_ms = BREATH_PERIOD_BREATH_MS;
        amplitude_target = CORE_AMP_BREATH_BASE +
                           CORE_AMP_BREATH_GAIN * s_phase_out.energy01;
        spread_target    = CORE_SPREAD_BREATH;
        break;
    case NEST_RHYTHM_CORE_REST:
    default:
        period_target_ms = BREATH_PERIOD_REST_MS;
        amplitude_target = CORE_AMP_REST;
        spread_target    = CORE_SPREAD_REST;
        break;
    }

    /* A tempo is a better clock than a constant, so follow it where there is
     * one. REST never does: a room that has not heard anything has no tempo
     * to breathe on, only the slowest fallback, and giving it a faster one
     * would be claiming the room is alive when it is not. */
    if (s_have_consumed && (s_frame.bpm > 0.0f) &&
        (s_core_state != NEST_RHYTHM_CORE_REST)) {
        period_target_ms = 60000.0f / s_frame.bpm;
    }

    /* Eased, not assigned: §6.3 requires the amplitude to fall away gradually
     * into REST rather than step, and the spread answers the same rule. */
    s_breath_period_ms += (period_target_ms - s_breath_period_ms) *
                          BREATH_EASE_PER_TICK;
    s_breath_amplitude += (amplitude_target - s_breath_amplitude) *
                          BREATH_EASE_PER_TICK;
    if (s_breath_amplitude < CORE_AMP_REST) {
        s_breath_amplitude = CORE_AMP_REST;
    }
    s_core_spread += (spread_target - s_core_spread) * BREATH_EASE_PER_TICK;

    const float breath_ticks = s_breath_period_ms / (float)TICK_PERIOD_MS;
    s_breath_phase += 1;
    if ((float)s_breath_phase >= breath_ticks) {
        s_breath_phase = 0;
    }
    const float t = (float)s_breath_phase / breath_ticks;
    float swell = 0.5f - 0.5f * cosf(t * 2.0f * PI_F);

    /* A tap on the core buys one faster heartbeat (§23.2). */
    float pulse = 0.0f;
    if (s_core_pulse_ms != 0) {
        const float dt = (float)(now - s_core_pulse_ms);
        if (dt < (float)CORE_PULSE_MS) {
            pulse = 0.6f * (1.0f - dt / (float)CORE_PULSE_MS);
        }
    }
    /* A tap on the colour butterfly at home is a shiver, not a heartbeat. */
    float shimmer = 0.0f;
    if (s_tap_shimmer_ms != 0) {
        const float dt = (float)(now - s_tap_shimmer_ms);
        if (dt < (float)TAP_SHIMMER_MS) {
            shimmer = 0.05f * sinf(dt / (float)TAP_SHIMMER_MS * 12.0f) *
                      (1.0f - dt / (float)TAP_SHIMMER_MS);
        }
    }

    /* --- the seat's ONE size --------------------------------------------
     * The seat holds one of two objects in turn. The two assets carry the SAME
     * butterfly artwork in different canvases (see the note at COLOUR/CORE
     * above), so one zoom serves both and the hand-over reads as one object
     * changing colour rather than two different-sized creatures (fixed
     * 2026-10-21: the old canvas-ratio scaling drew the white 1.56x larger).
     * The colour butterfly sets the size - energy-driven in flight (T29 §18),
     * the calm breathed seat size at home - and the empty-seat white matches
     * it exactly. */
    const bool flying = !colour_at_home;
    const float colour_scale =
        flying ? (float)pose.zoom * (1.0f + shimmer)
               : (float)CENTER_ZOOM *
                     (1.0f - (s_breath_amplitude + shimmer) * swell);
    const float white_scale = colour_scale;

    /* --- the core white butterfly --------------------------------------- */
    if (s_ui.core_butterfly) {
        rdc_hidden(s_ui.core_butterfly, &s_core_rdc, core_alpha <= 0.01f);
        rdc_scale(s_ui.core_butterfly, &s_core_rdc, (int32_t)white_scale);
        /* §23.2's tap heartbeat: now that the white's size is locked to the
         * colour butterfly it can no longer be a size pulse, so a tap buys a
         * brief brightening instead. */
        lv_opa_t core_opa = (lv_opa_t)(255.0f * core_alpha);
        if (pulse > 0.0f) {
            const int32_t boosted =
                (int32_t)core_opa + (int32_t)(pulse * 120.0f);
            core_opa = (lv_opa_t)(boosted > 255 ? 255 : boosted);
        }
        rdc_opa(s_ui.core_butterfly, &s_core_rdc, core_opa);
    }

    /* --- the colour butterfly ------------------------------------------- */
    if (flying) {
        /* Box pinned to the flight size while it is away and to the home size
         * on the seat; a size change is a layout pass, so it is done on the
         * transition and never per frame. The on-glass scale below still tracks
         * the effect every frame. */
        if (lv_obj_get_width(s_ui.center_butterfly) != FLY_SIZE_PX) {
            lv_obj_set_size(s_ui.center_butterfly, FLY_SIZE_PX, FLY_SIZE_PX);
        }
        /* T42: the lean rides on top of wherever the flight model put it, then
         * the sum is re-bounded - see clamp_to_safe_circle(). */
        int32_t tx = (int32_t)(pose.x) - (int32_t)NEST_RHYTHM_LAYOUT_CENTER_X_PX +
                     s_tilt_px_x;
        int32_t ty = (int32_t)(pose.y - (float)NEST_RHYTHM_LAYOUT_CENTER_Y_PX) +
                     (int32_t)pose.y_offset_px + s_tilt_px_y;
        clamp_to_safe_circle(&tx, &ty);
        rdc_translate(s_ui.center_butterfly, &s_center_rdc, tx, ty);
        rdc_scale(s_ui.center_butterfly, &s_center_rdc, (int32_t)colour_scale);
        /* Altitude: brightness and a small Y offset. Zoom belongs to energy
         * (T29 §18), so height cannot also use it. Recolor colour is constant
         * white (set once at creation); only the opacity animates. */
        rdc_recolor_opa(s_ui.center_butterfly, &s_center_rdc,
                        (lv_opa_t)(pose.height_permille * 90 / 1000));
    } else {
        if (lv_obj_get_width(s_ui.center_butterfly) != CENTER_SIZE_PX) {
            lv_obj_set_size(s_ui.center_butterfly, CENTER_SIZE_PX,
                            CENTER_SIZE_PX);
        }
        /* T42: at home there is no flight pose to add to, so the lean is the
         * whole offset. This is the case that makes the page feel like a toy:
         * no music playing, tilt the board, the butterfly slides. */
        int32_t tx = s_tilt_px_x;
        int32_t ty = s_tilt_px_y;
        clamp_to_safe_circle(&tx, &ty);
        rdc_translate(s_ui.center_butterfly, &s_center_rdc, tx, ty);
        rdc_scale(s_ui.center_butterfly, &s_center_rdc, (int32_t)colour_scale);
        rdc_recolor_opa(s_ui.center_butterfly, &s_center_rdc, 0);
    }
    /* Constant full opacity - push once, then the cache suppresses it. */
    rdc_opa(s_ui.center_butterfly, &s_center_rdc, LV_OPA_COVER);

    /* --- the nine white butterflies ------------------------------------- */
    for (uint8_t i = 0; i < NEST_RHYTHM_NUMBER_MAX; ++i) {
        if (!s_ui.slots[i]) {
            continue;
        }
        nest_rhythm_orbit_node_t node;
        if (!nest_rhythm_orbit_node(i, &node)) {
            continue;
        }

        /* Three states (T29 §2.2): grey -> arriving -> white. The 900 ms is
         * §8.5.2 ⑤, reused rather than invented. */
        if (node.present && !s_slot_connected[i]) {
            s_slot_connected[i] = true;
            s_slot_flyin_start_ms[i] = now;
        } else if (!node.present && s_slot_connected[i]) {
            /* Grey is only meaningful while withheld; set it on the way out
             * and let the arrival fade drive the opacity back to white. */
            s_slot_connected[i] = false;
            lv_obj_set_style_img_recolor(s_ui.slots[i],
                                         lv_color_make(0xB8, 0xB8, 0xC0), 0);
        }

        float arrival = 1.0f;
        if (node.present) {
            const float dt = (float)(now - s_slot_flyin_start_ms[i]);
            arrival = ease_out(dt / (float)NEST_RHYTHM_FLY_IN_MS);
        }

        const int32_t tx = (int32_t)node.x - (int32_t)NEST_RHYTHM_LAYOUT_CENTER_X_PX;
        const int32_t ty = (int32_t)node.y - (int32_t)NEST_RHYTHM_LAYOUT_CENTER_Y_PX;
        rdc_translate(s_ui.slots[i], &s_slot_rdc[i], tx, ty);

        /* Breath and brightness are the ONLY channels the group answers the
         * music on (T29 §24-24 L-B). Position came from the orbit and music
         * contributed nothing to it. */
        const float breath01 = (float)node.breath_permille / 1000.0f;
        const float bright01 = (float)node.bright_permille / 1000.0f;
        (void)bright01;

        lv_opa_t opa;
        lv_opa_t recolor_opa;
        if (!node.present) {
            opa = (lv_opa_t)SLOT_IDLE_OPA;
            recolor_opa = (lv_opa_t)SLOT_IDLE_RECOLOR_OPA;
        } else {
            opa = (lv_opa_t)(SLOT_IDLE_OPA + (uint32_t)((255 - SLOT_IDLE_OPA) *
                                                      arrival));
            recolor_opa = (lv_opa_t)(SLOT_IDLE_RECOLOR_OPA * (1.0f - arrival));
        }

        /* Size: the resting zoom, breathed. Zoom is what makes a butterfly
         * look like it is breathing without moving an inch. */
        float slot_scale = (float)SLOT_ZOOM * (1.0f + 0.10f * breath01);
        if (!node.present) {
            slot_scale = (float)SLOT_ZOOM * (1.0f + 0.06f * swell * 0.3f);
        }
        rdc_scale(s_ui.slots[i], &s_slot_rdc[i], (int32_t)slot_scale);
        rdc_opa(s_ui.slots[i], &s_slot_rdc[i], opa);
        rdc_recolor_opa(s_ui.slots[i], &s_slot_rdc[i], recolor_opa);
    }

    /* --- the microphone (§8.6 MIC_UNAVAILABLE) ---------------------------
     * The manual asks for the failure to be SHOWN and for an active retry to
     * exist. It is the only text on this page, and it is an error message
     * rather than the state machine's vocabulary. The text is set once at
     * creation; only the hidden flag flips here, and that is cached. */
    if (s_ui.mic_label) {
        rdc_hidden(s_ui.mic_label, &s_mic_rdc, !mic_down);
    }
}

/* ------------------------------------------------------------------
 * The beat tick
 * ------------------------------------------------------------------ */

static void consume_frame(void)
{
    if (!s_have_frame) {
        return;
    }
    s_have_frame = false;
    s_frame = s_incoming;
    s_have_consumed = true;
}

/*
 * Where the beat detector's output reaches the world.
 *
 * pop(), not latest(): latest() hands back the same frame on every call, and
 * this world advances its state machine on arrival, so re-feeding one frame
 * would re-trigger the same transition on every tick.
 */
static void pull_beat(void)
{
    nest_beat_frame_t frame;
    bool got = false;

    while (nest_beat_pop(&frame)) {
        got = true;
        s_beat_frames_total++;
    }
    if (got) {
        nest_world_rhythm_set_frame(&frame);
    }
}

/* Asking once is not enough, and the failure is silent.
 *
 * The world asks the arbiter for the microphone when it is entered. If that
 * request lands before the arbiter is ready - or while it is busy handing the
 * path to somebody else - it is refused and nothing ever retries. The world
 * then sits on screen with frames=0, every butterfly at rest and no indication
 * that anything is wrong, which is exactly the "walked into RHYTHM and got a
 * dead room" failure manual §8.6's MIC_UNAVAILABLE was written for.
 *
 * So the request is re-issued while the world is on screen until the arbiter
 * actually grants it, and a persistent refusal is what finally marks the
 * microphone unavailable. */
#define MIC_RETRY_MS 2000
#define MIC_REFUSE_LIMIT 5
/* Upper bound on how long entering RHYTHM waits for a stopping track to park
 * before it takes the microphone anyway. The wait normally ends as soon as the
 * player reports IDLE (see poll_mic_health); this is only the escape hatch for
 * a player that never gets there. */
#define MIC_HANDOVER_LIMIT_MS 1500

static uint8_t s_mic_refusals;
/* Non-zero while a handover is armed: entering RHYTHM while MUSIC was playing
 * does not ask the arbiter for anything, it only records when to stop waiting.
 * Cleared as soon as playback parks, or when the limit expires. */
static int64_t s_mic_handover_until_ms;
/* A request that was accepted is not a request that was granted: it only posts
 * to the arbiter's queue, and the grant is decided later in apply_request(),
 * which revokes it again when capture will not start
 * (main/nest_audio_source.c:137). Remember that one is outstanding so the next
 * poll can tell "still thinking" from "silently revoked". */
static bool s_mic_request_pending;

static void poll_mic_health(void)
{
    const bool available = nest_audio_source_is_available(NEST_AUDIO_SOURCE_MIC);

    if (!available) {
        nest_rhythm_phase_set_mic_health(NEST_RHYTHM_MIC_UNAVAILABLE);
        return;
    }

    /* Entering RHYTHM from a playing MUSIC page hands the output path over
     * from playback to capture, and that handover is only *ordered* on paper.
     *
     * `nest_ui_set_page()` posts the stop before it calls the world's enter
     * hook, but a posted stop is not a finished stop: the decode task still has
     * to ramp the tail out and close the stream, and the arbiter that grants
     * the microphone is a third task again. The two requests go into two
     * different queues, so the order they were *posted* in says nothing about
     * the order they are *served* in. Measured on-device, the arbiter won:
     *
     *   nest_rhythm: entered ... owner=SD
     *   nest_audio_src: SD released (MIC requested)   <- granted mid-ramp
     *   nest_player: source_write failed - stopping track
     *
     * That revoked the SD grant under a live sample - the click you hear on the
     * way into RHYTHM - and it demoted a deliberate stop into a write error the
     * player had to detect, which is the wrong place to find out.
     *
     * So entering arms a handover window and asks for nothing; this poll is what
     * asks, once the player has actually parked on IDLE. Waiting on the state
     * rather than on a deadline means the wait lasts as long as the fade-out
     * really takes instead of as long as we guessed it would, and a normal
     * entry costs about one 80 ms tick.
     *
     * The window is bounded for the same reason the retry is: a player that
     * never reaches IDLE must not hold the microphone hostage. When it expires
     * we ask anyway and accept the click over a dead room.
     *
     * The health flag is deliberately left alone either way: it answers "does
     * the microphone work", and "waiting for playback to let go of the path" is
     * not the same answer as "it is down". */
    if (s_mic_handover_until_ms != 0) {
        if (nest_player_get_state() == NEST_PLAYER_STATE_IDLE) {
            s_mic_handover_until_ms = 0; /* faded out and parked: proceed */
        } else if (now_ms() < s_mic_handover_until_ms) {
            return;                      /* still ramping: keep waiting */
        } else {
            ESP_LOGW(TAG, "playback did not park within %u ms of leaving MUSIC; "
                          "taking the microphone anyway",
                     (unsigned)MIC_HANDOVER_LIMIT_MS);
            s_mic_handover_until_ms = 0;
        }
    }

    if (nest_audio_source_peek() == NEST_AUDIO_SOURCE_MIC) {
        s_mic_refusals = 0u;
        s_mic_request_pending = false;
        nest_rhythm_phase_set_mic_health(NEST_RHYTHM_MIC_OK);
        return;
    }

    if (s_mic_request_pending) {
        /* The previous request answered ESP_OK and the microphone is still not
         * the owner: apply_request() granted it and took it back. Without this
         * the counter never moves - request() always succeeds - MIC_REFUSE_LIMIT
         * is never reached and the page shows a healthy microphone over a dead
         * room, which is exactly what §8.6's MIC_UNAVAILABLE exists to prevent. */
        s_mic_request_pending = false;
        ++s_mic_refusals;
        ESP_LOGW(TAG, "microphone grant did not stick, attempt %u", (unsigned)s_mic_refusals);
    }

    const int64_t now = now_ms();
    if (now - s_mic_retry_ms < MIC_RETRY_MS) {
        return;
    }
    s_mic_retry_ms = now;

    const esp_err_t err = NEST_AUDIO_SOURCE_REQUEST(NEST_AUDIO_SOURCE_MIC);
    if (err != ESP_OK) {
        ++s_mic_refusals;
        ESP_LOGW(TAG, "microphone request refused (%s), attempt %u",
                 esp_err_to_name(err), (unsigned)s_mic_refusals);
    } else {
        s_mic_request_pending = true;
        ESP_LOGI(TAG, "microphone requested, owner now %s",
                 nest_audio_source_name(nest_audio_source_peek()));
    }
    if (s_mic_refusals >= MIC_REFUSE_LIMIT) {
        nest_rhythm_phase_set_mic_health(NEST_RHYTHM_MIC_UNAVAILABLE);
    }
}

static void note_rhythm_diag(int64_t now)
{
    static int64_t s_last_ms = 0;
    if (s_last_ms != 0 && (now - s_last_ms) < (int64_t)RHYTHM_DIAG_PERIOD_MS) {
        return;
    }
    s_last_ms = now;

    nest_rhythm_flight_pose_t pose;
    (void)nest_rhythm_flight_pose(&pose);

    /* The three shares and the balance are the read-out for T29 §12.1 gate 2:
     * on real material the balance's sign must be right (bass-heavy negative,
     * airy positive) and must NOT flip when only the level changes. `bal=n/a`
     * means no spectrum yet - silence, or the rate cannot place the 2 kHz
     * edge below Nyquist. */
    nest_beat_spectrum_t spec;
    const bool have_spec = nest_beat_spectrum(&spec) && spec.valid;

    ESP_LOGI(TAG,
             "diag phase=%s core=%s audio=%s mic=%s fly=%s/%s e=%.2f res=%u "
             "frames=%u bpm=%.1f conf=%.2f butterflies=%u owner=%s "
             "bal=%s lo=%.2f mid=%.2f hi=%.2f",
             s_have_phase ? nest_rhythm_phase_state_name(s_phase_out.state) : "-",
             core_state_name(s_core_state),
             s_have_phase ? nest_rhythm_phase_audio_name(s_phase_out.audio) : "-",
             nest_rhythm_phase_mic_name(nest_rhythm_phase_mic_health()),
             nest_rhythm_flight_state_name(pose.state),
             nest_rhythm_flight_path_name(pose.path),
             (double)s_phase_out.energy01,
             (unsigned)s_phase_out.resonance_permille,
             (unsigned)s_beat_frames_total, (double)s_frame.bpm,
             (double)s_frame.confidence, (unsigned)s_butterfly_count,
             nest_audio_source_name(nest_audio_source_peek()),
             have_spec ? "ok" : "n/a",
             (double)(have_spec ? spec.band_low01 : -1.0f),
             (double)(have_spec ? spec.band_mid01 : -1.0f),
             (double)(have_spec ? spec.band_high01 : -1.0f));
}

static void push_response(void)
{
    butterfly_response_t response;
    if (!nest_world_rhythm_response(&response)) {
        return;
    }
    (void)nest_effect_apply_response(&response);
}

static void tick_cb(lv_timer_t *timer)
{
    (void)timer;
    pull_beat();
    consume_frame();
    poll_mic_health();
    render();
    push_response();
    note_rhythm_diag(now_ms());
}

/* ------------------------------------------------------------------
 * The response (L1 contract, §8.1)
 * ------------------------------------------------------------------ */

bool nest_world_rhythm_response(butterfly_response_t *out)
{
    if (!out) {
        return false;
    }
    if (!s_have_consumed) {
        return false;
    }

    butterfly_response_init(out, BUTTERFLY_RESPONSE_SOURCE_RHYTHM);

    /* §8.4: the group mode is a function of how many butterflies are present,
     * and it is the only thing in this response the transport layer needs in
     * order to choose unicast versus broadcast. With one butterfly paired this
     * is SOLO and goes out as a BLE unicast. */
    out->group_mode = (s_butterfly_count <= 1u) ? BUTTERFLY_GROUP_MODE_SOLO
                                                : BUTTERFLY_GROUP_MODE_SWARM;

    out->activity = (uint8_t)(s_phase_out.energy01 * 255.0f);
    out->duration_ms = 200;
    out->transition_ms =
        (s_phase_out.state == NEST_RHYTHM_PHASE_RESONANCE) ? 120u : 60u;

    /* The breath is the one visual parameter §9.5 lets RHYTHM share with the
     * other worlds, so it is the same period the centre seat breathes at. */
    out->breath_period_ms = (uint16_t)s_breath_period_ms;
    out->breath_amplitude = (uint8_t)(s_breath_amplitude * 255.0f * 4.0f > 255.0f
                                          ? 255.0f
                                          : s_breath_amplitude * 255.0f * 4.0f);

    /* group_sync is the room's cohesion, continuous since T28 H4-3. The far end
     * maps 255 to K_SYNC_MAX, never to full alignment - that cap lives in
     * nest_rhythm_orbit_k_sync_permille() and is shared with the on-screen
     * galaxy, so the two can never disagree about what 255 means. */
    out->group_sync = (uint8_t)(s_phase_out.resonance_permille * 255u / 1000u);
    return true;
}

/* ------------------------------------------------------------------
 * Public interface
 * ------------------------------------------------------------------ */

void nest_world_rhythm_create(lv_obj_t *parent)
{
    memset(&s_ui, 0, sizeof(s_ui));
    s_ui.root = parent;

    /* Reset dirty-check caches so the first render() pushes every value. */
    memset(&s_core_rdc, 0xFF, sizeof(s_core_rdc));
    memset(&s_center_rdc, 0xFF, sizeof(s_center_rdc));
    memset(&s_slot_rdc, 0xFF, sizeof(s_slot_rdc));
    memset(&s_mic_rdc, 0xFF, sizeof(s_mic_rdc));

    /* The core white goes UNDER the colour butterfly: it is the seat's
     * guardian, so when the colour one is on the seat it must not show
     * through. Created first, hidden until it is needed. */
    s_ui.core_butterfly = lv_image_create(parent);
    lv_image_set_src(s_ui.core_butterfly, &butterfly_white);
    lv_image_set_scale(s_ui.core_butterfly, CORE_ZOOM);
    lv_obj_set_size(s_ui.core_butterfly, CORE_SIZE_PX, CORE_SIZE_PX);
    lv_obj_center(s_ui.core_butterfly);
    lv_obj_set_style_img_opa(s_ui.core_butterfly, 0, 0);
    lv_obj_add_flag(s_ui.core_butterfly, LV_OBJ_FLAG_HIDDEN);

    /* The room: the colour butterfly, holding the centre seat until there is
     * music to go and look at. */
    s_ui.center_butterfly = lv_image_create(parent);
    lv_image_set_src(s_ui.center_butterfly, &butterfly_color);
    lv_image_set_scale(s_ui.center_butterfly, CENTER_ZOOM);
    lv_obj_set_size(s_ui.center_butterfly, CENTER_SIZE_PX, CENTER_SIZE_PX);
    /* Rotation is a pivot problem on an image, so the tilt is left at zero and
     * only the white butterflies carry a resting angle. */
    lv_obj_center(s_ui.center_butterfly);
    lv_obj_set_style_img_opa(s_ui.center_butterfly, LV_OPA_COVER, 0);
    /* Recolor colour is constant white; only the recolor OPACITY animates
     * (altitude), and render() now pushes that through the dirty-check cache
     * instead of re-asserting the colour every tick. */
    lv_obj_set_style_img_recolor(s_ui.center_butterfly, lv_color_white(), 0);

    /* The butterflies. Created once, in slot order, and never rebuilt - the
     * track-change path does not touch them, so there is no way to leak one per
     * skip. Connection state is applied per frame in render(). */
    for (uint8_t i = 0; i < NEST_RHYTHM_NUMBER_MAX; ++i) {
        lv_obj_t *img = lv_image_create(parent);
        lv_image_set_src(img, &butterfly_white);
        lv_image_set_scale(img, SLOT_ZOOM);
        lv_obj_set_size(img, SLOT_SIZE_PX, SLOT_SIZE_PX);
        lv_obj_center(img);
        lv_img_set_angle(img, s_roost_tilt[i]);
        lv_obj_set_style_img_opa(img, SLOT_IDLE_OPA, 0);
        lv_obj_set_style_img_recolor(img, lv_color_make(0xB8, 0xB8, 0xC0), 0);
        lv_obj_set_style_img_recolor_opa(img, SLOT_IDLE_RECOLOR_OPA, 0);
        s_ui.slots[i] = img;
    }

    /* The one piece of text on this page, and only ever visible when the
     * microphone is down (§8.6 MIC_UNAVAILABLE). */
    s_ui.mic_label = lv_label_create(parent);
    lv_obj_set_style_text_color(s_ui.mic_label, lv_color_make(0xFF, 0x8C, 0x2B), 0);
    lv_obj_set_style_text_align(s_ui.mic_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(s_ui.mic_label, "麦克风不可用 · 轻触重试");
    lv_obj_set_width(s_ui.mic_label, 240);
    lv_obj_align(s_ui.mic_label, LV_ALIGN_BOTTOM_MID, 0, -40);
    lv_obj_add_flag(s_ui.mic_label, LV_OBJ_FLAG_HIDDEN);

    s_ui.timer = lv_timer_create(tick_cb, TICK_PERIOD_MS, NULL);
    lv_timer_pause(s_ui.timer);

    ESP_LOGI(TAG, "world created V3.1: colour butterfly (seat + flight) + "
                  "core white (guardian) + %d white butterflies",
             NEST_RHYTHM_NUMBER_MAX);
}

void nest_world_rhythm_enter(void)
{
    /* NOTHING here resets the room. T29 §7.5: leaving freezes and coming back
     * continues the same space. Every one of these used to be reset on entry
     * and each one was a reason "continue" could not work:
     *   - the drift clock (the galaxy restarting at the manual's positions)
     *   - the AGC calibration (a room forgetting how loud it is)
     *   - the butterflies' positions and their breath.
     * The drift clock is therefore set once, on the first visit ever. */
    if (!s_layout_origin_set) {
        s_layout_origin_ms = now_ms();
        s_layout_origin_set = true;
    }
    if (!s_have_phase) {
        nest_rhythm_phase_reset();
        nest_rhythm_flight_reset();
        nest_rhythm_orbit_reset();
        s_breath_period_ms = BREATH_PERIOD_REST_MS;
        s_breath_amplitude = CORE_AMP_REST;
        s_core_spread      = CORE_SPREAD_REST;
        s_core_state       = NEST_RHYTHM_CORE_REST;
    }
    nest_rhythm_phase_note_exit(false);

    if (s_ui.timer) {
        lv_timer_resume(s_ui.timer);
    }
    /* The room listens to the room it is standing in, so it wants the
     * microphone - but entering does not ask for it.
     *
     * Asking here is what lost the race. The stop posted one line up in
     * nest_ui.c is still sitting in the decode task's queue when this hook
     * runs, and the arbiter is a third task; the request below used to be
     * granted first, which revoked the SD grant mid-fade and was audible as a
     * click into RHYTHM. Entering now only arms a handover window - see
     * poll_mic_health(), which asks once playback has actually parked. */
    s_mic_handover_until_ms = now_ms() + MIC_HANDOVER_LIMIT_MS;
    s_mic_request_pending   = false;
    ESP_LOGI(TAG, "entered (continuing): butterflies=%u handover=%ums owner=%s",
             (unsigned)count_butterflies(), (unsigned)MIC_HANDOVER_LIMIT_MS,
             nest_audio_source_name(nest_audio_source_peek()));
}

void nest_world_rhythm_exit(void)
{
    if (s_ui.timer) {
        lv_timer_pause(s_ui.timer);
    }
    /* Leaving cancels any handover still armed: the window only means
     * something while this world is on screen and polling. */
    s_mic_handover_until_ms = 0;
    s_mic_request_pending   = false;
    /* Hand the capture path back. R4: the arbiter owns I2S, so leaving asks
     * for OFF rather than reaching for nest_mic_stop() from here. */
    (void)NEST_AUDIO_SOURCE_REQUEST(NEST_AUDIO_SOURCE_OFF);

    /* Leaving FREEZES rather than resetting (T29 §7.5). The butterflies keep
     * their positions, the galaxy keeps its phase and the AGC keeps its
     * calibration; only the beat queue and the incoming frame are dropped,
     * because a frame that arrived while the page was away is stale. */
    nest_rhythm_phase_note_exit(true);
    s_have_frame = false;
    s_have_consumed = false;
    set_state(NEST_RHYTHM_STATE_IDLE);
    ESP_LOGI(TAG, "exited (frozen)");
}

void nest_world_rhythm_disturb(uint16_t x, uint16_t y)
{
    const int64_t now = now_ms();

    /* §8.6: while the microphone is down a tap is the active retry. */
    if (s_have_phase && s_phase_out.mic == NEST_RHYTHM_MIC_UNAVAILABLE) {
        if (now - s_mic_retry_ms > 1000) {
            s_mic_retry_ms = now;
            ESP_LOGI(TAG, "tap: retrying the microphone");
            (void)NEST_AUDIO_SOURCE_REQUEST(NEST_AUDIO_SOURCE_MIC);
        }
        return;
    }

    nest_rhythm_flight_pose_t pose;
    const bool have_pose = nest_rhythm_flight_pose(&pose);

    /* Distance to the centre seat decides whether the tap landed on whoever is
     * sitting in it. */
    const int32_t dx = (int32_t)x - NEST_RHYTHM_LAYOUT_CENTER_X_PX;
    const int32_t dy = (int32_t)y - NEST_RHYTHM_LAYOUT_CENTER_Y_PX;
    const bool on_seat = (dx * dx + dy * dy) <= 60 * 60;

    if (have_pose && pose.state == NEST_RHYTHM_FLIGHT_HOME && on_seat) {
        /* The colour butterfly is at home: it shivers once. It does not leave
         * the seat and it does not change state - a tap is an echo, not a
         * command (T29 §23.1). */
        s_tap_shimmer_ms = now;
        ESP_LOGI(TAG, "tap: colour butterfly shivered");
        return;
    }

    if (on_seat) {
        /* The core white is holding the seat: one faster heartbeat. It is the
         * room's pulse, so it is the one thing here that can be disturbed. */
        s_core_pulse_ms = now;
        ESP_LOGI(TAG, "tap: core heartbeat");
        return;
    }

    /* Everything else - the flying colour butterfly, a white butterfly, empty
     * space - is deliberately unanswered. A butterfly you can catch is a game
     * character, and a galaxy you can poke is a row of buttons. */
    ESP_LOGD(TAG, "tap at %u,%u ignored by design", (unsigned)x, (unsigned)y);
}

void nest_world_rhythm_set_frame(const nest_beat_frame_t *frame)
{
    if (!frame) {
        return;
    }
    s_incoming = *frame;
    s_have_frame = true;
}
