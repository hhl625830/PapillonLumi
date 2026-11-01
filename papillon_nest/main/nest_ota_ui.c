#include "nest_ota_ui.h"

#include <stdio.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lvgl.h"

#include "nest_lcd.h"
#include "nest_ota.h"
#include "nest_ui_tokens.h"
#include "nest_wifi_ui.h"

static const char *TAG = "nest_ota_ui";

/* ------------------------------------------------------------------ geometry
 *
 * Identical to the provisioning panel's numbers, and for the same reasons:
 * at the bottom edge y=296 the usable half-chord inside the 360 px circle is
 * sqrt(180^2 - 116^2) = 137 px against this panel's 124 px half-width, and the
 * Wi-Fi icon at (180, 85) with its 28 px hit radius reaches down only to y=113.
 * Reusing the block rather than inventing a second one is what keeps the two
 * panels from drifting into looking like two products. */
#define OTA_PANEL_X 56
#define OTA_PANEL_Y 196
#define OTA_PANEL_W 248
#define OTA_PANEL_H 100
#define OTA_PANEL_R NEST_UI_R_XL

/* Three stacked lines inside that 100 px: a caption, the version pair, and the
 * phase. Text is nest_font_16 (CJK - montserrat has no glyphs for any of it),
 * so a line is ~20 px tall and 22 px of pitch leaves air between them. */
#define OTA_REL_X(abs_x) ((abs_x) - (OTA_PANEL_X))
#define OTA_REL_Y(abs_y) ((abs_y) - (OTA_PANEL_Y))
#define OTA_TITLE_Y 204
#define OTA_VERSION_Y 232
#define OTA_PHASE_Y 260
#define OTA_LINE_W OTA_PANEL_W

/* V1 设计体系 2026-11-01：这四个值在 nest_wifi_ui.c 里一字不差地重复了一遍，
 * 现在两种都指向同一个 token，改一处即可。值本身未动（见
 * docs/design/Nest_UI_DesignSystem_V1_2026-11-01.md §4.2）。 */
#define OTA_COLOR_CAPTION NEST_UI_C_INK_SECONDARY
#define OTA_COLOR_VERSION NEST_UI_C_INK_PRIMARY
#define OTA_COLOR_PHASE NEST_UI_C_INK_SECONDARY
#define OTA_COLOR_PANEL NEST_UI_C_BG_SURFACE

/* Same 300 ms the provisioning panel uses. */
#define OTA_POLL_PERIOD_MS 300

/* How long a finished - and especially a FAILED - upgrade stays on screen.
 *
 * The successful case ends with a reboot, so this is really about failure: an
 * error that vanishes by itself tells the user nothing, and an error that never
 * leaves turns a transient problem into a permanent label on the dial. 10 s is
 * long enough to read a sentence twice. */
#define OTA_FAIL_LINGER_MS 10000

#define OTA_TEXT_MAX 64

/* ------------------------------------------------------------------- state */

typedef struct {
    lv_obj_t *panel;
    lv_obj_t *caption;
    lv_obj_t *version;
    lv_obj_t *phase;
    bool created;
    bool shown;
    int64_t last_poll_us;
    /* When the current error code first appeared; 0 = no error being shown. */
    int64_t fail_since_us;
    uint8_t shown_err;
    /* Last painted strings. Compared before every set_text, because an
     * lv_label_set_text() invalidates the label's area and a 300 ms repaint of
     * three unchanged labels is pure redraw cost on an 80 MHz SPI panel - the
     * exact thing this firmware spent a day removing from the clock hand. */
    char last_caption[OTA_TEXT_MAX];
    char last_version[OTA_TEXT_MAX];
    char last_phase[OTA_TEXT_MAX];
} ota_ui_t;

static ota_ui_t s_ui;

extern const lv_font_t nest_font_16;

/* ------------------------------------------------------------------- copy */

/* What went wrong, in the user's language.
 *
 * The provisioning panel's copy table (docs/PLAN/P3_provisioning_requirements
 * §1.5) rules technical terms out entirely, and the same rule applies here: the
 * person reading this did not ask for a firmware transport, they asked for the
 * clock to update itself. "设备正忙" beats "internal DMA headroom exhausted"
 * even though the second one is what the log says.
 *
 * Codes that share a sentence do so deliberately: two different internal causes
 * that ask the user for the same action are one sentence, not a diagnosis. */
static const char *failure_line(uint8_t err)
{
    switch (err) {
    case NEST_OTA_ERRCODE_TOO_BIG:
        return "空间不够，装不下";
    case NEST_OTA_ERRCODE_ROLLBACK:
        return "已经是最新版本";
    case NEST_OTA_ERRCODE_SIG:
    case NEST_OTA_ERRCODE_HASH:
        return "固件校验未通过";
    case NEST_OTA_ERRCODE_BOUNDS:
        return "传输不完整";
    case NEST_OTA_ERRCODE_STATE:
        return "步骤不对";
    case NEST_OTA_ERRCODE_OTA:
    case NEST_OTA_ERRCODE_NVS:
        return "写入失败";
    case NEST_OTA_ERRCODE_HTTP_DISABLED:
        return "没有可用的升级";
    case NEST_OTA_ERRCODE_HTTP_UNAVAILABLE:
        return "还没连上 Wi-Fi";
    case NEST_OTA_ERRCODE_HTTP_FAILED:
        return "下载失败";
    case NEST_OTA_ERRCODE_HTTP_NO_MEM:
    case NEST_OTA_ERRCODE_LCD_DMA:
        return "设备正忙，稍后再试";
    case NEST_OTA_ERRCODE_WRITE_REJECTED:
        return "配网窗口已关闭";
    case NEST_OTA_ERRCODE_TIMEOUT:
        return "传输中断，请重试";
    default:
        return "升级未完成";
    }
}

/* Phase words. The percentage only means something while bytes are moving, so
 * it is appended for DOWNLOAD and left off everywhere else - "校验中 88%" would
 * be a number answering a question nobody is asking. */
static void phase_line(char *out, size_t cap, nest_ota_phase_t phase, uint8_t pct)
{
    switch (phase) {
    case NEST_OTA_PHASE_DOWNLOAD:
        snprintf(out, cap, "下载中 %u%%", (unsigned)pct);
        break;
    case NEST_OTA_PHASE_VERIFY:
        snprintf(out, cap, "校验中…");
        break;
    case NEST_OTA_PHASE_COMMIT:
        snprintf(out, cap, "写入中…");
        break;
    case NEST_OTA_PHASE_REBOOT:
        snprintf(out, cap, "即将重启");
        break;
    case NEST_OTA_PHASE_IDLE:
    default:
        snprintf(out, cap, "准备中…");
        break;
    }
}

/* ---------------------------------------------------------------- building */

static lv_obj_t *make_line(void)
{
    lv_obj_t *label = lv_label_create(s_ui.panel);
    lv_obj_set_style_text_font(label, NEST_UI_T_BODY_CJK, 0);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    return label;
}

static void build_panel(void)
{
    s_ui.panel = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(s_ui.panel);
    lv_obj_set_pos(s_ui.panel, OTA_PANEL_X, OTA_PANEL_Y);
    lv_obj_set_size(s_ui.panel, OTA_PANEL_W, OTA_PANEL_H);
    lv_obj_set_style_radius(s_ui.panel, OTA_PANEL_R, 0);
    lv_obj_clear_flag(s_ui.panel, LV_OBJ_FLAG_SCROLLABLE);

    /* H5-a: not a cover. Transparent at the top, ~solid at the bottom, so the
     * part of the dial behind it reads as dimmed rather than gone. */
    lv_obj_set_style_bg_color(s_ui.panel, lv_color_hex(OTA_COLOR_PANEL), 0);
    lv_obj_set_style_bg_grad_color(s_ui.panel, lv_color_hex(OTA_COLOR_PANEL), 0);
    lv_obj_set_style_bg_grad_dir(s_ui.panel, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_main_opa(s_ui.panel, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_grad_opa(s_ui.panel, 245, 0);

    s_ui.caption = make_line();
    lv_obj_set_pos(s_ui.caption, OTA_REL_X(OTA_PANEL_X), OTA_REL_Y(OTA_TITLE_Y));
    lv_obj_set_width(s_ui.caption, OTA_LINE_W);
    lv_obj_set_style_text_color(s_ui.caption, lv_color_hex(OTA_COLOR_CAPTION), 0);

    s_ui.version = make_line();
    lv_obj_set_pos(s_ui.version, OTA_REL_X(OTA_PANEL_X), OTA_REL_Y(OTA_VERSION_Y));
    lv_obj_set_width(s_ui.version, OTA_LINE_W);
    lv_obj_set_style_text_color(s_ui.version, lv_color_hex(OTA_COLOR_VERSION), 0);

    s_ui.phase = make_line();
    lv_obj_set_pos(s_ui.phase, OTA_REL_X(OTA_PANEL_X), OTA_REL_Y(OTA_PHASE_Y));
    lv_obj_set_width(s_ui.phase, OTA_LINE_W);
    lv_obj_set_style_text_color(s_ui.phase, lv_color_hex(OTA_COLOR_PHASE), 0);

    s_ui.created = true;
}

/* Paint one line, but only if it actually changed. Returns nothing: an
 * unchanged line is the common case and must cost nothing. */
static void set_line(lv_obj_t *label, const char *text, char *last)
{
    if (strcmp(last, text) == 0) {
        return;
    }
    snprintf(last, OTA_TEXT_MAX, "%s", text);
    lv_label_set_text(label, text);
}

/* ------------------------------------------------------------------ public */

void nest_ota_ui_tick(void)
{
    const int64_t now_us = esp_timer_get_time();
    if (s_ui.last_poll_us != 0 &&
        (now_us - s_ui.last_poll_us) < (int64_t)OTA_POLL_PERIOD_MS * 1000) {
        return;
    }
    s_ui.last_poll_us = now_us;

    const uint8_t err = nest_ota_last_errcode();
    const nest_ota_phase_t phase = nest_ota_phase();

    /* Failure bookkeeping: a NEW code restarts the linger clock, the same code
     * ages out. Without the re-arm, one early error would time the display out
     * while a different, later one is still fresh. */
    if (err != s_ui.shown_err) {
        s_ui.shown_err = err;
        s_ui.fail_since_us = (err != 0) ? now_us : 0;
    }

    bool failed_result = false;
    if (err != 0 && s_ui.fail_since_us != 0) {
        failed_result = (now_us - s_ui.fail_since_us) < (int64_t)OTA_FAIL_LINGER_MS * 1000;
    }

    bool wanted = (phase != NEST_OTA_PHASE_IDLE) || failed_result;

    /* The provisioning panel owns the same pixels. Both being up at once would
     * stack two 248x100 sheets on top of each other, and provisioning is the one
     * with buttons the user has to be able to hit, so it wins. */
    if (wanted && nest_wifi_ui_is_open()) {
        wanted = false;
    }

    if (!wanted) {
        if (s_ui.shown) {
            if (!nest_lcd_lock(1000)) {
                return;
            }
            lv_obj_add_flag(s_ui.panel, LV_OBJ_FLAG_HIDDEN);
            s_ui.shown = false;
            nest_lcd_unlock();
            ESP_LOGI(TAG, "panel hidden");
        }
        return;
    }

    if (!nest_lcd_lock(1000)) {
        return;
    }

    if (!s_ui.created) {
        build_panel();
    }

    char caption[OTA_TEXT_MAX];
    char version[OTA_TEXT_MAX];
    char phase_text[OTA_TEXT_MAX];

    if (err != 0) {
        snprintf(caption, sizeof(caption), "固件升级未完成");
    } else if (phase == NEST_OTA_PHASE_REBOOT) {
        snprintf(caption, sizeof(caption), "固件升级完成");
    } else {
        snprintf(caption, sizeof(caption), "正在升级固件");
    }

    /* The version label is the one thing a screen can show that a progress bar
     * cannot: WHERE this is going. The running version comes from the app
     * descriptor, the target from the transfer itself. */
    const esp_app_desc_t *desc = esp_app_get_description();
    const char *current = (desc && desc->version[0] != '\0') ? desc->version : "?";
    const char *target = nest_ota_target_version();
    if (target == NULL || target[0] == '\0') {
        snprintf(version, sizeof(version), "v%s", current);
    } else {
        snprintf(version, sizeof(version), "v%s → v%s", current, target);
    }

    uint8_t pct = 0;
    uint32_t received = 0;
    uint32_t total = 0;
    uint8_t state = 0;
    (void)nest_ota_get_progress(&state, &pct, &received, &total);
    if (err != 0) {
        snprintf(phase_text, sizeof(phase_text), "%s", failure_line(err));
    } else {
        phase_line(phase_text, sizeof(phase_text), phase, pct);
    }

    set_line(s_ui.caption, caption, s_ui.last_caption);
    set_line(s_ui.version, version, s_ui.last_version);
    set_line(s_ui.phase, phase_text, s_ui.last_phase);

    if (!s_ui.shown) {
        lv_obj_clear_flag(s_ui.panel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_ui.panel);
        s_ui.shown = true;
        ESP_LOGI(TAG, "panel shown: %s / %s / %s", caption, version, phase_text);
    }

    nest_lcd_unlock();
}
