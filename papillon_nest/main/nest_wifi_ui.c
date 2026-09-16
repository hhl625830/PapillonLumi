#include "nest_wifi_ui.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "nest_lcd.h"
#include "nest_ui.h"
#include "nest_wifi.h"
#include "nest_wifi_prov.h"

static const char *TAG = "nest_wifi_ui";

#define WF_PASS_MAX 64
#define WF_AP_ROWS 6
#define WF_AP_ROW_H 30
#define WF_AP_ROW_GAP 6
#define WF_AP_ROW_Y0 76
#define WF_AP_ROW_X 40
#define WF_AP_ROW_W 280

#define WF_KEY_ROW_Y0 132
#define WF_KEY_H 34
#define WF_KEY_GAP 1
#define WF_KEY_AREA_X 32
#define WF_KEY_AREA_W 296
#define WF_TOUCH_HIT_PAD 3
#define WF_KEY_MAX 44

typedef enum {
    WF_KEY_LETTER = 0, /* param = ascii code */
    WF_KEY_BACKSPACE,
    WF_KEY_SHIFT,
    WF_KEY_MODE, /* abc <-> 123 */
    WF_KEY_SPACE,
    WF_KEY_CONNECT,
    WF_KEY_CLOSE,
    WF_KEY_BACK, /* back to the SSID list */
} wf_key_action_t;

typedef struct {
    uint16_t x, y, w, h;
    wf_key_action_t action;
    char base;       /* base letter/digit (case applied on render) */
    bool chinese;    /* render with nest_font_16 (multi-byte label) */
    const char *label; /* static label override */
} wf_key_t;

typedef enum {
    WF_VIEW_LIST = 0,
    WF_VIEW_PASS,
} wf_view_t;

typedef enum {
    WF_HIT_NONE = 0,
    WF_HIT_CLOSE,
    WF_HIT_FORGET,
    WF_HIT_SHOW,
    WF_HIT_RESCAN,
    WF_HIT_AP_BASE,
    WF_HIT_KEY_BASE = 32,
} wf_hit_t;

typedef struct {
    lv_obj_t *overlay;
    wf_view_t view;
    lv_obj_t *title;
    lv_obj_t *status;
    lv_obj_t *close_btn;
    lv_obj_t *forget_btn;

    lv_obj_t *list_page;
    lv_obj_t *ap_rows[WF_AP_ROWS];
    lv_obj_t *rescan_btn;

    lv_obj_t *pass_page;
    lv_obj_t *ssid_label;
    lv_obj_t *pass_panel;
    lv_obj_t *pass_label;
    lv_obj_t *show_btn;

    wf_key_t keys[44];
    uint8_t key_count;
    lv_obj_t *key_objs[44];
    lv_obj_t *key_labels[44];

    nest_wifi_ap_t aps[WF_AP_ROWS];
    uint8_t ap_count;
    char target_ssid[NEST_WIFI_SSID_LEN];
    bool target_encrypted;
    char pass[WF_PASS_MAX + 1];
    uint8_t pass_len;
    bool show_plain;
    bool caps;
    bool numeric;

    bool open;
    bool connecting;
    bool scan_running;
    bool scan_done;
    lv_timer_t *poll_timer;
    wf_hit_t active_hit;
} wf_state_t;

static wf_state_t s_wf;

extern const lv_font_t nest_font_16;
static void close_overlay_locked(void);

static void status_set(const char *text)
{
    if (s_wf.status) {
        lv_label_set_text(s_wf.status, text);
    }
}

static void refresh_forget_btn(void)
{
    if (!s_wf.forget_btn) {
        return;
    }
    /* Only offer "forget" on the list view, and only when something is stored. */
    bool visible = s_wf.view == WF_VIEW_LIST && nest_wifi_has_saved_credentials();
    if (visible) {
        lv_obj_clear_flag(s_wf.forget_btn, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_wf.forget_btn, LV_OBJ_FLAG_HIDDEN);
    }
}

static void refresh_status_line(void)
{
    if (s_wf.connecting) {
        status_set("连接中...");
        refresh_forget_btn();
        return;
    }
    switch (nest_wifi_get_state()) {
    case NEST_WIFI_STATE_CONNECTED:
        lv_label_set_text_fmt(s_wf.status, "已连接 · %s", nest_wifi_get_ssid());
        break;
    case NEST_WIFI_STATE_CONNECTING:
        status_set("连接中...");
        break;
    case NEST_WIFI_STATE_FAILED:
        status_set("连接失败，请重试");
        break;
    default:
        status_set(nest_wifi_has_saved_credentials() ? "已保存，等待连接" : "未联网");
        break;
    }
    refresh_forget_btn();
}

/* Show the "重新扫描" button only when the list is empty but no scan is in
 * flight — that is exactly the "scan failed / nothing found" dead-end state
 * that previously had no way out. */
static void refresh_rescan_btn(void)
{
    if (!s_wf.rescan_btn) {
        return;
    }
    bool show = s_wf.view == WF_VIEW_LIST && !s_wf.scan_running && s_wf.ap_count == 0;
    if (show) {
        lv_obj_clear_flag(s_wf.rescan_btn, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_wf.rescan_btn, LV_OBJ_FLAG_HIDDEN);
    }
}

static void refresh_pass_label(void)
{
    if (!s_wf.pass_label) {
        return;
    }
    if (s_wf.pass_len == 0) {
        lv_label_set_text(s_wf.pass_label, s_wf.show_plain ? "" : "Password");
        return;
    }
    if (s_wf.show_plain) {
        lv_label_set_text(s_wf.pass_label, s_wf.pass);
    } else {
        char dots[WF_PASS_MAX + 1];
        for (uint8_t i = 0; i < s_wf.pass_len; ++i) {
            dots[i] = '*';
        }
        dots[s_wf.pass_len] = '\0';
        lv_label_set_text(s_wf.pass_label, dots);
    }
}

static void refresh_show_btn(void)
{
    if (s_wf.show_btn) {
        lv_label_set_text(s_wf.show_btn, s_wf.show_plain ? LV_SYMBOL_EYE_CLOSE : LV_SYMBOL_EYE_OPEN);
    }
}

static bool point_in_rect(int32_t x, int32_t y, int32_t rx, int32_t ry, int32_t rw, int32_t rh)
{
    return x >= rx && x <= rx + rw && y >= ry && y <= ry + rh;
}

/* ---- keyboard layout ---------------------------------------------------- */

static uint16_t row_place(wf_key_t *keys, uint8_t count, uint16_t y, uint16_t total_w)
{
    uint16_t used = 0;
    for (uint8_t i = 0; i < count; ++i) {
        used += keys[i].w + WF_KEY_GAP;
    }
    used -= WF_KEY_GAP;
    uint16_t x = WF_KEY_AREA_X + (WF_KEY_AREA_W - used) / 2;
    for (uint8_t i = 0; i < count; ++i) {
        keys[i].x = x;
        keys[i].y = y;
        keys[i].h = WF_KEY_H;
        x += keys[i].w + WF_KEY_GAP;
    }
    return y + WF_KEY_H;
}

static uint8_t build_alpha_keys(wf_key_t *keys, uint8_t *row_counts)
{
    uint8_t n = 0;

    static const char *row0 = "qwertyuiop";
    static const char *row1 = "asdfghjkl";
    static const char *row2 = "zxcvbnm";

    for (const char *p = row0; *p; ++p) {
        keys[n++] = (wf_key_t){ .w = 28, .action = WF_KEY_LETTER, .base = *p };
    }
    row_counts[0] = n;
    for (const char *p = row1; *p; ++p) {
        keys[n++] = (wf_key_t){ .w = 28, .action = WF_KEY_LETTER, .base = *p };
    }
    row_counts[1] = n - row_counts[0];
    keys[n++] = (wf_key_t){ .w = 36, .action = WF_KEY_SHIFT, .label = "Aa" };
    for (const char *p = row2; *p; ++p) {
        keys[n++] = (wf_key_t){ .w = 26, .action = WF_KEY_LETTER, .base = *p };
    }
    keys[n++] = (wf_key_t){ .w = 36, .action = WF_KEY_BACKSPACE, .label = "DEL" };
    row_counts[2] = n - row_counts[0] - row_counts[1];
    keys[n++] = (wf_key_t){ .w = 44, .action = WF_KEY_MODE, .label = "123" };
    keys[n++] = (wf_key_t){ .w = 88, .action = WF_KEY_SPACE, .label = "Space" };
    keys[n++] = (wf_key_t){ .w = 28, .action = WF_KEY_LETTER, .base = '.' };
    keys[n++] = (wf_key_t){ .w = 28, .action = WF_KEY_LETTER, .base = '-' };
    keys[n++] = (wf_key_t){ .w = 80, .action = WF_KEY_CONNECT, .label = "Connect" };
    row_counts[3] = n - row_counts[0] - row_counts[1] - row_counts[2];
    return n;
}

static uint8_t build_numeric_keys(wf_key_t *keys, uint8_t *row_counts)
{
    uint8_t n = 0;

    static const char *row0 = "1234567890";
    static const char *row1 = "@#$%&*()\"'";
    /* '_' and '~' are common in Wi-Fi passwords; '<' '>' are not. */
    static const char *row2 = "/\\;:,+=_~";

    for (const char *p = row0; *p; ++p) {
        keys[n++] = (wf_key_t){ .w = 28, .action = WF_KEY_LETTER, .base = *p };
    }
    row_counts[0] = n;
    for (const char *p = row1; *p; ++p) {
        keys[n++] = (wf_key_t){ .w = 28, .action = WF_KEY_LETTER, .base = *p };
    }
    row_counts[1] = n - row_counts[0];
    for (const char *p = row2; *p; ++p) {
        keys[n++] = (wf_key_t){ .w = 24, .action = WF_KEY_LETTER, .base = *p };
    }
    keys[n++] = (wf_key_t){ .w = 36, .action = WF_KEY_BACKSPACE, .label = "DEL" };
    row_counts[2] = n - row_counts[0] - row_counts[1];
    keys[n++] = (wf_key_t){ .w = 44, .action = WF_KEY_MODE, .label = "ABC" };
    keys[n++] = (wf_key_t){ .w = 88, .action = WF_KEY_SPACE, .label = "Space" };
    keys[n++] = (wf_key_t){ .w = 28, .action = WF_KEY_LETTER, .base = '!' };
    keys[n++] = (wf_key_t){ .w = 28, .action = WF_KEY_LETTER, .base = '?' };
    keys[n++] = (wf_key_t){ .w = 80, .action = WF_KEY_CONNECT, .label = "Connect" };
    row_counts[3] = n - row_counts[0] - row_counts[1] - row_counts[2];
    return n;
}

static void layout_keys(void)
{
    uint8_t row_counts[4] = { 0 };
    s_wf.key_count = s_wf.numeric ? build_numeric_keys(s_wf.keys, row_counts)
                                  : build_alpha_keys(s_wf.keys, row_counts);
    uint16_t y = WF_KEY_ROW_Y0;
    uint8_t offset = 0;
    for (uint8_t r = 0; r < 4; ++r) {
        y = row_place(&s_wf.keys[offset], row_counts[r], y, WF_KEY_AREA_W);
        offset += row_counts[r];
    }
}

static void ensure_key_objects(void)
{
    if (!s_wf.pass_page) {
        return;
    }
    for (uint8_t i = 0; i < WF_KEY_MAX; ++i) {
        if (s_wf.key_objs[i]) {
            continue;
        }
        lv_obj_t *btn = lv_obj_create(s_wf.pass_page);
        lv_obj_remove_style_all(btn);
        lv_obj_set_style_radius(btn, 6, 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(btn, 1, 0);
        lv_obj_set_style_border_color(btn, lv_color_hex(0x2A3342), 0);

        lv_obj_t *lbl = lv_label_create(btn);
        lv_obj_center(lbl);
        s_wf.key_objs[i] = btn;
        s_wf.key_labels[i] = lbl;
    }
}

/* Updates the existing key widgets in place. Switching caps / layout used to
 * delete and rebuild ~90 objects, which forced a full-screen redraw and stalled
 * the whole UI for a noticeable moment. */
static void render_keys(void)
{
    if (!s_wf.pass_page) {
        return;
    }
    ensure_key_objects();

    for (uint8_t i = 0; i < WF_KEY_MAX; ++i) {
        lv_obj_t *btn = s_wf.key_objs[i];
        lv_obj_t *lbl = s_wf.key_labels[i];
        if (!btn || !lbl) {
            continue;
        }
        if (i >= s_wf.key_count) {
            lv_obj_add_flag(btn, LV_OBJ_FLAG_HIDDEN);
            continue;
        }

        const wf_key_t *key = &s_wf.keys[i];
        lv_obj_clear_flag(btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(btn, key->x, key->y);
        lv_obj_set_size(btn, key->w, key->h);

        bool accent = key->action == WF_KEY_CONNECT;
        bool active = (key->action == WF_KEY_SHIFT && s_wf.caps);
        lv_obj_set_style_bg_color(btn, lv_color_hex(accent ? 0xFF5D6C : (active ? 0x3A4656 : 0x141A24)), 0);
        lv_obj_set_style_text_font(lbl, key->chinese ? &nest_font_16 : &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(
            lbl, lv_color_hex(accent ? 0xFFFFFF : (active ? 0xFF5D6C : 0xE8EDF5)), 0);

        if (key->label) {
            lv_label_set_text(lbl, key->label);
        } else if (key->action == WF_KEY_LETTER) {
            char text[2] = { key->base, '\0' };
            if (!s_wf.numeric && s_wf.caps && key->base >= 'a' && key->base <= 'z') {
                text[0] = (char)(key->base - 'a' + 'A');
            }
            lv_label_set_text(lbl, text);
        }
    }
}

/* ---- list view ----------------------------------------------------------- */

static void render_list_rows(void)
{
    if (!s_wf.list_page) {
        return;
    }
    for (uint8_t i = 0; i < WF_AP_ROWS; ++i) {
        if (s_wf.ap_rows[i]) {
            lv_obj_del(s_wf.ap_rows[i]);
            s_wf.ap_rows[i] = NULL;
        }
    }

    for (uint8_t i = 0; i < s_wf.ap_count && i < WF_AP_ROWS; ++i) {
        const nest_wifi_ap_t *ap = &s_wf.aps[i];
        lv_obj_t *row = lv_obj_create(s_wf.list_page);
        lv_obj_remove_style_all(row);
        lv_obj_set_pos(row, WF_AP_ROW_X, WF_AP_ROW_Y0 + i * (WF_AP_ROW_H + WF_AP_ROW_GAP));
        lv_obj_set_size(row, WF_AP_ROW_W, WF_AP_ROW_H);
        lv_obj_set_style_radius(row, 8, 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x141A24), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);

        lv_obj_t *ssid = lv_label_create(row);
        /* SSIDs are arbitrary user text (often Chinese): montserrat has no CJK
         * glyphs, so the CJK-capable nest_font_16 is mandatory here. */
        lv_obj_set_style_text_font(ssid, &nest_font_16, 0);
        lv_obj_set_style_text_color(ssid, lv_color_hex(0xE8EDF5), 0);
        lv_label_set_text(ssid, ap->ssid);
        lv_obj_set_width(ssid, 196);
        lv_label_set_long_mode(ssid, LV_LABEL_LONG_DOT);
        lv_obj_align(ssid, LV_ALIGN_LEFT_MID, 10, 0);

        lv_obj_t *rssi = lv_label_create(row);
        lv_obj_set_style_text_font(rssi, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(rssi, lv_color_hex(0x8A93A3), 0);
        lv_label_set_text_fmt(rssi, "%d", ap->rssi);
        lv_obj_align(rssi, LV_ALIGN_RIGHT_MID, -10, 0);

        if (ap->encrypted) {
            lv_obj_t *lock = lv_obj_create(row);
            lv_obj_remove_style_all(lock);
            lv_obj_set_size(lock, 8, 8);
            lv_obj_set_style_radius(lock, 2, 0);
            lv_obj_set_style_border_width(lock, 1, 0);
            lv_obj_set_style_border_color(lock, lv_color_hex(0x8A93A3), 0);
            lv_obj_align(lock, LV_ALIGN_RIGHT_MID, -44, 0);
        }
        s_wf.ap_rows[i] = row;
    }
}

/* ---- scan ---------------------------------------------------------------- */

static void scan_task(void *arg)
{
    (void)arg;
    nest_wifi_ap_t aps[WF_AP_ROWS];
    uint8_t count = 0;
    ESP_LOGI(TAG, "scan_task: calling nest_wifi_scan");
    esp_err_t ret = nest_wifi_scan(aps, WF_AP_ROWS, &count);
    ESP_LOGI(TAG, "scan_task: nest_wifi_scan returned %s, count=%u", esp_err_to_name(ret), (unsigned)count);

    if (!s_wf.open) {
        s_wf.scan_running = false;
        vTaskDelete(NULL);
        return;
    }

    /* The scan result must reach the UI even if the LVGL lock is contended:
     * hold the lock only while touching LVGL objects. If the lock is busy,
     * back off briefly and retry a few times instead of silently dropping the
     * result, which would leave the list empty with no visible outcome. */
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (nest_lcd_lock(500)) {
            if (ret == ESP_OK) {
                memcpy(s_wf.aps, aps, sizeof(aps));
                s_wf.ap_count = count;
                s_wf.scan_done = true;
                render_list_rows();
                status_set(count > 0 ? "选择网络" : "未找到网络");
            } else {
                status_set("扫描失败，请重试");
            }
            refresh_rescan_btn();
            nest_lcd_unlock();
            s_wf.scan_running = false;
            vTaskDelete(NULL);
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    /* Even if the lock stayed contended, clear the in-flight flag so the rescan
     * button can surface on the next poll. Do the refresh under the lock if it
     * becomes available, otherwise let poll_timer_cb catch it. */
    s_wf.scan_running = false;
    if (nest_lcd_lock(500)) {
        refresh_rescan_btn();
        nest_lcd_unlock();
    }
    vTaskDelete(NULL);
}

/* Caller must hold the LVGL lock: it touches LVGL objects via status_set and
 * refresh_rescan_btn. Both call sites (open path and rescan hit) hold it. */
static void start_scan(void)
{
    if (s_wf.scan_running) {
        return;
    }
    s_wf.scan_running = true;
    status_set("扫描中...");
    refresh_rescan_btn();
    ESP_LOGI(TAG, "start_scan: creating scan task");
    if (xTaskCreate(scan_task, "wf_scan", 4096, NULL, 4, NULL) != pdPASS) {
        s_wf.scan_running = false;
        status_set("扫描失败，请重试");
        refresh_rescan_btn();
        ESP_LOGE(TAG, "start_scan: task create failed");
    }
}

/* ---- connect polling ------------------------------------------------------ */

static void poll_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (s_wf.connecting) {
        nest_wifi_state_t state = nest_wifi_get_state();
        if (state == NEST_WIFI_STATE_CONNECTING) {
            return;
        }

        s_wf.connecting = false;
        if (state == NEST_WIFI_STATE_CONNECTED) {
            char toast[64];
            snprintf(toast, sizeof(toast), "Wi-Fi 已连接 · %s", s_wf.target_ssid);
            close_overlay_locked();
            nest_ui_show_toast(toast);
        } else {
            status_set("连接失败，请重试");
        }
        return;
    }

    /* Safety net: if a scan finished but the rescan button state was never
     * refreshed (e.g. lock contention in scan_task), fix it up here. */
    if (!s_wf.scan_running && s_wf.view == WF_VIEW_LIST && s_wf.ap_count == 0) {
        refresh_rescan_btn();
    }
}

/* ---- view switching ------------------------------------------------------- */

static void show_view(wf_view_t view)
{
    s_wf.view = view;
    refresh_forget_btn();
    refresh_rescan_btn();
    if (s_wf.list_page) {
        if (view == WF_VIEW_LIST) {
            lv_obj_clear_flag(s_wf.list_page, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_wf.list_page, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (s_wf.pass_page) {
        if (view == WF_VIEW_PASS) {
            lv_obj_clear_flag(s_wf.pass_page, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_wf.pass_page, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void close_overlay_locked(void)
{
    s_wf.open = false;
    s_wf.connecting = false;
    s_wf.active_hit = WF_HIT_NONE;
    s_wf.pass_len = 0;
    memset(s_wf.pass, 0, sizeof(s_wf.pass));
    if (s_wf.overlay) {
        lv_obj_add_flag(s_wf.overlay, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_wf.poll_timer) {
        lv_timer_pause(s_wf.poll_timer);
    }
}

static void enter_pass_view(uint8_t ap_index)
{
    if (ap_index >= s_wf.ap_count) {
        return;
    }
    strlcpy(s_wf.target_ssid, s_wf.aps[ap_index].ssid, sizeof(s_wf.target_ssid));
    s_wf.target_encrypted = s_wf.aps[ap_index].encrypted;
    s_wf.pass_len = 0;
    s_wf.pass[0] = '\0';
    s_wf.show_plain = false;
    s_wf.active_hit = WF_HIT_NONE;
    refresh_pass_label();
    refresh_show_btn();
    if (s_wf.ssid_label) {
        lv_label_set_text(s_wf.ssid_label, s_wf.target_ssid);
    }
    show_view(WF_VIEW_PASS);
}

/* ---- input ---------------------------------------------------------------- */

static void connect_now(void)
{
    if (s_wf.target_encrypted && s_wf.pass_len < 8) {
        status_set("密码至少 8 位");
        return;
    }
    esp_err_t ret = nest_wifi_connect(s_wf.target_ssid, s_wf.pass);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "connect failed: %s", esp_err_to_name(ret));
        /* nest_wifi_connect saves before it dials, so an NVS error means the
         * network was never remembered - say so instead of a generic failure. */
        if (nest_wifi_error_is_storage(ret)) {
            status_set("保存失败，无法记住网络");
        } else {
            status_set("连接失败，请重试");
        }
        return;
    }
    s_wf.connecting = true;
    refresh_status_line();
}

static void key_action(const wf_key_t *key)
{
    switch (key->action) {
    case WF_KEY_LETTER:
        if (s_wf.pass_len < WF_PASS_MAX) {
            char c = key->base;
            if (!s_wf.numeric && s_wf.caps && c >= 'a' && c <= 'z') {
                c = (char)(c - 'a' + 'A');
            }
            s_wf.pass[s_wf.pass_len++] = c;
            s_wf.pass[s_wf.pass_len] = '\0';
            refresh_pass_label();
        }
        break;
    case WF_KEY_BACKSPACE:
        if (s_wf.pass_len > 0) {
            s_wf.pass[--s_wf.pass_len] = '\0';
            refresh_pass_label();
        }
        break;
    case WF_KEY_SHIFT:
        s_wf.caps = !s_wf.caps;
        s_wf.active_hit = WF_HIT_NONE;
        render_keys();
        break;
    case WF_KEY_MODE:
        s_wf.numeric = !s_wf.numeric;
        s_wf.active_hit = WF_HIT_NONE;
        layout_keys();
        render_keys();
        break;
    case WF_KEY_SPACE:
        if (s_wf.pass_len < WF_PASS_MAX) {
            s_wf.pass[s_wf.pass_len++] = ' ';
            s_wf.pass[s_wf.pass_len] = '\0';
            refresh_pass_label();
        }
        break;
    case WF_KEY_CONNECT:
        connect_now();
        break;
    default:
        break;
    }
}

/* Caller must hold the LVGL lock. */
static wf_hit_t hit_test_locked(uint16_t x, uint16_t y)
{
    if (point_in_rect(x, y, 272 - WF_TOUCH_HIT_PAD, 52 - WF_TOUCH_HIT_PAD, 32 + WF_TOUCH_HIT_PAD * 2,
                      36 + WF_TOUCH_HIT_PAD * 2)) {
        return WF_HIT_CLOSE;
    }

    if (s_wf.view == WF_VIEW_LIST) {
        if (!lv_obj_has_flag(s_wf.forget_btn, LV_OBJ_FLAG_HIDDEN) &&
            point_in_rect(x, y, 212 - WF_TOUCH_HIT_PAD, 52 - WF_TOUCH_HIT_PAD, 52 + WF_TOUCH_HIT_PAD * 2,
                          36 + WF_TOUCH_HIT_PAD * 2)) {
            return WF_HIT_FORGET;
        }
        if (!lv_obj_has_flag(s_wf.rescan_btn, LV_OBJ_FLAG_HIDDEN) &&
            point_in_rect(x, y, 110 - WF_TOUCH_HIT_PAD, 200 - WF_TOUCH_HIT_PAD, 140 + WF_TOUCH_HIT_PAD * 2,
                          40 + WF_TOUCH_HIT_PAD * 2)) {
            return WF_HIT_RESCAN;
        }
        for (uint8_t i = 0; i < s_wf.ap_count && i < WF_AP_ROWS; ++i) {
            uint16_t row_y = WF_AP_ROW_Y0 + i * (WF_AP_ROW_H + WF_AP_ROW_GAP);
            if (x >= WF_AP_ROW_X && x <= WF_AP_ROW_X + WF_AP_ROW_W && y >= row_y && y <= row_y + WF_AP_ROW_H) {
                return (wf_hit_t)(WF_HIT_AP_BASE + i);
            }
        }
        return WF_HIT_NONE;
    }

    if (point_in_rect(x, y, 272 - WF_TOUCH_HIT_PAD, 92 - WF_TOUCH_HIT_PAD, 54 + WF_TOUCH_HIT_PAD * 2,
                      32 + WF_TOUCH_HIT_PAD * 2)) {
        return WF_HIT_SHOW;
    }

    for (uint8_t i = 0; i < s_wf.key_count; ++i) {
        const wf_key_t *key = &s_wf.keys[i];
        if (point_in_rect(x, y, (int32_t)key->x - WF_TOUCH_HIT_PAD, (int32_t)key->y - WF_TOUCH_HIT_PAD,
                          (int32_t)key->w + WF_TOUCH_HIT_PAD * 2, (int32_t)key->h + WF_TOUCH_HIT_PAD * 2)) {
            return (wf_hit_t)(WF_HIT_KEY_BASE + i);
        }
    }
    return WF_HIT_NONE;
}

static void handle_hit_locked(wf_hit_t hit)
{
    if (hit == WF_HIT_CLOSE) {
        if (s_wf.view == WF_VIEW_LIST) {
            close_overlay_locked();
        } else {
            show_view(WF_VIEW_LIST);
        }
        return;
    }

    if (hit == WF_HIT_FORGET) {
        if (nest_wifi_forget() == ESP_OK) {
            nest_ui_show_toast("已忘记此网络");
            ESP_LOGI(TAG, "forgot stored Wi-Fi credentials");
        } else {
            nest_ui_show_toast("清除失败");
        }
        refresh_status_line();
        return;
    }

    if (hit == WF_HIT_RESCAN) {
        start_scan();
        return;
    }

    if (hit >= WF_HIT_AP_BASE && hit < WF_HIT_AP_BASE + WF_AP_ROWS) {
        enter_pass_view((uint8_t)(hit - WF_HIT_AP_BASE));
        return;
    }

    if (hit == WF_HIT_SHOW) {
        s_wf.show_plain = !s_wf.show_plain;
        refresh_pass_label();
        refresh_show_btn();
        return;
    }

    if (hit >= WF_HIT_KEY_BASE) {
        uint8_t index = (uint8_t)(hit - WF_HIT_KEY_BASE);
        if (index < s_wf.key_count) {
            key_action(&s_wf.keys[index]);
        }
    }
}

/* Highlight (or clear) a single key in place. Only that key's rectangle is
 * invalidated, so a press never forces the other 43 keys to repaint. */
static void set_key_pressed(uint8_t index, bool pressed)
{
    if (index >= s_wf.key_count || !s_wf.key_objs[index]) {
        return;
    }
    const wf_key_t *key = &s_wf.keys[index];
    bool accent = key->action == WF_KEY_CONNECT;
    bool active = (key->action == WF_KEY_SHIFT && s_wf.caps);
    lv_color_t c = lv_color_hex(pressed ? 0x3A4656
                                        : (accent ? 0xFF5D6C : (active ? 0x3A4656 : 0x141A24)));
    lv_obj_set_style_bg_color(s_wf.key_objs[index], c, 0);
}

/* Caller must hold the LVGL lock. */
static bool tap_locked(uint16_t x, uint16_t y)
{
    wf_hit_t hit = hit_test_locked(x, y);
    if (hit != WF_HIT_NONE && hit != s_wf.active_hit) {
        s_wf.active_hit = hit;
        if (hit >= WF_HIT_KEY_BASE) {
            /* Flash the key immediately so the press feels instant. */
            uint8_t index = (uint8_t)(hit - WF_HIT_KEY_BASE);
            set_key_pressed(index, true);
        }
        handle_hit_locked(hit);
    } else if (hit == WF_HIT_NONE) {
        s_wf.active_hit = WF_HIT_NONE;
    }
    return true; /* consume taps inside the overlay */
}

bool nest_wifi_ui_touch(const nest_touch_event_t *event)
{
    if (!s_wf.open || !event) {
        return false;
    }

    /* A downward swipe is a universal escape hatch: it closes the overlay from
     * anywhere, so the user is never trapped even if the corner close button is
     * hard to hit on the round panel. */
    if (event->type == NEST_TOUCH_EVENT_SWIPE_DOWN) {
        if (!nest_lcd_lock(30)) {
            return true;
        }
        close_overlay_locked();
        nest_lcd_unlock();
        return true;
    }

    bool should_handle = event->type == NEST_TOUCH_EVENT_DOWN || event->type == NEST_TOUCH_EVENT_MOVE ||
                         event->type == NEST_TOUCH_EVENT_UP;
    if (!should_handle) {
        return true;
    }
    /* Dispatch happens on the LVGL task now, but the lock is recursive and this
     * helper must stay safe from any caller, so wait instead of dropping: a
     * try-lock here silently swallowed every tap that landed during rendering. */
    if (!nest_lcd_lock(30)) {
        return true;
    }
    bool consumed = true;
    if (event->type == NEST_TOUCH_EVENT_UP) {
        /* Restore the pressed key's normal colour on release. */
        if (s_wf.active_hit >= WF_HIT_KEY_BASE) {
            uint8_t index = (uint8_t)(s_wf.active_hit - WF_HIT_KEY_BASE);
            set_key_pressed(index, false);
        }
        s_wf.active_hit = WF_HIT_NONE;

        /* Downward swipe fallback: the CST816 hw-gesture / classify_swipe path
         * needs ~36 px of travel, which a quick flick often fails to reach, so
         * the SWIPE_DOWN event is missed. Treat a release whose finger travelled
         * downward by a smaller distance as an explicit "dismiss" as well. */
        if (event->y > event->start_y && (event->y - event->start_y) >= 24) {
            close_overlay_locked();
            nest_lcd_unlock();
            return true;
        }
    } else if (event->type == NEST_TOUCH_EVENT_DOWN) {
        /* Only DOWN enters a character: MOVE used to slip onto neighbouring
         * keys whenever a finger drifted more than a couple of pixels. */
        consumed = tap_locked(event->x, event->y);
    }
    nest_lcd_unlock();
    return consumed;
}

/* ---- lifecycle ------------------------------------------------------------ */

static void build_overlay(void)
{
    s_wf.overlay = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(s_wf.overlay);
    lv_obj_set_pos(s_wf.overlay, 0, 0);
    lv_obj_set_size(s_wf.overlay, 360, 360);
    lv_obj_set_style_bg_color(s_wf.overlay, lv_color_hex(0x0B0F16), 0);
    lv_obj_set_style_bg_opa(s_wf.overlay, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_wf.overlay, 0, 0);
    lv_obj_clear_flag(s_wf.overlay, LV_OBJ_FLAG_SCROLLABLE);

    s_wf.title = lv_label_create(s_wf.overlay);
    lv_obj_set_style_text_font(s_wf.title, &nest_font_16, 0);
    lv_obj_set_style_text_color(s_wf.title, lv_color_hex(0xE8EDF5), 0);
    lv_label_set_text(s_wf.title, "Wi-Fi 配置");
    lv_obj_align(s_wf.title, LV_ALIGN_TOP_MID, 0, 12);

    s_wf.status = lv_label_create(s_wf.overlay);
    lv_obj_set_style_text_font(s_wf.status, &nest_font_16, 0);
    lv_obj_set_style_text_color(s_wf.status, lv_color_hex(0x8A93A3), 0);
    lv_obj_align(s_wf.status, LV_ALIGN_TOP_MID, 0, 36);

    s_wf.close_btn = lv_obj_create(s_wf.overlay);
    lv_obj_remove_style_all(s_wf.close_btn);
    lv_obj_set_pos(s_wf.close_btn, 272, 52);
    lv_obj_set_size(s_wf.close_btn, 32, 36);
    lv_obj_set_style_radius(s_wf.close_btn, 6, 0);
    lv_obj_set_style_bg_color(s_wf.close_btn, lv_color_hex(0x141A24), 0);
    lv_obj_set_style_bg_opa(s_wf.close_btn, LV_OPA_COVER, 0);
    lv_obj_t *close_lbl = lv_label_create(s_wf.close_btn);
    lv_obj_set_style_text_font(close_lbl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(close_lbl, lv_color_hex(0xE8EDF5), 0);
    lv_label_set_text(close_lbl, "X");
    lv_obj_center(close_lbl);

    s_wf.forget_btn = lv_obj_create(s_wf.overlay);
    lv_obj_remove_style_all(s_wf.forget_btn);
    lv_obj_set_pos(s_wf.forget_btn, 212, 52);
    lv_obj_set_size(s_wf.forget_btn, 52, 36);
    lv_obj_set_style_radius(s_wf.forget_btn, 6, 0);
    lv_obj_set_style_bg_color(s_wf.forget_btn, lv_color_hex(0x141A24), 0);
    lv_obj_set_style_bg_opa(s_wf.forget_btn, LV_OPA_COVER, 0);
    lv_obj_t *forget_lbl = lv_label_create(s_wf.forget_btn);
    lv_obj_set_style_text_font(forget_lbl, &nest_font_16, 0);
    lv_obj_set_style_text_color(forget_lbl, lv_color_hex(0xE8EDF5), 0);
    lv_label_set_text(forget_lbl, "忘记");
    lv_obj_center(forget_lbl);

    /* Fallback "rescan" affordance shown when the list is empty. It gives a
     * way out of the dead-end after a failed scan without reopening the page. */
    s_wf.rescan_btn = lv_obj_create(s_wf.overlay);
    lv_obj_remove_style_all(s_wf.rescan_btn);
    lv_obj_set_pos(s_wf.rescan_btn, 110, 200);
    lv_obj_set_size(s_wf.rescan_btn, 140, 40);
    lv_obj_set_style_radius(s_wf.rescan_btn, 8, 0);
    lv_obj_set_style_bg_color(s_wf.rescan_btn, lv_color_hex(0x232B38), 0);
    lv_obj_set_style_bg_opa(s_wf.rescan_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_wf.rescan_btn, 1, 0);
    lv_obj_set_style_border_color(s_wf.rescan_btn, lv_color_hex(0x2A3342), 0);
    lv_obj_t *rescan_lbl = lv_label_create(s_wf.rescan_btn);
    lv_obj_set_style_text_font(rescan_lbl, &nest_font_16, 0);
    lv_obj_set_style_text_color(rescan_lbl, lv_color_hex(0xE8EDF5), 0);
    lv_label_set_text(rescan_lbl, "重新扫描");
    lv_obj_center(rescan_lbl);
    lv_obj_add_flag(s_wf.rescan_btn, LV_OBJ_FLAG_HIDDEN);

    /* list page */
    s_wf.list_page = lv_obj_create(s_wf.overlay);
    lv_obj_remove_style_all(s_wf.list_page);
    lv_obj_set_pos(s_wf.list_page, 0, 0);
    lv_obj_set_size(s_wf.list_page, 360, 360);
    lv_obj_clear_flag(s_wf.list_page, LV_OBJ_FLAG_SCROLLABLE);

    /* password page */
    s_wf.pass_page = lv_obj_create(s_wf.overlay);
    lv_obj_remove_style_all(s_wf.pass_page);
    lv_obj_set_pos(s_wf.pass_page, 0, 0);
    lv_obj_set_size(s_wf.pass_page, 360, 360);
    lv_obj_clear_flag(s_wf.pass_page, LV_OBJ_FLAG_SCROLLABLE);

    s_wf.ssid_label = lv_label_create(s_wf.pass_page);
    /* Same reason as the list rows: the SSID can contain CJK characters. */
    lv_obj_set_style_text_font(s_wf.ssid_label, &nest_font_16, 0);
    lv_obj_set_style_text_color(s_wf.ssid_label, lv_color_hex(0xE8EDF5), 0);
    lv_label_set_text(s_wf.ssid_label, "");
    lv_obj_set_pos(s_wf.ssid_label, 56, 58);
    lv_obj_set_width(s_wf.ssid_label, 210);
    lv_label_set_long_mode(s_wf.ssid_label, LV_LABEL_LONG_DOT);

    s_wf.pass_panel = lv_obj_create(s_wf.pass_page);
    lv_obj_remove_style_all(s_wf.pass_panel);
    lv_obj_set_pos(s_wf.pass_panel, 30, 92);
    lv_obj_set_size(s_wf.pass_panel, 300, 32);
    lv_obj_set_style_radius(s_wf.pass_panel, 8, 0);
    lv_obj_set_style_bg_color(s_wf.pass_panel, lv_color_hex(0x141A24), 0);
    lv_obj_set_style_bg_opa(s_wf.pass_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_wf.pass_panel, 1, 0);
    lv_obj_set_style_border_color(s_wf.pass_panel, lv_color_hex(0x2A3342), 0);

    s_wf.pass_label = lv_label_create(s_wf.pass_panel);
    lv_obj_set_style_text_font(s_wf.pass_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_wf.pass_label, lv_color_hex(0xE8EDF5), 0);
    /* P0: pin the label to a fixed size so lv_label_set_text only invalidates this
     * small rectangle instead of resizing the label (and invalidating the whole
     * pass page) on every keystroke. A full-width password would still fit 64
     * chars, but the clipped single line keeps redraws bounded to one keypress. */
    lv_obj_set_size(s_wf.pass_label, 216, 20);
    lv_label_set_long_mode(s_wf.pass_label, LV_LABEL_LONG_CLIP);
    lv_label_set_text(s_wf.pass_label, "Password");
    lv_obj_align(s_wf.pass_label, LV_ALIGN_LEFT_MID, 8, 0);

    s_wf.show_btn = lv_obj_create(s_wf.pass_panel);
    lv_obj_remove_style_all(s_wf.show_btn);
    lv_obj_set_pos(s_wf.show_btn, 242, 4);
    lv_obj_set_size(s_wf.show_btn, 52, 24);
    lv_obj_set_style_radius(s_wf.show_btn, 6, 0);
    lv_obj_set_style_bg_color(s_wf.show_btn, lv_color_hex(0x232B38), 0);
    lv_obj_set_style_bg_opa(s_wf.show_btn, LV_OPA_COVER, 0);
    lv_obj_t *show_lbl = lv_label_create(s_wf.show_btn);
    lv_obj_set_style_text_font(show_lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(show_lbl, lv_color_hex(0xE8EDF5), 0);
    lv_label_set_text(show_lbl, LV_SYMBOL_EYE_OPEN);
    lv_obj_center(show_lbl);
    s_wf.show_btn = show_lbl; /* the label is updated in place; taps use the fixed rect below */

    layout_keys();
    render_keys();
    render_list_rows();
}

bool nest_wifi_ui_is_open(void)
{
    return s_wf.open;
}

void nest_wifi_ui_open(void)
{
    if (s_wf.open) {
        return;
    }
    if (!nest_lcd_lock(1000)) {
        ESP_LOGW(TAG, "open: LVGL lock unavailable");
        return;
    }

    ESP_LOGI(TAG, "open: overlay shown (scan_done=%d)", (int)s_wf.scan_done);

    if (!s_wf.overlay) {
        build_overlay();
    }

    s_wf.open = true;
    s_wf.connecting = false;
    s_wf.active_hit = WF_HIT_NONE;
    refresh_status_line();
    refresh_pass_label();
    refresh_show_btn();
    show_view(WF_VIEW_LIST);
    lv_obj_clear_flag(s_wf.overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_wf.overlay);

    if (!s_wf.poll_timer) {
        s_wf.poll_timer = lv_timer_create(poll_timer_cb, 300, NULL);
        lv_timer_pause(s_wf.poll_timer);
    }
    lv_timer_resume(s_wf.poll_timer);

    /* start_scan touches LVGL objects, so it must run under the lock. */
    if (!s_wf.scan_done) {
        start_scan();
    }

    nest_lcd_unlock();

    /* Opening the overlay IS entering provisioning mode: the BLE advertisement
     * that lets the mini program find the terminal follows this flag. Sharing
     * one entry point is what keeps the phone and the screen from calling
     * nest_wifi_connect() at the same time (docs/phase4_ble_provisioning.md §5). */
    nest_wifi_prov_set_mode(true);
}

void nest_wifi_ui_close(void)
{
    if (!s_wf.open) {
        return;
    }
    if (!nest_lcd_lock(1000)) {
        s_wf.open = false;
    } else {
        close_overlay_locked();
        nest_lcd_unlock();
    }

    /* Both exit paths must leave provisioning mode, otherwise a failed lock
     * would leave the terminal advertising indefinitely. */
    nest_wifi_prov_set_mode(false);
}
