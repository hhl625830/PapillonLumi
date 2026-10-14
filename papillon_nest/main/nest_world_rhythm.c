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
#include "nest_device_store.h"
#include "nest_effect.h"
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

/* The colour butterfly at home: 200 px of artwork shown at 120 px, so its
 * furthest corner is 85 px from the centre. */
#define CENTER_ZOOM 154
#define CENTER_SIZE_PX 120

/* The colour butterfly IN FLIGHT is drawn smaller on purpose. A moving object
 * invalidates two boxes per frame - where it was and where it is - so its size
 * is the single largest lever on frame cost, and T28 AC-10's +15 % budget is
 * already gone once it moves at all. 72 px is the top of the 64-80 px range
 * T30 §2.1 recommends.
 *
 * LVGL zoom is 0..256 against the source size: 256 * 72 / 200 = 92. */
#define FLY_ZOOM 92
#define FLY_SIZE_PX 72

/* The core white: the same 128 px artwork blown up to 120 px. Reusing the
 * existing asset rather than commissioning a new one is T29 §18; the cost is
 * that the artwork is now above its native resolution, which is a visual risk
 * to be checked on the glass, not a reason to add a 2 MB asset. */
#define CORE_ZOOM 240
#define CORE_SIZE_PX 120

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
#define SLOT_IDLE_OPA 82 /* LV_OPA_COVER is 255; 82/255 ~= 0.32 */
#define SLOT_IDLE_RECOLOR_OPA 200

/* --- Breathing (T29 §6.3) ------------------------------------------------
 * REST and BREATH are different things: REST is a room that has never had
 * anything in it, BREATH is a room that went quiet a moment ago. REST must
 * still breathe - a still butterfly reads as a crashed device. */
#define CORE_REST_AMPLITUDE 0.02f
#define CORE_BREATH_BASE 0.04f
#define CORE_BREATH_GAIN 0.18f
#define BREATH_FALLBACK_MS 4000
#define BREATH_EASE_PER_TICK 0.10f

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
 * State
 * ------------------------------------------------------------------ */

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

/* The L2 arbiter's last broadcast. */
static nest_rhythm_phase_output_t s_phase_out;
static bool                       s_have_phase;

/* MIC_HEALTH retry bookkeeping (§8.6: an active retry must exist). */
static int64_t  s_mic_retry_ms;

static int64_t now_ms(void);

static void set_state(nest_rhythm_state_t next);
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

static void place_at(lv_obj_t *img, int16_t x, int16_t y)
{
    if (img == NULL) {
        return;
    }
    /* The box is centred on the page once at creation (lv_obj_center, same as
     * the centre butterfly) and the roost is applied as a translation from the
     * page centre. That is correct for any source size or zoom, and it is the
     * convention the boot butterflies already use. */
    lv_obj_set_style_translate_x(img, x - NEST_RHYTHM_LAYOUT_CENTER_X_PX, 0);
    lv_obj_set_style_translate_y(img, y - NEST_RHYTHM_LAYOUT_CENTER_Y_PX, 0);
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

static void render(void)
{
    if (!s_ui.center_butterfly) {
        return;
    }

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

    nest_rhythm_flight_input_t flight_in;
    memset(&flight_in, 0, sizeof(flight_in));
    flight_in.energy01 = s_phase_out.energy01;
    flight_in.onset = s_have_consumed && s_frame.onset;
    flight_in.bpm = s_have_consumed ? s_frame.bpm : 0.0f;
    flight_in.confidence = s_have_consumed ? s_frame.confidence : 0.0f;
    flight_in.phase = s_have_consumed ? s_frame.phase : 0.0f;
    /* The three bands are unavailable in V1 (T29 §12): -1 is the documented
     * "not available" marker and the flight module degrades on it. */
    flight_in.band_low01 = -1.0f;
    flight_in.band_mid01 = -1.0f;
    flight_in.band_high01 = -1.0f;
    flight_in.resonance_permille = s_phase_out.resonance_permille;
    flight_in.emotion = s_phase_out.emotion;
    flight_in.dt_ms = TICK_PERIOD_MS;
    (void)nest_rhythm_flight_step(&flight_in);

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
    const bool colour_at_home = (pose.state == NEST_RHYTHM_FLIGHT_HOME);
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
     * butterflies breathe on one clock. Its period follows the tempo; its
     * depth follows the room, and REST keeps a floor so a dead room does not
     * look switched off. */
    const float breath_target_ms = (s_have_consumed && s_frame.bpm > 0.0f)
                                       ? (60000.0f / s_frame.bpm)
                                       : (float)BREATH_FALLBACK_MS;
    s_breath_period_ms += (breath_target_ms - s_breath_period_ms) *
                          BREATH_EASE_PER_TICK;
    float amplitude_target = CORE_REST_AMPLITUDE;
    if (!mic_down && s_phase_out.ever_awake) {
        amplitude_target = CORE_BREATH_BASE +
                           CORE_BREATH_GAIN * s_phase_out.energy01;
    }
    /* Eased, not assigned: T29 §6.3 requires the amplitude to fall away
     * gradually into REST, never to step. */
    s_breath_amplitude += (amplitude_target - s_breath_amplitude) *
                          BREATH_EASE_PER_TICK;
    if (s_breath_amplitude < CORE_REST_AMPLITUDE) {
        s_breath_amplitude = CORE_REST_AMPLITUDE;
    }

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

    /* --- the core white butterfly --------------------------------------- */
    if (s_ui.core_butterfly) {
        const bool shown = (core_alpha > 0.01f);
        if (shown) {
            lv_obj_remove_flag(s_ui.core_butterfly, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_ui.core_butterfly, LV_OBJ_FLAG_HIDDEN);
        }
        float core_scale = (float)CORE_ZOOM *
                           (1.0f - (s_breath_amplitude + pulse) * swell);
        lv_image_set_scale(s_ui.core_butterfly, (int32_t)core_scale);
        lv_obj_set_style_img_opa(s_ui.core_butterfly,
                                 (lv_opa_t)(255.0f * core_alpha), 0);
    }

    /* --- the colour butterfly ------------------------------------------- */
    const bool flying = !colour_at_home;
    if (flying) {
        /* Size is pinned to the flight size while it is away and to the home
         * size when it is on the seat. Changing size is a layout pass, so it is
         * done on the transition, never per frame. */
        if (lv_obj_get_width(s_ui.center_butterfly) != FLY_SIZE_PX) {
            lv_obj_set_size(s_ui.center_butterfly, FLY_SIZE_PX, FLY_SIZE_PX);
        }
        place_at(s_ui.center_butterfly, pose.x, pose.y);
        const float scale = (float)pose.zoom * (1.0f + shimmer);
        lv_image_set_scale(s_ui.center_butterfly, (int32_t)scale);
        /* Altitude: brightness and a small Y offset. Zoom belongs to energy
         * (T29 §18), so height cannot also use it. */
        lv_obj_set_style_img_recolor(s_ui.center_butterfly, lv_color_white(), 0);
        lv_obj_set_style_img_recolor_opa(s_ui.center_butterfly,
                                         (lv_opa_t)(pose.height_permille * 90 / 1000),
                                         0);
        lv_obj_set_style_translate_y(s_ui.center_butterfly,
                                     (pose.y - NEST_RHYTHM_LAYOUT_CENTER_Y_PX) +
                                         pose.y_offset_px,
                                     0);
    } else {
        if (lv_obj_get_width(s_ui.center_butterfly) != CENTER_SIZE_PX) {
            lv_obj_set_size(s_ui.center_butterfly, CENTER_SIZE_PX,
                            CENTER_SIZE_PX);
        }
        place_at(s_ui.center_butterfly, NEST_RHYTHM_LAYOUT_CENTER_X_PX,
                 NEST_RHYTHM_LAYOUT_CENTER_Y_PX);
        float home_scale = (float)CENTER_ZOOM *
                           (1.0f - (s_breath_amplitude + shimmer) * swell);
        lv_image_set_scale(s_ui.center_butterfly, (int32_t)home_scale);
        lv_obj_set_style_img_recolor_opa(s_ui.center_butterfly, 0, 0);
    }
    lv_obj_set_style_img_opa(s_ui.center_butterfly, LV_OPA_COVER, 0);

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
            s_slot_connected[i] = false;
        }

        float arrival = 1.0f;
        if (node.present) {
            const float dt = (float)(now - s_slot_flyin_start_ms[i]);
            arrival = ease_out(dt / (float)NEST_RHYTHM_FLY_IN_MS);
        }

        place_at(s_ui.slots[i], node.x, node.y);

        /* Breath and brightness are the ONLY channels the group answers the
         * music on (T29 §24-24 L-B). Position came from the orbit and music
         * contributed nothing to it. */
        const float breath01 = (float)node.breath_permille / 1000.0f;
        const float bright01 = (float)node.bright_permille / 1000.0f;

        if (!node.present) {
            lv_obj_set_style_img_opa(s_ui.slots[i], (lv_opa_t)SLOT_IDLE_OPA, 0);
            lv_obj_set_style_img_recolor(s_ui.slots[i],
                                         lv_color_make(0x9A, 0x9A, 0xA2), 0);
            lv_obj_set_style_img_recolor_opa(s_ui.slots[i],
                                             (lv_opa_t)SLOT_IDLE_RECOLOR_OPA, 0);
        } else {
            const lv_opa_t opa =
                (lv_opa_t)(SLOT_IDLE_OPA + (uint32_t)((255 - SLOT_IDLE_OPA) *
                                                      arrival));
            lv_obj_set_style_img_opa(s_ui.slots[i], opa, 0);
            lv_obj_set_style_img_recolor_opa(
                s_ui.slots[i],
                (lv_opa_t)(SLOT_IDLE_RECOLOR_OPA * (1.0f - arrival)), 0);
        }

        /* Size: the resting zoom, breathed. Zoom is what makes a butterfly
         * look like it is breathing without moving an inch. */
        float slot_scale = (float)SLOT_ZOOM * (1.0f + 0.10f * breath01);
        if (!node.present) {
            slot_scale = (float)SLOT_ZOOM * (1.0f + 0.06f * swell * 0.3f);
            (void)bright01;
        }
        lv_image_set_scale(s_ui.slots[i], (int32_t)slot_scale);
    }

    /* --- the microphone (§8.6 MIC_UNAVAILABLE) ---------------------------
     * The manual asks for the failure to be SHOWN and for an active retry to
     * exist. It is the only text on this page, and it is an error message
     * rather than the state machine's vocabulary. */
    if (s_ui.mic_label) {
        if (mic_down) {
            lv_obj_remove_flag(s_ui.mic_label, LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(s_ui.mic_label, "麦克风不可用 · 轻触重试");
        } else {
            lv_obj_add_flag(s_ui.mic_label, LV_OBJ_FLAG_HIDDEN);
        }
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

static uint8_t s_mic_refusals;

static void poll_mic_health(void)
{
    const bool available = nest_audio_source_is_available(NEST_AUDIO_SOURCE_MIC);

    if (!available) {
        nest_rhythm_phase_set_mic_health(NEST_RHYTHM_MIC_UNAVAILABLE);
        return;
    }

    if (nest_audio_source_current() == NEST_AUDIO_SOURCE_MIC) {
        s_mic_refusals = 0u;
        nest_rhythm_phase_set_mic_health(NEST_RHYTHM_MIC_OK);
        return;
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
        ESP_LOGI(TAG, "microphone requested, owner now %s",
                 nest_audio_source_name(nest_audio_source_current()));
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

    ESP_LOGI(TAG,
             "diag phase=%s audio=%s mic=%s fly=%s/%s e=%.2f res=%u "
             "frames=%u bpm=%.1f conf=%.2f butterflies=%u owner=%s",
             s_have_phase ? nest_rhythm_phase_state_name(s_phase_out.state) : "-",
             s_have_phase ? nest_rhythm_phase_audio_name(s_phase_out.audio) : "-",
             nest_rhythm_phase_mic_name(nest_rhythm_phase_mic_health()),
             nest_rhythm_flight_state_name(pose.state),
             nest_rhythm_flight_path_name(pose.path),
             (double)s_phase_out.energy01,
             (unsigned)s_phase_out.resonance_permille,
             (unsigned)s_beat_frames_total, (double)s_frame.bpm,
             (double)s_frame.confidence, (unsigned)s_butterfly_count,
             nest_audio_source_name(nest_audio_source_current()));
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
        lv_obj_set_style_img_recolor(img, lv_color_make(0x9A, 0x9A, 0xA2), 0);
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
        s_breath_period_ms = (float)BREATH_FALLBACK_MS;
        s_breath_amplitude = CORE_REST_AMPLITUDE;
    }
    nest_rhythm_phase_note_exit(false);

    if (s_ui.timer) {
        lv_timer_resume(s_ui.timer);
    }
    /* The room listens to the room it is standing in, so entering it asks the
     * arbiter for the microphone. The request is non-blocking on purpose
     * (nest_audio_source.h): starting capture is the arbiter task's business,
     * and page entry can be running on the LVGL task. */
    const esp_err_t mic_requested =
        NEST_AUDIO_SOURCE_REQUEST(NEST_AUDIO_SOURCE_MIC);
    ESP_LOGI(TAG, "entered (continuing): butterflies=%u mic_request=%s owner=%s",
             (unsigned)count_butterflies(), esp_err_to_name(mic_requested),
             nest_audio_source_name(nest_audio_source_current()));
}

void nest_world_rhythm_exit(void)
{
    if (s_ui.timer) {
        lv_timer_pause(s_ui.timer);
    }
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
