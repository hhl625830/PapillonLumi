#include "nest_wifi_ui.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "lvgl.h"
#include "nest_lcd.h"
#include "nest_radio_coex.h"
#include "esp_app_desc.h"
#include "nest_ui.h"
#include "nest_wifi.h"
#include "nest_wifi_prov.h"
#include "nest_ota.h"
#include "nest_ui_tokens.h"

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
#define WF_PANEL_R NEST_UI_R_XL

#define WF_STATUS_X WF_PANEL_X
#define WF_STATUS_Y 200
#define WF_STATUS_W WF_PANEL_W
/* Two lines, not one: "GL-MT3000-5G" kinds of network name do not fit on a
 * single 248 px line at nest_font_16, and the phone-channel state has to show a
 * name plus a sentence. 36 px also keeps a 24 px gap above the buttons. */
#define WF_STATUS_H 36

#define WF_BTN_Y 244
/* 40 -> 44（V1 决策 P3）：触控目标下限。面板 196..296，按钮底边 244+44=288，
 * 仍留 8 px 下边距；状态行 200..236 与按钮之间仍有 8 px。
 * 命中判定 hit_test() 直接用 lv_obj_get_height()，所以热区跟着一起长。 */
#define WF_BTN_H 44
#define WF_BTN_W 116
#define WF_BTN_A_X 62
#define WF_BTN_B_X 182
#define WF_BTN_SINGLE_W 236

/* Three-across, used by exactly one view (WF_VIEW_MANAGE, which offers 固件升级
 * alongside the two it already had). 74 px is the widest three buttons fit in
 * the panel's 236 px of usable width with 7 px gaps (62+74=136, 143+74=217,
 * 224+74=298 - the last one lands on the panel's 6 px right inset). It is also
 * the narrowest that still holds a four-character nest_font_16 label without
 * wrapping: 4 x 16 px = 64 px. Do not widen the labels. */
#define WF_BTN3_W 74
#define WF_BTN3_A_X 62
#define WF_BTN3_B_X 143
#define WF_BTN3_C_X 224

/* The numbers above are SCREEN coordinates (that is what a touch event carries
 * and what §1.3 of the requirements document quotes). Widgets are children of
 * the panel, so children need panel-relative positions; going through these two
 * keeps a single source for the geometry instead of a second set of constants
 * that can drift away from the first. */
#define WF_REL_X(abs_x) ((abs_x) - (WF_PANEL_X))
#define WF_REL_Y(abs_y) ((abs_y) - (WF_PANEL_Y))

/* V1 设计体系 2026-11-01：这四个值此前一字不差地在 nest_ota_ui.c 里重复了一遍，
 * 现在两边都指向同一批 token。STATUS 的数值随决策 B 从 0x8A93A3 并到 0x9E9EB8
 * （对比度 6.55 -> 7.76），这是本轮唯一一处「改了像素」的颜色改动。 */
#define WF_COLOR_STATUS NEST_UI_C_INK_SECONDARY
#define WF_COLOR_TEXT NEST_UI_C_INK_PRIMARY
#define WF_COLOR_BUTTON NEST_UI_C_BG_RAISED
#define WF_COLOR_PANEL NEST_UI_C_BG_SURFACE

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
    /* Reached from MANAGE and from nowhere else. It is the OTA advertising
     * window made visible: the terminal is discoverable so the mini program can
     * connect and push an image, and unlike the views above it has NO coex
     * session behind it - no radio token, and the current association is left
     * up because the image is fetched over it. */
    WF_VIEW_OTA,
} wf_view_t;

typedef enum {
    WF_HIT_NONE = 0,
    WF_HIT_A,
    WF_HIT_B,
    WF_HIT_C,   /* the three-across layout's third button - see WF_BTN3_*  */
} wf_hit_t;

/* The mini program over BLE is the ONLY provisioning channel (product ruling
 * 2026-10-16, reversing the earlier "双通道并存": the SoftAP / wifi_prov_mgr
 * channel is removed outright). The enum therefore has exactly two reachable
 * values, and it is kept rather than collapsed into a bool because "which
 * channel is holding the radio" is still the question stop_active_channel()
 * asks - a bool would answer it as "yes" and then have nowhere to put the
 * teardown that goes with each. */
typedef enum {
    WF_CHANNEL_NONE = 0,
    WF_CHANNEL_BLE,
} wf_channel_t;

typedef struct {
    lv_obj_t *panel;
    lv_obj_t *status;
    lv_obj_t *btn_a;
    lv_obj_t *label_a;
    lv_obj_t *btn_b;
    lv_obj_t *label_b;
    /* Button C exists for one view only (WF_VIEW_MANAGE, the three-across
     * layout - see WF_BTN3_*). Views that do not use it must hide it explicitly,
     * which is what the default at the top of render_view() is for. */
    lv_obj_t *btn_c;
    lv_obj_t *label_c;
    /* Live OTA progress bar, shown only in WF_VIEW_OTA during DOWNLOAD. The
     * panel has an 8 px gap between the two-line status (ends rel y=40) and the
     * buttons (start rel y=48); the bar lives in that gap. */
    lv_obj_t *ota_bar;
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

/* The phone picks the terminal out of a list by NAME, so the name goes on screen
 * even though the mini program filters on the service UUID. Without it the user
 * is told to open an app that then shows them one or more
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

/* Map an OTA error byte to the one-line cause the user can act on. Mirrors the
 * phone's describeOtaCtrlError wording where it differs by remedy, so the two
 * surfaces do not disagree about what went wrong. */
static const char *ota_err_text(uint8_t code)
{
    switch (code) {
    case NEST_OTA_ERRCODE_HTTP_DISABLED:
        return "此版本不支持在线升级";
    case NEST_OTA_ERRCODE_HTTP_UNAVAILABLE:
        return "未连接 Wi-Fi，请先配网";
    case NEST_OTA_ERRCODE_HTTP_FAILED:
        return "下载或校验失败";
    case NEST_OTA_ERRCODE_HTTP_NO_MEM:
        return "内存不足，请重启后重试";
    case NEST_OTA_ERRCODE_WRITE_REJECTED:
        return "升级通道未开启";
    case NEST_OTA_ERRCODE_LCD_DMA:
        return "屏幕资源不足，请重试";
    case NEST_OTA_ERRCODE_TIMEOUT:
        return "升级超时，请重试";
    case NEST_OTA_ERRCODE_NONE:
        return "";
    default:
        return "固件校验失败";
    }
}

/* The OTA view mirrors the device's own upgrade lifecycle instead of a static
 * "go to your phone" line. It reads nest_ota_phase() / nest_ota_get_progress()
 * / nest_ota_last_errcode() - the same three the phone gets on the 0x15 notify
 * - so the screen and the phone never disagree about where the upgrade is.
 *
 * Called on entry (render_view) and every poll tick while the view is up. */
static void update_ota_status(void)
{
    static char buf[WF_STATUS_MAX];
    const uint8_t phase = nest_ota_phase();
    const uint8_t err = nest_ota_last_errcode();
    uint8_t pct = 0;
    nest_ota_get_progress(NULL, &pct, NULL, NULL);

    if (err != NEST_OTA_ERRCODE_NONE) {
        snprintf(buf, sizeof(buf), "升级失败：%s", ota_err_text(err));
        lv_label_set_text(s_ui.status, buf);
        lv_obj_add_flag(s_ui.ota_bar, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    switch (phase) {
    case NEST_OTA_PHASE_DOWNLOAD:
        snprintf(buf, sizeof(buf), "正在下载固件 %u%%", (unsigned)pct);
        lv_label_set_text(s_ui.status, buf);
        lv_obj_clear_flag(s_ui.ota_bar, LV_OBJ_FLAG_HIDDEN);
        lv_bar_set_value(s_ui.ota_bar, pct, LV_ANIM_OFF);
        return;
    case NEST_OTA_PHASE_VERIFY:
        lv_label_set_text(s_ui.status, "校验固件中…");
        lv_obj_clear_flag(s_ui.ota_bar, LV_OBJ_FLAG_HIDDEN);
        lv_bar_set_value(s_ui.ota_bar, 100, LV_ANIM_OFF);
        return;
    case NEST_OTA_PHASE_COMMIT:
        lv_label_set_text(s_ui.status, "正在写入…");
        lv_obj_clear_flag(s_ui.ota_bar, LV_OBJ_FLAG_HIDDEN);
        lv_bar_set_value(s_ui.ota_bar, 100, LV_ANIM_OFF);
        return;
    case NEST_OTA_PHASE_REBOOT:
        lv_label_set_text(s_ui.status, "升级完成，即将重启");
        lv_obj_add_flag(s_ui.ota_bar, LV_OBJ_FLAG_HIDDEN);
        return;
    case NEST_OTA_PHASE_IDLE:
    default:
        break;
    }

    /* IDLE: the window is open but nothing has been fetched yet. Say which
     * terminal this is (the phone lists rows by name) and whether a phone is
     * already holding the link - "waiting" vs "connected, about to go" read
     * very differently to the person standing at the clock. */
    const char *name = nest_wifi_prov_device_name();
    const char *version = esp_app_get_description()->version;
    if (nest_wifi_prov_ota_client_connected()) {
        snprintf(buf, sizeof(buf), "已连接，准备升级\n%s · %s", name, version);
    } else if (name != NULL && name[0] != '\0') {
        snprintf(buf, sizeof(buf), "等待小程序连接\n%s · %s", name, version);
    } else {
        snprintf(buf, sizeof(buf), "等待小程序连接\n版本 %s", version);
    }
    lv_label_set_text(s_ui.status, buf);
    lv_obj_add_flag(s_ui.ota_bar, LV_OBJ_FLAG_HIDDEN);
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
    } else if (btn == s_ui.btn_b) {
        lv_label_set_text(s_ui.label_b, text);
    } else {
        lv_label_set_text(s_ui.label_c, text);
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

    /* Button C is the third button of the three-across layout and nothing else,
     * so it is hidden here rather than in the eight cases that do not use it.
     * A view added later then loses nothing by omitting it, instead of
     * inheriting a button placed - and labelled - for a different view. */
    show_button(s_ui.btn_c, NULL, 0, 0, false);
    /* OTA progress bar is only ever shown by update_ota_status(); hide it on
     * every view change so a non-OTA view never inherits a stale fill. */
    lv_obj_add_flag(s_ui.ota_bar, LV_OBJ_FLAG_HIDDEN);

    switch (s_ui.view) {
    case WF_VIEW_ENTRY:
        status_set("把家里的 Wi-Fi 交给它");
        show_button(s_ui.btn_a, "小程序配网", WF_BTN_A_X, WF_BTN_SINGLE_W, true);
        show_button(s_ui.btn_b, NULL, 0, 0, false);
        return;

    case WF_VIEW_MANAGE:
        /* Three across, in the order a user is most likely to want them:
         * 固件升级 (it needs no other step and it is why anyone opens this
         * panel on a working network), 重新配网, then 忘记网络 last because it
         * is the one that cannot be undone.
         *
         * 重新配网 keeps its old meaning and its old consequence - entering it
         * drops the current association, because a session that exists to be
         * handed a new network has to. 固件升级 deliberately does not: it opens
         * the OTA window instead, and that window's whole reason for existing is
         * to be discoverable *without* giving up the network the image arrives
         * over. None of these is 关闭: a tap on any empty spot of the panel
         * still dismisses (handle_hit's WF_HIT_NONE branch), so no button has to
         * be spent on a way out. */
        status_with_network(nest_wifi_is_connected() ? "家里的网络已连上" : "上次连的是");
        show_button(s_ui.btn_a, "固件升级", WF_BTN3_A_X, WF_BTN3_W, true);
        show_button(s_ui.btn_b, "重新配网", WF_BTN3_B_X, WF_BTN3_W, true);
        show_button(s_ui.btn_c, "忘记网络", WF_BTN3_C_X, WF_BTN3_W, true);
        return;

    case WF_VIEW_WAITING:
        status_with_mini_program();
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
        /* Deliberately no entry button: BLE registration failed, so there is no
         * second channel to offer and nothing here can fix it. Say so plainly
         * instead of showing a button that can only fail. */
        status_set("今天配不了网，过一会儿再试");
        show_button(s_ui.btn_a, "取消", WF_BTN_A_X, WF_BTN_SINGLE_W, true);
        show_button(s_ui.btn_b, NULL, 0, 0, false);
        return;

    case WF_VIEW_FORGET:
        status_set("确定要忘记这个网络吗？");
        show_button(s_ui.btn_a, "忘记", WF_BTN_A_X, WF_BTN_W, true);
        show_button(s_ui.btn_b, "取消", WF_BTN_B_X, WF_BTN_W, true);
        return;

    case WF_VIEW_OTA:
        /* One button, and it is 取消. There is nothing else to offer: the
         * terminal's job during this view is to stay discoverable while the mini
         * program drives the upgrade, and every control over the upgrade itself
         * lives on the phone. What the screen DOES owe the user is a mirror of
         * the upgrade it is watching - update_ota_status() reads the device's own
         * OTA phase / progress and shows it, so the thirty-odd seconds of a
         * download are not a blank "go look at your phone" panel. */
        update_ota_status();
        show_button(s_ui.btn_a, "取消", WF_BTN_A_X, WF_BTN_SINGLE_W, true);
        show_button(s_ui.btn_b, NULL, 0, 0, false);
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
    lv_obj_set_style_radius(btn, NEST_UI_R_LG, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(WF_COLOR_BUTTON), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    /* V1 决策 A：填充相对面板只有 1.35:1，边界在弱光下会糊掉。补 1 px 描边
     * （3.01:1）而不是把填充调亮 —— 加亮会让它从「面板上的控件」变成「另一块面板」。 */
    lv_obj_set_style_border_width(btn, NEST_UI_STROKE_W, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(NEST_UI_C_STROKE), 0);
    lv_obj_set_style_border_opa(btn, LV_OPA_COVER, 0);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *label = lv_label_create(btn);
    /* nest_font_16 and not montserrat: these are Chinese labels and montserrat
     * has no CJK glyphs at all. */
    lv_obj_set_style_text_font(label, NEST_UI_T_BODY_CJK, 0);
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
    lv_obj_set_style_text_font(s_ui.status, NEST_UI_T_BODY_CJK, 0);
    lv_obj_set_style_text_color(s_ui.status, lv_color_hex(WF_COLOR_STATUS), 0);
    lv_obj_set_style_text_align(s_ui.status, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_ui.status, LV_LABEL_LONG_WRAP);

    s_ui.btn_a = make_button();
    s_ui.label_a = lv_obj_get_child(s_ui.btn_a, 0);
    s_ui.btn_b = make_button();
    s_ui.label_b = lv_obj_get_child(s_ui.btn_b, 0);
    s_ui.btn_c = make_button();
    s_ui.label_c = lv_obj_get_child(s_ui.btn_c, 0);

    s_ui.ota_bar = lv_bar_create(s_ui.panel);
    lv_obj_remove_style_all(s_ui.ota_bar);
    lv_obj_set_pos(s_ui.ota_bar, 14, 42);
    lv_obj_set_size(s_ui.ota_bar, 220, 5);
    lv_obj_set_style_radius(s_ui.ota_bar, 3, LV_PART_MAIN);
    lv_obj_set_style_radius(s_ui.ota_bar, 3, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_ui.ota_bar, lv_color_hex(0x1A2330), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_ui.ota_bar, lv_color_hex(0x4DA3FF), LV_PART_INDICATOR);
    lv_obj_add_flag(s_ui.ota_bar, LV_OBJ_FLAG_HIDDEN);
}

/* -------------------------------------------------------------- session flow */

/* Opening a channel is two bells, not one, and both have to ring: coex owns the
 * bounded radio session (180 s, audio precedence, the sync ride-along after a
 * success) while the channel module owns the hotspot itself. Starting one from
 * inside the other is what previously left the screen and the radio disagreeing
 * about whether provisioning was running. */
/* Runs OUTSIDE the LVGL lock. Reports what the UI needs through the
 * out-parameters instead of calling set_view() itself - see wf_action_t. */
static bool session_start_radio(wf_channel_t *channel_out, bool *dropped_out)
{
    bool dropped = false;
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
        dropped = true;
        ESP_LOGI(TAG, "dropped the current association to make room for a new one");
    }

    if (nest_radio_coex_state() == NEST_COEX_PROVISIONING) {
        nest_radio_coex_exit_provisioning(false);
    }

    if (nest_radio_coex_enter_provisioning() != ESP_OK) {
        ESP_LOGW(TAG, "coex refused to enter provisioning");
        return false;
    }

    if (nest_wifi_prov_ble_available()) {
        nest_wifi_prov_set_mode(true);
        *channel_out = WF_CHANNEL_BLE;
    } else {
        /* Nothing to fall back to: the SoftAP channel (wifi_prov_mgr) was
         * removed on 2026-10-16, so BLE being unusable means provisioning is
         * genuinely unavailable. Hand the radio token back before reporting -
         * leaving coex in PROVISIONING with no channel up is what used to keep
         * the icon amber for a full 180 s with nothing behind it. */
        nest_radio_coex_exit_provisioning(false);
        return false;
    }

    *dropped_out = dropped;
    return true;
}

/* User-initiated end of a session: the hotspot goes away and the radio tokes
 * are given straight back. Deliberately does NOT touch the screensaver - that
 * is app_main's reconcile below, which covers this exit and every other one. */
static void session_cancel_radio(bool was_dropped)
{
    stop_active_channel();
    nest_radio_coex_exit_provisioning(false);

    /* Cancelling has to put back what starting the session took away.
     * nest_wifi_disconnect() arms the driver's retry counter precisely so that
     * a disconnect is not undone behind our back, which means "I changed my
     * mind" would otherwise leave the terminal offline until the next sync
     * window - hours later.
     *
     * `was_dropped` is the flag session_start_radio() reported, snapshotted
     * under the lock by the caller: this runs unlocked and must not read s_ui. */
    if (was_dropped) {
        if (nest_wifi_connect_saved() != ESP_OK) {
            ESP_LOGW(TAG, "could not restore the previous network after cancel");
        }
    }
}

/* Erases the credential. The toast and the view change are LVGL work and stay
 * in apply_action(); this only reports whether the erase worked. */
static bool network_forget_radio(void)
{
    /* Nothing to restore afterwards: nest_wifi_forget() drops the association
     * and there are no credentials left to reconnect to. */
    const bool ok = nest_wifi_forget() == ESP_OK;
    if (ok) {
        ESP_LOGI(TAG, "forgot the stored network");
    } else {
        ESP_LOGW(TAG, "forget failed");
    }
    return ok;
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

    /* The OTA view makes a promise that expires on its own: it tells the user
     * to go and find this terminal in the mini program, and the window it
     * describes closes after 180 s with nothing connected. A panel still
     * pointing at a terminal that has stopped advertising is worse than one
     * that admits the attempt is over - and backing out here lands the user on
     * the panel they came from, which is exactly what 取消 would have done.
     *
     * It also must not fall through: the coex guard below is about
     * provisioning, and an OTA view is never in that state. */
    if (s_ui.view == WF_VIEW_OTA) {
        /* Mirror the upgrade as it actually progresses (see update_ota_status).
         * This is the only view whose words are driven by the OTA module rather
         * than by the provisioning driver, so it is painted every tick instead
         * of on driver edges. */
        update_ota_status();
        if (!nest_wifi_prov_ota_window_open()) {
            set_view(nest_wifi_has_saved_credentials() ? WF_VIEW_MANAGE : WF_VIEW_ENTRY);
        }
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

/* A tap lands on a button where that button IS, not where the geometry
 * constants put it.
 *
 * WF_BTN_A_X / WF_BTN_B_X describe the two-across layout; the three-across one
 * (WF_BTN3_*) puts button B at 143 and button C at 224, so a test that kept
 * quoting the constants would miss every tap on B and find a button C that
 * isn't there. Reading the widgets also makes the single-wide buttons (236 px)
 * work without a third set of X constants to keep in step.
 *
 * Hidden buttons are skipped, and a hidden button keeps stale coordinates -
 * which is exactly why the visibility check has to come first. */
static bool hit_button(lv_obj_t *btn, uint16_t x, uint16_t y, int32_t height)
{
    if (btn == NULL || lv_obj_has_flag(btn, LV_OBJ_FLAG_HIDDEN)) {
        return false;
    }
    /* Widgets are children of the panel, so their coordinates are
     * panel-relative; a touch event carries screen coordinates. This is
     * WF_REL_X / WF_REL_Y run backwards, at the one place that has to. */
    return point_in_rect((int32_t)x, (int32_t)y,
                         lv_obj_get_x(btn) + WF_PANEL_X,
                         lv_obj_get_y(btn) + WF_PANEL_Y,
                         lv_obj_get_width(btn), height);
}

static wf_hit_t hit_test(uint16_t x, uint16_t y)
{
    const int32_t height = lv_obj_get_height(s_ui.btn_a);

    if (hit_button(s_ui.btn_a, x, y, height)) {
        return WF_HIT_A;
    }
    if (hit_button(s_ui.btn_b, x, y, height)) {
        return WF_HIT_B;
    }
    if (hit_button(s_ui.btn_c, x, y, height)) {
        return WF_HIT_C;
    }
    return WF_HIT_NONE;
}

/* --------------------------------------------------------------- tap handling
 *
 * A tap used to be handled whole inside the LVGL lock. That was wrong:
 * nest_lcd_lock(ms) bounds only how long we WAIT for the lock - once taken it is
 * held until unlock, so a Wi-Fi reconnect or an NVS erase inside it froze the
 * whole screen for as long as they took (AGENTS.md R6). The radio
 * half may not run under the lock and the widget half may not run outside it, so
 * one tap is now three steps:
 *
 *   1. decide_action()  - under the lock: read the view, say WHAT to do
 *   2. perform_action() - unlocked: the radio / NVS / flash work
 *   3. apply_action()   - under the lock again: set_view / toast / sheet_closed
 *
 * The lock is dropped between 1 and 3, so step 1 snapshots everything step 3
 * needs (including the dropped-association flag) instead of re-reading it later.
 */

typedef enum {
    WF_ACT_NONE = 0,
    WF_ACT_CLOSE,               /* sheet_closed()                              */
    WF_ACT_START,               /* open a provisioning session (radio)         */
    WF_ACT_CANCEL,              /* end the session, keep the panel             */
    WF_ACT_CANCEL_AND_CLOSE,
    WF_ACT_FORGET,              /* erase the stored credential (NVS)           */
    WF_ACT_VIEW_FORGET,         /* pure UI: go to the confirm step             */
    WF_ACT_VIEW_MANAGE_OR_ENTRY,/* pure UI: back out of the confirm step       */
    /* The OTA trio. These are NOT pure UI and they are deliberately not the
     * WF_ACT_CANCEL machinery either: that path ends a coex session (and its
     * exit_provisioning() call), and an OTA window has no coex session to end -
     * borrowing it would be borrowing its side effects too. */
    WF_ACT_VIEW_OTA,            /* open the advertising window, go to its view */
    WF_ACT_OTA_CANCEL,          /* close the window, keep the panel            */
    WF_ACT_OTA_CANCEL_AND_CLOSE /* close the window and the panel              */
} wf_action_t;

/* What the unlocked half learned that the locked half needs. */
typedef struct {
    bool started;
    bool forgot;
    bool has_credentials; /* read after a forget, decides the next view */
    wf_channel_t channel;
    bool dropped;
} wf_side_effect_t;

static wf_action_t decide_action(wf_hit_t hit)
{
    if (hit == WF_HIT_NONE) {
        /* A tap that misses both buttons dismisses: with no X anywhere on the
         * panel there has to be a way out that does not require knowing a hidden
         * gesture, and "tap somewhere empty" is the one already used everywhere
         * else on this product. */
        if (s_ui.view == WF_VIEW_FORGET) {
            return WF_ACT_VIEW_MANAGE_OR_ENTRY;
        }
        /* Dismissing the OTA view has to close the advertising window with it.
         * A beacon left on air with nobody looking at the panel that opened it
         * is exactly the always-on advertisement this panel exists to avoid. */
        if (s_ui.view == WF_VIEW_OTA) {
            return WF_ACT_OTA_CANCEL_AND_CLOSE;
        }
        const bool in_session = s_ui.view == WF_VIEW_WAITING || s_ui.view == WF_VIEW_CONNECTING ||
                                s_ui.view == WF_VIEW_FAILED || s_ui.view == WF_VIEW_TIMEOUT ||
                                s_ui.view == WF_VIEW_UNAVAILABLE;
        return in_session ? WF_ACT_CANCEL_AND_CLOSE : WF_ACT_CLOSE;
    }

    /* Button A means something different in every view, and so does a miss:
     * the label on screen is the user's only map, so each case is spelled out
     * rather than collapsed into "primary/secondary". */
    const bool primary = (hit == WF_HIT_A);
    switch (s_ui.view) {
    case WF_VIEW_ENTRY:
        return primary ? WF_ACT_START : WF_ACT_CLOSE;

    case WF_VIEW_WAITING:
    case WF_VIEW_CONNECTING:
    case WF_VIEW_UNAVAILABLE:
        return primary ? WF_ACT_CANCEL_AND_CLOSE : WF_ACT_NONE;

    case WF_VIEW_FAILED:
    case WF_VIEW_TIMEOUT:
        /* One more try means a whole new window, not a continuation of the old
         * one: coex restarts its clock when it is entered again, which is
         * exactly what makes the 180 s a real wall clock. */
        return primary ? WF_ACT_START : WF_ACT_CANCEL_AND_CLOSE;

    case WF_VIEW_MANAGE:
        /* Three buttons, three different verbs, and the labels are the only map
         * the user has - so each hit is named rather than collapsed into
         * primary/secondary.
         *
         * 固件升级 opens the OTA advertising window: a beacon, nothing else.
         * 重新配网 is the ordinary session start (same as the entry view), whose
         * one difference is that an association may have to be dropped first -
         * session_start_radio() owns that. */
        if (hit == WF_HIT_A) {
            return WF_ACT_VIEW_OTA;
        }
        return (hit == WF_HIT_B) ? WF_ACT_START : WF_ACT_VIEW_FORGET;

    case WF_VIEW_FORGET:
        return primary ? WF_ACT_FORGET : WF_ACT_VIEW_MANAGE_OR_ENTRY;

    case WF_VIEW_OTA:
        return primary ? WF_ACT_OTA_CANCEL : WF_ACT_NONE;
    }
    return WF_ACT_NONE;
}

static void perform_action(wf_action_t action, bool was_dropped, wf_side_effect_t *se)
{
    switch (action) {
    case WF_ACT_START:
        se->started = session_start_radio(&se->channel, &se->dropped);
        break;
    case WF_ACT_CANCEL:
    case WF_ACT_CANCEL_AND_CLOSE:
        session_cancel_radio(was_dropped);
        break;
    case WF_ACT_FORGET:
        se->forgot = network_forget_radio();
        se->has_credentials = nest_wifi_has_saved_credentials();
        break;
    case WF_ACT_VIEW_OTA:
        /* Opening the OTA window is a real radio change, so it happens here and
         * not under the LVGL lock: it takes the same mutex the NimBLE host and
         * the poll do. It is a flag and a timestamp, but a lock held across a
         * screen update is a lock held too long regardless of its contents. */
        nest_wifi_prov_ble_start_ota_window();
        break;
    case WF_ACT_OTA_CANCEL:
    case WF_ACT_OTA_CANCEL_AND_CLOSE:
        nest_wifi_prov_ble_stop_ota_window();
        break;
    default:
        break;
    }
}

static void apply_action(wf_action_t action, const wf_side_effect_t *se)
{
    switch (action) {
    case WF_ACT_START:
        if (se->started) {
            s_ui.channel = se->channel;
            s_ui.dropped_association = se->dropped;
            /* Re-seed the driver edge: whatever the driver is doing right now
             * predates this view, so only a NEW transition may move the words. */
            s_ui.last_state = nest_wifi_get_state();
            set_view(WF_VIEW_WAITING);
        } else {
            set_view(WF_VIEW_UNAVAILABLE);
        }
        break;
    case WF_ACT_CANCEL:
        s_ui.dropped_association = false;
        break;
    case WF_ACT_CANCEL_AND_CLOSE:
        s_ui.dropped_association = false;
        sheet_closed();
        break;
    case WF_ACT_FORGET:
        s_ui.dropped_association = false;
        nest_ui_show_toast(se->forgot ? "已忘记，再用小程序配网" : "清除失败");
        /* The panel stays where it is and becomes the entry panel. Closing it
         * here would push the user back to a bare dial they have to tap again
         * for something they already said they wanted to do. */
        set_view(se->has_credentials ? WF_VIEW_MANAGE : WF_VIEW_ENTRY);
        break;
    case WF_ACT_VIEW_FORGET:
        set_view(WF_VIEW_FORGET);
        break;
    case WF_ACT_VIEW_MANAGE_OR_ENTRY:
        set_view(nest_wifi_has_saved_credentials() ? WF_VIEW_MANAGE : WF_VIEW_ENTRY);
        break;
    case WF_ACT_VIEW_OTA:
        /* Only if there is a service to advertise. A device whose GATT server
         * never came up cannot be upgraded over BLE either, and UNAVAILABLE is
         * already the view this panel uses to say "the channel is gone". */
        set_view(nest_wifi_prov_ble_available() ? WF_VIEW_OTA : WF_VIEW_UNAVAILABLE);
        break;
    case WF_ACT_OTA_CANCEL:
        set_view(nest_wifi_has_saved_credentials() ? WF_VIEW_MANAGE : WF_VIEW_ENTRY);
        break;
    case WF_ACT_OTA_CANCEL_AND_CLOSE:
        sheet_closed();
        break;
    case WF_ACT_CLOSE:
        sheet_closed();
        break;
    case WF_ACT_NONE:
    default:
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

    /* Two locked windows with the radio work in between - see the note above
     * wf_action_t for why one tap is no longer one critical section. */
    if (!nest_lcd_lock(30)) {
        return true;
    }
    const wf_hit_t hit = hit_test(event->x, event->y);
    const wf_action_t action = decide_action(hit);
    /* Snapshot: perform_action() runs unlocked and must not read s_ui. */
    const bool was_dropped = s_ui.dropped_association;
    nest_lcd_unlock();

    wf_side_effect_t se = { 0 };
    perform_action(action, was_dropped, &se);

    if (!nest_lcd_lock(30)) {
        /* The side effect has already happened, so dropping the view update is
         * the lesser evil compared with blocking the render task a second time. */
        ESP_LOGW(TAG, "touch: could not re-take the lock, view not updated");
        return true;
    }
    apply_action(action, &se);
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
    if (s_ui.view == WF_VIEW_ENTRY && !nest_wifi_prov_ble_available()) {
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
