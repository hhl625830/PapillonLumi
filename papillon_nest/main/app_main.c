#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "nest_ble_central.h"
#include "nest_device_store.h"
#include "nest_effect.h"
#include "nest_espnow.h"
#include "nest_lcd.h"
#include "nest_page_manager.h"
#include "nest_player.h"
#include "nest_radio.h"
#include "nest_radio_coex.h"
#include "nest_rhythm_layout.h"
#include "nest_sd.h"
#include "nest_audio.h"
#include "nest_audio_source.h"
#include "nest_gesture.h"
#include "nest_i2c.h"
#include "nest_imu_probe.h"
#include "nest_imu_qmi8658.h"
#include "nest_mic_probe.h"
#include "nest_motion.h"
#include "nest_saver.h"
#include "nest_selftest.h"
#include "nest_time.h"
#include "nest_transition.h"
#include "sdkconfig.h"
#include "nest_touch.h"
#include "nest_ui.h"
#include "nest_wifi.h"
#include "nest_world_nature.h"
#include "nest_world_rhythm.h"
#include "nest_wifi_prov.h"
#include "nest_ota.h"
#include "nest_ota_http.h"
#include "nest_ota_ui.h"
#include "nest_wifi_ui.h"

static const char *TAG = "papillon_nest";

/* Boot heap trace.
 *
 * The board used to reboot ~3 s after power-up with
 *   ESP_ERROR_CHECK failed: esp_err_t 0x101 (ESP_ERR_NO_MEM) ... esp_timer_create
 * raised from the Wi-Fi/BT coexist layer the moment Wi-Fi reached assoc, so the
 * BOOT animation never got to play. esp_timer_create only fails on allocation
 * failure, i.e. internal DRAM is exhausted at that point.
 *
 * Internal and PSRAM are printed separately because CONFIG_SPIRAM_USE_MALLOC is
 * on: with the threshold now at 1024 (see sdkconfig.defaults - it was 16384
 * until 2026-10-12, when libhelix's ~8.8 KB of decoder structs were measured
 * shattering the internal heap) only allocations <= 1 KB are forced onto
 * internal DRAM. Anything larger a caller wants off internal must ask for
 * MALLOC_CAP_SPIRAM explicitly, which is what nest_mic.c does for its
 * non-DMA staging buffers. `max_blk` matters as much as the total - a
 * fragmented heap fails a small allocation just as readily as a full one. */
static void log_heap(const char *step)
{
    ESP_LOGI(TAG, "heap[%s] internal=%u max_blk=%u dma=%u spiram=%u total=%u", step,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)esp_get_free_heap_size());
}

/* The loop only samples the touch controller now; event dispatch happens on the
 * LVGL task. Keep it quicker than the touch poll gate so sampling is not delayed. */
#define NEST_MAIN_LOOP_PERIOD_MS 5
/* IMU posture sampling. Deliberately decoupled from the loop period: one sample
 * costs two I2C transactions (~1.3 ms at 100 kHz).
 *
 * 20 Hz -> 40 Hz (2026-10-18). For the posture STATE MACHINE 20 Hz was already
 * past diminishing returns - pick-up and put-down are seconds-scale events. The
 * reason to sample faster is the posture VISUAL: the tilt-driven ball on the
 * dial is drawn from these samples, and at 20 Hz a continuous tilt arrived in
 * 50 ms steps that the eye reads as stepping rather than sliding. 40 Hz also
 * sits above the 30 Hz the ball's own timer redraws at, so no redraw reuses a
 * stale sample. */
#define IMU_SAMPLE_PERIOD_MS 25
#define NEST_STATUS_REFRESH_PERIOD_MS 5000
#define NEST_TOUCH_TAP_MAX_PX 22
#define NEST_TOUCH_LONG_PRESS_MS 700

/* The screensaver idle threshold no longer lives here. It moved into
 * nest_saver (NEST_SAVER_IDLE_MS, manual §10.7 S2) because S1/S2 are *policy*:
 * RHYTHM must never sleep and every world times itself, neither of which a
 * single "time since last touch" counter in this file can express. Keeping a
 * second copy here would let the two drift apart silently. */

/* Touch samples are read on the app task (I2C, may block) and handed to the
 * LVGL task through this queue. Dispatching inside an lv_timer means the event
 * handler runs in the LVGL thread already holding the lock, so hit testing and
 * rendering are serialised and a tap can never be lost to lock contention. */
#define NEST_TOUCH_QUEUE_LEN 8
#define NEST_TOUCH_DISPATCH_PERIOD_MS 10

static bool s_brightness_dragging;
static bool s_hue_dragging;
static bool s_swipe_active;

/* HOLD used to be tracked here: §8.8 asked for a 3 s hold to leave RHYTHM for
 * MUSIC, and the touch driver's 700 ms LONG_PRESS was too short to provide it,
 * so the press was timed on this side and handed to the world.
 *
 * It is deleted rather than left unreferenced. T31 §3 cancels HOLD outright -
 * both the 3 s exit and the 5 s ending ritual - because V2.2 Stage 07 rules that
 * page changes in RHYTHM are swipes. A press now arms nothing. */
/* S1/S2/S6 are nest_saver's job now: per-world timers, RHYTHM exempt, playback
 * untouched. This variable only carries dt into the arbiter, so its seed value
 * is deliberately 0 rather than "now" - holding the loop's own clock here too
 * was what allowed the old version to disagree with the arbiter about how long
 * a world had been idle. */
static int64_t s_last_saver_tick_ms;

/* --- W2 (power): the panel is the largest load on this board ---------------
 * nest_saver only ever drew a veil - the backlight stayed at 70 % underneath
 * it for the entire idle period, so a "sleeping" dial was still burning the
 * single biggest budget item on the board. Dim with the veil, restore on
 * wake, and ramp instead of jumping so it reads as the dial going to sleep. */
#define NEST_BACKLIGHT_ACTIVE_PCT     70
/* Saver brightness: dim but not off.
 *
 * REVERTED 2026-10-31: this was briefly 0 % (fully off) alongside
 * nest_lcd_display_sleep(). Together they made the idle dial completely black
 * and, with no repaint queued on wake, looked indistinguishable from a dead
 * panel. 6 % keeps the dial readable while still cutting most of the backlight
 * current - the backlight is the dominant idle cost, not the panel logic. */
#define NEST_BACKLIGHT_SAVER_PCT       6
#define NEST_BACKLIGHT_RAMP_PCT_PER_S 60
static uint8_t s_backlight_pct = NEST_BACKLIGHT_ACTIVE_PCT;
/* The target is written from two tasks: the app task's polling loop and the
 * LVGL task's dispatch-path wake (handle_touch_event). A single aligned byte
 * store is atomic on Xtensa so no lock is needed, but it must not be treated
 * as loop-invariant by the optimiser - hence volatile. */
static volatile uint8_t s_backlight_target_pct = NEST_BACKLIGHT_ACTIVE_PCT;

static void set_backlight_target(uint8_t pct)
{
    s_backlight_target_pct = pct;
}

/* Driven from the 5 ms app loop. LEDC only - it never takes the LVGL lock
 * (AGENTS.md §6: no hardware side effects inside the lock). */
static void drive_backlight_ramp(uint32_t dt_ms)
{
    if (s_backlight_pct == s_backlight_target_pct) {
        return;
    }
    uint32_t step = (dt_ms * NEST_BACKLIGHT_RAMP_PCT_PER_S) / 1000u;
    if (step == 0u) {
        step = 1u;
    }
    if (s_backlight_pct < s_backlight_target_pct) {
        const uint32_t next = (uint32_t)s_backlight_pct + step;
        s_backlight_pct = (next > s_backlight_target_pct) ? s_backlight_target_pct
                                                          : (uint8_t)next;
    } else {
        const uint32_t next = (s_backlight_pct > step)
                                  ? (uint32_t)s_backlight_pct - step
                                  : 0u;
        s_backlight_pct = (next < s_backlight_target_pct) ? s_backlight_target_pct
                                                          : (uint8_t)next;
    }
    nest_lcd_set_backlight(s_backlight_pct);
}
static nest_wifi_state_t s_last_wifi_state = NEST_WIFI_STATE_DISABLED;
/* The coexistence state is watched alongside the driver state because the icon
 * mapping below is edge-triggered on the driver only. A provisioning success
 * writes NVS but does not move the Wi-Fi driver out of IDLE, so without this
 * second edge the icon would stay grey-unprovisioned until the driver happened
 * to change on its own. See the loop. */
static nest_coex_state_t s_last_coex_state = NEST_COEX_IDLE;
/* Last world the audio policy has been reconciled against - see the loop. This
 * is why entering MUSIC is detected as an edge rather than as a poll: asking for
 * the SD source on every 5 ms tick would keep re-posting the same request. */
static nest_page_t s_last_page = NEST_PAGE_TIME;
/* Last butterfly group mode the audio policy reconciled against. A DUET/SWARM
 * group can form (or a butterfly can leave) while the page stays put, and that
 * flips whether the radio may stay stopped (SOLO) or must come back up
 * (non-SOLO, for ESP-NOW). P0-1's set_audio() already handles a same-scope
 * group-mode change, but it is only invoked here - so the group-mode edge must
 * be detected too, not just the page edge. */
static butterfly_group_mode_t s_last_group_mode = BUTTERFLY_GROUP_MODE_SOLO;
static QueueHandle_t s_touch_queue;
static lv_timer_t *s_touch_dispatch_timer;

static uint16_t abs_diff_u16(uint16_t a, uint16_t b)
{
    return a > b ? a - b : b - a;
}

static bool is_tap_release(const nest_touch_event_t *event)
{
    return event && event->duration_ms < NEST_TOUCH_LONG_PRESS_MS &&
           abs_diff_u16(event->x, event->start_x) <= NEST_TOUCH_TAP_MAX_PX &&
           abs_diff_u16(event->y, event->start_y) <= NEST_TOUCH_TAP_MAX_PX;
}

/* Reference distance for a committed swipe. The driver only reports a swipe
 * once it has recognised one, so this is a scale, not a live threshold. */
#define NEST_SWIPE_COMMIT_PX 60

/* Horizontal speed of the gesture, signed, px/s. Estimated from the fields
 * nest_touch already reports - the driver is deliberately left untouched. */
static int32_t swipe_velocity_px_s(const nest_touch_event_t *event)
{
    if (!event || event->duration_ms == 0) {
        return 0;
    }

    const int32_t dx = (int32_t)event->x - (int32_t)event->start_x;
    return dx * 1000 / (int32_t)event->duration_ms;
}

/* How decisively the gesture was committed, 0..1000. */
static int16_t swipe_progress_permille(const nest_touch_event_t *event)
{
    if (!event) {
        return 0;
    }

    int32_t dx = (int32_t)event->x - (int32_t)event->start_x;
    int32_t dy = (int32_t)event->y - (int32_t)event->start_y;
    int32_t distance = dx < 0 ? -dx : dx;
    int32_t abs_dy = dy < 0 ? -dy : dy;
    if (abs_dy > distance) {
        distance = abs_dy;
    }

    int32_t permille = distance * 1000 / NEST_SWIPE_COMMIT_PX;
    if (permille > NEST_PAGE_PROGRESS_PERMILLE_FULL) {
        permille = NEST_PAGE_PROGRESS_PERMILLE_FULL;
    }
    return (int16_t)permille;
}

/* Every world switch goes through the page manager, carrying the gesture that
 * caused it. The manager - not this file - owns the world list and the order. */
static void request_next_page(int8_t direction, const nest_touch_event_t *event)
{
    const nest_transition_direction_t transition_direction =
        direction > 0 ? NEST_TRANSITION_DIR_LEFT : NEST_TRANSITION_DIR_RIGHT;
    const int16_t progress = swipe_progress_permille(event);
    transition_context_t gesture = {
        .from_page = nest_page_manager_get_page(),
        .to_page = nest_page_manager_get_page(), /* manager resolves the target */
        .direction = transition_direction,
        .progress_permille = transition_direction == NEST_TRANSITION_DIR_LEFT
                                 ? (int16_t)-progress
                                 : progress,
        .velocity_px_s = swipe_velocity_px_s(event),
        .phase = NEST_TRANSITION_PHASE_SETTLING,
        .interruptible = true,
    };
    (void)nest_page_manager_request_next_ex(direction, &gesture);
}

/* Batch A moved status requests behind the radio facade but dropped the body
 * of this helper, leaving four call sites undefined. Requests now go through
 * nest_radio so the app layer never reaches into the BLE central directly. */
static void request_status_if_ready(void)
{
    esp_err_t ret = nest_radio_request_current_status();
    if (ret == ESP_OK || ret == ESP_ERR_INVALID_STATE) {
        return;
    }
    ESP_LOGW(TAG, "request current status failed: %s", esp_err_to_name(ret));
}

/* ------------------------------------------------- provisioning session plumbing
 *
 * Ownership, stated once because three modules are involved and the bug this
 * batch fixes was caused by all three half-owning the same thing:
 *
 *   nest_radio_coex   owns the 180 s clock and nothing else. It publishes ONE
 *                     expiry edge; every teardown is a reaction to it.
 *   channel modules     own their radio object (hotspot / advertisement) and get
 *                     told to open or close it.
 *   this file         is the single consumer. It is the only place that runs a
 *                     whole teardown, so the order in the frozen rules
 *                     (stop the channel -> close the panel -> exit the
 *                     provisioning state) exists in exactly one function, and
 *                     "did the window close?" has exactly one answer.
 */

/* S4 / H5-a: suspend the screensaver for the whole of a provisioning session.
 *
 * Wired here and not inside the panel on purpose:
 *   - the panel is one way a session becomes visible, not the only one, and a
 *     suspend that lives inside it would be missed by any session that outlives
 *     or bypasses the panel;
 *   - S4 is a *screensaver* rule and nest_saver is the module that owns it, so
 *     the call belongs to the layer that already arbitrates between the two,
 *     not to a widget that would then be deciding screensaver policy;
 *   - this loop is already the observer of the coex state edge, so there is no
 *     new polling to add.
 *
 * nest_saver_suspend() had no product caller at all before this (only its host
 * test), which is why H5-a's "pause the screensaver during provisioning" was a
 * requirement on paper and not a behaviour on hardware. */
static bool s_saver_suspended;

static void reconcile_screensaver_suspension(void)
{
    const bool wanted = nest_wifi_ui_is_open() || nest_radio_coex_state() == NEST_COEX_PROVISIONING;
    if (wanted == s_saver_suspended) {
        return;
    }
    s_saver_suspended = wanted;
    nest_saver_suspend(wanted);
    ESP_LOGI(TAG, "screensaver %s (provisioning)", wanted ? "suspended" : "resumed");
}

/* Timeout: the one place the three teardown steps happen together.
 *
 * The panel is NOT closed here - §2.1 forbids it, and silently vanishing is the
 * one outcome a user cannot interpret. It swaps to its result state instead. */
static void settle_provisioning_timeout(void)
{
    if (!nest_radio_coex_take_provision_timeout()) {
        return;
    }
    ESP_LOGW(TAG, "provisioning window expired: closing the channel and showing the result");

    nest_wifi_prov_ble_stop_window();
    nest_wifi_prov_set_mode(false);
    nest_wifi_ui_show_timeout_result();
    /* coex already left PROVISIONING on the tick that fired the edge; this is
     * idempotent and keeps the third step visible at the call site. */
    nest_radio_coex_exit_provisioning(false);
}

/* Success: the frozen D-3 order, in one function, with nest_wifi_ui_close()
 * finally having a caller. */
static void finish_provisioning_success(void)
{
    ESP_LOGI(TAG, "provisioning succeeded: closing the channel and the panel");

    nest_wifi_prov_ble_stop_window();
    nest_wifi_prov_set_mode(false);
    nest_wifi_ui_close();
    /* No network name: manual §19.2 H5-a and the copy table both rule it out -
     * a raw SSID reads as an error message, not as confirmation. */
    nest_ui_show_toast("家里的网络已连上");
    nest_radio_coex_exit_provisioning(true);
}

/* T02: the five nest_effect_apply_* companions are gone - world semantics go
 * through nest_effect_apply_response() and everything else speaks effect
 * documents straight to the radio, which is the transport's only public entry.
 * The group mode comes from the radio itself: the device store is still the
 * only wired source of "how many butterflies" until C21 lands. */
static esp_err_t send_effect_document(const nest_butterfly_effect_t *effect,
                                      const char *what)
{
    const esp_err_t ret = nest_radio_send_effect(effect, nest_radio_group_mode());
    if (ret == ESP_OK) {
        return ret;
    }
    if (ret == ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "%s not sent: no transport ready", what);
    } else {
        ESP_LOGW(TAG, "%s failed: %s", what, esp_err_to_name(ret));
    }
    return ret;
}

static void send_current_effect(const nest_ui_light_effect_t *effect)
{
    if (!effect) {
        return;
    }

    const nest_butterfly_effect_t document = {
        .command_id = effect->command_id,
        .payload = {0},
        .payload_len = 0,
        .priority = 0,
    };
    if (send_effect_document(&document, "effect") == ESP_OK) {
        ESP_LOGI(TAG, "set current effect mode=%u command=0x%02x", effect->mode,
                 effect->command_id);
    }
}

static void send_current_color(const nest_ui_light_color_t *color, bool from_center)
{
    if (!color) {
        return;
    }

    const nest_butterfly_effect_t document = {
        .command_id = NEST_PAPILLON_CMD_SET_COLOR,
        .payload = {color->r, color->g, color->b},
        .payload_len = 3,
        .priority = 0,
    };
    const esp_err_t ret = send_effect_document(&document, "color");
    if (ret == ESP_OK) {
        char buf[48];
        snprintf(buf, sizeof(buf), from_center ? "颜色 #%02X%02X%02X 已同步到蝴蝶" : "颜色 #%02X%02X%02X 已同步",
                 color->r, color->g, color->b);
        nest_ui_show_toast(buf);
        ESP_LOGI(TAG, "set current color #%02x%02x%02x", color->r, color->g, color->b);
    } else if (ret == ESP_ERR_INVALID_STATE) {
        nest_ui_show_toast("未连接 · 颜色未发送");
    }
}

static void send_current_brightness(uint8_t brightness)
{
    const nest_butterfly_effect_t document = {
        .command_id = NEST_PAPILLON_CMD_SET_BRIGHTNESS,
        .payload = {brightness},
        .payload_len = 1,
        .priority = 0,
    };
    const esp_err_t ret = send_effect_document(&document, "brightness");
    if (ret == ESP_OK) {
        char buf[32];
        snprintf(buf, sizeof(buf), "亮度 %u 已同步", brightness);
        nest_ui_show_toast(buf);
        ESP_LOGI(TAG, "set current brightness %u", brightness);
    } else if (ret == ESP_ERR_INVALID_STATE) {
        nest_ui_show_toast("未连接 · 亮度未发送");
    }
}

static void handle_touch_event(const nest_touch_event_t *event)
{
    if (!event || event->type == NEST_TOUCH_EVENT_NONE) {
        return;
    }

    /* The screensaver reset happens in the polling loop, not here: this runs on
     * the LVGL task and only ever sees events that loop forwarded, so resetting
     * in both places would have two tasks writing the arbiter for one press. */

    /* S3 (§2.6): asleep means the first touch only wakes the dial - dispatching
     * it too would let a half-awake finger open Wi-Fi setup or change world.
     * The polling loop already consumes that press; this second check closes
     * the window where the veil came down between posting and dispatch. */
    if (nest_ui_screensaver_active()) {
        nest_ui_set_screensaver(false);
        /* W2: same wake as the polling loop, seen from the LVGL task. */
        set_backlight_target(NEST_BACKLIGHT_ACTIVE_PCT);
        return;
    }

    /* H5-a: while the provisioning panel is up it consumes EVERYTHING,
     * including horizontal swipes - switching worlds underneath an open panel
     * moves the world the panel is anchored to. This guard used to sit after
     * the gesture verdict block, so a committed swipe still switched worlds,
     * which contradicts the panel's own contract (nest_wifi_ui.c: it swallows
     * horizontal swipes, H5-a disables page changes). */
    if (nest_wifi_ui_is_open()) {
        (void)nest_wifi_ui_touch(event);
        return;
    }

    /* T4 (§10.9): SETTLING locks TAP and HOLD, and the 80 ms that follow
     * ignore a new touch start. The old test only covered SINGLE_CLICK /
     * LONG_PRESS / DOUBLE_CLICK - none of which nest_touch ever synthesises -
     * so the rule was dead in practice and a tap landing inside a transition
     * could still open the Wi-Fi panel or hit a MUSIC control.
     *
     * Swipes and the tail of a swipe must stay exempt: a reverse swipe is the
     * only way to cancel a switch (T3), and if the UP that ends a swipe were
     * swallowed the s_swipe_active flag would stay armed and eat the next
     * real tap. */
    const bool is_tap_release_event = event->type == NEST_TOUCH_EVENT_UP &&
                                      is_tap_release(event);
    if (nest_transition_input_locked() &&
        (event->type == NEST_TOUCH_EVENT_DOWN ||
         event->type == NEST_TOUCH_EVENT_MOVE ||
         (is_tap_release_event && !s_swipe_active))) {
        ESP_LOGD(TAG, "input swallowed during transition/cooldown: type=%s",
                 nest_touch_event_name(event->type));
        return;
    }

    /* N1-N4 are decided by the gesture module; this function only acts on the
     * verdict. The verdict is computed before the page-specific branching so a
     * swipe can never be reinterpreted as a tap on whatever is underneath. */
    const nest_page_t page = nest_page_manager_get_page();

    /*
     * MUSIC controls must get first refusal on a short touch. If this is left
     * below nest_gesture_feed(), a tap near the control row can be classified
     * by the page gesture state machine and never reach the player command.
     * Playlist and volume also need the DOWN/MOVE/UP sequence before the
     * generic gesture path sees it.
     */
    if (page == NEST_PAGE_MUSIC) {
        const bool pressed = event->type != NEST_TOUCH_EVENT_UP;
        const bool music_touch = nest_ui_handle_music_touch(event->x, event->y, pressed);
        if (music_touch) {
            return;
        }
        if (event->type == NEST_TOUCH_EVENT_UP && is_tap_release(event)) {
            uint8_t music_index = 0;
            nest_ui_control_t music_control =
                nest_ui_control_at(event->x, event->y, &music_index);
            if (music_control == NEST_UI_CONTROL_MUSIC_PREV ||
                music_control == NEST_UI_CONTROL_MUSIC_PLAY ||
                music_control == NEST_UI_CONTROL_MUSIC_NEXT) {
                nest_ui_handle_music_control(music_control);
                return;
            }
        }
    }

    const nest_gesture_verdict_t verdict = nest_gesture_feed(page, event);
    const nest_gesture_event_t *gesture = nest_gesture_last_event();

    if (verdict == NEST_GESTURE_PAGE_STEP && gesture != NULL) {
        const int8_t step = gesture->direction == NEST_GESTURE_DIR_LEFT ? 1 : -1;
        if (!nest_gesture_committed(gesture)) {
            /* N4: neither far enough nor fast enough -> rebound, no switch. */
            ESP_LOGI(TAG, "gesture: step %d rebounded (dx=%u velocity=%ld)",
                     (int)step, (unsigned)gesture->displacement,
                     (long)gesture->velocity_px_s);
            return;
        }
        /* T4: during SETTLING only a reverse swipe is accepted, and its single
         * job is to cancel the switch (T3). A swipe the same way is left alone
         * rather than stacked on top of the running one - a second transition
         * would restart the clock mid-flight and both pages would jump. */
        if (nest_transition_active()) {
            const nest_transition_direction_t wanted =
                step > 0 ? NEST_TRANSITION_DIR_LEFT : NEST_TRANSITION_DIR_RIGHT;
            const bool cancelled =
                wanted != nest_transition_context()->direction &&
                nest_page_manager_reverse();
            ESP_LOGI(TAG, "gesture: step %d during a transition -> %s", (int)step,
                     cancelled ? "cancelled" : "ignored");
            return;
        }
        /* N5: the world list is linear. At either end there is no target, so
         * the edge rebound is reported once and nothing moves. */
        if (!nest_page_manager_can_step(step)) {
            ESP_LOGI(TAG, "gesture: edge rebound on %s (step=%d)",
                     nest_page_name(page), (int)step);
            return;
        }
        request_next_page(step, event);
        return;
    }

    /* N2: only COSMOS binds a vertical swipe. MUSIC deliberately does not -
     * V-11 removed "swipe up/down changes track" for good. */
    if (verdict == NEST_GESTURE_VERTICAL && page == NEST_PAGE_COSMOS &&
        gesture != NULL) {
        const int8_t dir = gesture->direction == NEST_GESTURE_DIR_UP ? 1 : -1;
        send_current_effect(nest_ui_select_next_light_effect(dir));
        return;
    }

    if (verdict == NEST_GESTURE_CIRCULAR_DRAG) {
        /* COSMOS rotates its galaxy; T03 owns that animation. Nothing else in
         * the app layer may turn a circular drag into a page change. */
        ESP_LOGD(TAG, "gesture: circular drag arc=%u px", (unsigned)gesture->arc_px);
        return;
    }

    switch (event->type) {
    case NEST_TOUCH_EVENT_DOWN: {
        /* Manual §8.8: arm the 3 s hold on any press while RHYTHM is showing.
         * Armed on every press, not only on the ring - the finger does not have
         * to land on a target, and making it do so would be a gesture nobody
         * would discover. */
        /* T31 §3 / T29 Stage 07: HOLD is cancelled outright - both the 3 s
         * exit to MUSIC and the 5 s ending ritual. Page changes in RHYTHM are
         * swipes and nothing else, so a press arms nothing. The state that used
         * to be kept here is deleted rather than left unreferenced: an
         * unreferenced exit path is a path someone wires back up. */
        uint8_t index = 0;
        nest_ui_control_t control = nest_ui_control_at(event->x, event->y, &index);
        if (control == NEST_UI_CONTROL_BRIGHTNESS) {
            (void)nest_ui_brightness_from_point(event->x, event->y);
            s_brightness_dragging = true;
        } else if (control == NEST_UI_CONTROL_HUE) {
            (void)nest_ui_hue_from_point(event->x, event->y);
            s_hue_dragging = true;
        }
        break;
    }

    case NEST_TOUCH_EVENT_MOVE:
        if (s_hue_dragging) {
            (void)nest_ui_hue_from_point(event->x, event->y);
        }
        if (s_brightness_dragging) {
            (void)nest_ui_brightness_from_point(event->x, event->y);
        }
        break;

    case NEST_TOUCH_EVENT_UP: {
        /* HOLD is gone (T31 §3). A press that does not become a swipe is now
         * just a press. */
        if (s_swipe_active) {
            s_swipe_active = false;
            s_brightness_dragging = false;
            s_hue_dragging = false;
            break;
        }

        if (s_hue_dragging) {
            s_hue_dragging = false;
            nest_ui_light_color_t color;
            nest_ui_get_current_color(&color);
            send_current_color(&color, false);
            break;
        }

        if (s_brightness_dragging) {
            s_brightness_dragging = false;
            send_current_brightness(nest_ui_get_light_brightness());
            break;
        }

        /* COLOR is a cross-screen overlay now: while it is open its palette
         * owns the tap, whatever world happens to be showing underneath. */
        if (nest_ui_color_overlay_visible() && is_tap_release(event)) {
            uint8_t index = 0;
            nest_ui_control_t control = nest_ui_control_at(event->x, event->y, &index);
            if (control == NEST_UI_CONTROL_COLOR_SYNC) {
                nest_ui_light_color_t color;
                nest_ui_get_current_color(&color);
                send_current_color(&color, true);
            } else if (control == NEST_UI_CONTROL_NONE) {
                /* Tap outside the palette dismisses it. */
                nest_ui_set_color_overlay(false);
            }
            break;
        }

        /* Removed 2026-10-18: the page-dot branch that used to sit here. It ran
         * BEFORE the per-world branches, so any tap that a world's own hit test
         * declined fell through to the dots - which is how a tap on the lower
         * half of a MUSIC control turned into a world jump. The dots are gone;
         * nothing about the ordering below depends on them. */

        if (nest_page_manager_get_page() == NEST_PAGE_MUSIC &&
            nest_ui_handle_music_touch(event->x, event->y, event->type != NEST_TOUCH_EVENT_UP)) {
            break;
        } else if (nest_page_manager_get_page() == NEST_PAGE_MUSIC && is_tap_release(event)) {
            uint8_t index = 0;
            nest_ui_control_t control = nest_ui_control_at(event->x, event->y, &index);
            if (control == NEST_UI_CONTROL_MUSIC_PREV || control == NEST_UI_CONTROL_MUSIC_PLAY ||
                control == NEST_UI_CONTROL_MUSIC_NEXT) {
                nest_ui_handle_music_control(control);
            }
        } else if (nest_page_manager_get_page() == NEST_PAGE_COSMOS && is_tap_release(event)) {
            uint8_t index = 0;
            nest_ui_control_t control = nest_ui_control_at(event->x, event->y, &index);
            if (control == NEST_UI_CONTROL_EFFECT) {
                send_current_effect(nest_ui_select_light_effect(index));
            } else if (control == NEST_UI_CONTROL_COLOR_SYNC) {
                nest_ui_light_color_t color;
                nest_ui_get_current_color(&color);
                send_current_color(&color, true);
            } else {
                request_status_if_ready();
            }
        } else if (nest_page_manager_get_page() == NEST_PAGE_NATURE && is_tap_release(event)) {
            /* Manual SS6.10: a tap in NATURE is a disturbance, not a menu. */
            nest_world_nature_disturb(event->x, event->y);
        } else if (nest_page_manager_get_page() == NEST_PAGE_RHYTHM && is_tap_release(event)) {
            /* Manual §8.7: a tap interrupts the resonance and the world
             * re-focuses, and it is explicitly not a device command - so it
             * does not go through nest_effect. T41 §3.2 turned that tap echo
             * into a brightness pulse on the seated butterfly, but the path
             * was unreachable: it hung off SINGLE_CLICK, and nest_touch never
             * synthesises that event. A tap release is what actually arrives. */
            nest_world_rhythm_disturb(event->x, event->y);
        } else if (nest_page_manager_get_page() == NEST_PAGE_TIME && is_tap_release(event)) {
            uint8_t index = 0;
            if (nest_ui_control_at(event->x, event->y, &index) == NEST_UI_CONTROL_WIFI_CONFIG) {
                /* T18 第 72 条 / T03A §4.2. The icon renders "not connected"
                 * both when the device was never provisioned and when it is
                 * provisioned but按需 disconnected, so "not connected" cannot
                 * keep meaning "start provisioning" - it would re-run the whole
                 * flow over credentials already in NVS. The verdict comes from
                 * the coexistence module and nowhere else. */
                switch (nest_radio_coex_on_icon_tap()) {
                case NEST_COEX_TAP_START_PROVISIONING:
                    /* Raising the panel and entering the PROVISIONING state are
                     * two different things and they no longer happen together.
                     * D6: nothing is advertised until the user has picked a
                     * route, so the panel comes up with an entry button and no
                     * radio session; picking that button is what rings
                     * nest_radio_coex_enter_provisioning() (from the panel).
                     * Sharing one entry point for both used to mean the panel
                     * could not be opened without claiming the radio. */
                    ESP_LOGI(TAG, "coex: TAP_START_PROVISIONING");
                    nest_wifi_ui_open();
                    break;
                case NEST_COEX_TAP_TRY_RECONNECT:
                    /* Same thing as opening a sync window: associate, SNTP,
                     * drop the association again. No UI - state table #9/#11/#14
                     * deliberately give no panel for "it has credentials and is
                     * simply not associated right now". */
                    (void)nest_radio_coex_request_sync_window();
                    ESP_LOGI(TAG, "coex: TAP_TRY_RECONNECT");
                    nest_ui_show_toast("正在连接 Wi-Fi…");
                    break;
                case NEST_COEX_TAP_SHOW_STATUS:
                default:
                    /* State table #13: a tap on a connected icon shows the
                     * network and offers 忘记网络 / 重新配网. The butterfly
                     * status request that used to be the whole behaviour of this
                     * branch is gone - it asks a *butterfly* for its effect
                     * state, which has nothing to do with the Wi-Fi icon the
                     * finger is on. */
                    ESP_LOGI(TAG, "coex: TAP_SHOW_STATUS");
                    nest_wifi_ui_open();
                    break;
                }
                break;
            }
            request_status_if_ready();
        }
        break;
    }

    case NEST_TOUCH_EVENT_SWIPE_LEFT:
        if (!s_brightness_dragging && !s_hue_dragging) {
            s_swipe_active = true;
            request_next_page(1, event);
        }
        break;

    case NEST_TOUCH_EVENT_SWIPE_RIGHT:
        if (!s_brightness_dragging && !s_hue_dragging) {
            s_swipe_active = true;
            request_next_page(-1, event);
        }
        break;

    case NEST_TOUCH_EVENT_SWIPE_UP:
        if (!s_brightness_dragging && !s_hue_dragging && nest_page_manager_get_page() == NEST_PAGE_COSMOS) {
            s_swipe_active = true;
            send_current_effect(nest_ui_select_next_light_effect(1));
        }
        break;

    case NEST_TOUCH_EVENT_SWIPE_DOWN:
        if (!s_brightness_dragging && !s_hue_dragging && nest_page_manager_get_page() == NEST_PAGE_COSMOS) {
            s_swipe_active = true;
            send_current_effect(nest_ui_select_next_light_effect(-1));
        }
        break;

    case NEST_TOUCH_EVENT_SINGLE_CLICK:
        /* Manual §8.7: on RHYTHM a tap interrupts the resonance and the world
         * re-focuses. It is explicitly not a device command, so this does not
         * go through nest_effect. */
        if (nest_page_manager_get_page() == NEST_PAGE_RHYTHM) {
            nest_world_rhythm_disturb(event->x, event->y);
        }
        request_status_if_ready();
        break;

    case NEST_TOUCH_EVENT_LONG_PRESS:
        request_status_if_ready();
        break;

    case NEST_TOUCH_EVENT_DOUBLE_CLICK:
        /* COLOR lost its slot in the world sequence, so the palette needs a
         * gesture of its own: double tap summons / dismisses it. */
        nest_ui_set_color_overlay(!nest_ui_color_overlay_visible());
        break;

    default:
        break;
    }
}

/* Runs on the LVGL task inside lv_timer_handler(), so it already owns the LVGL
 * lock: every touch event is guaranteed to be dispatched, and rendering happens
 * right after in the same pass. */
static void touch_dispatch_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (!s_touch_queue) {
        return;
    }

    nest_touch_event_t event;
    while (xQueueReceive(s_touch_queue, &event, 0) == pdTRUE) {
        handle_touch_event(&event);
    }

    /* Do NOT force a synchronous redraw here. This callback runs INSIDE
     * lv_timer_handler() on the LVGL task. Calling lv_refr_now(NULL) re-enters
     * LVGL's refresh state machine and, far worse, performs a full synchronous
     * screen flush on every dispatch. Continuous touch - a drag or a held finger
     * emits MOVE samples roughly every 8 ms, drained here every 10 ms - therefore
     * triggered this ~100 times per second, saturating the SPI bus and pinning
     * the LVGL task inside flush so it could not process the next touch. That is
     * precisely the "touch is sluggish / unresponsive" symptom reported.
     *
     * handle_touch_event() marks the affected LVGL objects dirty through the
     * normal retained-mode API, so LVGL's own display-refresh timer draws them on
     * the very next lv_timer_handler() pass (<= one dispatch period, imperceptible
     * latency). Let that cycle do the drawing. */
}

static bool post_touch_event(const nest_touch_event_t *event)
{
    if (!s_touch_queue || !event) {
        return false;
    }
    if (xQueueSend(s_touch_queue, event, 0) == pdTRUE) {
        return true;
    }
    /* Queue full: drop the oldest sample so the newest gesture still wins. */
    nest_touch_event_t stale;
    (void)xQueueReceive(s_touch_queue, &stale, 0);
    return xQueueSend(s_touch_queue, event, 0) == pdTRUE;
}

#if CONFIG_PAPILLON_NEST_OTA_BENCH_AUTOSTART
/* ------------------------------------------------------- bench OTA autostart
 *
 * BENCH ONLY (CONFIG_PAPILLON_NEST_OTA_BENCH_AUTOSTART, default n; with n this
 * block does not exist in the binary). The bench rig has no BLE central, so the
 * trigger that normally arrives as a 0x04 CTRL write comes from here instead.
 *
 * It calls nest_wifi_prov_request_wifi_ota() - the exact entry point the 0x04
 * handler uses - rather than nest_ota_http_start(), so the measured path keeps
 * the product flow's memory preflight, task stack and error-code semantics.
 *
 * 15 s of headroom so the heap numbers are taken with LVGL, BLE and Wi-Fi all
 * up; one attempt only, and a single give-up at 30 s if the association never
 * completes. No retry loop: a bench that silently retries hides the failure it
 * exists to show.
 *
 * One thing the boot policy does that a bench run must not inherit: with saved
 * credentials the device dials, reads the clock and then calls
 * nest_wifi_disconnect() ("dial, take the time, let go", nest_radio_coex.c:289).
 * That happens a few seconds after boot, and mid-download it would abort the
 * transfer. A phone-driven upgrade always starts from the post-provisioning
 * state, where the association is kept - so the hook asks coex for that same
 * state via nest_radio_coex_note_credentials_written() instead of racing the
 * policy. It is the documented entry for "credentials exist, no session open",
 * and it re-dials if the window has already let go. */
#define NEST_BENCH_OTA_AUTOSTART_READY_MS 15000
#define NEST_BENCH_OTA_AUTOSTART_GIVEUP_MS 30000

static void bench_ota_autostart_tick(void)
{
    static bool attempted;
    static bool link_requested;
    if (attempted) {
        return;
    }

    int64_t uptime_ms = esp_timer_get_time() / 1000;
    if (uptime_ms < NEST_BENCH_OTA_AUTOSTART_READY_MS) {
        return;
    }

    if (!nest_ota_http_configured()) {
        /* Build-time property: waiting longer cannot fix it. */
        ESP_LOGW(TAG, "BENCH AUTOSTART 放弃: 未配置 manifest URL");
        attempted = true;
        return;
    }

    if (!link_requested) {
        link_requested = true;
        ESP_LOGW(TAG, "BENCH AUTOSTART: 申请保持关联（开机 sync 窗口结束后默认会断开）");
        nest_radio_coex_note_credentials_written();
    }

    if (!nest_wifi_is_connected()) {
        if (uptime_ms < NEST_BENCH_OTA_AUTOSTART_GIVEUP_MS) {
            return; /* still give the join a chance; this is the same attempt */
        }
        ESP_LOGW(TAG, "BENCH AUTOSTART 放弃（Wi-Fi 未连）");
        attempted = true;
        return;
    }

    attempted = true;
    ESP_LOGW(TAG, "BENCH AUTOSTART: 台架自动触发 Wi-Fi OTA（生产禁用）");
    if (!nest_wifi_prov_request_wifi_ota()) {
        ESP_LOGW(TAG, "BENCH AUTOSTART: 已有下载在跑，本次忽略");
    }
}
#endif /* CONFIG_PAPILLON_NEST_OTA_BENCH_AUTOSTART */


/* P0-1 (2026-10-18): IMU ingestion + posture reaction moved off the 5 ms
 * app_main loop. The QMI8658 read is a blocking 100 kHz I2C transaction
 * (~1.3 ms for STATUS0 + 12 data bytes); running it inline stalled touch
 * dispatch and transition paint. It now runs at its own 40 Hz cadence on a
 * dedicated task. Feed and the posture reaction stay together so motion state
 * is consumed atomically (no cross-task race on nest_motion's internals). */
static void imu_sampler_task(void *arg)
{
    (void)arg;
    const TickType_t period = pdMS_TO_TICKS(IMU_SAMPLE_PERIOD_MS);
    for (;;) {
        if (nest_imu_available()) {
            nest_imu_sample_t raw;
            if (nest_imu_read(&raw) == ESP_OK) {
                nest_motion_sample_t m = {
                    .acc_x = raw.acc_x, .acc_y = raw.acc_y, .acc_z = raw.acc_z,
                    .gyr_x = raw.gyr_x, .gyr_y = raw.gyr_y, .gyr_z = raw.gyr_z,
                };
                uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
                nest_motion_feed(&m, now_ms);

                if (nest_device_store_connection_count() == 0) {
                    nest_motion_tilt_t lean;
                    nest_motion_tilt_screen(&lean);
                    nest_world_rhythm_set_tilt(lean.x_permille, lean.y_permille);
                    nest_world_nature_set_tilt(lean.x_permille, lean.y_permille);
                } else {
                    nest_world_rhythm_set_tilt(0, 0);
                    nest_world_nature_set_tilt(0, 0);
                }

                if (nest_motion_take_onset()) {
                    ESP_LOGI("app_main", "posture: ASTIR (intensity %u) -> wake + disturb",
                             nest_motion_intensity());
                    nest_saver_wake();
                    switch (nest_page_manager_get_page()) {
                    case NEST_PAGE_NATURE:
                        nest_world_nature_disturb(180, 180);
                        break;
                    case NEST_PAGE_RHYTHM:
                        nest_world_rhythm_disturb(180, 180);
                        break;
                    default:
                        break;
                    }
                }
                if (nest_motion_take_settle()) {
                    ESP_LOGI("app_main", "posture: REST");
                }
            }
        }
        vTaskDelay(period);
    }
}

/* Step 0 probe: per-task CPU% (needs CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS)
 * and core affinity, so the core-0/1 split and any priority inversion show up
 * before we re-balance tasks. */
static void nest_perf_dump(void)
{
    static TaskStatus_t s_tasks[32];
    uint32_t total_run_time = 0;
    UBaseType_t n = uxTaskGetSystemState(s_tasks, 32, &total_run_time);
    if (n == 0 || total_run_time == 0) {
        return;
    }
    ESP_LOGI("app_main", "=== perf: %u tasks, totalRunTime=%u ===", n, total_run_time);
    for (UBaseType_t i = 0; i < n; i++) {
        const uint32_t pct = (s_tasks[i].ulRunTimeCounter * 100U) / total_run_time;
        ESP_LOGI("app_main", "  %-16s core=%ld prio=%d cpu=%3u%% hw=%u",
                 s_tasks[i].pcTaskName, (long)xTaskGetCoreID(s_tasks[i].xHandle),
                 s_tasks[i].uxCurrentPriority, pct,
                 s_tasks[i].usStackHighWaterMark);
    }
}

/* --- W1 (power): dynamic frequency scaling --------------------------------
 *
 * CONFIG_PM_ENABLE was off, so the S3 sat at 240 MHz for the whole session,
 * asleep dial included. DFS lets the CPU fall to 80 MHz whenever no task is
 * runnable and climb back the moment one is.
 *
 * Light sleep is deliberately NOT enabled here. This is an always-on QSPI
 * panel whose refresh is driven by the CPU, and gating the CPU mid-refresh
 * shows up as a visible stutter; that is the W3 follow-up and it needs
 * on-glass proof that the ST77916 holds its image before it ships.
 *
 * Peripheral clocks are unaffected: on the S3 the APB bus stays at 80 MHz
 * across DFS, so the 80 MHz LCD SPI, I2C, the console UART and the LEDC
 * backlight PWM keep their rates. Confirm the console baud and the panel on
 * the first DFS build anyway. */
static void configure_cpu_dfs(void)
{
#if defined(CONFIG_PM_ENABLE)
    esp_pm_config_t pm = {
        .max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
        .min_freq_mhz = 80,
        .light_sleep_enable = false,
    };
    const esp_err_t ret = esp_pm_configure(&pm);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "DFS unavailable (%s) - CPU pinned at %d MHz",
                 esp_err_to_name(ret), CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ);
        return;
    }
    ESP_LOGI(TAG, "DFS on: %d..%d MHz, light sleep off",
             (int)pm.min_freq_mhz, (int)pm.max_freq_mhz);
#else
    ESP_LOGW(TAG, "CONFIG_PM_ENABLE off - CPU pinned at %d MHz",
             CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ);
#endif
}

/* Why did this boot happen?
 *
 * A spontaneous reset mid-song can only be diagnosed from the NEXT boot,
 * because the two likeliest causes - a supply dip under the power amp and a
 * panic whose UART output is lost in the reset - both take the console down
 * before they can say anything. The reason code survives in RTC memory across
 * all of them, so it is printed unconditionally at INFO on every start. */
static const char *reset_reason_name(esp_reset_reason_t reason)
{
    switch (reason) {
    case ESP_RST_UNKNOWN:   return "UNKNOWN";
    case ESP_RST_POWERON:   return "POWERON";
    case ESP_RST_EXT:       return "EXT";
    case ESP_RST_SW:        return "SW (esp_restart)";
    case ESP_RST_PANIC:     return "PANIC";
    case ESP_RST_INT_WDT:   return "INT_WDT";
    case ESP_RST_TASK_WDT:  return "TASK_WDT";
    case ESP_RST_WDT:       return "WDT";
    case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
    case ESP_RST_BROWNOUT:  return "BROWNOUT (supply dip)";
    case ESP_RST_SDIO:      return "SDIO";
    case ESP_RST_USB:       return "USB";
    case ESP_RST_JTAG:      return "JTAG";
    case ESP_RST_EFUSE:     return "EFUSE";
    default:                return "other";
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "Papillon Nest V0 prototype start");
    ESP_LOGI(TAG, "boot cause: %s (%d)", reset_reason_name(esp_reset_reason()),
             (int)esp_reset_reason());
    log_heap("boot");

    configure_cpu_dfs();

    nest_device_store_init();
    ESP_LOGI(TAG, "nest_rhythm_layout selfcheck: %s",
             nest_rhythm_layout_selfcheck() ? "PASS" : "FAIL");
    /* I2C first: the LCD, RTC, codec and touch controller all hang off buses
     * owned by nest_i2c, so it must exist before any of them initialise. */
    ESP_ERROR_CHECK(nest_i2c_init());

    /* IMU (L0, QMI8658 @0x6B). Degradable by design: AGENTS.md §6 forbids
     * ESP_ERROR_CHECK on anything but the I2C bus itself, so a missing or
     * silent IMU logs and moves on - the product loses posture context, not
     * the device. */
    esp_err_t imu_ret = nest_imu_init();
    if (imu_ret != ESP_OK) {
        ESP_LOGW(TAG, "IMU unavailable (%s) - posture context degraded",
                 esp_err_to_name(imu_ret));
    }

    /* 1g in LSB is MEASURED, not derived: the vendor reference contradicts
     * itself on the accel range (see nest_imu_qmi8658.h), so the probe reads
     * |accel| at rest - where gravity is the only acceleration - and hands the
     * number to nest_motion. Without the probe we fall back to the documented
     * placeholder, which is exactly the kind of unverified constant the gate
     * exists to prevent. */
    uint32_t imu_one_g_lsb = 0;
#if defined(CONFIG_PAPILLON_NEST_IMU_PROBE) && CONFIG_PAPILLON_NEST_IMU_PROBE
    log_heap("before_imu_probe");
    nest_imu_probe_run(&imu_one_g_lsb);
    log_heap("after_imu_probe");
#endif

    nest_motion_config_t imu_motion_cfg;
    nest_motion_get_default_config(&imu_motion_cfg);
    if (imu_one_g_lsb > 0) {
        imu_motion_cfg.accel_one_g_lsb = imu_one_g_lsb;
    }
    nest_motion_init(&imu_motion_cfg);

#if defined(CONFIG_PAPILLON_NEST_MIC_PROBE) && CONFIG_PAPILLON_NEST_MIC_PROBE
    /* STEP 05 T01 hardware probe. Placed here, between nest_i2c_init() and
     * nest_audio_init(), and that position is the point rather than an
     * accident:
     *   - the buses exist, so Step 0/1 can ask the ES7210 anything at all;
     *   - no TX channel exists yet. The probe listens on IO47 and drives no
     *     DOUT, so playback cannot loop back into its own input and pose as a
     *     working microphone (docs/PLAN/STEP05_rhythm_chain_2026-10-03.md
     *     SS4.3). It deletes its channel before returning, so the TX channel
     *     nest_audio_init() later creates finds the GPIO matrix free.
     * The probe is a pure diagnostic - it adds no product behaviour, and
     * setting CONFIG_PAPILLON_NEST_MIC_PROBE=n removes both this call and the
     * module without deleting a line. */
    log_heap("before_mic_probe");
    nest_mic_probe_run();
    log_heap("after_mic_probe");
#endif

    ESP_ERROR_CHECK(nest_lcd_init());
    nest_ui_init();
    /* T2: the transition clock must exist before any switch can arm it -
     * commit_page() calls nest_transition_begin(), and the first world change
     * can arrive from a touch as soon as the main loop starts. */
    nest_transition_init();
    /* Page manager adopts whatever world nest_ui came up on, then owns every
     * subsequent switch. */
    nest_page_manager_init();
    s_last_page = nest_page_manager_get_page();
    /* The saver starts on whatever world the UI came up on, so the first world
     * gets a full five minutes too instead of inheriting whatever the previous
     * one had left. */
    nest_saver_init();
    nest_saver_notify_page(s_last_page);
    log_heap("ui");

    /* BLE before Wi-Fi, on purpose.
     *
     * nest_ble_central_init() is the one and only NimBLE entry point: it runs
     * nimble_port_init() (controller + host) and registers the Wi-Fi
     * provisioning GATT table from inside, so provisioning cannot come up
     * before it either.
     *
     * The controller needs a large contiguous internal block, and Wi-Fi eats
     * internal DRAM as soon as it starts associating: measured on this board,
     * internal was ~117 KB / max_blk 73 KB before nest_wifi_init() and ~61 KB /
     * max_blk 31 KB by the time Wi-Fi reached assoc, which is where
     * `BLE_INIT: hci inits failed` -> nimble_port_init() -> ESP_FAIL used to
     * abort the whole board ~3 s after power-up and kill the BOOT animation
     * with it. Taking the controller while the heap is still empty fixes the
     * allocation instead of papering over it. */
    esp_err_t ble_ret = nest_ble_central_init();
    log_heap("ble");
    if (ble_ret != ESP_OK) {
        /* Deliberately not ESP_ERROR_CHECK: a dead provisioning path must not
         * reboot the terminal every 3 s. nest_ble_central_init() already treats
         * a failed provisioning registration as non-fatal for the same reason. */
        ESP_LOGE(TAG, "BLE central init failed: %s; butterfly control and Wi-Fi keep running without it",
                 esp_err_to_name(ble_ret));
    }

    /* Wi-Fi first: it owns netif/event loop and powers ESP-NOW + SNTP. */
    esp_err_t wifi_ret = nest_wifi_init();
    log_heap("wifi");
    if (wifi_ret != ESP_OK) {
        ESP_LOGW(TAG, "Wi-Fi init failed: %s; on-screen setup stays available on next boot",
                 esp_err_to_name(wifi_ret));
    }
    esp_err_t espnow_ret = nest_espnow_init();
    log_heap("espnow");
    if (espnow_ret != ESP_OK) {
        ESP_LOGW(TAG, "ESP-NOW init failed: %s; group control disabled", esp_err_to_name(espnow_ret));
    }

    esp_err_t time_ret = nest_time_init();
    if (time_ret != ESP_OK) {
        ESP_LOGW(TAG, "time init failed: %s; watch face uses system uptime fallback", esp_err_to_name(time_ret));
    }
    /* Radio coexistence (T03A / T18 第 69 条) sits above both: it needs the
     * Wi-Fi driver to exist before it can decide whether to associate, and it
     * needs nest_time to tell it when a sync succeeded. Non-fatal - a failed
     * policy module leaves Wi-Fi behaving exactly as it does today. */
    esp_err_t coex_ret = nest_radio_coex_init();
    if (coex_ret != ESP_OK) {
        ESP_LOGW(TAG, "radio coex init failed: %s; Wi-Fi stays unmanaged", esp_err_to_name(coex_ret));
    }

    nest_ui_show_boot();
    log_heap("boot_shown");

#if defined(CONFIG_PAPILLON_NEST_IMU_PROBE_WATCH) && CONFIG_PAPILLON_NEST_IMU_PROBE_WATCH
    /* IMU 诊断观察窗。放在 nest_ui_show_boot() 之后，理由与麦克风 listen 那条
     * 完全一致：此刻 LVGL 任务已经起来了，屏幕是亮的，日志让人"现在拿起它"
     * 才有人看得见 —— 放在 nest_lcd_init() 之前会让屏黑着等，读起来像死机。
     * 只通过本地 sdkconfig 打开，绝不写进被跟踪的 defaults。 */
    nest_imu_probe_watch(15000);
#endif

#if defined(CONFIG_PAPILLON_NEST_MIC_PROBE_LISTEN) && CONFIG_PAPILLON_NEST_MIC_PROBE_LISTEN
    /* Diagnostic follow-up (H2): a 20 s listen session that marks the slot a
     * clap lands on, so the L/R SELECT strap can be read off the log.
     *
     * Deliberately AFTER nest_ui_show_boot(): the LVGL task is up by now, so
     * the screen shows the boot frame while this blocks - placing it before
     * nest_lcd_init() (as it briefly was) left the panel dark for ~23 s, which
     * reads as a dead boot. It still runs BEFORE nest_audio_init() so the
     * throwaway RX channel does not contend with the playback TX channel.
     * Opt-in via local sdkconfig only - never the tracked defaults. */
    nest_mic_probe_listen();
#endif

    esp_err_t touch_ret = nest_touch_init();
    if (touch_ret != ESP_OK) {
        ESP_LOGW(TAG, "touch init failed: %s; UI remains display-only", esp_err_to_name(touch_ret));
    }

    s_touch_queue = xQueueCreate(NEST_TOUCH_QUEUE_LEN, sizeof(nest_touch_event_t));
    if (!s_touch_queue) {
        ESP_LOGE(TAG, "create touch queue failed; touch stays disabled");
    } else if (nest_lcd_lock(1000)) {
        s_touch_dispatch_timer = lv_timer_create(touch_dispatch_timer_cb, NEST_TOUCH_DISPATCH_PERIOD_MS, NULL);
        if (s_touch_dispatch_timer) {
            ESP_LOGI(TAG, "touch dispatch timer created (period %u ms)", NEST_TOUCH_DISPATCH_PERIOD_MS);
        } else {
            ESP_LOGE(TAG, "create touch dispatch timer failed; touch stays disabled");
        }
        nest_lcd_unlock();
    } else {
        ESP_LOGE(TAG, "LVGL lock unavailable for touch dispatch timer; touch stays disabled");
    }

    /* Audio path: ES8311 DAC + I2S + TF card, then the decode task.
     *
     * T09/G08: no autoplay. This used to call nest_player_play_index(0) right
     * here, unconditionally, which handed the SD source the output path before
     * anybody asked for it and left app_main holding policy it cannot see. Now
     * ownership starts at OFF and is granted when MUSIC asks for it (see the
     * loop below); playback itself starts from the MUSIC play control, which on
     * an idle player means "play the current track". */
    esp_err_t audio_ret = nest_audio_init();
    if (audio_ret != ESP_OK) {
        ESP_LOGW(TAG, "audio init failed: %s; speaker stays off", esp_err_to_name(audio_ret));
    }
#if NEST_AUDIO_SELFTEST_AT_BOOT
    /* Bench-only "no audio" probe: chirps a 1 kHz tone at 8 kHz so the I2S/DAC
     * path can be scoped independently of the SD/decoder stack. Off in
     * production (see nest_audio.h). */
    if (audio_ret == ESP_OK) {
        nest_audio_selftest();
    }
#endif
    esp_err_t sd_ret = nest_sd_init();
    if (sd_ret != ESP_OK) {
        ESP_LOGW(TAG, "SD card init failed: %s; MUSIC reports 0 tracks",
                 esp_err_to_name(sd_ret));
    } else {
        if (audio_ret == ESP_OK) {
            /* The arbiter only becomes ready after the playback HAL succeeds.
             * Its availability bit is the P4-a source of truth used by MUSIC. */
            esp_err_t arbiter_ret = nest_audio_source_init();
            if (arbiter_ret != ESP_OK) {
                ESP_LOGW(TAG, "audio arbiter failed: %s; no source can be granted",
                         esp_err_to_name(arbiter_ret));
            }
        }

        /* Scan the SD even when audio output is unavailable. The MUSIC degraded
         * state must report the real track count rather than hiding media behind
         * the failed output path. Controls remain disabled by source availability. */
        esp_err_t player_ret = nest_player_init();
        if (player_ret == ESP_OK && nest_player_get_track_count() > 0U) {
            ESP_LOGI(TAG, "SD ready with %u track(s); audio output available=%d",
                     (unsigned)nest_player_get_track_count(),
                     (int)nest_audio_source_is_available(NEST_AUDIO_SOURCE_SD));
        } else if (player_ret != ESP_OK) {
            ESP_LOGW(TAG, "player init failed: %s", esp_err_to_name(player_ret));
        } else {
            ESP_LOGW(TAG, "no playable .mp3/.wav files in the card root");
        }
    }

    /* Bench probe: auto-play track 0 at boot so the whole playback chain can be
     * observed without touching the screen (the UI is what we are debugging, so
     * it cannot be the thing we drive the test with).
     *
     * The switch is defined AND used in this file only. That is deliberate: the
     * NEST_AUDIO_SELFTEST_AT_BOOT bug was exactly this shape - a macro defined
     * in one .c and tested in another, where it silently evaluated to 0. */
#define NEST_BOOT_PLAY_PROBE 0
#if NEST_BOOT_PLAY_PROBE
    if (nest_player_get_track_count() > 0U) {
        ESP_LOGW(TAG, "BOOT PLAY PROBE: auto-playing track 0");
        nest_player_play_index(0);
    } else {
        ESP_LOGW(TAG, "BOOT PLAY PROBE: no tracks to play");
    }
#endif

    log_heap("peripherals");

    int64_t last_status_refresh_ms = 0;
    int64_t last_heap_log_ms = 0;
    int64_t last_perf_log_ms = 0;
    s_last_saver_tick_ms = esp_timer_get_time() / 1000;

    /* P0-1: IMU sampling + posture reaction now run on imu_sampler_task at 40 Hz,
     * so the blocking 100 kHz I2C read no longer stalls this 5 ms loop, touch
     * dispatch, or transition paint. */
    if (xTaskCreate(imu_sampler_task, "nest_imu", 2560, NULL, 3, NULL) != pdPASS) {
        ESP_LOGE("app_main", "create IMU sampler task failed");
    }

    while (true) {
        nest_touch_event_t event;
        if (nest_touch_poll(&event)) {
            /* Any touch is user activity (§10.7 S2), including the one that is
             * about to be swallowed as a wake-up press - without this reset the
             * arbiter stays asleep and the very next tick puts the veil back
             * down, so the dial would look impossible to wake. This is the
             * single writer for that reset, deliberately on the app task. */
            nest_saver_notify_input();
            /* §2.6: while asleep the first touch only wakes the dial. Dispatching
             * it as well would let a half-awake finger open the Wi-Fi setup or
             * jump worlds, so the wake-up press is consumed here. */
            if (nest_ui_screensaver_active()) {
                nest_ui_set_screensaver(false);
                /* W2: waking the dial restores the panel brightness. */
                set_backlight_target(NEST_BACKLIGHT_ACTIVE_PCT);
                /* W1 REVERTED 2026-10-31: nest_lcd_display_sleep(false) used to
                 * run here. Waking the ST77916 with SLPOUT+DISPON alone leaves
                 * the panel showing nothing, because LVGL still believes every
                 * region is clean and never queues a repaint - so the dial came
                 * back blank and read as "dead / cannot be tapped". Left out
                 * until the wake path also forces a full invalidate. */
            } else {
                (void)post_touch_event(&event);
            }
        }

        int64_t now_ms = esp_timer_get_time() / 1000;

        /* S1/S2: advance the per-world idle clock. dt is *measured*, not the
         * nominal NEST_MAIN_LOOP_PERIOD_MS: this iteration also runs a BLE scan
         * and a heap snapshot, so the real gap is regularly longer than 5 ms and
         * a constant would make every five minutes drift slow.
         * nest_saver_tick() returns true only on an asleep-state edge, so nothing
         * below touches the UI while the state is steady. */
        const uint32_t saver_dt_ms = (uint32_t)(now_ms - s_last_saver_tick_ms);
        s_last_saver_tick_ms = now_ms;
        if (nest_saver_tick(saver_dt_ms)) {
            ESP_LOGI(TAG, "screensaver asleep=%d page=%s", (int)nest_saver_active(),
                     nest_page_name(nest_page_manager_get_page()));
        }
        if (nest_saver_active() != nest_ui_screensaver_active()) {
            /* No page gate any more. S1 says all four sleeping worlds share the
             * sleep state, and nest_ui now paints the veil above them all (S5),
             * so the arbiter's verdict applies wherever it was reached.
             *
             * This branch read "only wake the UI on TIME" until today's bench
             * run, because the sleeping butterfly was a child of the TIME page
             * and a veil nobody could see would swallow the first tap. Moving
             * the layer to the screen removed the reason for the gate. */
            /* W2: the veil and the backlight move together. The arbiter is the
             * only authority on asleep, so the brightness follows its verdict
             * rather than the UI's copy of it. */
            set_backlight_target(nest_saver_active() ? NEST_BACKLIGHT_SAVER_PCT
                                                     : NEST_BACKLIGHT_ACTIVE_PCT);
            nest_ui_set_screensaver(nest_saver_active());
            /* W1: park the ST77916 in sleep on the saver edge (and wake it back
             * up when the saver clears). Re-entry is a no-op, so the steady
             * state never re-pokes the controller. */
            /* W1 REVERTED 2026-10-31: parking the ST77916 in sleep on the saver
             * edge is what made the screen unrecoverable (see the wake path
             * above). Backlight dimming alone still delivers most of the idle
             * saving, so the panel sleep stays off until wake is fixed. */
        }

        /* W2: ramp the panel brightness toward whatever the arbiter asked for.
         * Cheap when steady - it returns immediately on a match. */
        drive_backlight_ramp(saver_dt_ms);

        /* Volume persistence, deferred here on purpose: the slider is dragged in
         * the LVGL touch path, and an NVS write is a hardware side effect
         * (AGENTS.md R6). nest_audio_volume_commit() no-ops unless the value is
         * dirty AND has settled, so the steady state costs one comparison. */
        (void)nest_audio_volume_commit();

        /* T2: advance the world-transition clock and paint it.
         *
         * tick() runs every iteration, not only while a transition is live -
         * the 80 ms cooldown that follows SETTLING is counted down inside it,
         * and that countdown is what T4 reads to keep swallowing taps.
         *
         * The paint is edge-triggered: every frame while the clock runs, plus
         * the single frame after it stops. That trailing frame is the one that
         * hides the outgoing page and resets both pages' zoom and opacity, so
         * skipping it would leave two live worlds and the next world faded. */
        const bool transition_was_running = nest_transition_active();
        const bool transition_running = nest_transition_tick(saver_dt_ms);
        if (transition_running || transition_was_running ||
            nest_ui_transition_reset_pending()) {
            nest_ui_apply_transition();
        }
        /* Sampled far more often than the status refresh on purpose: the NO_MEM
         * abort lands ~3 s after power-up, so only a sub-second trace shows the
         * heap level in the seconds right before Wi-Fi reaches assoc. */
        if (now_ms - last_heap_log_ms >= 500) {
            last_heap_log_ms = now_ms;
            log_heap("run");
        }
        if (now_ms - last_perf_log_ms >= 15000) {
            last_perf_log_ms = now_ms;
            nest_perf_dump();
        }
        if (now_ms - last_status_refresh_ms >= NEST_STATUS_REFRESH_PERIOD_MS) {
            /* Snapshot refresh is driven by nest_ui's own page timer now; the
             * 5 s tick only keeps scanning and asking for a fresh status. */
            (void)nest_ble_central_start_scan();
            request_status_if_ready();
            last_status_refresh_ms = now_ms;
        }

        /* Credentials are a coexistence fact, not a driver fact: writing NVS at
         * the end of a provisioning session does not move nest_wifi's state
         * machine, so this edge - not the driver one below - is what repaints a
         * grey "unprovisioned" icon into grey "provisioned, offline". */
        nest_coex_state_t coex_state = nest_radio_coex_state();
        if (coex_state != s_last_coex_state) {
            ESP_LOGI(TAG, "coex: %s -> %s", nest_radio_coex_state_name(s_last_coex_state),
                     nest_radio_coex_state_name(coex_state));
            s_last_coex_state = coex_state;
            /* Force one more pass of the mapping below on the next iteration. */
            s_last_wifi_state = (nest_wifi_state_t)-1;
        }

        nest_wifi_state_t wifi_state = nest_wifi_get_state();
        if (wifi_state != s_last_wifi_state) {
            s_last_wifi_state = wifi_state;
            /* Driver state -> visual state (§2.3). The UI owns the icon states,
             * so the mapping happens here rather than in nest_ui: the UI must
             * not depend on the Wi-Fi driver's enum. DISABLED and IDLE both mean
             * "not associated", which is grey either way - but grey has two
             * meanings now and they fork on NVS (T03A §2.3). */
            nest_ui_wifi_state_t ui_wifi_state;
            switch (wifi_state) {
            case NEST_WIFI_STATE_CONNECTING:
                ui_wifi_state = NEST_UI_WIFI_PROVISIONING;
                break;
            case NEST_WIFI_STATE_CONNECTED:
                ui_wifi_state = NEST_UI_WIFI_CONNECTED;
                break;
            case NEST_WIFI_STATE_FAILED:
                ui_wifi_state = NEST_UI_WIFI_FAILED;
                break;
            case NEST_WIFI_STATE_DISABLED:
            case NEST_WIFI_STATE_IDLE:
            default:
                ui_wifi_state = nest_radio_coex_has_credentials() ? NEST_UI_WIFI_PROVISIONED_OFFLINE
                                                                  : NEST_UI_WIFI_UNPROVISIONED;
                break;
            }
            nest_ui_update_wifi_state(ui_wifi_state);
            ESP_LOGI(TAG, "Wi-Fi state: %d -> ui %d", (int)wifi_state, (int)ui_wifi_state);
        }

        /* Audio source policy (T09/G08). This is the only place outside the
         * arbiter that decides who may own the output path, and it is edge
         * triggered - asking every 5 ms would just re-post the same request.
         *
         * Leaving MUSIC deliberately releases nothing: the manual requires
         * playback to continue across TIME / COSMOS / NATURE, so there is no
         * request(OFF) here and SD is never taken back once granted. Releasing
         * it waits for IG15's source toggle, which needs a control that does not
         * exist yet.
         *
         * request() only posts to the arbiter's queue - no codec access - so the
         * ~40 ms stop that a real switch costs never lands on this loop. */
        nest_page_t page = nest_page_manager_get_page();
        butterfly_group_mode_t group_mode = nest_radio_group_mode();
        /* Reconcile on either edge: a page change OR a group-mode change while
         * the page holds. P0-1's set_audio() already re-applies the group mode
         * when the scope is unchanged, so pushing on a group-mode edge is what
         * lets a SOLO->DUET flip wake the radio (ESP-NOW) without leaving the
         * RHYTHM world. */
        if (page != s_last_page || group_mode != s_last_group_mode) {
            ESP_LOGI(TAG, "world %s -> %s (group %d -> %d)",
                     nest_page_name(s_last_page), nest_page_name(page),
                     (int)s_last_group_mode, (int)group_mode);
            s_last_page = page;
            s_last_group_mode = group_mode;
            /* S2: the world we left is forgotten and the one we entered starts
             * from zero, so a five-minute stint cannot be spread across two
             * worlds. Entering is also user activity, which the arbiter applies
             * when it clears the outgoing pages timer. */
            nest_saver_notify_page(page);
            /* Manual §12.5 A7: drop the Wi-Fi association BEFORE the audio
             * chain moves (stop SD -> 200 ms silence -> start MIC). Serialised
             * on purpose: esp_wifi_disconnect() raises driver events, and
             * folding them into A3's 200 ms window would make a MIC wake-up
             * problem impossible to attribute. group_mode rides in on the same
             * push as the audio scope (裁定 O2-a) so this module never asks
             * nest_radio - no L2 -> L2 dependency. */
            nest_coex_audio_mode_t coex_audio = NEST_COEX_AUDIO_OFF;
            if (page == NEST_PAGE_MUSIC) {
                coex_audio = NEST_COEX_AUDIO_MUSIC;
            } else if (page == NEST_PAGE_RHYTHM) {
                coex_audio = NEST_COEX_AUDIO_RHYTHM;
            }
            nest_radio_coex_set_audio(coex_audio, group_mode);
            if (page == NEST_PAGE_MUSIC) {
                esp_err_t src_ret = NEST_AUDIO_SOURCE_REQUEST(NEST_AUDIO_SOURCE_SD);
                if (src_ret != ESP_OK) {
                    ESP_LOGW(TAG, "MUSIC could not claim SD audio: %s", esp_err_to_name(src_ret));
                }
            }
        }

        /* HOLD 3 s -> MUSIC was removed with the rest of HOLD (T31 §3). RHYTHM
         * leaves only by swipe. */

        /* BLE provisioning channel. Runs here, not in the NimBLE callback:
         * applying credentials means writing NVS and reconfiguring Wi-Fi, and
         * flash access inside the BLE host task would stall its timing. The
         * same call also pushes state changes to the phone and reconciles the
         * provisioning advertisement. */
        nest_wifi_prov_poll();

        /* OTA watchdog. Must run on the app task for the same reason the poll
         * does - it ends a transfer, and ending one means esp_ota_abort() plus
         * an NVS erase, neither of which belongs on the NimBLE host task.
         *
         * It is what gives an interrupted upgrade an ending. Without it a phone
         * that went to the background left the device in RECEIVING forever,
         * holding a stale session in NVS, with a progress number frozen at
         * wherever the last chunk landed - indistinguishable from a transfer
         * that was still working. Runs even when no OTA is in flight: the tick
         * exits on the state check, and the alternative is a second call site
         * that someone has to remember to add. */
        nest_ota_tick();

        /* The screen half of the same story. Kept separate from the watchdog on
         * purpose: one decides whether the transfer is still alive, the other
         * only ever reports what the transfer says about itself. */
        nest_ota_ui_tick();

        /* Bench OTA hook: no-op unless CONFIG_PAPILLON_NEST_OTA_BENCH_AUTOSTART
         * is on, and then exactly one attempt per boot. Same task context as
         * the poll (app task), so the download still starts in the poll. */
#if CONFIG_PAPILLON_NEST_OTA_BENCH_AUTOSTART
        bench_ota_autostart_tick();
#endif

        /* The prov channel just started a join? It publishes that as an edge
         * (L0 must not call into L3), so the panel is handed the name here -
         * L4 -> L3 is the allowed direction. Must run right after the poll,
         * because the panel re-seeds its driver edge from the current Wi-Fi
         * state and a late hand-off would see a join that has already moved on. */
        char pending_ssid[NEST_WIFI_SSID_LEN];
        if (nest_wifi_prov_take_pending_connect(pending_ssid, sizeof(pending_ssid))) {
            nest_wifi_ui_adopt_pending_connect(pending_ssid);
        }

        /* Coexistence policy: the sync window and the provisioning timeout are
         * both counted here, one main-loop period at a time. Same layer as the
         * prov poll and nest_saver_tick - no task of its own. */
        nest_radio_coex_tick(NEST_MAIN_LOOP_PERIOD_MS);

        /* P0-1 (2026-10-18): IMU ingestion + posture reaction moved to
         * imu_sampler_task (40 Hz, own task). The QMI8658 read was a blocking
         * 100 kHz I2C transaction (~1.3 ms) that stalled this 5 ms loop; it now
         * runs off-loop so touch dispatch and transition paint are never blocked
         * by the sensor read. Nothing here touches IMU anymore. */

        /* Everything that reacts to the provisioning session is handled here,
         * in order, right after the clock that drives it:
         *   1. the 180 s expiry   -> close the channel, swap the panel, leave
         *   2. an association     -> the frozen success sequence
         * Both read the same edge, so "the window closed" is answered once. */
        settle_provisioning_timeout();

        if (nest_radio_coex_state() == NEST_COEX_PROVISIONING && nest_wifi_is_connected()) {
            finish_provisioning_success();
            /* The success path calls exit_provisioning(true), so the coex state
             * read below is already stale; the next iteration re-reads it and
             * this branch cannot fire twice for one session. */
        }

        /* S4 / H5-a: the screensaver sleeps while a provisioning session is up,
         * and comes back the moment it is not - whichever way it ended. */
        reconcile_screensaver_suspension();

        vTaskDelay(pdMS_TO_TICKS(NEST_MAIN_LOOP_PERIOD_MS));
    }
}
