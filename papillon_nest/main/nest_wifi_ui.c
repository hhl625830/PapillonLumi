#include "nest_wifi_ui.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "lvgl.h"
#include "nest_lcd.h"
#include "nest_radio_coex.h"
#include "nest_ui.h"
#include "nest_wifi.h"
#include "nest_wifi_prov.h"
#include "nest_wifi_prov_softap.h"

static const char *TAG = "nest_wifi_ui";

/* ------------------------------------------------------------------ geometry
 *
 * Every number below is either frozen by manual §19.2 H5-a or by
 * docs/PLAN/P3_provisioning_requirements_2026-10-11.md §1.3; none are "looks
 * about right". The two constraints they have to satisfy simultaneously:
 *
 *   - the container's four corners stay inside the visible circle: at the
 *     bottom edge y=296 the usable half-chord is sqrt(180^2 - 116^2) = 137 px,
 *     and the panel's own half-width is 124 px - 13 px to spare;
 *   - it never touches the Wi-Fi icon at (180, 85), hit radius 28. The icon's
 *     lowest reachable pixel is y=113; the panel starts at y=196.
 */
#define WF_PANEL_X 56
#define WF_PANEL_Y 196
#define WF_PANEL_W 248
#define WF_PANEL_H 100
#define WF_PANEL_R 22

#define WF_STATUS_X WF_PANEL_X
#define WF_STATUS_Y 200
#define WF_STATUS_W WF_PANEL_W
/* Two lines, not one: "GL-MT3000-5G" kinds of network name do not fit on a
 * single 248 px line at nest_font_16, and the phone-channel state has to show a
 * name plus a sentence. 36 px also keeps a 24 px gap above the buttons. */
#define WF_STATUS_H 36

#define WF_BTN_Y 244
#define WF_BTN_H 40
#define WF_BTN_W 116
#define WF_BTN_A_X 62
#define WF_BTN_B_X 182
#define WF_BTN_SINGLE_W 236

/* The numbers above are SCREEN coordinates (that is what a touch event carries
 * and what §1.3 of the requirements document quotes). Widgets are children of
 * the panel, so children need panel-relative positions; going through these two
 * keeps a single source for the geometry instead of a second set of constants
 * that can drift away from the first. */
#define WF_REL_X(abs_x) ((abs_x) - (WF_PANEL_X))
#define WF_REL_Y(abs_y) ((abs_y) - (WF_PANEL_Y))

#define WF_COLOR_STATUS 0x8A93A3
#define WF_COLOR_TEXT 0xE8EDF5
#define WF_COLOR_BUTTON 0x232B38
#define WF_COLOR_PANEL 0x0B0F16

/* UI-only poll: nothing here decides anything about the session, it just keeps
 * the words in step with the driver. Same 300 ms the old overlay used. */
#define WF_POLL_PERIOD_MS 300
#define WF_STATUS_MAX 160

/* ------------------------------------------------------------------- panels */

typedef enum {
    WF_VIEW_ENTRY = 0,   /* nothing stored  -> the single provisioning entry  */
    WF_VIEW_MANAGE,      /* network known   -> forget + re-provision          */
    WF_VIEW_WAITING,     /* hotspot up, waiting for the phone                 */
    WF_VIEW_CONNECTING,  /* dialling what the phone sent                      */
    WF_VIEW_FAILED,      /* joined and refused, session deliberately still up */
    WF_VIEW_TIMEOUT,     /* the 180 s edge: stays open, offers one more try   */
    WF_VIEW_UNAVAILABLE, /* the channel refused to come up                    */
    WF_VIEW_FORGET,      /* nest_wifi_forget() cannot be undone -> one layer  */
} wf_view_t;

typedef enum {
    WF_HIT_NONE = 0,
    WF_HIT_A,
    WF_HIT_B,
} wf_hit_t;

typedef enum {
    WF_CHANNEL_NONE = 0,
    WF_CHANNEL_BLE,
    WF_CHANNEL_SOFTAP,
} wf_channel_t;

typedef struct {
    lv_obj_t *panel;
    lv_obj_t *status;
    lv_obj_t *btn_a;
    lv_obj_t *label_a;
    lv_obj_t *btn_b;
    lv_obj_t *label_b;
    lv_timer_t *poll_timer;
    wf_view_t view;
    bool open;
    wf_channel_t channel;
    /* True when THIS panel dropped an existing association to make room for a
     * new one. It is what makes "重新配网" cancellable: nest_wifi_disconnect()
     * arms the driver's retry counter to suppress auto-reconnect (by design -
     * otherwise every disconnect would be undone immediately), so without an
     * explicit restore a user who opens this panel, changes their mind and taps
     * cancel is left offline. Set only when we actually disconnect, never reset
     * by a retry, so "再试一次" and then cancel still lands back online. */
    bool dropped_association;
    /* See poll_timer_cb(): the panel follows driver EDGES, and this is the edge's
     * other half. */
    nest_wifi_state_t last_state;
} wf_ui_t;

static wf_ui_t s_ui;

extern const lv_font_t nest_font_16;

/* ------------------------------------------------------------------- helpers */

static const char *last_network_name(void)
{
    const char *ssid = nest_wifi_get_ssid();
    return (ssid && ssid[0] != '\0') ? ssid : NULL;
}

/* A network name goes on screen in exactly this one place and always on the
 * second line under a plain sentence. Naming the network is useful; printing a
 * bare SSID is how "connect to AF: 0x0" sounds to the person holding the clock. */
static void status_with_network(const char *lead_line)
{
    static char buf[WF_STATUS_MAX];
    const char *ssid = last_network_name();
    if (ssid) {
        /* Trimmed because a 32-byte SSID can end mid-character; nest_wifi keeps
         * the raw bytes and only the copy here is touched. */
        char name[NEST_WIFI_SSID_LEN];
        snprintf(name, sizeof(name), "%s", ssid);
        nest_wifi_trim_partial_utf8(name);
        snprintf(buf, sizeof(buf), "%s\n%s", lead_line, name);
    } else {
        snprintf(buf, sizeof(buf), "%s", lead_line);
    }
    lv_label_set_text(s_ui.status, buf);
}

static void status_set(const char *text)
{
    if (s_ui.status) {
        lv_label_set_text(s_ui.status, text);
    }
}

/* Line one explains, line two is the name to look for in the phone's list. */
static void status_with_hotspot(void)
{
    static char buf[WF_STATUS_MAX];
    const char *name = nest_wifi_prov_softap_name();
    buf[0] = '\0';
    if (name && name[0] != '\0') {
        snprintf(buf, sizeof(buf), "用手机连上这个网络：\n%s", name);
    } else {
        /* No name means BLE registration never ran, so there is no identity to
         * advertise anyway - say nothing rather than inventing one. */
        snprintf(buf, sizeof(buf), "用手机连上它，然后回到这里");
    }
    status_set(buf);
}

/* BLE branch: the phone picks the terminal out of a list by NAME, so the name
 * goes on screen even though the mini program filters on the service UUID.
 * Without it the user is told to open an app that then shows them one or more
 * "PAPILLON-NEST-xxxx" rows with no way to tell which one is this clock. */
static void status_with_mini_program(void)
{
    static char buf[WF_STATUS_MAX];
    const char *name = nest_wifi_prov_device_name();
    if (name && name[0] != '\0') {
        snprintf(buf, sizeof(buf), "打开小程序，找到它配网\n%s", name);
    } else {
        snprintf(buf, sizeof(buf), "打开小程序，靠近它配网");
    }
    status_set(buf);
}

static void status_with_phone_channel(void)
{
    if (s_ui.channel == WF_CHANNEL_SOFTAP) {
        status_with_hotspot();
        return;
    }
    status_with_mini_program();
}

/* `x` and `width` are the SCREEN-space values from the geometry block, so every
 * caller can quote the same numbers a touch event is tested against. */
static void show_button(lv_obj_t *btn, const char *text, int32_t x, int32_t width, bool visible)
{
    if (!btn) {
        return;
    }
    if (!visible) {
        lv_obj_add_flag(btn, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_pos(btn, WF_REL_X(x), WF_REL_Y(WF_BTN_Y));
    lv_obj_set_size(btn, width, WF_BTN_H);
    if (btn == s_ui.btn_a) {
        lv_label_set_text(s_ui.label_a, text);
    } else {
        lv_label_set_text(s_ui.label_b, text);
    }
}

/* One place decides what the panel says and offers. Every reachable combination
 * has to land on a defined view: an undefined one here is a blank panel with a
 * button that does nothing, which is worse than no panel. */
static void render_view(void)
{
    if (!s_ui.panel) {
        return;
    }

    switch (s_ui.view) {
    case WF_VIEW_ENTRY:
        status_set("把家里的 Wi-Fi 交给它");
        show_button(s_ui.btn_a, "手机配网", WF_BTN_A_X, WF_BTN_SINGLE_W, true);
        show_button(s_ui.btn_b, NULL, 0, 0, false);
        return;

    case WF_VIEW_MANAGE:
        /* Button A is 重新配网, not 关闭: with credentials stored this panel is
         * the only place a network can be changed, and before this it meant
         * "forget first, then provision" - two gestures and an irreversible one
         * in the middle for what is one intent. Closing is still one tap on any
         * empty spot of the panel (handle_hit's WF_HIT_NONE branch), so nothing
         * is lost by spending the button on the thing the user actually came
         * for. matches state table #13's "忘记网络 / 重新配网" wording. */
        status_with_network(nest_wifi_is_connected() ? "家里的网络已连上" : "上次连的是");
        show_button(s_ui.btn_a, "重新配网", WF_BTN_A_X, WF_BTN_W, true);
        show_button(s_ui.btn_b, "忘记网络", WF_BTN_B_X, WF_BTN_W, true);
        return;

    case WF_VIEW_WAITING:
        /* SoftAP needs the network name; BLE needs the mini-program route. */
        status_with_phone_channel();
        show_button(s_ui.btn_a, "取消", WF_BTN_A_X, WF_BTN_SINGLE_W, true);
        show_button(s_ui.btn_b, NULL, 0, 0, false);
        return;

    case WF_VIEW_CONNECTING:
        status_set("正在连");
        show_button(s_ui.btn_a, "取消", WF_BTN_A_X, WF_BTN_SINGLE_W, true);
        show_button(s_ui.btn_b, NULL, 0, 0, false);
        return;

    case WF_VIEW_FAILED:
        status_set("没连上，密码可能不对");
        show_button(s_ui.btn_a, "再试一次", WF_BTN_A_X, WF_BTN_W, true);
        show_button(s_ui.btn_b, "取消", WF_BTN_B_X, WF_BTN_W, true);
        return;

    case WF_VIEW_TIMEOUT:
        status_set("还没连上。要再试一次吗？");
        show_button(s_ui.btn_a, "再试一次", WF_BTN_A_X, WF_BTN_W, true);
        show_button(s_ui.btn_b, "取消", WF_BTN_B_X, WF_BTN_W, true);
        return;

    case WF_VIEW_UNAVAILABLE:
        /* Deliberately no entry button. Anything else would be the firmware
         * quietly switching to a channel the user did not pick, which is the one
         * thing D1 exists to prevent - saying so plainly costs one line. */
        status_set("这一条今天用不了，过一会儿再试");
        show_button(s_ui.btn_a, "取消", WF_BTN_A_X, WF_BTN_SINGLE_W, true);
        show_button(s_ui.btn_b, NULL, 0, 0, false);
        return;

    case WF_VIEW_FORGET:
        status_set("确定要忘记这个网络吗？");
        show_button(s_ui.btn_a, "忘记", WF_BTN_A_X, WF_BTN_W, true);
        show_button(s_ui.btn_b, "取消", WF_BTN_B_X, WF_BTN_W, true);
        return;
    }
}

static void set_view(wf_view_t view)
{
    if (s_ui.view == view) {
        return;
    }
    s_ui.view = view;
    render_view();
}

static void stop_active_channel(void)
{
    switch (s_ui.channel) {
    case WF_CHANNEL_BLE:
        nest_wifi_prov_ble_stop_window();
        nest_wifi_prov_set_mode(false);
        break;
    case WF_CHANNEL_SOFTAP:
        nest_wifi_prov_softap_stop();
        break;
    case WF_CHANNEL_NONE:
        break;
    }
    s_ui.channel = WF_CHANNEL_NONE;
}

/* ------------------------------------------------------------------ building */

static lv_obj_t *make_button(void)
{
    lv_obj_t *btn = lv_obj_create(s_ui.panel);
    lv_obj_remove_style_all(btn);
    lv_obj_set_style_radius(btn, 18, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(WF_COLOR_BUTTON), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *label = lv_label_create(btn);
    /* nest_font_16 and not montserrat: these are Chinese labels and montserrat
     * has no CJK glyphs at all. */
    lv_obj_set_style_text_font(label, &nest_font_16, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(WF_COLOR_TEXT), 0);
    lv_obj_center(label);
    return btn;
}

static void build_panel(void)
{
    s_ui.panel = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(s_ui.panel);
    lv_obj_set_pos(s_ui.panel, WF_PANEL_X, WF_PANEL_Y);
    lv_obj_set_size(s_ui.panel, WF_PANEL_W, WF_PANEL_H);
    lv_obj_set_style_radius(s_ui.panel, WF_PANEL_R, 0);
    lv_obj_clear_flag(s_ui.panel, LV_OBJ_FLAG_SCROLLABLE);

    /* H5-a: NOT a full-screen mask. Same base colour the old overlay used, but
     * vertically transparent at the top growing to almost solid at the bottom,
     * so the covered part of the dial reads as "dimmed" rather than "gone".
     * The two stop opacities are the whole difference between this and the
     * previous `LV_OPA_COVER` 360x360 rectangle.
     *
     * (LVGL 9.2 honours per-stop alpha for a linear gradient - see
     * lv_obj_draw.c, which copies bg_main_opa / bg_grad_opa into
     * bg_grad.stops[].opa.) */
    lv_obj_set_style_bg_color(s_ui.panel, lv_color_hex(WF_COLOR_PANEL), 0);
    lv_obj_set_style_bg_grad_color(s_ui.panel, lv_color_hex(WF_COLOR_PANEL), 0);
    lv_obj_set_style_bg_grad_dir(s_ui.panel, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_main_opa(s_ui.panel, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_grad_opa(s_ui.panel, 245, 0);

    s_ui.status = lv_label_create(s_ui.panel);
    lv_obj_set_pos(s_ui.status, WF_STATUS_X - WF_PANEL_X, WF_STATUS_Y - WF_PANEL_Y);
    lv_obj_set_width(s_ui.status, WF_STATUS_W);
    lv_obj_set_style_text_font(s_ui.status, &nest_font_16, 0);
    lv_obj_set_style_text_color(s_ui.status, lv_color_hex(WF_COLOR_STATUS), 0);
    lv_obj_set_style_text_align(s_ui.status, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_ui.status, LV_LABEL_LONG_WRAP);

    s_ui.btn_a = make_button();
    s_ui.label_a = lv_obj_get_child(s_ui.btn_a, 0);
    s_ui.btn_b = make_button();
    s_ui.label_b = lv_obj_get_child(s_ui.btn_b, 0);
}

/* -------------------------------------------------------------- session flow */

/* Opening a channel is two bells, not one, and both have to ring: coex owns the
 * bounded radio session (180 s, audio precedence, the sync ride-along after a
 * success) while the channel module owns the hotspot itself. Starting one from
 * inside the other is what previously left the screen and the radio disagreeing
 * about whether provisioning was running. */
static void start_session(void)
{
    stop_active_channel();

    /* 重新配网 while a network is already up: drop that association before the
     * session starts. Two reasons, and both are load-bearing:
     *
     *   1. app_main's success test is "coex says PROVISIONING and the driver
     *      says CONNECTED". With the old association still up that is true the
     *      moment the session opens, so the phone never gets asked for anything
     *      and the terminal congratulates itself on a network it already had.
     *   2. the phone is about to name a network; the whole point is that the
     *      current one is not it.
     *
     * nest_wifi_disconnect() sets the driver state synchronously, so there is
     * no window in which the app task can still read "connected" - the check
     * above cannot race with this. */
    if (nest_wifi_is_connected()) {
        (void)nest_wifi_disconnect();
        s_ui.dropped_association = true;
        ESP_LOGI(TAG, "dropped the current association to make room for a new one");
    }

    if (nest_radio_coex_state() == NEST_COEX_PROVISIONING) {
        nest_radio_coex_exit_provisioning(false);
    }

    if (nest_radio_coex_enter_provisioning() != ESP_OK) {
        ESP_LOGW(TAG, "coex refused to enter provisioning");
        set_view(WF_VIEW_UNAVAILABLE);
        return;
    }

    if (nest_wifi_prov_ble_available()) {
        nest_wifi_prov_set_mode(true);
        s_ui.channel = WF_CHANNEL_BLE;
    } else if (nest_wifi_prov_softap_available()) {
        if (nest_wifi_prov_softap_start() != ESP_OK) {
            /* Never leave the radio claimed for 180 s by a start that failed. */
            nest_wifi_prov_softap_stop();
            nest_radio_coex_exit_provisioning(false);
            set_view(WF_VIEW_UNAVAILABLE);
            return;
        }
        s_ui.channel = WF_CHANNEL_SOFTAP;
    } else {
        nest_radio_coex_exit_provisioning(false);
        set_view(WF_VIEW_UNAVAILABLE);
        return;
    }

    /* Re-seed the driver edge: whatever the driver is doing right now predates
     * this view, so only a NEW transition may move the words again. */
    s_ui.last_state = nest_wifi_get_state();
    set_view(WF_VIEW_WAITING);
}

/* User-initiated end of a session: the hotspot goes away and the radio tokes
 * are given straight back. Deliberately does NOT touch the screensaver - that
 * is app_main's reconcile below, which covers this exit and every other one. */
static void cancel_session(void)
{
    stop_active_channel();
    nest_radio_coex_exit_provisioning(false);

    /* Cancelling has to put back what starting the session took away.
     * nest_wifi_disconnect() arms the driver's retry counter precisely so that
     * a disconnect is not undone behind our back, which means "I changed my
     * mind" would otherwise leave the terminal offline until the next sync
     * window - hours later. */
    if (s_ui.dropped_association) {
        s_ui.dropped_association = false;
        if (nest_wifi_connect_saved() != ESP_OK) {
            ESP_LOGW(TAG, "could not restore the previous network after cancel");
        }
    }
}

static void forget_network(void)
{
    /* Nothing to restore afterwards: nest_wifi_forget() drops the association
     * and there are no credentials left to reconnect to. */
    s_ui.dropped_association = false;
    if (nest_wifi_forget() == ESP_OK) {
        nest_ui_show_toast("已忘记，选一种方式重新配网");
        ESP_LOGI(TAG, "forgot the stored network");
    } else {
        nest_ui_show_toast("清除失败");
        ESP_LOGW(TAG, "forget failed");
    }
    /* The panel stays where it is and becomes the entry panel. Closing it here
     * would push the user back to a bare dial they have to tap again for
     * something they already said they wanted to do. */
    set_view(nest_wifi_has_saved_credentials() ? WF_VIEW_MANAGE : WF_VIEW_ENTRY);
}

static void sheet_closed(void)
{
    s_ui.open = false;
    /* Re-seed the driver edge: whatever the driver is doing right now predates
     * this view, so only a NEW transition may move the words again. */
    s_ui.last_state = nest_wifi_get_state();
    if (s_ui.panel) {
        lv_obj_add_flag(s_ui.panel, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_ui.poll_timer) {
        lv_timer_pause(s_ui.poll_timer);
    }
}

/* -------------------------------------------------------------------- polling */

static void poll_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (!s_ui.open) {
        return;
    }

    /* Management panels follow the association, nothing else: "connected" has
     * to become "last known network" if the router goes away while the user is
     * looking at it. */
    if (s_ui.view == WF_VIEW_MANAGE) {
        render_view();
        return;
    }

    if (nest_radio_coex_state() != NEST_COEX_PROVISIONING) {
        return;
    }

    /* EDGE-triggered, not level-triggered. The driver PARKS in FAILED until
     * something dials again (nest_wifi's state machine deliberately waits
     * there), so asking "are we failed?" would repaint "再试一次" over a retry
     * the instant the user pressed it - the previous level-based version had
     * exactly that bug. Counting the transition instead means a refusal is shown
     * once, when it happens, and stays shown until the next attempt. */
    const nest_wifi_state_t state = nest_wifi_get_state();
    if (state == s_ui.last_state) {
        return;
    }
    s_ui.last_state = state;

    switch (state) {
    case NEST_WIFI_STATE_CONNECTING:
        set_view(WF_VIEW_CONNECTING);
        break;
    case NEST_WIFI_STATE_FAILED:
        /* Session stays open on purpose (D5): the panel offers one more try
         * instead of dumping the user back on a dial that claims nothing
         * happened. The hotspot is deliberately left up for the retry. */
        set_view(WF_VIEW_FAILED);
        break;
    case NEST_WIFI_STATE_CONNECTED:
        /* app_main owns the "it worked" finish (stop the channel, close the
         * panel, toast, leave the provisioning state) so exactly one place runs
         * that sequence in the frozen order. Here we only stop claiming to be
         * waiting for the phone. */
        set_view(WF_VIEW_CONNECTING);
        break;
    default:
        break;
    }
}

/* --------------------------------------------------------------------- input */

static bool point_in_rect(int32_t x, int32_t y, int32_t rx, int32_t ry, int32_t rw, int32_t rh)
{
    return x >= rx && x <= rx + rw && y >= ry && y <= ry + rh;
}

static wf_hit_t hit_test(uint16_t x, uint16_t y)
{
    const bool b_visible = s_ui.btn_b && !lv_obj_has_flag(s_ui.btn_b, LV_OBJ_FLAG_HIDDEN);
    const int32_t width_b = lv_obj_get_width(s_ui.btn_b);
    const int32_t height = lv_obj_get_height(s_ui.btn_b);

    if (point_in_rect(x, y, WF_BTN_A_X, WF_BTN_Y, lv_obj_get_width(s_ui.btn_a), height)) {
        return WF_HIT_A;
    }
    if (b_visible && point_in_rect(x, y, WF_BTN_B_X, WF_BTN_Y, width_b, height)) {
        return WF_HIT_B;
    }
    return WF_HIT_NONE;
}

static void handle_hit(wf_hit_t hit)
{
    if (hit == WF_HIT_NONE) {
        /* A tap that misses both buttons dismisses: with no X anywhere on the
         * panel there has to be a way out that does not require knowing a hidden
         * gesture, and "tap somewhere empty" is the one already used everywhere
         * else on this product. */
        if (s_ui.view == WF_VIEW_FORGET) {
            set_view(nest_wifi_has_saved_credentials() ? WF_VIEW_MANAGE : WF_VIEW_ENTRY);
            return;
        }
        const bool in_session = s_ui.view == WF_VIEW_WAITING || s_ui.view == WF_VIEW_CONNECTING ||
                                s_ui.view == WF_VIEW_FAILED || s_ui.view == WF_VIEW_TIMEOUT ||
                                s_ui.view == WF_VIEW_UNAVAILABLE;
        if (in_session) {
            cancel_session();
        }
        sheet_closed();
        return;
    }

    /* Button A means something different in every view, and so does a miss:
     * the label on screen is the user's only map, so each case is spelled out
     * rather than collapsed into "primary/secondary". */
    const bool primary = (hit == WF_HIT_A);
    switch (s_ui.view) {
    case WF_VIEW_ENTRY:
        if (primary) {
            start_session(); /* 手机配网 */
        } else {
            sheet_closed();
        }
        break;

    case WF_VIEW_WAITING:
    case WF_VIEW_CONNECTING:
    case WF_VIEW_UNAVAILABLE:
        if (primary) {
            cancel_session();
            sheet_closed();
        }
        break;

    case WF_VIEW_FAILED:
    case WF_VIEW_TIMEOUT:
        if (primary) {
            /* One more try means a whole new window, not a continuation of the
             * old one: coex restarts its clock when it is entered again, which
             * is exactly what makes the 180 s a real wall clock. */
            start_session();
        } else {
            cancel_session();
            sheet_closed();
        }
        break;
    case WF_VIEW_MANAGE:
        if (primary) {
            /* 重新配网: same session start as the entry view, credentials and
             * all. The only difference is that here an association may have to
             * be dropped first - start_session() owns that. */
            start_session();
        } else {
            set_view(WF_VIEW_FORGET);
        }
        break;
    case WF_VIEW_FORGET:
        if (primary) {
            forget_network();
        } else {
            set_view(nest_wifi_has_saved_credentials() ? WF_VIEW_MANAGE : WF_VIEW_ENTRY);
        }
        break;
    }
}

bool nest_wifi_ui_touch(const nest_touch_event_t *event)
{
    if (!s_ui.open || !event) {
        return false;
    }
    /* Everything is consumed while the panel is up - including horizontal
     * swipes - because H5-a disables page changes for the duration of a
     * provisioning session. Returning false here would hand the gesture to the
     * page manager and slide the user onto MUSIC midway through. */
    if (event->type != NEST_TOUCH_EVENT_DOWN) {
        return true;
    }

    if (!nest_lcd_lock(30)) {
        return true;
    }
    handle_hit(hit_test(event->x, event->y));
    nest_lcd_unlock();
    return true;
}

/* ------------------------------------------------------------------ lifecycle */

bool nest_wifi_ui_is_open(void)
{
    return s_ui.open;
}

void nest_wifi_ui_open(void)
{
    if (s_ui.open) {
        return;
    }
    if (!nest_lcd_lock(1000)) {
        ESP_LOGW(TAG, "open: LVGL lock unavailable");
        return;
    }

    if (!s_ui.panel) {
        build_panel();
    }

    s_ui.open = true;
    /* A freshly raised panel has dropped nothing: whatever a previous visit did
     * to the association is either finished or was already restored. */
    s_ui.dropped_association = false;
    /* Re-seed the driver edge: whatever the driver is doing right now predates
     * this view, so only a NEW transition may move the words again. */
    s_ui.last_state = nest_wifi_get_state();
    s_ui.view = nest_wifi_has_saved_credentials() ? WF_VIEW_MANAGE : WF_VIEW_ENTRY;

    /* Starting the entry view from the channel's availability answers D6 in the
     * other direction too: there is no button to press when the channel is not
     * there, rather than a button that fails when pressed. */
    if (s_ui.view == WF_VIEW_ENTRY && !nest_wifi_prov_ble_available() &&
        !nest_wifi_prov_softap_available()) {
        s_ui.view = WF_VIEW_UNAVAILABLE;
    }
    render_view();

    lv_obj_clear_flag(s_ui.panel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_ui.panel);

    if (!s_ui.poll_timer) {
        s_ui.poll_timer = lv_timer_create(poll_timer_cb, WF_POLL_PERIOD_MS, NULL);
        lv_timer_pause(s_ui.poll_timer);
    }
    lv_timer_resume(s_ui.poll_timer);

    ESP_LOGI(TAG, "open: panel shown (view %d)", (int)s_ui.view);
    nest_lcd_unlock();
}

void nest_wifi_ui_close(void)
{
    if (!s_ui.open) {
        return;
    }
    if (!nest_lcd_lock(1000)) {
        /* LVGL could not take ownership of this close, so the pixels stay - but
         * the provisioning session is over either way and must not outlive the
         * screen state. */
        sheet_closed();
        return;
    }
    sheet_closed();
    nest_lcd_unlock();
    ESP_LOGI(TAG, "close: panel hidden");
}

void nest_wifi_ui_show_timeout_result(void)
{
    if (!s_ui.open) {
        return;
    }
    if (!nest_lcd_lock(1000)) {
        ESP_LOGW(TAG, "timeout: LVGL lock unavailable, result not shown");
        return;
    }
    /* Re-seed the driver edge: whatever the driver is doing right now predates
     * this view, so only a NEW transition may move the words again. */
    s_ui.last_state = nest_wifi_get_state();
    set_view(WF_VIEW_TIMEOUT);
    nest_lcd_unlock();
}

void nest_wifi_ui_adopt_pending_connect(const char *ssid)
{
    if (!s_ui.open || !ssid || ssid[0] == '\0') {
        return; /* nothing to show the result in - this is not an error */
    }
    if (!nest_lcd_lock(1000)) {
        ESP_LOGW(TAG, "adopt: LVGL lock unavailable, not tracking that join");
        return;
    }
    /* Re-seed the driver edge: whatever the driver is doing right now predates
     * this view, so only a NEW transition may move the words again. */
    s_ui.last_state = nest_wifi_get_state();
    set_view(WF_VIEW_CONNECTING);
    nest_lcd_unlock();
    ESP_LOGI(TAG, "adopt: tracking the join of \"%s\"", ssid);
}
