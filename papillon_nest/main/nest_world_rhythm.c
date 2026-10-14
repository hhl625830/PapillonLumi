#include "nest_world_rhythm.h"

/* L3 UI / WORLD - RHYTHM (manual §8).
 *
 * Reads like a specification because most of it is one. The five states, the
 * numbering, the 1-vs-many transport split, the tap rule and the two holds are
 * all manual text, and the comments below quote the section they come from
 * rather than paraphrasing it.
 *
 * What is a placeholder, and is marked as one: everything §19.2 H4 defers. The
 * H4 block is kept together at the top so the later measurement pass is a table
 * edit, and so a reader can see in one glance which numbers are a decision and
 * which are a guess.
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

#define TAG "nest_rhythm"

#define PI_F 3.14159265358979323846f

#define SCREEN_CENTER_PX 180

/* Manual §2 / device tokens: the safe circle is r <= 168 (12 px inside the
 * 180 px glass). Every butterfly below is placed against that, not the glass. */
#define SAFE_R_MAX_PX 168

/* ------------------------------------------------------------------
 * The composition (manual §8.5.1, proposed 2026-10-03)
 *
 * One colour butterfly in the centre - the room, the thing that is listening -
 * and nine white butterflies settled around it, each at its own angle and each
 * turned a little differently, the way a group of butterflies actually rests
 * rather than the way a chart draws them.
 *
 * What this deliberately does NOT do, because the manual rules it out:
 *   - no numbers. §5.4: "01-09 is a system identity, not default UI
 *     information". The numbers exist in the protocol, not on the glass.
 *   - no state caption. §8.6 freezes the five technical states as states and
 *     says their visual form is verified later. Printing LISTENING on the
 *     screen would ship the state machine's internal vocabulary as if it were a
 *     product. The states are for the log; the glass shows the room.
 *   - no even ring, no grid, no nine fixed slots. §5.3: "a nine-grid, a
 *     circular menu, or nine fixed buttons are not adopted. Size, halo,
 *     motion, breathing and position are all spatial language."
 * ------------------------------------------------------------------ */

/* The centre butterfly: 200 px of artwork shown at 120 px. 120 px puts its
 * furthest corner 85 px from the centre, leaving room for the innermost white
 * butterfly without collision. LVGL zoom is 0..256 against the source size. */
#define CENTER_ZOOM 154
#define CENTER_SIZE_PX 120

/* The white butterflies: 128 px of artwork shown at 32 px. */
#define SLOT_ZOOM 64
#define SLOT_SIZE_PX 32

/* Both SIZE_PX values are handed to lv_obj_set_size(), and that is load-bearing
 * rather than cosmetic. lv_image declares LV_SIZE_CONTENT and its self-size
 * callback reports the SOURCE size, so lv_image_set_scale() changes what gets
 * drawn without changing the box: a 128 px source at 0.25 scale still owns a
 * 128x128 box, and a 200 px source at 0.6 still owns 200x200. Nine of those
 * boxes on a ring overlap into more than the whole 360x360 glass, and since
 * render() moves all nine every frame, the panel was repainting itself end to
 * end at 7.5 fps. Pinning each box to what is actually drawn cuts the
 * invalidated area by 16x for the slots and by ~2.8x for the centre. */

/* Row ④: how each butterfly is tilted where it rests. Tenths of a degree for
 * lv_img_set_angle(). A butterfly at rest is not square to the screen, and
 * giving each one a different tilt is most of what makes the group read as
 * alive rather than as a row of pins.
 *
 * WHERE each one rests is not here any more. It moved to nest_rhythm_layout.c,
 * which owned a second - different, and never drawn - copy of these nine points
 * until 2026-10-05. Keeping the tilt here is deliberate: it is a drawing
 * decision, whereas the roost is geometry the manual freezes. */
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

/* Row ⑧: move one white butterfly to where `drift_ms` of drift puts it.
 *
 * The layout module owns the geometry and answers in absolute screen
 * coordinates; LVGL wants the top-left of a 32 px image, so half a butterfly
 * comes off each axis here. Both worlds talk about the same butterfly only
 * because this subtraction lives in exactly one place.
 *
 * A NULL object is not an error worth reporting: the nine images exist for the
 * life of the world, and this function is called from create before every one
 * of them is assigned. */
static void place_butterfly(lv_obj_t *img, uint8_t slot, uint32_t drift_ms)
{
    if (img == NULL) {
        return;
    }
    nest_rhythm_point_t roost;
    if (!nest_rhythm_layout_at(slot, drift_ms, &roost)) {
        return;
    }
    /* The image object keeps the source's 128 px box; SLOT_ZOOM only scales
     * what is drawn INSIDE that box, around its centre. lv_obj_set_pos() moves
     * the box itself, so "roost minus half the visible butterfly" parked every
     * box 48 px up-left of its roost and drew every butterfly 48 px down-right
     * of where the layout table says. The old hand-tuned table hid this by
     * being eyeballed ~45 px inward on the bench; a geometry-derived table
     * does not, and the whole ring visibly sagged toward the bottom-right.
     *
     * The box is centred on the page once at creation (lv_obj_center, same as
     * the centre butterfly), and the roost is applied as a translation from
     * the page centre. That is correct for any source size or zoom, and it is
     * the convention the boot butterflies already use (set_image_position()). */
    lv_obj_set_style_translate_x(img, roost.x - NEST_RHYTHM_LAYOUT_CENTER_X_PX, 0);
    lv_obj_set_style_translate_y(img, roost.y - NEST_RHYTHM_LAYOUT_CENTER_Y_PX, 0);
}

/* An unconnected butterfly is present but withheld: 32 % opacity, so you can
 * see the room has room for more without drawing an empty placeholder. Faded
 * to nothing it would be gone, and drawn grey it would be a control. This is
 * the only encoding of connection state on the glass - there is no row of
 * numbers to count. */
#define SLOT_IDLE_OPA 82 /* LV_OPA_COVER is 255; 82/255 ~= 0.32 */

/* ------------------------------------------------------------------
 * H4 - visual mapping (design frozen per T28, 2026-10-13).
 *
 * §19.2 H4 was "deferred until prototype measurement". T26 (2026-10-12)
 * opened the real microphone and T28 (2026-10-13) turned the measured
 * distribution into the concrete curves below. These are the first tuned
 * values, to be re-verified on a real room via the T28 acceptance checks
 * before the manual §19.2 is re-opened by team-lead.
 *
 * What this block now does that the placeholder did not (T28 H4-1..H4-4):
 *   - energy -> activity uses an AGC (relative noise-floor gate + adaptive
 *     peak gain) instead of a hard 0.02 full scale, so a quiet and a loud room
 *     both land in a visible range;
 *   - the beat engine's onset is consumed as a short visual pulse;
 *   - the breathing follows the tempo and phase drives a group "cohesion"
 *     pulse, turning group_sync from 0/255 into a continuous value;
 *   - the 5 s hold becomes an ending ritual (disperse + fade to white, stays
 *     on RHYTHM), implemented in nest_world_rhythm_hold().
 * ------------------------------------------------------------------ */

/* H4 runtime state - declared here so activity_from_energy() can see s_agc_gain.
 * Reset on enter/exit (see nest_world_rhythm_enter / _exit). */
static float   s_agc_running_peak;   /* asymmetric peak of smoothed_energy */
static float   s_agc_gain;           /* current AGC gain */
static bool    s_agc_init;
static float   s_noise_floor;        /* room ambient, from nest_beat_stats */
static int64_t s_onset_start_ms;     /* last reported onset, or far past */
static int64_t s_phase_pulse_start_ms;
static float   s_phase_prev;         /* previous frame.phase for wrap detect */
static float   s_breath_period_ms;   /* eased breathing period, ms (H4-3) */
static bool    s_ritual_active;
static int64_t s_ritual_start_ms;
static nest_rhythm_state_t s_ritual_prior_state;

/* H4-1: adaptive gain control ---------------------------------------
 * The placeholder conflated "is there sound" and "how loud". The gate answers
 * the first relative to the room's own noise floor (not a fixed 0.003), and the
 * gain answers the second relative to the room's own recent peak (not 0.02). */
#define K_LISTEN 3.0f
#define AGC_PEAK_ALPHA_UP   0.0267f   /* TICK_PERIOD_MS(80) / 3000 ms attack */
#define AGC_PEAK_ALPHA_DOWN 0.0100f   /* TICK_PERIOD_MS(80) / 8000 ms release */
#define AGC_GAIN_MIN 0.5f
/* Real music energy is ~0.0015-0.019 of int16 full scale (T28 §1.1). The
 * placeholder's GAIN_MAX 8 left the butterflies pinned near 30/255; 64 lets a
 * loud room actually breathe. Candidate - confirm on a real room (T28 AC-1/2). */
#define AGC_GAIN_MAX 64.0f
#define AGC_TARGET_PEAK 0.85f

/* H4-2: onset pulse -------------------------------------------------- */
#define ONSET_ATTACK_MS 80
#define ONSET_TAU_MS 120
#define ONSET_CENTER_GAIN 0.12f
#define ONSET_SLOT_GAIN 0.06f

/* H4-3: tempo + phase ------------------------------------------------ */
#define BREATH_EASE_PER_TICK 0.10f
#define BREATH_FALLBACK_MS 4000
#define PHASE_PULSE_GAIN 0.08f
#define PHASE_PULSE_MS 90

/* H4-4: ending ritual ------------------------------------------------ */
#define HOLD_RITUAL_MS 5000           /* T28 §4.4: 3 s exit, 5 s ritual */
#define RITUAL_TOTAL_MS 2400
#define RITUAL_DISPERSE_MS 1800
#define RITUAL_RESET_MS 600
#define RITUAL_CANCEL_MS 1000         /* TAP inside this window cancels */
#define RITUAL_EXPAND 1.8f

/* Activity 0..255 from the AGC (T28 H4-1). The gate and gain are refreshed
 * once per tick by update_beat_stats(); this only applies the perceptual sqrt
 * so the quiet end stays visible. */
static uint8_t activity_from_energy(float energy)
{
    if (energy <= 0.0f) {
        return 0;
    }
    float nx = energy * s_agc_gain;
    if (nx > 1.0f) {
        nx = 1.0f;
    }
    return (uint8_t)(sqrtf(nx) * 255.0f);
}

/* Confidence the beat engine must reach before the room is called RESONANCE.
 * The engine already decides what counts as a tempo; this only decides how
 * sure the room must be before the butterflies move as one. */
#define H4_RESONANCE_CONFIDENCE 0.6f

/* Manual §8.8: HOLD 3 s leaves for MUSIC. HOLD 5 s is a different, ending
 * ritual (§8.8) whose animation is explicitly not frozen - see the note on
 * nest_world_rhythm_hold(). */
#define HOLD_EXIT_MS 3000
/* A press only counts as a hold if it stays put: sliding away is a swipe, and
 * swiping off RHYTHM must not fire the exit by accident. Matches the tap
 * slop already used in app_main. */
#define HOLD_SLOP_PX 22

/* 40 -> 80: nine white butterflies are drawn through LVGL's transform path
 * (resting tilt + source zoom), so a frame costs ~87 ms on the software
 * renderer even with the box fix. Demanding 25 fps only saturated the LVGL
 * task - delivered a jittery 11 fps - and starved BLE. 12.5 fps is a regular
 * cadence for a slow drift, frees half the CPU, and reads the same: a butterfly
 * crossing a 300 px orbit in 12 s still looks like a butterfly crossing a 300
 * px orbit in 12 s, regardless of how many frames the renderer drew for it. */
#define TICK_PERIOD_MS 80

/* ------------------------------------------------------------------
 * Objects
 * ------------------------------------------------------------------ */

typedef struct {
    lv_obj_t *root;

    /* The single colour butterfly in the centre (the room, the host). */
    lv_obj_t *center_butterfly;

    /* Nine white butterflies on a ring, one slot each (§8.1: count and
     * numbering both live here). A slot is an lv_image recolorable to show
     * connected / in-progress / unconnected. */
    lv_obj_t *slots[NEST_RHYTHM_NUMBER_MAX];

    lv_timer_t *timer;
} rhythm_ui_t;

static rhythm_ui_t s_ui;

/* ------------------------------------------------------------------
 * State
 * ------------------------------------------------------------------ */

static nest_rhythm_state_t s_state = NEST_RHYTHM_STATE_IDLE;

/* The beat seam. Written by the producer, consumed by our own timer on the LVGL
 * task; a plain struct copy is enough because a torn read would only cost one
 * frame of a value that is itself a snapshot. */
static nest_beat_frame_t s_incoming;
static bool              s_have_frame;

/* The last frame we actually consumed, for the response and for phase. */
static nest_beat_frame_t s_frame;
static bool              s_have_consumed;

/* Manual §8.7: a tap interrupts the current resonance and re-focuses. The
 * interruption is a short-lived flag rather than a state, because the manual
 * describes an interruption, not a new resting state. */
static bool     s_interrupted;
static int64_t  s_interrupt_until_ms;

/* Manual §8.8: the hold fills over three seconds. Progress is kept in permille
 * so it is resolution-independent, exactly as the page transition context is. */
static bool    s_holding;
static int64_t s_hold_started_ms;
static int32_t s_hold_permille;

/* §8.1: this world owns connection state for the butterflies. Counted from the
 * device store rather than tracked separately, so there is one truth. */
static uint8_t s_butterfly_count;

/* §8.8: the world asks to be left, and app_main does it. See the note on
 * release_and_leave() for why this is a flag and not a page call. */
static bool s_exit_requested;

/* The centre butterfly's breath, in frames since the last full breath. See
 * render() for why this counts frames rather than milliseconds. */
static int32_t s_breath_phase;

/* Row ⑧ drift clock. Reset on entry rather than read from the monotonic clock
 * directly, for two reasons: RHYTHM is the one world that never sleeps (S1), so
 * elapsed time here has no natural ceiling, and int64 -> uint32 narrowing is a
 * thing to do deliberately once per visit rather than once per frame. The layout
 * handles any value, but a counter that starts at zero each visit stays easy to
 * reason about in logs. */
static int64_t s_layout_origin_ms;

static int64_t now_ms(void);

static void set_state(nest_rhythm_state_t next);
static void render(void);
static void release_and_leave(void);
static void enter_listening(void);

/* T28 H4 helpers, declared before use. */
static void update_beat_stats(void);
static float onset_envelope_ms(int32_t dt);
static float phase_envelope_ms(int32_t dt);
static void start_ritual(void);
static void render_ritual(int64_t now);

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


/* How many butterflies are usable right now. §8.1 makes the count this world's
 * business, and §8.4 splits the transport on it, so the render and the response
 * must both read the same number. */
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
 * State transitions (manual §8.6)
 * ------------------------------------------------------------------ */

static void set_state(nest_rhythm_state_t next)
{
    if (s_state == next) {
        return;
    }
    /* Copied before the write: nest_world_rhythm_state_name() reads s_state,
     * so calling it after the assignment would log the same name twice. A GCC
     * statement expression would be tidier but is not standard C, and this file
     * is built with -Werror under -std=c11. */
    const char *from_name = nest_world_rhythm_state_name();
    s_state = next;
    ESP_LOGI(TAG, "state %s -> %s", from_name, nest_world_rhythm_state_name());
}

/* §8.6 LISTENING is entered on arrival and left for BEAT once a tempo is
 * actually locked. Silence therefore parks the world in LISTENING forever,
 * which is the honest state - §8.6 has no "nothing is happening" state, and
 * inventing one would be reading a product decision into a frozen list. */
static void enter_listening(void)
{
    s_have_consumed = false;
    set_state(NEST_RHYTHM_STATE_LISTENING);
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

static void advance_states(void)
{
    if (!s_have_consumed) {
        return;
    }

    /* §8.7: the interruption suspends the escalation for its moment rather
     * than reversing it. The manual says a tap re-focuses, not that it undoes
     * the beat. */
    const int64_t now = now_ms();
    const bool interrupted = s_interrupted && (now < s_interrupt_until_ms);

    if (s_state == NEST_RHYTHM_STATE_LISTENING) {
        /* Only a locked tempo promotes the world past LISTENING. A loud room
         * with no beat in it is still LISTENING. The energy gate is now relative
         * to the room's own noise floor (T28 H4-1), so a quiet room and a loud
         * room both start following the beat once it is audible above the hum. */
        if (s_frame.bpm > 0.0f && s_frame.confidence > 0.0f &&
            s_frame.energy >= K_LISTEN * s_noise_floor && !interrupted) {
            set_state(NEST_RHYTHM_STATE_BEAT);
        }
        return;
    }

    if (s_state == NEST_RHYTHM_STATE_BEAT) {
        /* RESONANCE is the shared state: the world and the butterflies moving
         * together. Entering it needs a confidence the beat engine actually
         * reports, not a threshold invented here - nest_beat already decides
         * what counts as a tempo, and a second opinion would only disagree. */
        if (s_frame.confidence >= H4_RESONANCE_CONFIDENCE && !interrupted) {
            set_state(NEST_RHYTHM_STATE_RESONANCE);
        }
        return;
    }

    if (s_state == NEST_RHYTHM_STATE_RESONANCE) {
        /* The tempo is lost, so the shared rhythm is over. Drop back to BEAT
         * rather than to LISTENING: the world is still following a beat that
         * briefly went missing, and yanking it back to "listening" on a single
         * dropped frame would make the whole page flinch. */
        if (s_frame.bpm <= 0.0f) {
            set_state(NEST_RHYTHM_STATE_BEAT);
        }
    }
}
/* ------------------------------------------------------------------
 * T28 H4 helpers
 * ------------------------------------------------------------------ */

/* H4-1: refresh the AGC gate and gain from the beat engine's own stats. Called
 * once per tick, before advance_states(), so both the LISTENING gate and the
 * activity curve see the same numbers. Cheap: one stats snapshot. */
static void update_beat_stats(void)
{
    nest_beat_stats_t stats;
    if (!nest_beat_stats(&stats)) {
        return;
    }
    s_noise_floor = stats.noise_floor;

    const float se = stats.smoothed_energy;
    if (!s_agc_init) {
        s_agc_running_peak = (se > 1e-6f) ? se : 1e-6f;
        s_agc_init = true;
    } else if (se > s_agc_running_peak) {
        s_agc_running_peak += (se - s_agc_running_peak) * AGC_PEAK_ALPHA_UP;
    } else {
        s_agc_running_peak += (se - s_agc_running_peak) * AGC_PEAK_ALPHA_DOWN;
    }
    if (s_agc_running_peak < 1e-6f) {
        s_agc_running_peak = 1e-6f;
    }
    float gain = AGC_TARGET_PEAK / s_agc_running_peak;
    if (gain < AGC_GAIN_MIN) {
        gain = AGC_GAIN_MIN;
    } else if (gain > AGC_GAIN_MAX) {
        gain = AGC_GAIN_MAX;
    }
    s_agc_gain = gain;
}

/* H4-2: onset envelope. 0 -> 1 over ONSET_ATTACK_MS, then exponential decay
 * (tau ONSET_TAU_MS). Returns 0 once well past the event. */
static float onset_envelope_ms(int32_t dt)
{
    if (dt < 0 || dt > 600) {
        return 0.0f;
    }
    if (dt < (int32_t)ONSET_ATTACK_MS) {
        return (float)dt / (float)ONSET_ATTACK_MS;
    }
    const float k = (float)(dt - (int32_t)ONSET_ATTACK_MS) / (float)ONSET_TAU_MS;
    return expf(-k);
}

/* H4-3: phase cohesion envelope. A beat boundary fires it; it decays over
 * PHASE_PULSE_MS. */
static float phase_envelope_ms(int32_t dt)
{
    if (dt < 0 || dt > (int32_t)PHASE_PULSE_MS * 3) {
        return 0.0f;
    }
    return expf(-(float)dt / (float)PHASE_PULSE_MS);
}

static void render(void)
{
    if (!s_ui.center_butterfly) {
        return;
    }

    const int64_t now = now_ms();

    /* The ending ritual owns the whole screen while it runs (T28 H4-4). */
    if (s_ritual_active) {
        render_ritual(now);
        return;
    }

    /* --- connection (manual §8.1 items 4, 5, 6) ------------------------ */
    /* The count comes from the device store rather than from a local tally, so
     * there is exactly one truth about how many butterflies are present. */
    s_butterfly_count = count_butterflies();

    /* A butterfly is present or it is not, and presence is the whole of
     * §8.1's "connection state confirmation". The connected ones are drawn at
     * full opacity, the rest at SLOT_IDLE_OPA: present in the room, not yet
     * arrived. This is the only place connection state reaches the glass, and
     * it needs no number to be read. */
    for (uint8_t i = 0; i < NEST_RHYTHM_NUMBER_MAX; ++i) {
        const bool connected = (i < s_butterfly_count);
        const lv_opa_t target = connected ? LV_OPA_COVER : (lv_opa_t)SLOT_IDLE_OPA;
        if (s_ui.slots[i] && lv_obj_get_style_img_opa(s_ui.slots[i], 0) != target) {
            lv_obj_set_style_img_opa(s_ui.slots[i], target, 0);
        }
    }

    /* --- row ⑧: the roosts drift (manual §8.5.2) ---------------------- */
    /* Every butterfly moves on its own clock, so the room is never still and
     * never moves as one thing. This runs each frame rather than as an LVGL
     * animation on purpose: nine independent infinite animations would each need
     * their own phase held somewhere, and this way the phase has one owner - the
     * layout module, which is also the only place the geometry is stated.
     *
     * The amplitude is small enough that each butterfly stays in its own sector
     * of the glass, which row ⑦ depends on: position is how you tell 03 from 08,
     * because no number is printed anywhere. */
    if (s_layout_origin_ms != 0) {
        const uint32_t drift_ms = (uint32_t)(now - s_layout_origin_ms);
        for (uint8_t i = 0; i < NEST_RHYTHM_NUMBER_MAX; ++i) {
            place_butterfly(s_ui.slots[i], i, drift_ms);
        }
    }

    /* --- the room's breath, onset pulse and phase cohesion ----------- */
    /* The breath is the one motion that runs with no audio. Its depth is now
     * driven by the AGC activity (T28 H4-1) rather than raw energy, so a quietly
     * playing room still breathes visibly, and its period follows the tempo
     * (T28 H4-3) so the room and the butterflies share one clock. The phase
     * counter is in ticks; the period is converted from ms to ticks for the wrap. */
    const float breath_target_ms = (s_have_consumed && s_frame.bpm > 0.0f)
                                       ? (60000.0f / s_frame.bpm)
                                       : (float)BREATH_FALLBACK_MS;
    s_breath_period_ms += (breath_target_ms - s_breath_period_ms) * BREATH_EASE_PER_TICK;
    const float breath_ticks = s_breath_period_ms / (float)TICK_PERIOD_MS;
    s_breath_phase += 1;
    if ((float)s_breath_phase >= breath_ticks) {
        s_breath_phase = 0;
    }
    const float t = (float)s_breath_phase / breath_ticks;
    const float swell = 0.5f - 0.5f * cosf(t * 2.0f * PI_F);

    /* Activity 0..1 from the AGC - this is what makes the breath loudness-aware. */
    const float act01 = s_have_consumed ? ((float)activity_from_energy(s_frame.energy) / 255.0f) : 0.0f;
    const float depth = 0.04f + 0.18f * act01;

    /* Onset pulse (T28 H4-2): arm on a newly reported onset, then decay. */
    if (s_have_consumed && s_frame.onset) {
        s_onset_start_ms = now;
    }
    const float onset_env = onset_envelope_ms((int32_t)(now - s_onset_start_ms));

    /* Phase cohesion pulse (T28 H4-3): a beat boundary (phase wrap) pulses the
     * whole group together, scaled by confidence. */
    float phase_env = 0.0f;
    if (s_have_consumed && s_frame.bpm > 0.0f) {
        if (s_phase_prev >= 0.0f && s_frame.phase < s_phase_prev) {
            s_phase_pulse_start_ms = now;
        }
        s_phase_prev = s_frame.phase;
        phase_env = phase_envelope_ms((int32_t)(now - s_phase_pulse_start_ms));
    }
    const float cohesion = (s_state == NEST_RHYTHM_STATE_RESONANCE)
                               ? s_frame.confidence
                               : (s_have_consumed ? s_frame.confidence * 0.5f : 0.0f);

    /* Centre butterfly: breath * onset * phase. */
    float center_scale = (float)CENTER_ZOOM * (1.0f - depth * swell);
    center_scale *= (1.0f + ONSET_CENTER_GAIN * onset_env);
    center_scale *= (1.0f + PHASE_PULSE_GAIN * cohesion * phase_env);
    int32_t czoom = (int32_t)center_scale;
    if (czoom < 40) czoom = 40;
    lv_image_set_scale(s_ui.center_butterfly, czoom);

    /* White butterflies: a shared scale bump from onset + phase cohesion, so the
     * group reads as one thing being pushed by the beat. */
    const float slot_bump = 1.0f + ONSET_SLOT_GAIN * onset_env + PHASE_PULSE_GAIN * cohesion * phase_env;
    const int32_t szoom = (int32_t)((float)SLOT_ZOOM * slot_bump);
    for (uint8_t i = 0; i < NEST_RHYTHM_NUMBER_MAX; ++i) {
        if (s_ui.slots[i]) {
            lv_image_set_scale(s_ui.slots[i], szoom);
        }
    }

    /* --- the hold (manual §8.8) ---------------------------------------- */
    /* A hold is a transition, not a resting state, so it is drawn on the room
     * itself rather than on a progress bar: the breath deepens and the
     * butterflies hold still, which reads as "finishing" without a ring
     * filling up. */
    if (s_holding) {
        const int32_t elapsed = (int32_t)(now - s_hold_started_ms);
        s_hold_permille = elapsed * 1000 / HOLD_EXIT_MS;
        if (s_hold_permille > 1000) {
            s_hold_permille = 1000;
        }
    } else if (s_hold_permille != 0) {
        s_hold_permille = 0;
    }

    /* The hold shows as the room dimming, which is the one thing that reads as
     * "this is finishing" without a progress bar. The breath is suppressed while
     * it runs: a hold that kept breathing would look like nothing was
     * happening, and the whole point of the three seconds is that the user can
     * see it counting. */
    if (s_holding) {
        const int32_t dim = LV_OPA_COVER - (s_hold_permille * (LV_OPA_COVER - 140)) / 1000;
        lv_obj_set_style_img_opa(s_ui.center_butterfly, (lv_opa_t)dim, 0);
    } else {
        lv_obj_set_style_img_opa(s_ui.center_butterfly, LV_OPA_COVER, 0);
        /* undo any ritual recolor left over from a cancelled ritual */
        lv_obj_set_style_img_recolor_opa(s_ui.center_butterfly, 0, 0);
    }
}

/* Manual §8.1 item 7: the butterflies follow the room together. The response is
 * pushed from here rather than by a separate task, for two reasons that are the
 * same reason: the world already ticks at 25 Hz, and a beat is not worth a task
 * of its own. nest_effect throttles and owns the transport, so this stays a
 * description of intent rather than a wire operation.
 *
 * The response is skipped before the first frame arrives - there is nothing to
 * describe yet, and a zeroed response would read as "the room is silent", which
 * is a different statement from "nothing has been heard". */
static void push_response(void)
{
    butterfly_response_t response;
    if (!nest_world_rhythm_response(&response)) {
        return;
    }
    (void)nest_effect_apply_response(&response);
}

/*
 * Where the beat detector's output reaches the world.
 *
 * pop(), not latest(): latest() hands back the same frame on every call, and
 * this world advances its state machine on arrival, so re-feeding one frame
 * would re-trigger the same transition on every tick. Draining instead means
 * the newest frame wins and the queue cannot back up behind a slow tick.
 *
 * The world is L3 and nest_beat is L2, so pulling from here is a downward
 * dependency and needs no seam. nest_world_rhythm_set_frame() stays public
 * because the phone-side path (T23 §4) will push frames that did not come
 * from this microphone.
 */
/*
 * Frames pulled from the detector since boot. Diagnostic only - it counts
 * what reached the world, which is what note_rhythm_diag() reports.
 */
static uint32_t s_beat_frames_total;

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

/*
 * Diagnostic window on the listen path.
 *
 * "The butterflies do not react" has two very different causes - capture never
 * started, or capture is running and the detector is not producing anything -
 * and they are indistinguishable from the glass. This prints the two numbers
 * that separate them (frames seen, and the latest frame's energy) on a slow
 * cadence so the console stays readable while a room is being tested.
 *
 * Remove once H4 is frozen; it is a probe, not a feature.
 */
#define RHYTHM_DIAG_PERIOD_MS 2000u

static void note_rhythm_diag(int64_t now)
{
    static int64_t s_last_ms = 0;
    if (s_last_ms != 0 && (now - s_last_ms) < (int64_t)RHYTHM_DIAG_PERIOD_MS) {
        return;
    }
    s_last_ms = now;

    const uint8_t activity = activity_from_energy(s_frame.energy);

    ESP_LOGI(TAG, "diag state=%d frames=%u energy=%.4f bpm=%.1f conf=%.2f act=%u gain=%.1f peak=%.4f butterflies=%u",
             (int)s_state, (unsigned)s_beat_frames_total, (double)s_frame.energy,
             (double)s_frame.bpm, (double)s_frame.confidence, (unsigned)activity,
             (double)s_agc_gain, (double)s_agc_running_peak,
             (unsigned)count_butterflies());
}

static void tick_cb(lv_timer_t *timer)
{
    (void)timer;
    /* The ending ritual owns the screen while it runs (T28 H4-4); the beat
     * queue and response are frozen for its ~2.4 s. */
    if (s_ritual_active) {
        render();
        return;
    }
    pull_beat();
    consume_frame();
    update_beat_stats();
    advance_states();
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
     * order to choose unicast versus broadcast. */
    out->group_mode = (s_butterfly_count <= 1u) ? BUTTERFLY_GROUP_MODE_SOLO
                                                : BUTTERFLY_GROUP_MODE_SWARM;

    /* Energy drives activity, and duration is a hold rather than a release:
     * §8.1 wants the butterflies *following* the room, so the state is
     * continuous and never asks them to let go. */
    /* Scaled by activity_from_energy() rather than straight onto 0..255: a
     * linear map spends its range on loudness the room never reaches, and the
     * butterflies read the room as silent. See the curve above. */
    out->activity = activity_from_energy(s_frame.energy);
    out->duration_ms = 200;
    out->transition_ms = (s_state == NEST_RHYTHM_STATE_RESONANCE) ? 120u : 60u;

    /* The breath is the one visual parameter §9.5 lets RHYTHM share with the
     * other worlds. It follows the eased tempo computed in render() (T28 H4-3),
     * so it is the same period the centre butterfly breathes at. */
    out->breath_period_ms = (uint16_t)s_breath_period_ms;
    out->breath_amplitude = out->activity;

    /* §8.1 item 7: joint rhythm. group_sync is a continuous cohesion 0..255 now
     * (T28 H4-3), not the old 0/255 - the far end reads how tightly the room is
     * locking, not just whether it is. */
    out->group_sync = s_have_consumed ? (uint8_t)(s_frame.confidence * 255.0f) : 0u;
    return true;
}

/* ------------------------------------------------------------------
 * Public interface
 * ------------------------------------------------------------------ */
void nest_world_rhythm_create(lv_obj_t *parent)
{
    memset(&s_ui, 0, sizeof(s_ui));
    s_ui.root = parent;

    /* The room: one colour butterfly in the centre. It is the thing that is
     * listening, so it is the only thing on the page drawn at full scale and
     * the only one that moves on its own. */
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
        /* LVGL 9 names this lv_img_set_angle and takes tenths of a degree. It
         * rotates about the object centre, so the tilt needs the box centred
         * first: place_butterfly() positions by translating from the page
         * centre, which is only correct if the box starts centred - same
         * convention as the centre butterfly and the boot butterflies. */
        lv_obj_center(img);
        lv_img_set_angle(img, s_roost_tilt[i]);
        place_butterfly(img, i, 0U);
        lv_obj_set_style_img_opa(img, SLOT_IDLE_OPA, 0);
        s_ui.slots[i] = img;
    }

    s_ui.timer = lv_timer_create(tick_cb, TICK_PERIOD_MS, NULL);
    lv_timer_pause(s_ui.timer);

    ESP_LOGI(TAG, "world created: centre butterfly + %d white butterflies "
                  "(roosts per §8.5.2 row 2, drifting per row 8)",
             NEST_RHYTHM_NUMBER_MAX);
}

void nest_world_rhythm_enter(void)
{
    enter_listening();
    s_holding = false;
    s_hold_permille = 0;
    /* Reset the H4 runtime so each visit re-calibrates to the room it is in. */
    s_agc_init = false;
    s_agc_running_peak = 1e-6f;
    s_agc_gain = AGC_GAIN_MAX;
    s_noise_floor = 0.0f;
    s_onset_start_ms = -1000000LL;
    s_phase_pulse_start_ms = -1000000LL;
    s_phase_prev = -1.0f;
    s_breath_period_ms = (float)BREATH_FALLBACK_MS;
    s_breath_phase = 0;
    s_ritual_active = false;
    /* Restart the drift rather than letting it run from power-on: each visit to
     * the room begins with the butterflies where the manual draws them. */
    s_layout_origin_ms = now_ms();
    if (s_ui.timer) {
        lv_timer_resume(s_ui.timer);
    }
    /* The room listens to the room it is standing in, so entering it asks the
     * arbiter for the microphone. The request is non-blocking on purpose
     * (nest_audio_source.h): starting capture is the arbiter task's business,
     * and page entry can be running on the LVGL task. */
    (void)NEST_AUDIO_SOURCE_REQUEST(NEST_AUDIO_SOURCE_MIC);
    ESP_LOGI(TAG, "entered: listening, butterflies=%u", (unsigned)count_butterflies());
}

void nest_world_rhythm_exit(void)
{
    if (s_ui.timer) {
        lv_timer_pause(s_ui.timer);
    }
    /* Hand the capture path back. R4: the arbiter owns I2S, so leaving asks
     * for OFF rather than reaching for nest_mic_stop() from here - the same
     * reason the entry above asks instead of starting capture itself. */
    (void)NEST_AUDIO_SOURCE_REQUEST(NEST_AUDIO_SOURCE_OFF);
    /* Leaving the world drops everything it was holding: no timer, no frame,
     * no hold in progress. §8.8 asks for exactly this on the way out, and doing
     * it here means the three ways out (swipe, hold, timeout) cannot diverge. */
    s_have_frame = false;
    s_have_consumed = false;
    s_holding = false;
    s_hold_permille = 0;
    s_interrupted = false;
    s_breath_phase = 0;
    s_ritual_active = false;
    set_state(NEST_RHYTHM_STATE_IDLE);
    ESP_LOGI(TAG, "exited");
}

void nest_world_rhythm_disturb(uint16_t x, uint16_t y)
{
    (void)x;
    (void)y;
    /* T28 H4-4: a TAP inside the first second of the ending ritual cancels it
     * and returns to the resonance in progress (reversible per design). */
    if (s_ritual_active && (now_ms() - s_ritual_start_ms) < (int64_t)RITUAL_CANCEL_MS) {
        ESP_LOGI(TAG, "ritual cancelled by TAP within %d ms", (int)RITUAL_CANCEL_MS);
        s_ritual_active = false;
        return;  /* normal render resumes next tick, restoring the room */
    }
    /* §8.7: a tap interrupts the current resonance and the world re-focuses.
     * It is explicitly not a device command, so nothing is sent. */
    s_interrupted = true;
    s_interrupt_until_ms = now_ms() + 600;
    if (s_state == NEST_RHYTHM_STATE_RESONANCE) {
        ESP_LOGI(TAG, "tap: resonance interrupted, re-focusing");
    }
}

bool nest_world_rhythm_hold(uint32_t held_ms)
{
    if (held_ms < (uint32_t)HOLD_EXIT_MS) {
        return false;            /* < 3 s: just a press, no action */
    }
    if (held_ms < (uint32_t)HOLD_RITUAL_MS) {
        /* Manual §8.8 HOLD 3 s, in full: leave for MUSIC with MIC off, Beat off
         * and the rhythm radio released, and let the SD source come back. */
        ESP_LOGI(TAG, "HOLD 3 s complete -> EXIT to MUSIC");
        release_and_leave();
        return true;
    }
    /* §8.8 HOLD 5 s: the ending ritual (T28 H4-4). It stays on RHYTHM - the
     * butterflies disperse and the central one fades to white, then the world
     * resets to a restful, re-pairable LISTENING. No page change, no release. */
    start_ritual();
    return false;
}

/* Enter the ending ritual. Called from nest_world_rhythm_hold() once the press
 * has been held past HOLD_RITUAL_MS and released. The ritual is driven entirely
 * by render_ritual() on the LVGL task; it sends nothing over the wire. */
static void start_ritual(void)
{
    s_ritual_prior_state = s_state;
    s_ritual_active = true;
    s_ritual_start_ms = now_ms();
    s_holding = false;
    s_hold_permille = 0;
    ESP_LOGI(TAG, "HOLD 5 s complete -> ending ritual (stays on RHYTHM)");
}

/* T28 H4-4: the ending ritual timeline, run from render() while s_ritual_active.
 * Stage A (0..RITUAL_DISPERSE_MS): centre shrinks + fades to white + fades out,
 * the nine butterflies spiral outward and fade. Stage B (rest): the world is
 * restored to a restful LISTENING, ready to re-pair - no page change. */
static void render_ritual(int64_t now)
{
    const int32_t dt = (int32_t)(now - s_ritual_start_ms);
    if (dt >= (int32_t)RITUAL_TOTAL_MS) {
        /* Ritual done: return to a restful, re-pairable RHYTHM. */
        s_ritual_active = false;
        set_state(NEST_RHYTHM_STATE_LISTENING);
        lv_image_set_scale(s_ui.center_butterfly, CENTER_ZOOM);
        lv_obj_set_style_img_opa(s_ui.center_butterfly, LV_OPA_COVER, 0);
        lv_obj_set_style_img_recolor_opa(s_ui.center_butterfly, 0, 0);
        for (uint8_t i = 0; i < NEST_RHYTHM_NUMBER_MAX; ++i) {
            if (!s_ui.slots[i]) {
                continue;
            }
            place_butterfly(s_ui.slots[i], i, (uint32_t)(now - s_layout_origin_ms));
            lv_image_set_scale(s_ui.slots[i], SLOT_ZOOM);
            const bool connected = (i < s_butterfly_count);
            lv_obj_set_style_img_opa(s_ui.slots[i],
                                     connected ? LV_OPA_COVER : (lv_opa_t)SLOT_IDLE_OPA, 0);
            lv_obj_set_style_img_recolor_opa(s_ui.slots[i], 0, 0);
        }
        ESP_LOGI(TAG, "ritual complete -> restful LISTENING, re-pairable");
        return;
    }

    const float af = ((float)dt / (float)RITUAL_DISPERSE_MS) > 1.0f
                         ? 1.0f
                         : ((float)dt / (float)RITUAL_DISPERSE_MS);

    /* Centre: shrink, recolor toward white, fade out. */
    const int32_t czoom = CENTER_ZOOM - (int32_t)((float)(CENTER_ZOOM - 96) * af);
    lv_image_set_scale(s_ui.center_butterfly, czoom);
    lv_obj_set_style_img_opa(s_ui.center_butterfly, (lv_opa_t)(LV_OPA_COVER * (1.0f - af)), 0);
    lv_obj_set_style_img_recolor(s_ui.center_butterfly, lv_color_white(), 0);
    lv_obj_set_style_img_recolor_opa(s_ui.center_butterfly, (lv_opa_t)(LV_OPA_COVER * af), 0);

    /* White butterflies: spiral outward (radial expand about the page centre)
     * and fade. */
    for (uint8_t i = 0; i < NEST_RHYTHM_NUMBER_MAX; ++i) {
        if (!s_ui.slots[i]) {
            continue;
        }
        nest_rhythm_point_t roost;
        if (nest_rhythm_layout_at(i, (uint32_t)(now - s_layout_origin_ms), &roost)) {
            const float dx = (float)(roost.x - NEST_RHYTHM_LAYOUT_CENTER_X_PX);
            const float dy = (float)(roost.y - NEST_RHYTHM_LAYOUT_CENTER_Y_PX);
            const float e = 1.0f + (RITUAL_EXPAND - 1.0f) * af;
            lv_obj_set_style_translate_x(s_ui.slots[i], (int32_t)(dx * e), 0);
            lv_obj_set_style_translate_y(s_ui.slots[i], (int32_t)(dy * e), 0);
        }
        lv_image_set_scale(s_ui.slots[i], (int32_t)((float)SLOT_ZOOM * (1.0f - 0.4f * af)));
        lv_obj_set_style_img_opa(s_ui.slots[i], (lv_opa_t)(LV_OPA_COVER * (1.0f - af)), 0);
    }
}

/* Called by app_main's hold tracking, which owns the press geometry. */
void nest_world_rhythm_hold_begin(void)
{
    s_holding = true;
    s_hold_started_ms = now_ms();
    s_hold_permille = 0;
}

void nest_world_rhythm_hold_end(void)
{
    s_holding = false;
    s_hold_permille = 0;
}

void nest_world_rhythm_set_frame(const nest_beat_frame_t *frame)
{
    if (!frame) {
        return;
    }
    s_incoming = *frame;
    s_have_frame = true;
}

/* The exit sequence (§8.8). Runs on the LVGL task like everything else here,
 * but it does not touch a transport directly: the release is expressed as a
 * response with duration 0, which is the contract's way of saying "let go",
 * and nest_effect decides what that costs on the wire.
 *
 * The page change itself is NOT done here. Page state belongs to
 * nest_page_manager (L4) and a world is L3, so asking for a page from down
 * here would be a dependency pointing the wrong way - the exact violation the
 * layering rules exist to prevent. Instead the world raises a flag and app_main,
 * which already watches page edges on its own loop, acts on it. That also keeps
 * the release and the page change on the same task, in that order. */
static void release_and_leave(void)
{
    set_state(NEST_RHYTHM_STATE_EXIT);

    butterfly_response_t release;
    if (nest_world_rhythm_response(&release)) {
        release.duration_ms = BUTTERFLY_RESPONSE_DURATION_RELEASE_MS;
        (void)nest_effect_apply_response(&release);
    }

    s_exit_requested = true;
}

bool nest_world_rhythm_take_exit_request(void)
{
    const bool requested = s_exit_requested;
    s_exit_requested = false;
    return requested;
}
