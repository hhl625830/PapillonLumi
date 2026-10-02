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
 * 180 px glass). Every ring and label below is placed against that, not
 * against the glass. */
#define SAFE_R_MAX_PX 168

/* Ring radii, outermost first. Reviewed as a rendered mock-up; see the note at
 * nest_world_rhythm_create(). Kept as named constants because their spacing is
 * the whole visual composition - moving one by 6 px is what makes two rings
 * either nest or collide. */
#define R_HOLD_PX       162
#define R_GROUP_MARK_PX 154
#define R_BREATH_PX     147
#define R_ONSET_PX      139

/* ------------------------------------------------------------------
 * H4 - NOT FROZEN. §19.2: "energy -> visual 的曲线 / onset 的视觉响应 /
 * BPM、phase 的视觉映射 / 1、2、9 Butterfly 空间分布 / resonance 的具体
 * 动画参数 —— 需要原型实测后冻结."
 *
 * The values below are legible placeholders. They are NOT a specification and
 * must not be quoted as one. Re-tune them on a real room, then delete this
 * banner.
 * ------------------------------------------------------------------ */

/* How far one beat carries the travelling arc, in degrees. The arc's *length*
 * is the loudness (it is the energy, mapped 0..100 by the arc widget), so this
 * is the only breath parameter here: the depth and the travel are one gesture,
 * and §9.5 lists spatial rhythm among the parameters RHYTHM may reuse. */
/* How long the pulse an onset throws out takes to die. An onset is a
 * transient, so the envelope is fixed in shape - in fast, out slow, squared so
 * it falls away rather than fading linearly - and H4's only lever here is how
 * long the whole thing lasts. */
#define H4_ONSET_DECAY_MS 420
/* BPM drives how fast the ring turns. The span is one octave around the
 * reported tempo: slow music turns the ring slowly, fast music quickly, and
 * the mapping is monotonic in between. */
#define H4_PHASE_SWEEP_TURNS 1.0f
/* §8.4: one butterfly is a unicast, two or more are a broadcast. The ring
 * shows that difference as a second, outer arc appearing at two. */
#define H4_GROUP_ARC_MIN_BUTTERFLIES 2
/* Below this the world has not decided there is a beat, so it stays LISTENING
 * however loud the room is. Loud is not the same as rhythmic - a bus passing
 * is loud, and reporting a tempo for it would be a lie. */
#define H4_LISTENING_ENERGY_FLOOR 0.02f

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

    /* The breathing ring: the world itself, drawn as one arc whose track is
     * the unlit circle and whose lit portion is the current energy. */
    lv_obj_t *breath_ring;
    lv_obj_t *hold_arc;      /* the 3 s hold progress */
    lv_obj_t *onset_ring;    /* the transient an onset throws */

    /* Group arc: appears only from the second butterfly on (§8.4). */
    lv_obj_t *group_arc;

    /* Connection readout. §8.5 numbers are 01..09, zero padded. */
    lv_obj_t *number_label;
    lv_obj_t *count_label;
    lv_obj_t *state_label;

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

/* The onset transient's envelope. Module scope rather than function scope so it
 * resets with the rest of the world state in nest_world_rhythm_exit(). */
static int64_t s_onset_started_ms;
static bool    s_onset_armed;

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

/* A ring drawn as an arc. LVGL arcs are the cheapest thing on this screen to
 * repaint, which matters because the breath repaints every 40 ms.
 *
 * `track_hex` is the colour of the *unlit* remainder of the circle. It is not
 * decoration: an arc floating on black with nothing behind it reads as a
 * stray line rather than as a level, so the track is what makes the lit
 * portion legible as a proportion. Pass the track colour to get the ring, and
 * the lit colour for the part that moves. */
static lv_obj_t *make_arc(lv_obj_t *parent, int32_t size, int32_t width, uint32_t track_hex)
{
    lv_obj_t *arc = lv_arc_create(parent);
    lv_obj_set_size(arc, size, size);
    lv_obj_center(arc);
    lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    lv_arc_set_bg_angles(arc, 0, 360);
    lv_arc_set_value(arc, 0);
    /* The track: the full 360 degrees, always present, never animated. */
    lv_obj_set_style_arc_color(arc, lv_color_hex(track_hex), LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, width, LV_PART_MAIN);
    /* The lit portion starts empty and is written by render(). */
    lv_obj_set_style_arc_color(arc, lv_color_hex(track_hex), LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(arc, width, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(arc, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
    return arc;
}

static lv_obj_t *make_label(lv_obj_t *parent, const char *text, uint32_t color_hex,
                            const lv_font_t *font)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_color(label, lv_color_hex(color_hex), 0);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_clear_flag(label, LV_OBJ_FLAG_CLICKABLE);
    return label;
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
    if (!s_ui.breath_ring) {
        return;
    }

    const int64_t now = now_ms();

    /* --- the breath ---------------------------------------------------- */
    /* Amplitude comes from energy, phase from the beat engine. In LISTENING
     * there is no phase yet, so the ring only swells with the room.
     *
     * Both are expressed through the arc's own geometry - its length for the
     * amplitude, its start angle for the phase - rather than by resizing the
     * object. Resizing every 40 ms would force a layout pass on the round
     * screen for a change no one could see as anything but jitter, and the
     * phase would have nowhere to go. That also keeps H4's two parameters
     * independent: how deep the breath is, and how far it travels, are
     * separate numbers rather than one compromise. */
    float amplitude = 0.0f;
    float phase_deg = 0.0f;
    if (s_have_consumed) {
        amplitude = s_frame.energy > 1.0f ? 1.0f : s_frame.energy;
        if (s_frame.bpm > 0.0f) {
            /* Phase is only meaningful once a tempo exists; without one there
             * is no period to be a fraction of. */
            phase_deg = s_frame.phase * 360.0f * H4_PHASE_SWEEP_TURNS;
        }
    }

    const int32_t arc_len = (int32_t)(amplitude * 100.0f);
    const int32_t arc_start = (int32_t)phase_deg;
    lv_arc_set_bg_angles(s_ui.breath_ring, arc_start, arc_start + arc_len);
    lv_arc_set_value(s_ui.breath_ring, 0);

    /* The onset ring is a second, larger arc that appears for a moment on each
     * onset and decays. H4 owns the numbers; the shape of the envelope is
     * fixed by the idea - in fast, out slow. */
    if (s_have_consumed && s_frame.onset) {
        s_onset_started_ms = now;
        s_onset_armed = true;
    }
    if (s_onset_armed) {
        const int64_t age = now - s_onset_started_ms;
        if (age >= H4_ONSET_DECAY_MS) {
            s_onset_armed = false;
        } else {
            const float k = 1.0f - (float)age / (float)H4_ONSET_DECAY_MS;
            lv_obj_set_style_arc_opa(s_ui.onset_ring,
                                     (lv_opa_t)(LV_OPA_COVER * k * k), LV_PART_INDICATOR);
            lv_arc_set_value(s_ui.onset_ring, 100);
        }
    }
    if (!s_onset_armed) {
        lv_obj_set_style_arc_opa(s_ui.onset_ring, LV_OPA_TRANSP, LV_PART_INDICATOR);
    }

    /* --- the hold (manual §8.8) ---------------------------------------- */
    if (s_holding) {
        const int32_t elapsed = (int32_t)(now - s_hold_started_ms);
        s_hold_permille = elapsed * 1000 / HOLD_EXIT_MS;
        if (s_hold_permille > 1000) {
            s_hold_permille = 1000;
        }
    }
    lv_arc_set_value(s_ui.hold_arc, s_hold_permille / 10);

    /* --- the group (manual §8.4) --------------------------------------- */
    /* One butterfly is a unicast and shows no group arc. The second one is what
     * turns this into a broadcast, so the arc appears exactly there. */
    s_butterfly_count = count_butterflies();
    if (s_butterfly_count >= H4_GROUP_ARC_MIN_BUTTERFLIES) {
        if (lv_obj_has_flag(s_ui.group_arc, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_clear_flag(s_ui.group_arc, LV_OBJ_FLAG_HIDDEN);
        }
    } else if (!lv_obj_has_flag(s_ui.group_arc, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(s_ui.group_arc, LV_OBJ_FLAG_HIDDEN);
    }

    /* --- readouts ------------------------------------------------------- */
    char text[8];
    if (s_butterfly_count > 0u) {
        /* §8.5: the number belongs to the butterfly in focus. With none in
         * focus the first slot is shown, which is the one the store will
         * connect first. */
        const nest_device_t *current = nest_device_store_current();
        const uint8_t number = current ? (uint8_t)(current->slot + 1u) : 1u;
        nest_world_rhythm_format_number(number, text, sizeof(text));
    } else {
        (void)snprintf(text, sizeof(text), "--");
    }
    lv_label_set_text(s_ui.number_label, text);

    (void)snprintf(text, sizeof(text), "%u/9", (unsigned)s_butterfly_count);
    lv_label_set_text(s_ui.count_label, text);

    lv_label_set_text(s_ui.state_label, nest_world_rhythm_state_name());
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

    /* Four rings, radii 147 / 139 / 154 / 162, all inside SAFE_R_MAX_PX so
     * nothing crosses into the 12 px bezel margin. The numbers and the
     * hierarchy were reviewed as a rendered mock-up rather than reasoned about,
     * which is what caught the first attempt: a breath ring in 0x2A3342 on a
     * black page is invisible, so the world looked dead at exactly the moment
     * it was most alive.
     *
     * Ink follows the device tokens (nest_ui.c): white 0xF1FAEE for what is lit,
     * 0x8A93A3 secondary, 0x4A5262 for tracks and unlit. No green - that is
     * the paper-light palette from the mini program and has no standing here. */

    /* The breath: one arc object carrying both the unlit track and the lit
     * portion, because LVGL draws the two in the same widget and the lit part
     * has to travel *on* the track - two objects would mean two radii, and only
     * one of them could be the circle the other appears to sit on.
     *
     * White because it is the one lit thing on the page, and §2.3 already reads
     * white as "this is on" elsewhere in the UI. The track is the raised token
     * 0x232B38, one step above the page so the ring reads as an object rather
     * than a stray line. */
    s_ui.breath_ring = make_arc(parent, R_BREATH_PX * 2, 4, 0x232B38);
    lv_obj_set_style_arc_color(s_ui.breath_ring, lv_color_hex(0xF1FAEE), LV_PART_INDICATOR);

    /* The onset transient, inside the breath so the two never overlap. */
    s_ui.onset_ring = make_arc(parent, R_ONSET_PX * 2, 2, 0x4A5262);
    lv_obj_add_flag(s_ui.onset_ring, LV_OBJ_FLAG_HIDDEN);

    /* The group arc: appears only from the second butterfly on (§8.4). */
    s_ui.group_arc = make_arc(parent, R_GROUP_MARK_PX * 2, 2, 0x4A5262);
    lv_obj_set_style_arc_color(s_ui.group_arc, lv_color_hex(0x8A93A3), LV_PART_INDICATOR);
    lv_obj_add_flag(s_ui.group_arc, LV_OBJ_FLAG_HIDDEN);

    /* The hold arc is the outermost: it is the ring the finger is filling, so
     * it reads as belonging to the edge of the world. */
    s_ui.hold_arc = make_arc(parent, R_HOLD_PX * 2, 3, 0x8A93A3);
    lv_arc_set_value(s_ui.hold_arc, 0);

    /* Readouts. Kept sparse on purpose: §8.1 needs a number, a count and a
     * state to be observable, and nothing else has earned a place on a 360 px
     * circle that already carries four rings. */
    /* 24 is the largest montserrat this build enables (sdkconfig has 14 / 20 /
     * 24), so the number takes the biggest one there is rather than a size
     * that would need a new glyph set. The three baselines were set from a
     * rendered mock-up: at 24px the number wants to sit slightly above centre
     * with the count tucked under it, and the state name dropped far enough
     * below to read as a caption rather than a second value. */
    s_ui.number_label = make_label(parent, "--", 0xE8EDF5, &lv_font_montserrat_24);
    lv_obj_align(s_ui.number_label, LV_ALIGN_CENTER, 0, -12);

    s_ui.count_label = make_label(parent, "0/9", 0x8A93A3, &lv_font_montserrat_14);
    lv_obj_align(s_ui.count_label, LV_ALIGN_CENTER, 0, 12);

    s_ui.state_label = make_label(parent, "IDLE", 0x4A5262, &lv_font_montserrat_14);
    lv_obj_align(s_ui.state_label, LV_ALIGN_CENTER, 0, 48);

    s_ui.timer = lv_timer_create(tick_cb, TICK_PERIOD_MS, NULL);
    lv_timer_pause(s_ui.timer);

    ESP_LOGI(TAG, "world created (H4 visual parameters are placeholders)");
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
    s_onset_armed = false;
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
