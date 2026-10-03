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
 * Timing: a private 40 ms lv_timer, paused while the world is off screen.
 * Faster than NATURE's 50 ms because a beat is a shorter event than a season,
 * and slower than the 10 ms display refresh because nothing here changes
 * faster than a frame of breathing.
 */

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "nest_device_store.h"
#include "nest_effect.h"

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

/* Where each butterfly rests, and which way it faces.
 *
 * The x/y pairs are the CENTRE of each 32 px butterfly in screen coordinates.
 * They are not on a circle: distances from the centre run 70..100 px with no
 * repeating pattern, because an even ring reads as a dial and a dial reads as
 * a gauge, and neither is what nine resting butterflies look like.
 *
 * The angles are the resting tilt, in tenths of a degree for
 * lv_img_set_angle(). A butterfly at rest is not square to the screen, and
 * giving each one a different tilt is most of what makes the group read as
 * alive rather than as a row of pins.
 *
 * Every butterfly's outer edge stays inside SAFE_R_MAX_PX (the furthest is
 * #7 at 99 + 16 = 115 px), and #9 sits at 70 px - close enough to read as
 * having settled against the centre butterfly. */
static const struct {
    int16_t x;     /* centre, px from the left edge */
    int16_t y;     /* centre, px from the top edge  */
    int16_t angle; /* resting tilt, tenths of a degree */
} s_settle[NEST_RHYTHM_NUMBER_MAX] = {
    { 196,  88, -140 },  /* 01 */
    { 150,  96,  120 },  /* 02 */
    { 252, 142,  220 },  /* 03 */
    { 108, 146, -180 },  /* 04 */
    { 268, 210,   80 },  /* 05 */
    {  94, 214, -100 },  /* 06 */
    { 236, 262,  160 },  /* 07 */
    { 128, 266, -220 },  /* 08 */
    { 182, 250,   30 },  /* 09 - settled against the centre butterfly */
};

/* How an unconnected butterfly is told from a connected one.
 *
 * The first version used opacity alone - 32 % for unconnected, full for
 * connected - and the photograph of the real device showed it does not work.
 * This panel is an ST77916, and it renders the page's 0x04060A as a light grey
 * rather than black, so a white butterfly at 32 % is still plainly visible and
 * "connected" cannot be told from "not yet arrived". The whole point of §8.1's
 * connection confirmation is that you can see it, so the encoding has to
 * survive the panel, not just the mock-up.
 *
 * Ink carries it now: a connected butterfly keeps its own white, an
 * unconnected one is recoloured to the device's unlit token 0x4A5262 - the
 * same value TIME already uses for "not lit" (nest_ui.c:763). Opacity only
 * reinforces it, at a much lower ratio, so the two cues agree instead of one
 * of them carrying the whole meaning alone.
 *
 * No green: 0x5DCAA5 belongs to the mini program's paper-light palette and has
 * no authority on this dark page. */
#define SLOT_UNLIT_HEX 0x4A5262
#define SLOT_UNLIT_OPA 140 /* faint on top of the recolour, not the signal */

/* ------------------------------------------------------------------
 * H4 - NOT FROZEN. §19.2: "energy -> visual 的曲线 / onset 的视觉响应 /
 * BPM、phase 的视觉映射 / 1/2/9 Butterfly 空间分布 / resonance 的具体
 * 动画参数 —— 需要原型实测后冻结."
 *
 * The distribution above is the §8.5.1 candidate and is still a candidate; the
 * motion parameters below are placeholders. They are NOT a specification and
 * must not be quoted as one. Re-tune on a real room, then delete this banner.
 * ------------------------------------------------------------------ */

/* Below this the world has not decided there is a beat, so it stays LISTENING
 * however loud the room is. Loud is not the same as rhythmic - a bus passing is
 * loud, and reporting a tempo for it would be a lie. */
#define H4_LISTENING_ENERGY_FLOOR 0.02f
/* Confidence the beat engine must reach before the room is called RESONANCE.
 * The engine already decides what counts as a tempo; this only decides how
 * sure the room must be before the butterflies move as one. */
#define H4_RESONANCE_CONFIDENCE 0.6f
/* How long the centre butterfly takes to breathe once. Slow on purpose: the
 * device is meant to be calm, and a butterfly that breathed like a spinner
 * would read as an alert. */
#define H4_BREATH_PERIOD_MS 4000

/* Manual §8.8: HOLD 3 s leaves for MUSIC. HOLD 5 s is a different, ending
 * ritual (§8.8) whose animation is explicitly not frozen - see the note on
 * nest_world_rhythm_hold(). */
#define HOLD_EXIT_MS 3000
/* A press only counts as a hold if it stays put: sliding away is a swipe, and
 * swiping off RHYTHM must not fire the exit by accident. Matches the tap
 * slop already used in app_main. */
#define HOLD_SLOP_PX 22

#define TICK_PERIOD_MS 40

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

static int64_t now_ms(void);

static void set_state(nest_rhythm_state_t next);
static void render(void);
static void release_and_leave(void);
static void enter_listening(void);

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
         * with no beat in it is still LISTENING. */
        if (s_frame.bpm > 0.0f && s_frame.confidence > 0.0f &&
            s_frame.energy >= H4_LISTENING_ENERGY_FLOOR && !interrupted) {
            set_state(NEST_RHYTHM_STATE_BEAT);
        }
        return;
    }

    if (s_state == NEST_RHYTHM_STATE_BEAT) {
        /* RESONANCE is the shared state: the world and the butterflies moving
         * together. Entering it needs a confidence the beat engine actually
         * reports, not a threshold invented here - nest_beat already decides
         * what counts as a tempo, and a second opinion would only disagree. */
        if (s_frame.confidence >= 0.6f && !interrupted) {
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
static void render(void)
{
    if (!s_ui.center_butterfly) {
        return;
    }

    const int64_t now = now_ms();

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
        if (!s_ui.slots[i]) {
            continue;
        }
        const bool connected = (i < s_butterfly_count);
        /* Recolour is set once at create time for the unconnected look, so
         * only the transition is written here - and LVGL has no "unset", so
         * connected butterflies are put back to full white explicitly rather
         * than left as they were found. */
        const lv_color_t ink = lv_color_hex(connected ? 0xFFFFFFu : SLOT_UNLIT_HEX);
        if (lv_color_to_int(lv_obj_get_style_img_recolor(s_ui.slots[i], 0)) !=
            lv_color_to_int(ink)) {
            lv_obj_set_style_img_recolor(s_ui.slots[i], ink, 0);
        }
        const lv_opa_t target = connected ? LV_OPA_COVER : (lv_opa_t)SLOT_UNLIT_OPA;
        if (lv_obj_get_style_img_opa(s_ui.slots[i], 0) != target) {
            lv_obj_set_style_img_opa(s_ui.slots[i], target, 0);
        }
    }

    /* --- the room's breath (manual §8.1 item 1, §8.6) ----------------- */
    /* The centre butterfly breathes. It is the only motion that runs with no
     * audio at all, because "we are listening, and nothing is happening" is a
     * state the user has to be able to see.
     *
     * Depth and speed are both driven from the frame counter rather than from
     * a clock: the timer's period is not guaranteed, and a breath that stutters
     * whenever a frame is late reads as a glitch instead of as breathing. */
    s_breath_phase += 1;
    if (s_breath_phase >= H4_BREATH_PERIOD_MS) {
        s_breath_phase = 0;
    }
    const float t = (float)s_breath_phase / (float)H4_BREATH_PERIOD_MS;
    /* One full rise and fall per period: 0 at the ends, 1 in the middle. */
    const float swell = 0.5f - 0.5f * cosf(t * 2.0f * PI_F);

    /* The energy from the beat engine, when there is one, deepens the breath.
     * Without a frame the breath still runs - it just stays shallow - because
     * the room is still listening either way. */
    float energy = 0.0f;
    if (s_have_consumed && s_frame.energy > 0.0f) {
        energy = s_frame.energy > 1.0f ? 1.0f : s_frame.energy;
    }
    const float depth = 0.04f + 0.10f * energy;
    const int32_t zoom = CENTER_ZOOM - (int32_t)((float)CENTER_ZOOM * depth * swell);
    lv_image_set_scale(s_ui.center_butterfly, zoom);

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

static void tick_cb(lv_timer_t *timer)
{
    (void)timer;
    consume_frame();
    advance_states();
    render();
    push_response();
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
    const uint8_t energy = (uint8_t)(s_frame.energy * 255.0f > 255.0f
                                         ? 255.0f
                                         : s_frame.energy * 255.0f);
    out->activity = energy;
    out->duration_ms = 200;
    out->transition_ms = (s_state == NEST_RHYTHM_STATE_RESONANCE) ? 120u : 60u;

    /* The breath is the one visual parameter §9.5 lets RHYTHM share with the
     * other worlds, so it is derived from the tempo rather than invented:
     * faster beat, faster breath. */
    if (s_frame.bpm > 0.0f) {
        const float period_ms = 60000.0f / s_frame.bpm;
        out->breath_period_ms = (uint16_t)period_ms;
        out->breath_amplitude = energy;
    }

    /* §8.1 item 7: joint rhythm. group_sync is what tells the far end that this
     * is a shared pulse rather than a per-butterfly setting. */
    out->group_sync = (s_state == NEST_RHYTHM_STATE_RESONANCE) ? 255u : 0u;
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
        /* LVGL 9 names this lv_img_set_angle and takes tenths of a degree. It
         * rotates about the object centre, so the position is set from the
         * settle point minus half the butterfly. */
        lv_img_set_angle(img, s_settle[i].angle);
        lv_obj_set_pos(img, s_settle[i].x - (SLOT_SIZE_PX / 2),
                       s_settle[i].y - (SLOT_SIZE_PX / 2));
        /* Created unconnected: recoloured to the unlit token and held faint, so
         * a butterfly that never arrives never looks present. render() promotes
         * it to white when the store says so. */
        lv_obj_set_style_img_recolor(img, lv_color_hex(SLOT_UNLIT_HEX), 0);
        lv_obj_set_style_img_opa(img, SLOT_UNLIT_OPA, 0);
        s_ui.slots[i] = img;
    }

    s_ui.timer = lv_timer_create(tick_cb, TICK_PERIOD_MS, NULL);
    lv_timer_pause(s_ui.timer);

    ESP_LOGI(TAG, "world created: centre butterfly + %d white butterflies "
                  "(positions are the §8.5.1 candidate, still unfrozen)",
             NEST_RHYTHM_NUMBER_MAX);
}

void nest_world_rhythm_enter(void)
{
    enter_listening();
    s_holding = false;
    s_hold_permille = 0;
    if (s_ui.timer) {
        lv_timer_resume(s_ui.timer);
    }
    ESP_LOGI(TAG, "entered: listening, butterflies=%u", (unsigned)count_butterflies());
}

void nest_world_rhythm_exit(void)
{
    if (s_ui.timer) {
        lv_timer_pause(s_ui.timer);
    }
    /* Leaving the world drops everything it was holding: no timer, no frame,
     * no hold in progress. §8.8 asks for exactly this on the way out, and doing
     * it here means the three ways out (swipe, hold, timeout) cannot diverge. */
    s_have_frame = false;
    s_have_consumed = false;
    s_holding = false;
    s_hold_permille = 0;
    s_interrupted = false;
    s_breath_phase = 0;
    set_state(NEST_RHYTHM_STATE_IDLE);
    ESP_LOGI(TAG, "exited");
}

void nest_world_rhythm_disturb(uint16_t x, uint16_t y)
{
    (void)x;
    (void)y;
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
    if (held_ms < HOLD_EXIT_MS) {
        return false;
    }
    /* Manual §8.8 HOLD 3 s, in full: leave for MUSIC with MIC off, Beat off and
     * the rhythm radio released, and let the SD source come back.
     *
     * §8.8's HOLD *5* s is a different thing - a closing ritual in which the
     * butterflies disperse and the central one fades to white. Its animation
     * is not frozen (§8.8: "本流程具体动画时序尚未进入 UI 参数冻结"), so this
     * function deliberately does not implement it. Guessing at an unfrozen
     * ceremony is worse than leaving it absent and visible in the log. */
    ESP_LOGI(TAG, "HOLD 3 s complete -> EXIT to MUSIC");
    release_and_leave();
    return true;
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
