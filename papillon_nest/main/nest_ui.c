#include "nest_ui.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "nest_lcd.h"
#include "nest_music.h"
#include "nest_time.h"
#include "nest_transition.h"
#include "nest_ui_tokens.h"
#include "nest_world_nature.h"
#include "nest_world_rhythm.h"
#include "nest_motion.h"
#include "nest_player.h"

#include "assets/butterfly_color.c"
#include "assets/butterfly_white.c"
#include "assets/color_palette.c"
#include "assets/planets/earth.c"
#include "assets/planets/jupiter.c"
#include "assets/planets/mars.c"
#include "assets/planets/mercury.c"
#include "assets/planets/neptune.c"
#include "assets/planets/pluto.c"
#include "assets/planets/saturn.c"
#include "assets/planets/uranus.c"
#include "assets/planets/venus.c"
#include "assets/nest_font_planet_20.c"

extern const lv_font_t nest_font_16; /* defined in nest_font_16_loader.c (own TU) */

static const char *TAG = "nest_ui";

#define NEST_UI_BOOT_DURATION_MS 18000U
#define NEST_UI_BOOT_START_X 352
#define NEST_UI_BOOT_START_Y 412
#define NEST_UI_BOOT_CTRL_X 8
#define NEST_UI_BOOT_CTRL_Y 96
#define NEST_UI_BOOT_END_X 180
#define NEST_UI_BOOT_END_Y 172
#define NEST_UI_BOOT_EXIT_CTRL_X 198
#define NEST_UI_BOOT_EXIT_CTRL_Y -36
#define NEST_UI_BOOT_EXIT_END_X 468
#define NEST_UI_BOOT_EXIT_END_Y -118
#define NEST_UI_BOOT_WAVE_AMP 26.0f
#define NEST_UI_BOOT_WAVE_WARP 9.2f
#define NEST_UI_BOOT_BUTTERFLY_ZOOM 128.0f
#define NEST_UI_BOOT_COLOR_ZOOM 128.0f
#define NEST_UI_BOOT_FLYIN_END_MS 7000U
#define NEST_UI_BOOT_LAND_END_MS 12000U
#define NEST_UI_BOOT_REVEAL_END_MS 14500U
#define NEST_UI_BOOT_FLYOUT_END_MS 17000U
#define NEST_UI_BOOT_FADE_END_MS 18000U

#define NEST_UI_PI 3.14159265358979323846f

/* 常驻把玩球：表盘 hub 跟随倾斜的最大平移幅度（px）。幅度够大才能一眼看出方向。 */
#define NEST_UI_HUB_TILT_PX 140
#define NEST_UI_COUNT_OF(a) (sizeof(a) / sizeof((a)[0]))

#define NEST_UI_PALETTE_SAT 0.82f
#define NEST_UI_PALETTE_HUE_R_INNER 58
#define NEST_UI_PALETTE_HUE_R_OUTER 132
#define NEST_UI_PALETTE_BRIGHT_R_INNER 140
#define NEST_UI_PALETTE_BRIGHT_R_OUTER 180
#define NEST_UI_PALETTE_HUE_MARKER_R 96
#define NEST_UI_PALETTE_BRIGHT_MARKER_R 161
#define NEST_UI_TOAST_MS 1400
#define NEST_UI_WIFI_ICON_CX 180
#define NEST_UI_WIFI_ICON_CY 85
#define NEST_UI_WIFI_ICON_HIT_R 28

/* Manual §2.3 colours: grey for "nothing here", white for "connected".
 * PROVISIONING breathes at 0.5 Hz (2 s period); FAILED blinks the red bang at
 * 1 Hz and gives up after 30 s, falling back to plain grey. */
/* V1 设计体系 2026-11-01：三个值改引用 token，数值不变。白色那条走的是
 * NEST_UI_C_SNOW（品牌雪白，等价设计规格 --nest-snow），不走正文墨白 —— 两者
 * 是不同的角色，见 nest_ui_tokens.h。 */
#define NEST_UI_WIFI_GREY NEST_UI_C_INK_MUTED
#define NEST_UI_WIFI_WHITE NEST_UI_C_SNOW
/* H5-a (manual §19.2): while a provisioning session is open the icon is amber
 * 0xFF8C2B and STEADY. It is the only indication the user gets that the window
 * is open at all - a breathing icon reads as "thinking", which on this product
 * is indistinguishable from idle, and the frozen rule is explicit that the state
 * is a continuous one. */
#define NEST_UI_WIFI_AMBER NEST_UI_C_ACCENT
#define NEST_UI_WIFI_BANG_COLOR NEST_UI_C_DANGER
#define NEST_UI_WIFI_BANG_PERIOD_MS 1000
#define NEST_UI_WIFI_FAIL_TIMEOUT_MS 30000
#define NEST_UI_WIFI_ANIM_TICK_MS 100

/* Manual §2.6/§2.7: 400 ms to fall asleep, 400 ms to wake. */
#define NEST_UI_SCREENSAVER_FADE_MS 400

/* §4.4 the sleep butterfly: one colour butterfly, centred, breathing alone.
 * sleep_layer is the black veil that takes the dial away behind it. */
#define NEST_UI_SLEEP_BUTTERFLY_ZOOM   256  /* 1.0x of the 200 px colour source */
#define NEST_UI_SLEEP_BREATH_ZOOM      272  /* +6% on the inhale */
#define NEST_UI_SLEEP_WING_ZOOM        266  /* wings open ~4% with it */
#define NEST_UI_SLEEP_OPA_MIN          120
#define NEST_UI_SLEEP_OPA_MAX          200
#define NEST_UI_SLEEP_BREATH_MS        2600 /* inhale; playback makes it 5.2 s */

/* Manual §2.2 puts the centre date at r <= 60. It sits on the 6 o'clock side
 * (positive y is down) so it clears the hub dot, and mirrors the temperature /
 * humidity pair that holds ±46 on the opposite side. */
#define NEST_UI_CLOCK_DATE_Y 46

/* Removed 2026-10-18: the five page dots (former D-22) are gone - they were
 * never used to navigate and their 13 px hit circles on the bottom arc were
 * the reason a tap on the lower half of any control jumped worlds: app_main
 * tested PAGE_DOT before the per-world branches. Do not reintroduce them
 * without also reintroducing that ordering problem.
 *
 * Window after a local ring edit during which echoed status packets are ignored. */
#define NEST_UI_BRIGHT_ECHO_GUARD_MS 3000

typedef enum {
    NEST_UI_BOOT_FLY_IN = 0,
    NEST_UI_BOOT_LANDING,
    NEST_UI_BOOT_BREATHING,
    NEST_UI_BOOT_FLY_OUT,
    NEST_UI_BOOT_FADE,
    NEST_UI_BOOT_COMPLETE,
} nest_ui_boot_phase_t;

typedef struct {
    lv_obj_t *screen;
    /* One container per world; NEST_PAGE_COUNT keeps this in step with the
     * enum. COLOR is not a world any more, so the palette and the brightness
     * ring hang off `color_overlay` instead of a page of their own. */
    lv_obj_t *pages[NEST_PAGE_COUNT];
    lv_obj_t *color_overlay;
    bool color_overlay_visible;
    lv_obj_t *clock_time;
    lv_obj_t *clock_date;
    lv_obj_t *wifi_arcs[3];
    lv_obj_t *wifi_dot;
    lv_obj_t *wifi_bang;
    /* Everything the dial draws except the sleep butterfly. One container so
     * the screensaver can fade the whole face as a single object (§4.4). */
    lv_obj_t *clock_face;
    lv_obj_t *clock_ticks[60];
    lv_obj_t *clock_numbers[12];
    lv_obj_t *clock_hands[3];
    /* T42 校准球：表盘正中 hub 跟随倾斜平移，肉眼确认 IMU→屏幕方向。 */
    lv_obj_t *clock_hub;
    lv_obj_t *sleep_layer;
    lv_obj_t *sleep_butterfly;
    lv_point_precise_t clock_tick_points[60][2];
    lv_point_precise_t clock_hand_points[3][2];
    lv_obj_t *effect_status;
    lv_obj_t *planet_images[9];
    lv_obj_t *planet_labels[9];
    lv_obj_t *palette_image;
    lv_obj_t *color_core;
    lv_obj_t *color_hex;
    lv_obj_t *hue_marker;
    lv_obj_t *bright_marker;
    lv_obj_t *bright_marker_value;
    lv_obj_t *toast;
    lv_timer_t *toast_timer;
    nest_ui_wifi_state_t wifi_state;
    lv_timer_t *wifi_anim_timer;
    int64_t wifi_state_since_ms;
    bool screensaver;
    lv_obj_t *boot_layer;
    lv_obj_t *boot_dial;
    lv_obj_t *boot_glow;
    lv_obj_t *butterfly_white;
    lv_obj_t *butterfly_color;
    lv_obj_t *landing_shadow;
    lv_obj_t *dark_ring[24];
    bool boot_ready;
    bool boot_finished;
    bool boot_skip_requested;
    nest_ui_boot_phase_t boot_phase;
    nest_page_t page;
    uint8_t effect_index;
    uint16_t hue;
    float bright_angle;
    int64_t boot_t0_us;
    lv_timer_t *boot_timer;
    lv_timer_t *page_timer;
    lv_timer_t *hub_tilt_timer; /* 常驻把玩球：30Hz 缓动跟随 + 随机变色 */
} nest_ui_state_t;

static nest_ui_state_t s_ui;
static lv_timer_t *s_guard_timer;
static bool s_lvgl_ready;
static uint8_t s_light_brightness = 204;
/* ms timestamp of the last local brightness edit; starts far in the past so the
 * first status packet from the butterfly is accepted. */
static int64_t s_brightness_local_ms = -1000000LL;

static const nest_ui_light_effect_t s_effects[] = {
    { NEST_PAPILLON_CMD_PLANET_MERCURY, 6 },
    { NEST_PAPILLON_CMD_PLANET_VENUS, 7 },
    { NEST_PAPILLON_CMD_PLANET_EARTH, 8 },
    { NEST_PAPILLON_CMD_PLANET_MARS, 9 },
    { NEST_PAPILLON_CMD_PLANET_JUPITER, 10 },
    { NEST_PAPILLON_CMD_PLANET_SATURN, 11 },
    { NEST_PAPILLON_CMD_PLANET_URANUS, 12 },
    { NEST_PAPILLON_CMD_PLANET_NEPTUNE, 13 },
    { NEST_PAPILLON_CMD_PLANET_PLUTO, 14 },
};

static const lv_image_dsc_t *s_planet_sources[] = {
    &planet_mercury, &planet_venus, &planet_earth, &planet_mars, &planet_jupiter,
    &planet_saturn, &planet_uranus, &planet_neptune, &planet_pluto,
};

static const float s_planet_radii[] = { 54.0f, 68.0f, 82.0f, 96.0f, 112.0f, 126.0f, 140.0f, 138.0f, 140.0f };
static const char *s_planet_names[] = { "水星", "金星", "地球", "火星", "木星", "土星", "天王星", "海王星", "冥王星" };
static const int32_t s_planet_base_zooms[] = { 210, 210, 210, 210, 188, 132, 188, 210, 210 };
static const lv_point_t s_planet_label_pos[] = {
    { 0, -84 },    /* 水星 */
    { 64, -77 },   /* 金星 */
    { 118, -21 },  /* 地球 */
    { 120, 69 },   /* 火星 */
    { 23, 63 },    /* 木星 */
    { -28, 76 },   /* 土星 */
    { -121, 30 },  /* 天王星 */
    { -84, -15 },  /* 海王星 */
    { -61, -73 },  /* 冥王星 */
};
static const uint32_t s_planet_label_colors[] = {
    0xA4AEBC, 0xFFDD9A, 0x529CFF, 0xFF6F4E, 0xFFB86F, 0xEECE8E, 0x68E1DA, 0x4C76FF, 0xBE96FF,
};

static int32_t clamp_i32(int32_t value, int32_t min, int32_t max)
{
    if (value < min) {
        return min;
    }
    if (value > max) {
        return max;
    }
    return value;
}

static float clamp_f(float value, float min, float max)
{
    if (value < min) {
        return min;
    }
    if (value > max) {
        return max;
    }
    return value;
}

static void set_wifi_icon_color(uint32_t color_hex)
{
    for (uint8_t i = 0; i < 3; ++i) {
        if (s_ui.wifi_arcs[i]) {
            lv_obj_set_style_arc_color(s_ui.wifi_arcs[i], lv_color_hex(color_hex), LV_PART_MAIN);
        }
    }
    if (s_ui.wifi_dot) {
        lv_obj_set_style_bg_color(s_ui.wifi_dot, lv_color_hex(color_hex), 0);
    }
}

/* Opacity is the animation channel: PROVISIONING and FAILED keep the icon grey
 * and move only its alpha, so the colour stays meaningful. */
static void set_wifi_icon_opa(lv_opa_t opa)
{
    for (uint8_t i = 0; i < 3; ++i) {
        if (s_ui.wifi_arcs[i]) {
            lv_obj_set_style_arc_opa(s_ui.wifi_arcs[i], opa, LV_PART_MAIN);
        }
    }
    if (s_ui.wifi_dot) {
        lv_obj_set_style_bg_opa(s_ui.wifi_dot, opa, 0);
    }
}

static void set_wifi_bang_visible(bool visible)
{
    if (!s_ui.wifi_bang) {
        return;
    }
    if (visible) {
        lv_obj_clear_flag(s_ui.wifi_bang, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_ui.wifi_bang, LV_OBJ_FLAG_HIDDEN);
    }
}

/* Paint the static half of a state. The animated half (breathing alpha, blinking
 * bang) is driven by wifi_anim_timer_cb(). */
static void update_wifi_icon(void)
{
    switch (s_ui.wifi_state) {
    case NEST_UI_WIFI_CONNECTED:
        set_wifi_icon_color(NEST_UI_WIFI_WHITE);
        set_wifi_icon_opa(LV_OPA_COVER);
        set_wifi_bang_visible(false);
        break;
    case NEST_UI_WIFI_PROVISIONING:
        /* H5-a. Its own case, not a fall-through into the greys: the manual
         * freezes this state as amber STEADY and until now it rendered as grey
         * plus the breathing below, i.e. as either "nothing happening" or
         * "thinking" - neither of which tells the user a provisioning window is
         * open and accepting connections, which is exactly the fact that has to
         * be visible (H5-a 也要 let them close it). */
        set_wifi_icon_color(NEST_UI_WIFI_AMBER);
        set_wifi_icon_opa(LV_OPA_COVER);
        set_wifi_bang_visible(false);
        break;
    case NEST_UI_WIFI_FAILED:
    case NEST_UI_WIFI_UNPROVISIONED:
    /* Provisioned but not associated: grey, like UNPROVISIONED. Deliberately
     * not FAILED - the blinking red bang says "we tried and it broke", while
     * this state is the normal resting state of a Wi-Fi that only wakes up for
     * NTP (T03A §2.3, T18 第 72 条). */
    case NEST_UI_WIFI_PROVISIONED_OFFLINE:
    default:
        set_wifi_icon_color(NEST_UI_WIFI_GREY);
        set_wifi_icon_opa(LV_OPA_COVER);
        set_wifi_bang_visible(false);
        break;
    }
}

/* One anim per hand. Static because lv_anim_start() keeps the structure alive
 * after the caller returns. */
static lv_anim_t s_hand_fade_anim[3];

static void hand_fade_cb(void *var, int32_t value)
{
    lv_obj_set_style_opa((lv_obj_t *)var, (lv_opa_t)value, 0);
}

/* Fading out ends at alpha 0, which is invisible but still drawn on every one
 * of the page timer's 1 Hz updates. Take the hand out of the tree once it is
 * dark; waking clears the flag before fading back in. */
static void hand_fade_completed_cb(lv_anim_t *anim)
{
    /* lv_anim_get_var() is not exposed in this LVGL version; the var is a
     * public field on lv_anim_t. */
    lv_obj_t *hand = (lv_obj_t *)anim->var;
    if (hand && s_ui.screensaver) {
        lv_obj_add_flag(hand, LV_OBJ_FLAG_HIDDEN);
    }
}

/* ------------------------------------------------------------------ */
/* The sleep butterfly (manual §4.4).                                  */
/*                                                                     */
/* The old sleep state hid the hands and nothing else: the dial went    */
/* from "a clock" to "a clock with no hands", which reads as broken,    */
/* not asleep. The sleep state is now a small scene instead: the hands  */
/* fold away and one white silhouette fades in above the date and       */
/* breathes - zoom and ink swell on the inhale, the wings open a        */
/* little with it, and everything settles on the exhale. The date, the  */
/* Wi-Fi icon and the page dots stay exactly where they were.           */
/*                                                                     */
/* The breath is one animation with playback (inhale = exhale =         */
/* NEST_UI_SLEEP_BREATH_MS, ~5.2 s round trip) so the phase can never   */
/* drift apart between zoom, ink and wings. The silhouette reuses the   */
/* boot asset: no new flash, and the sleeping bird is the same butterfly*/
/* the user met at boot.                                                */
/* ------------------------------------------------------------------ */

static lv_anim_t s_sleep_entrance_anim;   /* the 400 ms fade-in / fade-out */
static lv_anim_t s_sleep_breath_anim[3];  /* zoom / ink / wings, one phase */
static lv_anim_t s_sleep_veil_anim;       /* the black veil over the dial */

static void sleep_zoom_cb(void *var, int32_t value)
{
    lv_obj_set_style_transform_zoom((lv_obj_t *)var, value, 0);
}

static void sleep_ink_cb(void *var, int32_t value)
{
    lv_obj_set_style_opa((lv_obj_t *)var, (lv_opa_t)value, 0);
}

static void sleep_wing_cb(void *var, int32_t value)
{
    /* Image-internal scale, separate from the style zoom above: the body
     * swells while the wings open, and the two must not multiply blindly.
     * pivot is the image centre, set once at creation. */
    lv_image_set_scale_x((lv_obj_t *)var, (uint32_t)value);
}

static void sleep_breath_start(lv_obj_t *img)
{
    struct {
        lv_anim_exec_xcb_t cb;
        int32_t from;
        int32_t to;
    } const legs[3] = {
        { sleep_zoom_cb, NEST_UI_SLEEP_BUTTERFLY_ZOOM, NEST_UI_SLEEP_BREATH_ZOOM },
        { sleep_ink_cb,  NEST_UI_SLEEP_OPA_MIN,        NEST_UI_SLEEP_OPA_MAX },
        { sleep_wing_cb, LV_SCALE_NONE,                NEST_UI_SLEEP_WING_ZOOM },
    };
    for (int i = 0; i < 3; ++i) {
        lv_anim_init(&s_sleep_breath_anim[i]);
        lv_anim_set_var(&s_sleep_breath_anim[i], img);
        lv_anim_set_exec_cb(&s_sleep_breath_anim[i], legs[i].cb);
        lv_anim_set_values(&s_sleep_breath_anim[i], legs[i].from, legs[i].to);
        lv_anim_set_time(&s_sleep_breath_anim[i], NEST_UI_SLEEP_BREATH_MS);
        lv_anim_set_playback_duration(&s_sleep_breath_anim[i], NEST_UI_SLEEP_BREATH_MS);
        lv_anim_set_path_cb(&s_sleep_breath_anim[i], lv_anim_path_ease_in_out);
        lv_anim_set_repeat_count(&s_sleep_breath_anim[i], LV_ANIM_REPEAT_INFINITE);
        lv_anim_start(&s_sleep_breath_anim[i]);
    }
}

static void sleep_entrance_done_cb(lv_anim_t *anim)
{
    lv_obj_t *img = (lv_obj_t *)anim->var;
    /* The entrance races the wake-up: only hand over to the breathing if the
     * dial is still asleep. The page check that used to sit here is gone with
     * the move to a screen-level layer - the breathe is the same one on every
     * world now (S5). Wake-up already stops it via the animations below. */
    if (img && s_ui.screensaver) {
        sleep_breath_start(img);
    }
}

static void sleep_veil_cb(void *var, int32_t value)
{
    lv_obj_set_style_bg_opa((lv_obj_t *)var, (lv_opa_t)value, 0);
}

static void sleep_veil_exit_done_cb(lv_anim_t *anim)
{
    lv_obj_t *veil = (lv_obj_t *)anim->var;
    if (veil && !s_ui.screensaver) {
        lv_obj_add_flag(veil, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_opa(veil, LV_OPA_TRANSP, 0);
        if (s_ui.sleep_butterfly) {
            lv_obj_add_flag(s_ui.sleep_butterfly, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void sleep_butterfly_stop_breath(lv_obj_t *img)
{
    lv_anim_delete(img, sleep_zoom_cb);
    lv_anim_delete(img, sleep_ink_cb);
    lv_anim_delete(img, sleep_wing_cb);
}

/* Butterfly half of the sleep transition. Runs under the LCD lock, same as
 * the hand fades. The layer now hangs off the screen rather than the TIME
 * page, so `on` no longer depends on which world is in front: S5 wants the
 * same central butterfly whichever one it is. RHYTHM never gets here - the
 * arbiter exempts it (S1), so `on` can never be true while it is showing. */
static void sleep_butterfly_apply_locked(bool on)
{
    lv_obj_t *img = s_ui.sleep_butterfly;
    lv_obj_t *veil = s_ui.sleep_layer;
    if (!img || !veil) {
        return;
    }
    if (on && !s_ui.screensaver) {
        return;
    }

    lv_anim_delete(img, sleep_ink_cb);
    lv_anim_delete(veil, sleep_veil_cb);
    sleep_butterfly_stop_breath(img);

    if (on) {
        lv_obj_clear_flag(veil, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(img, LV_OBJ_FLAG_HIDDEN);

        lv_anim_init(&s_sleep_veil_anim);
        lv_anim_set_var(&s_sleep_veil_anim, veil);
        lv_anim_set_exec_cb(&s_sleep_veil_anim, sleep_veil_cb);
        lv_anim_set_values(&s_sleep_veil_anim, LV_OPA_TRANSP, LV_OPA_COVER);
        lv_anim_set_time(&s_sleep_veil_anim, NEST_UI_SCREENSAVER_FADE_MS);
        lv_anim_start(&s_sleep_veil_anim);

        lv_anim_init(&s_sleep_entrance_anim);
        lv_anim_set_var(&s_sleep_entrance_anim, img);
        lv_anim_set_exec_cb(&s_sleep_entrance_anim, sleep_ink_cb);
        lv_anim_set_values(&s_sleep_entrance_anim, LV_OPA_TRANSP, NEST_UI_SLEEP_OPA_MIN);
        lv_anim_set_time(&s_sleep_entrance_anim, NEST_UI_SCREENSAVER_FADE_MS);
        lv_anim_set_completed_cb(&s_sleep_entrance_anim, sleep_entrance_done_cb);
        lv_anim_start(&s_sleep_entrance_anim);
    } else {
        const int32_t veil_from = lv_obj_get_style_bg_opa(veil, 0);
        lv_anim_init(&s_sleep_veil_anim);
        lv_anim_set_var(&s_sleep_veil_anim, veil);
        lv_anim_set_exec_cb(&s_sleep_veil_anim, sleep_veil_cb);
        lv_anim_set_values(&s_sleep_veil_anim, veil_from, LV_OPA_TRANSP);
        lv_anim_set_time(&s_sleep_veil_anim, NEST_UI_SCREENSAVER_FADE_MS);
        lv_anim_set_completed_cb(&s_sleep_veil_anim, sleep_veil_exit_done_cb);
        lv_anim_start(&s_sleep_veil_anim);

        const int32_t from = lv_obj_get_style_opa(img, 0);
        lv_anim_init(&s_sleep_entrance_anim);
        lv_anim_set_var(&s_sleep_entrance_anim, img);
        lv_anim_set_exec_cb(&s_sleep_entrance_anim, sleep_ink_cb);
        lv_anim_set_values(&s_sleep_entrance_anim, from > 0 ? from : LV_OPA_TRANSP, LV_OPA_TRANSP);
        lv_anim_set_time(&s_sleep_entrance_anim, NEST_UI_SCREENSAVER_FADE_MS);
        lv_anim_start(&s_sleep_entrance_anim);
    }
}

/* Sleep (manual §4.4): the veil covers the dial and the butterfly fades in on
 * top of it, alone. update_clock_page() keeps running underneath, so the hands
 * are where they should be the moment we wake. */
static void apply_screensaver_locked(bool on)
{
    for (uint8_t i = 0; i < 3; ++i) {
        lv_obj_t *hand = s_ui.clock_hands[i];
        if (!hand) {
            continue;
        }
        lv_anim_delete(hand, hand_fade_cb);
        if (on) {
            lv_obj_clear_flag(hand, LV_OBJ_FLAG_HIDDEN);
            lv_anim_init(&s_hand_fade_anim[i]);
            lv_anim_set_var(&s_hand_fade_anim[i], hand);
            lv_anim_set_exec_cb(&s_hand_fade_anim[i], hand_fade_cb);
            lv_anim_set_time(&s_hand_fade_anim[i], NEST_UI_SCREENSAVER_FADE_MS);
            lv_anim_set_values(&s_hand_fade_anim[i], LV_OPA_COVER, LV_OPA_TRANSP);
            lv_anim_set_completed_cb(&s_hand_fade_anim[i], hand_fade_completed_cb);
            lv_anim_start(&s_hand_fade_anim[i]);
        } else {
            lv_obj_clear_flag(hand, LV_OBJ_FLAG_HIDDEN);
            lv_anim_init(&s_hand_fade_anim[i]);
            lv_anim_set_var(&s_hand_fade_anim[i], hand);
            lv_anim_set_exec_cb(&s_hand_fade_anim[i], hand_fade_cb);
            lv_anim_set_time(&s_hand_fade_anim[i], NEST_UI_SCREENSAVER_FADE_MS);
            lv_anim_set_values(&s_hand_fade_anim[i], LV_OPA_TRANSP, LV_OPA_COVER);
            lv_anim_start(&s_hand_fade_anim[i]);
        }
    }
    sleep_butterfly_apply_locked(on);
}

bool nest_ui_screensaver_active(void)
{
    return s_ui.screensaver;
}

void nest_ui_set_screensaver(bool on)
{
    if (!nest_lcd_lock(1000)) {
        return;
    }
    if (s_ui.screensaver == on) {
        nest_lcd_unlock();
        return;
    }
    s_ui.screensaver = on;
    apply_screensaver_locked(on);
    ESP_LOGI(TAG, "screensaver %s", on ? "on" : "off");
    nest_lcd_unlock();
}

/* 100 ms tick, running only while a state needs animation. Both animations are
 * derived from elapsed time rather than an accumulated counter, so a missed or
 * late tick cannot make the phase drift. */
static void wifi_anim_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    int64_t elapsed_ms = esp_timer_get_time() / 1000 - s_ui.wifi_state_since_ms;

    if (s_ui.wifi_state == NEST_UI_WIFI_FAILED) {
        if (elapsed_ms >= NEST_UI_WIFI_FAIL_TIMEOUT_MS) {
            /* 30 s without a connection: stop shouting and settle to grey. */
            nest_ui_update_wifi_state(NEST_UI_WIFI_UNPROVISIONED);
            return;
        }
        set_wifi_bang_visible((elapsed_ms % NEST_UI_WIFI_BANG_PERIOD_MS) <
                              (NEST_UI_WIFI_BANG_PERIOD_MS / 2));
        return;
    }

    /* PROVISIONING used to breathe here. It no longer does - H5-a freezes it as
     * amber and STEADY, and the two together were contradictory: a continuously
     * open window was being drawn as something pulsing. Amber alone carries
     * "still waiting for you"; the panel carries the words. */
    lv_timer_pause(timer);
}

static float angle_from_point(uint16_t x, uint16_t y)
{
    /* 0 deg at 12 o'clock, clockwise. */
    return fmodf(atan2f((float)y - 180.0f, (float)x - 180.0f) * 180.0f / NEST_UI_PI + 90.0f + 360.0f, 360.0f);
}

static uint8_t brightness_from_angle(float angle)
{
    /* Top = 255, bottom = 0, symmetric on both halves. */
    return (uint8_t)lroundf(255.0f * (1.0f - fminf(angle, 360.0f - angle) / 180.0f));
}

static void hsv_to_rgb(uint16_t hue_deg, float s, float v, uint8_t *r, uint8_t *g, uint8_t *b)
{
    /* Mirrors the design prototype's hsvToHex channel math. */
    const float h = (float)(hue_deg % 360);
    float f5 = 0.0f, f3 = 0.0f, f1 = 0.0f;

    float k = fmodf(5.0f + h / 60.0f, 6.0f);
    f5 = v - v * s * fmaxf(0.0f, fminf(k, fminf(4.0f - k, 1.0f)));
    k = fmodf(3.0f + h / 60.0f, 6.0f);
    f3 = v - v * s * fmaxf(0.0f, fminf(k, fminf(4.0f - k, 1.0f)));
    k = fmodf(1.0f + h / 60.0f, 6.0f);
    f1 = v - v * s * fmaxf(0.0f, fminf(k, fminf(4.0f - k, 1.0f)));

    *r = (uint8_t)lroundf(f5 * 255.0f);
    *g = (uint8_t)lroundf(f3 * 255.0f);
    *b = (uint8_t)lroundf(f1 * 255.0f);
}

static float smoothstepf(float x)
{
    x = clamp_f(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

static float fast_lift_slow_fall(float phase)
{
    phase = phase - floorf(phase);
    if (phase < 0.35f) {
        return smoothstepf(phase / 0.35f);
    }
    return 1.0f - smoothstepf((phase - 0.35f) / 0.65f);
}

static void set_obj_alpha(lv_obj_t *obj, lv_opa_t opa)
{
    if (!obj) {
        return;
    }
    lv_obj_set_style_opa(obj, opa, 0);
}

static void page_enter_translate_cb(void *obj, int32_t value)
{
    lv_obj_set_style_translate_y((lv_obj_t *)obj, value, 0);
}

static void page_enter_alpha_cb(void *obj, int32_t value)
{
    lv_obj_set_style_opa((lv_obj_t *)obj, (lv_opa_t)value, 0);
}

static void set_image_position(lv_obj_t *obj, int32_t x, int32_t y)
{
    if (!obj) {
        return;
    }
    lv_obj_set_style_translate_x(obj, x - NEST_LCD_H_RES / 2, 0);
    lv_obj_set_style_translate_y(obj, y - NEST_LCD_V_RES / 2, 0);
}

static void set_obj_transform(lv_obj_t *obj, int32_t angle, int32_t zoom)
{
    if (!obj) {
        return;
    }
    lv_obj_set_style_transform_pivot_x(obj, (lv_coord_t)(lv_obj_get_width(obj) / 2), 0);
    lv_obj_set_style_transform_pivot_y(obj, (lv_coord_t)(lv_obj_get_height(obj) / 2), 0);
    lv_obj_set_style_transform_rotation(obj, angle, 0);
    lv_obj_set_style_transform_zoom(obj, zoom, 0);
}

/* The colour the screen is painted, and the colour every world sits on.
 *
 * The two have to be the same. T6 slides the pages edge to edge, so they cover
 * the panel between them, but the round panel bezel is not rectangular: at the
 * extreme corners of the 360x360 box there is no lit pixel at all, and anything
 * that peeks past a page's own background would show as a sliver of a
 * different black chasing the edge for 260 ms. */
#define NEST_UI_WORLD_BG_COLOR 0x04060A

static lv_obj_t *make_fullscreen_panel(lv_obj_t *parent)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, 0, 0);
    lv_obj_set_size(obj, NEST_LCD_H_RES, NEST_LCD_V_RES);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(obj, lv_color_hex(NEST_UI_WORLD_BG_COLOR), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    return obj;
}

static lv_obj_t *make_ring(lv_obj_t *parent, int32_t size, int32_t width, uint32_t color_hex, lv_opa_t opa)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_size(obj, size, size);
    lv_obj_set_style_radius(obj, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(obj, width, 0);
    lv_obj_set_style_border_color(obj, lv_color_hex(color_hex), 0);
    lv_obj_set_style_border_opa(obj, opa, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    return obj;
}

static lv_obj_t *make_line(lv_obj_t *parent, uint32_t color_hex, int32_t width)
{
    lv_obj_t *line = lv_line_create(parent);
    lv_obj_set_size(line, NEST_LCD_H_RES, NEST_LCD_V_RES);
    lv_obj_set_pos(line, 0, 0);
    lv_obj_set_style_line_color(line, lv_color_hex(color_hex), 0);
    lv_obj_set_style_line_width(line, width, 0);
    lv_obj_set_style_line_rounded(line, true, 0);
    lv_obj_clear_flag(line, LV_OBJ_FLAG_SCROLLABLE);
    return line;
}

/* The dial centre, in page coordinates. */
#define NEST_UI_CLOCK_CENTER_PX 180

/* Hand lengths, in px. Only the second hand has a tail, so that it reads as
 * passing through the centre rather than starting at it. */
#define NEST_UI_CLOCK_HAND_HOUR_PX 82
#define NEST_UI_CLOCK_HAND_MINUTE_PX 120
#define NEST_UI_CLOCK_HAND_SECOND_PX 150
#define NEST_UI_CLOCK_TAIL_SECOND_PX 20

/* 1.0 degree, in tenths: a move smaller than this cannot be seen, so paying to
 * repaint it buys nothing. */
#define NEST_UI_CLOCK_HAND_MIN_STEP_TENTHS 10

/* A hand is a line that reaches `reach` px from the centre.
 *
 * The obvious build - one lv_line sized to the whole dial with its points set to
 * the current hour - is what this replaced, and its cost is easy to miss:
 * lv_line_set_points() invalidates the OBJECT, not the line, so each of the three
 * hands marked the entire 360x360 panel dirty. Twice a second that came to a
 * full-screen repaint of ~250 ms, twice a second, forever, on every page - the
 * page timer that drives it does not care which world is showing.
 *
 * The box is now only as large as the arc this hand can sweep, which is the
 * smallest a redrawn line can be: the points stay in page-relative form, so the
 * object has to cover the whole circle the hand describes. Its centre is the
 * dial centre.
 *
 * Rotating a small object with transform_rotation was tried first and is worse -
 * measured at flush_ready 658/5 s against 180/5 s for the original - because
 * LVGL renders a transformed object through an intermediate layer. */
static lv_obj_t *make_hand(lv_obj_t *parent, uint32_t color_hex, int32_t width,
                           int32_t reach, lv_point_precise_t *points)
{
    lv_obj_t *hand = lv_line_create(parent);
    lv_obj_set_size(hand, reach * 2, reach * 2);
    lv_obj_set_pos(hand, NEST_UI_CLOCK_CENTER_PX - reach,
                   NEST_UI_CLOCK_CENTER_PX - reach);
    lv_obj_set_style_line_color(hand, lv_color_hex(color_hex), 0);
    lv_obj_set_style_line_width(hand, width, 0);
    lv_obj_set_style_line_rounded(hand, true, 0);
    lv_obj_clear_flag(hand, LV_OBJ_FLAG_SCROLLABLE);
    /* The dial centre is the middle of this box; update_clock_page() sets the
     * real endpoints every time the hand moves. */
    points[0] = (lv_point_precise_t){ .x = reach, .y = reach };
    points[1] = (lv_point_precise_t){ .x = reach, .y = reach };
    lv_line_set_points(hand, points, 2);
    return hand;
}

/* The second hand, as 60 baked lines instead of one line whose points are
 * rewritten every second.
 *
 * Why: lv_line_set_points() invalidates the OBJECT, and the box an analog hand
 * lives in has to cover the whole circle its tip sweeps (make_hand sizes it to
 * reach*2 = 300x300 for the second hand). Rewriting those points once a second
 * therefore repainted ~90 k pixels once a second - which the Step 0 probe read
 * back as "72% of the panel every second" and which turned out to be almost the
 * whole LVGL task load while sitting still.
 *
 * A second hand is inherently discrete: it jumps one notch per second and never
 * interpolates. So the line never needs recomputing - bake all 60 positions once
 * and toggle visibility. Each baked line's box is only as big as that line is
 * (~170x9 horizontal, ~120x120 at 45 deg, ~9 k px averaged), so moving the hand
 * repaints the two boxes involved (~18 k px) instead of the sweep circle (~90 k).
 * Same pixels, about a fifth of the redraw.
 *
 * The caller gets back a 300x300 container holding the lines, so everything that
 * treated clock_hands[2] as one object (the screensaver hand fade) still works:
 * LVGL applies the parent's opacity to the subtree. */
#define NEST_UI_CLOCK_SECOND_STEPS 60
static lv_obj_t *s_second_lines[NEST_UI_CLOCK_SECOND_STEPS];
static lv_point_precise_t s_second_points[NEST_UI_CLOCK_SECOND_STEPS][2];
static int s_second_visible = -1;

static lv_obj_t *make_second_hand(lv_obj_t *parent, uint32_t color_hex, int32_t width)
{
    const float cx = (float)NEST_UI_CLOCK_HAND_SECOND_PX;
    const int32_t box = NEST_UI_CLOCK_HAND_SECOND_PX * 2;

    lv_obj_t *container = lv_obj_create(parent);
    lv_obj_remove_style_all(container);
    lv_obj_clear_flag(container, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(container, box, box);
    lv_obj_set_pos(container, NEST_UI_CLOCK_CENTER_PX - NEST_UI_CLOCK_HAND_SECOND_PX,
                   NEST_UI_CLOCK_CENTER_PX - NEST_UI_CLOCK_HAND_SECOND_PX);

    for (int k = 0; k < NEST_UI_CLOCK_SECOND_STEPS; ++k) {
        const float ang = -NEST_UI_PI / 2.0f +
                          (float)k * (2.0f * NEST_UI_PI / (float)NEST_UI_CLOCK_SECOND_STEPS);
        const float tail = -(float)NEST_UI_CLOCK_TAIL_SECOND_PX;
        const float x0 = cx + cosf(ang) * tail;
        const float y0 = cx + sinf(ang) * tail;
        const float x1 = cx + cosf(ang) * cx;
        const float y1 = cx + sinf(ang) * cx;

        /* Padding: enough for half the stroke plus the rounded cap at either end,
         * so the line never gets clipped by its own box. */
        const int32_t pad = width + 2;
        const int32_t bx = (int32_t)floorf(fminf(x0, x1)) - pad;
        const int32_t by = (int32_t)floorf(fminf(y0, y1)) - pad;
        const int32_t bx2 = (int32_t)ceilf(fmaxf(x0, x1)) + pad;
        const int32_t by2 = (int32_t)ceilf(fmaxf(y0, y1)) + pad;

        lv_obj_t *line = lv_line_create(container);
        lv_obj_set_style_line_width(line, width, 0);
        lv_obj_set_style_line_color(line, lv_color_hex(color_hex), 0);
        lv_obj_set_style_line_rounded(line, true, 0);
        lv_obj_set_pos(line, bx, by);
        lv_obj_set_size(line, bx2 - bx, by2 - by);
        s_second_points[k][0] = (lv_point_precise_t){
            .x = (lv_coord_t)lroundf(x0 - bx), .y = (lv_coord_t)lroundf(y0 - by)
        };
        s_second_points[k][1] = (lv_point_precise_t){
            .x = (lv_coord_t)lroundf(x1 - bx), .y = (lv_coord_t)lroundf(y1 - by)
        };
        lv_line_set_points(line, s_second_points[k], 2);
        lv_obj_add_flag(line, LV_OBJ_FLAG_HIDDEN);
        s_second_lines[k] = line;
    }
    return container;
}

static lv_obj_t *make_image(lv_obj_t *parent, const lv_image_dsc_t *src)
{
    lv_obj_t *img = lv_image_create(parent);
    lv_image_set_src(img, src);
    lv_obj_clear_flag(img, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(img, LV_OPA_TRANSP, 0);
    lv_obj_set_style_img_recolor_opa(img, LV_OPA_TRANSP, 0);
    lv_obj_set_style_opa(img, LV_OPA_COVER, 0);
    return img;
}

static lv_obj_t *make_label(lv_obj_t *parent, const char *text, uint32_t color_hex, const lv_font_t *font)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_color(label, lv_color_hex(color_hex), 0);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_letter_space(label, 0, 0);
    lv_obj_set_style_bg_opa(label, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(label, LV_OBJ_FLAG_SCROLLABLE);
    return label;
}

/* Defined below; the overlay needs to repaint the palette when it opens. */
static void update_color_page(void);

static void apply_color_overlay_locked(bool visible)
{
    s_ui.color_overlay_visible = visible;
    if (!s_ui.color_overlay) {
        return;
    }
    if (visible) {
        lv_obj_clear_flag(s_ui.color_overlay, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_ui.color_overlay);
    } else {
        lv_obj_add_flag(s_ui.color_overlay, LV_OBJ_FLAG_HIDDEN);
    }
}

static void set_page_visible_locked(nest_page_t page)
{
    /* T2/T6: while the 260 ms transition runs, the *other* participant has to
     * stay visible - it is the other half of the cross-fade. Hiding it here is
     * what made every switch a hard cut. Only the two participants are ever
     * live: every other page is still hidden, so this does not leak a third
     * world into the frame.
     *
     * Which one is "other" depends on direction, and taking whichever of the
     * pair is not `page` covers both. On a forward run we are handed the
     * entering page, so the survivor is from_page. On a T3 rewind the logical
     * page has already been put back on the origin, so the survivor is to_page -
     * keying on from_page there would hide the page being rewound away from. */
    const bool in_transition = nest_transition_active();
    const transition_context_t *context = nest_transition_context();
    const nest_page_t other =
        context->from_page == page ? context->to_page : context->from_page;

    for (uint8_t i = 0; i < NEST_UI_COUNT_OF(s_ui.pages); ++i) {
        const bool wants_visible = (i == (uint8_t)page) ||
                                   (in_transition && i == (uint8_t)other);
        if (wants_visible) {
            lv_obj_clear_flag(s_ui.pages[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_ui.pages[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* The page being dissolved in has to be the one on top, and that is
     * to_page - not `page`. They differ exactly when it matters: on a T3 rewind
     * `page` is already the origin, so raising it would put the opaque page the
     * user is returning to above the one that is supposed to be fading off, and
     * the unwind would land as a hard cut. to_page keeps its role through a
     * rewind, so raising it is right in both directions.
     *
     * The colour overlay is deliberately re-raised after it: the overlay lives
     * above the worlds by design, and a page moved to the foreground would
     * otherwise bury it for the rest of the session. */
    if (in_transition) {
        lv_obj_move_foreground(s_ui.pages[context->to_page]);
    }

    /* The palette floats above the worlds, so it never survives a switch. */
    apply_color_overlay_locked(false);
    if (in_transition) {
        lv_obj_move_foreground(s_ui.color_overlay);
    }
    nest_music_set_visible(page == NEST_PAGE_MUSIC);
}

bool nest_ui_color_overlay_visible(void)
{
    if (!nest_lcd_lock(1000)) {
        return false;
    }
    bool visible = s_ui.color_overlay_visible;
    nest_lcd_unlock();
    return visible;
}

void nest_ui_set_color_overlay(bool visible)
{
    if (!nest_lcd_lock(1000)) {
        return;
    }
    apply_color_overlay_locked(visible);
    if (visible) {
        update_color_page();
    }
    nest_lcd_unlock();
}

/* Indexed by struct tm::tm_wday, which counts 0 = Sunday. */
static const char *s_weekday_names[7] = {
    "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT",
};

/* Dial centre date: "10/02 FRI", refreshed 1/min.
 *
 * clock_date used to be created and then immediately hidden, so the dial never
 * showed a date at all. The label is pure ASCII - month/day digits and a
 * three-letter weekday - so it renders with montserrat rather than the CJK
 * nest_font_16 asset, which only earns its flash here if the text is Chinese.
 *
 * page_timer_cb() runs this every second, but lv_label_set_text() dirties the
 * label on every call, which would repaint the dial once a second for a field
 * that changes once a minute. The cache holds the source fields rather than
 * the rendered string, so an unchanged tick costs nothing and the effective
 * refresh stays at 1/min. */
static void update_clock_date(void)
{
    if (!s_ui.clock_date) {
        return;
    }
    struct tm timeinfo = { 0 };
    nest_time_get_local(&timeinfo);

    /* tm_year counts from 1900, so <= 100 means the clock has never settled:
     * neither SNTP nor the RTC has produced a usable time yet (seen on every
     * cold boot as "RTC time is not valid yet"). Painting 1970-01-01 would be
     * worse than a placeholder, so fall back to the same "--" shape the
     * temperature / humidity slots use when no butterfly is connected. */
    bool valid = timeinfo.tm_year > 100;
    int mon = valid ? timeinfo.tm_mon + 1 : 0;
    int mday = valid ? timeinfo.tm_mday : 0;
    int wday = (valid && timeinfo.tm_wday >= 0 && timeinfo.tm_wday < 7) ? timeinfo.tm_wday : -1;

    static int last_mon = -1;
    static int last_mday = -1;
    static int last_wday = -2;
    if (mon == last_mon && mday == last_mday && wday == last_wday) {
        return;
    }
    last_mon = mon;
    last_mday = mday;
    last_wday = wday;

    if (wday >= 0) {
        lv_label_set_text_fmt(s_ui.clock_date, "%02d/%02d %s", mon, mday, s_weekday_names[wday]);
        lv_obj_set_style_text_color(s_ui.clock_date, lv_color_hex(0xE8EDF5), 0);
    } else {
        lv_label_set_text(s_ui.clock_date, "--/--");
        lv_obj_set_style_text_color(s_ui.clock_date, lv_color_hex(0x8A93A3), 0);
    }
    /* One line per real change, i.e. at most 1/min - the cache above keeps the
     * 1 Hz page timer out of here. */
    ESP_LOGI(TAG, "clock date -> %s", lv_label_get_text(s_ui.clock_date));
}

/* How far each hand reaches, and therefore the half-width of its box. Index is
 * hour, minute, second. */
static const float s_hand_length[3] = {
    NEST_UI_CLOCK_HAND_HOUR_PX,
    NEST_UI_CLOCK_HAND_MINUTE_PX,
    NEST_UI_CLOCK_HAND_SECOND_PX,
};

/* Last angle pushed to each hand, in tenths of a degree. INT32_MIN means nothing
 * has been applied yet, so the first update always lands. */
static int32_t s_hand_angle_tenths[3] = { INT32_MIN, INT32_MIN, INT32_MIN };

static void update_clock_page(void)
{
    struct tm timeinfo = { 0 };
    nest_time_get_local(&timeinfo);
    const float hour_angle = ((float)(timeinfo.tm_hour % 12) + (float)timeinfo.tm_min / 60.0f +
                              (float)timeinfo.tm_sec / 3600.0f) * (2.0f * NEST_UI_PI / 12.0f) - NEST_UI_PI / 2.0f;
    const float minute_angle = ((float)timeinfo.tm_min + (float)timeinfo.tm_sec / 60.0f) *
                               (2.0f * NEST_UI_PI / 60.0f) - NEST_UI_PI / 2.0f;
    const float second_angle = (float)timeinfo.tm_sec * (2.0f * NEST_UI_PI / 60.0f) - NEST_UI_PI / 2.0f;
    const float angles[3] = { hour_angle, minute_angle, second_angle };

    /* Second hand: show the baked line for this second. Toggling visibility
     * repaints only the two lines involved, instead of invalidating a 300x300
     * sweep circle once a second (see make_second_hand). */
    const int second_idx = timeinfo.tm_sec % NEST_UI_CLOCK_SECOND_STEPS;
    if (second_idx != s_second_visible) {
        if (s_second_visible >= 0) {
            lv_obj_add_flag(s_second_lines[s_second_visible], LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_remove_flag(s_second_lines[second_idx], LV_OBJ_FLAG_HIDDEN);
        s_second_visible = second_idx;
    }

    /* Hour and minute only - the second hand was handled above. */
    for (uint8_t i = 0; i < 2; ++i) {
        const int32_t tenths = (int32_t)lroundf(angles[i] * 1800.0f / NEST_UI_PI);
        const int32_t delta = tenths - s_hand_angle_tenths[i];
        /* A hand that has not moved visibly is not worth repainting. The second
         * hand advances once a second and the other two far more slowly, so
         * without this test the 500 ms timer repainted all three twice a second
         * for nothing. */
        if (s_hand_angle_tenths[i] != INT32_MIN &&
            delta < NEST_UI_CLOCK_HAND_MIN_STEP_TENTHS &&
            -delta < NEST_UI_CLOCK_HAND_MIN_STEP_TENTHS) {
            continue;
        }
        s_hand_angle_tenths[i] = tenths;

        /* Points are relative to the hand's own box, whose centre is the dial
         * centre - so the shared 180,180 of the old page-wide coordinate system
         * becomes each hand's own half-width. */
        const float cx = s_hand_length[i];
        const float start = (i == 2) ? -(float)NEST_UI_CLOCK_TAIL_SECOND_PX : 0.0f;
        s_ui.clock_hand_points[i][0] = (lv_point_precise_t){
            .x = (lv_coord_t)lroundf(cx + cosf(angles[i]) * start),
            .y = (lv_coord_t)lroundf(cx + sinf(angles[i]) * start),
        };
        s_ui.clock_hand_points[i][1] = (lv_point_precise_t){
            .x = (lv_coord_t)lroundf(cx + cosf(angles[i]) * s_hand_length[i]),
            .y = (lv_coord_t)lroundf(cx + sinf(angles[i]) * s_hand_length[i]),
        };
        lv_line_set_points(s_ui.clock_hands[i], s_ui.clock_hand_points[i], 2);
    }
    update_clock_date();
}

/* 常驻把玩球（2026-10-17）：表盘正中 hub 跟随倾斜滚动 + 缓慢随机变色，纯视觉趣味。
 * 倾斜用 nest_motion_tilt_gravity()（绝对重力→水平必归零），方向复用与彩蝶/节气
 * 同一套已校验的镜面映射。早期版本用 30Hz 无脑改样式，在节气/音乐页也空转，
 * 拖垮渲染致卡顿；现改为「仅表盘页 + 开机后」才动，且只在数值变化时写样式。 */
static uint32_t s_hub_col_cur = 0xFFF4E0;
static uint32_t s_hub_col_tgt = 0xFFF4E0;
static uint32_t s_hub_col_next_ms = 0;
static uint32_t s_hub_col_last = 0xFFF4E0;
static const uint32_t s_hub_palette[12] = {
    0xFF6B6B, 0xFF9F45, 0xFFD93D, 0x9BE564, 0x4ECDC4, 0x45B7D1,
    0x5C7CFA, 0x9775FA, 0xC780FA, 0xF06595, 0xFFA8C5, 0xA3E635
};
static int32_t s_hub_tx = 0;
static int32_t s_hub_ty = 0;
static int32_t s_hub_tx_last = 0;
static int32_t s_hub_ty_last = 0;
static void hub_tilt_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    /* 门控：只在表盘页 + 开机动画结束后才动球。其它页完全空转，
     * 不再每帧改样式，避免拖垮节气粒子/音乐盘等重渲染页面。 */
    if (!s_ui.boot_finished || s_ui.page != NEST_PAGE_TIME || !s_ui.clock_hub) {
        return;
    }
    const uint32_t now = lv_tick_get();
    nest_motion_tilt_t lean;
    nest_motion_tilt_gravity(&lean);
    int32_t target_x = (int32_t)lean.x_permille * NEST_UI_HUB_TILT_PX / 1000;
    int32_t target_y = (int32_t)lean.y_permille * NEST_UI_HUB_TILT_PX / 1000;
    /* 死区：接近水平直接归零，消除微噪导致的 1~2px 残留偏移。 */
    if (target_x > -4 && target_x < 4) {
        target_x = 0;
    }
    if (target_y > -4 && target_y < 4) {
        target_y = 0;
    }
    /* 指数缓动跟随。
     *
     * 3/10 at 30 Hz, not the 2/5 it used to be at 20 Hz. The follow is a
     * one-pole low-pass with tau ~= 1/(k*f): 2/5 at 20 Hz was ~125 ms, 2/5 at
     * 30 Hz would be ~83 ms, i.e. a different - and twitchier - feel for no
     * reason. 3/10 at 30 Hz lands back on ~111 ms, so the ball answers the hand
     * exactly as it did, while being redrawn 1.5x as often: same motion, half
     * the time between the positions along it. */
    s_hub_tx += (target_x - s_hub_tx) * 3 / 10;
    s_hub_ty += (target_y - s_hub_ty) * 3 / 10;
    /* 接近零时吸附，避免整数截断卡在 1~2px。 */
    if (target_x == 0 && s_hub_tx > -2 && s_hub_tx < 2) {
        s_hub_tx = 0;
    }
    if (target_y == 0 && s_hub_ty > -2 && s_hub_ty < 2) {
        s_hub_ty = 0;
    }
    if (s_hub_tx != s_hub_tx_last || s_hub_ty != s_hub_ty_last) {
        lv_obj_set_style_translate_x(s_ui.clock_hub, (lv_coord_t)s_hub_tx, 0);
        lv_obj_set_style_translate_y(s_ui.clock_hub, (lv_coord_t)s_hub_ty, 0);
        s_hub_tx_last = s_hub_tx;
        s_hub_ty_last = s_hub_ty;
    }
    /* 颜色：每 ~2.2s 随机挑一色，向目标缓动 ~1/8；仅量化色变化才写样式。
     *
     * lv_tick_elaps() rather than `now >= s_hub_col_next_ms`: lv_tick_get()
     * wraps every ~49.7 days, and an absolute comparison against a deadline
     * that wrapped to a small value is false for the following ~49.7 days too,
     * so on a terminal that is never switched off the hub would settle on one
     * colour and stay there. Same pattern nest_music.c uses for its press
     * timing. */
    if (lv_tick_elaps(s_hub_col_next_ms) >= 2200) {
        s_hub_col_next_ms = now + 2200;
        s_hub_col_tgt = s_hub_palette[((now >> 4) ^ (now >> 9)) % 12];
    }
    const int dr = (int)((s_hub_col_tgt >> 16) & 0xFF) - (int)((s_hub_col_cur >> 16) & 0xFF);
    const int dg = (int)((s_hub_col_tgt >> 8) & 0xFF) - (int)((s_hub_col_cur >> 8) & 0xFF);
    const int db = (int)(s_hub_col_tgt & 0xFF) - (int)(s_hub_col_cur & 0xFF);
    int cr = (int)((s_hub_col_cur >> 16) & 0xFF) + dr / 8;
    int cg = (int)((s_hub_col_cur >> 8) & 0xFF) + dg / 8;
    int cb = (int)(s_hub_col_cur & 0xFF) + db / 8;
    if (cr < 0) cr = 0; else if (cr > 255) cr = 255;
    if (cg < 0) cg = 0; else if (cg > 255) cg = 255;
    if (cb < 0) cb = 0; else if (cb > 255) cb = 255;
    s_hub_col_cur = ((uint32_t)(uint8_t)cr << 16) | ((uint32_t)(uint8_t)cg << 8) | (uint8_t)cb;
    if (s_hub_col_cur != s_hub_col_last) {
        lv_obj_set_style_bg_color(s_ui.clock_hub, lv_color_hex(s_hub_col_cur), 0);
        s_hub_col_last = s_hub_col_cur;
    }
}

static void update_planet_selection(void)
{
    /* Cache: the 500 ms timer used to rewrite all nine planets' transform /
     * alpha / label styles every tick even when the selected effect had not
     * changed (P1-2). Skip the whole loop when effect_index is unchanged. */
    static int s_last_effect_index = -1;
    if (s_ui.effect_index == s_last_effect_index) {
        return;
    }
    s_last_effect_index = s_ui.effect_index;

    for (uint8_t i = 0; i < NEST_UI_COUNT_OF(s_ui.planet_images); ++i) {
        int32_t zoom = s_planet_base_zooms[i];
        if (i == s_ui.effect_index) {
            zoom += 50;
            set_obj_alpha(s_ui.planet_images[i], LV_OPA_COVER);
        } else {
            set_obj_alpha(s_ui.planet_images[i], LV_OPA_80);
        }
        set_obj_transform(s_ui.planet_images[i], 0, zoom);
        if (s_ui.planet_labels[i]) {
            lv_obj_set_style_opa(s_ui.planet_labels[i], i == s_ui.effect_index ? LV_OPA_COVER : LV_OPA_60, 0);
        }
    }
}

static void update_effect_page(void)
{
    if (s_ui.effect_status) {
        lv_label_set_text(s_ui.effect_status, s_planet_names[s_ui.effect_index]);
    }
    update_planet_selection();
}

static void update_color_page(void)
{
    /* Cache: the 500 ms page timer used to recompute the palette and rewrite
     * its styles/labels every tick even when hue/brightness had not moved
     * (P1-1). Skip the whole redraw when nothing changed. */
    static bool     s_color_inited = false;
    static uint16_t s_last_hue = 0;
    static float    s_last_bright_angle = 0.0f;
    static uint8_t  s_last_brightness = 0;
    if (s_color_inited &&
        (uint16_t)s_ui.hue == s_last_hue &&
        s_ui.bright_angle == s_last_bright_angle &&
        s_light_brightness == s_last_brightness) {
        return;
    }
    s_color_inited = true;
    s_last_hue = (uint16_t)s_ui.hue;
    s_last_bright_angle = s_ui.bright_angle;
    s_last_brightness = s_light_brightness;

    uint8_t r, g, b;
    hsv_to_rgb(s_ui.hue, NEST_UI_PALETTE_SAT, 1.0f, &r, &g, &b);
    if (s_ui.color_core) {
        lv_obj_set_style_bg_color(s_ui.color_core, lv_color_make(r, g, b), 0);
    }

    float luma = (0.2126f * r + 0.7152f * g + 0.0722f * b) / 255.0f;
    uint32_t ink = luma > 0.55f ? 0x181A20 : 0xFFFFFF;
    if (s_ui.color_hex) {
        lv_obj_set_style_text_color(s_ui.color_hex, lv_color_hex(ink), 0);
    }

    if (s_ui.color_hex) {
        lv_label_set_text_fmt(s_ui.color_hex, "#%02X%02X%02X", r, g, b);
    }

    if (s_ui.hue_marker) {
        float ha = ((float)s_ui.hue - 90.0f) * NEST_UI_PI / 180.0f;
        lv_obj_set_pos(s_ui.hue_marker,
                       (lv_coord_t)lroundf(180.0f + NEST_UI_PALETTE_HUE_MARKER_R * cosf(ha)) - 9,
                       (lv_coord_t)lroundf(180.0f + NEST_UI_PALETTE_HUE_MARKER_R * sinf(ha)) - 9);
    }
    if (s_ui.bright_marker) {
        float ba = (s_ui.bright_angle - 90.0f) * NEST_UI_PI / 180.0f;
        lv_obj_set_pos(s_ui.bright_marker,
                       (lv_coord_t)lroundf(180.0f + NEST_UI_PALETTE_BRIGHT_MARKER_R * cosf(ba)) - 17,
                       (lv_coord_t)lroundf(180.0f + NEST_UI_PALETTE_BRIGHT_MARKER_R * sinf(ba)) - 17);
    }
    if (s_ui.bright_marker_value) {
        lv_label_set_text_fmt(s_ui.bright_marker_value, "%u", s_light_brightness);
    }
}

static void toast_hide_cb(lv_timer_t *timer)
{
    /* Runs on the LVGL task with the lock already held. */
    if (s_ui.toast) {
        lv_obj_add_flag(s_ui.toast, LV_OBJ_FLAG_HIDDEN);
    }
    lv_timer_pause(timer);
}

/* Defined below. Runs with the LVGL lock already held, from the page timer.
 * The BLE layer only writes nest_device_store; pulling here keeps the NimBLE
 * host task off the LVGL lock entirely (architecture §9.7/§11.2: L0 must not
 * depend on L3). */
static void sync_brightness_from_device_locked(void);

static void page_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    /* Only refresh the page that is actually on screen. The 500 ms tick used
     * to repaint the clock, the COSMOS effect planets and the colour overlay
     * on EVERY world, so a steady music or screensaver page kept churning
     * objects it could not even see (P1-3). The clock only matters on TIME;
     * the planets only on COSMOS; the palette only while its overlay is open. */
    switch (s_ui.page) {
    case NEST_PAGE_TIME:
        update_clock_page();
        break;
    case NEST_PAGE_COSMOS:
        update_effect_page();
        break;
    default:
        break;
    }
    if (nest_ui_color_overlay_visible()) {
        update_color_page();
    }
    /* Pull, never pushed: this is where the device store reaches the screen. */
    sync_brightness_from_device_locked();
}

static lv_obj_t *make_page(lv_obj_t *parent)
{
    /* Deliberately the same colour as the screen behind it: see
     * NEST_UI_WORLD_BG_COLOR for what a mismatch costs during a switch. */
    return make_fullscreen_panel(parent);
}

static void setup_pages(void)
{
    s_ui.pages[NEST_PAGE_TIME] = make_page(s_ui.screen);
    s_ui.pages[NEST_PAGE_COSMOS] = make_page(s_ui.screen);
    s_ui.pages[NEST_PAGE_NATURE] = make_page(s_ui.screen);
    s_ui.pages[NEST_PAGE_MUSIC] = make_page(s_ui.screen);
    s_ui.pages[NEST_PAGE_RHYTHM] = make_page(s_ui.screen);
    nest_music_create(s_ui.pages[NEST_PAGE_MUSIC]);

    /* NATURE is real content now (T08): a seasonal field driven by nest_season.
     * RHYTHM (T11) is the five technical states of manual §8.6 plus the
     * connection and numbering that §8.1 gives this world and nothing else. Its
     * visual parameters are still H4 placeholders - see the banner at the top
     * of nest_world_rhythm.c. */
    nest_world_nature_create(s_ui.pages[NEST_PAGE_NATURE]);
    nest_world_rhythm_create(s_ui.pages[NEST_PAGE_RHYTHM]);

    /* COLOR is no longer a world: the palette + brightness ring live on this
     * overlay so the same controls stay reachable from any world. Created last
     * so it stacks above every page. */
    s_ui.color_overlay = make_page(s_ui.screen);
    s_ui.color_overlay_visible = false;
    lv_obj_add_flag(s_ui.color_overlay, LV_OBJ_FLAG_HIDDEN);

    for (uint8_t i = 0; i < 60; ++i) {
        float angle = (float)i * (2.0f * NEST_UI_PI / 60.0f) - NEST_UI_PI / 2.0f;
        float outer_radius = 175.0f;
        float inner_radius = (i % 5 == 0) ? 150.0f : 163.0f;
        s_ui.clock_tick_points[i][0] = (lv_point_precise_t){
            .x = (lv_coord_t)lroundf(180.0f + cosf(angle) * inner_radius),
            .y = (lv_coord_t)lroundf(180.0f + sinf(angle) * inner_radius),
        };
        s_ui.clock_tick_points[i][1] = (lv_point_precise_t){
            .x = (lv_coord_t)lroundf(180.0f + cosf(angle) * outer_radius),
            .y = (lv_coord_t)lroundf(180.0f + sinf(angle) * outer_radius),
        };
        s_ui.clock_ticks[i] = make_line(s_ui.pages[NEST_PAGE_TIME], i % 5 == 0 ? 0xF2F2F7 : 0x3A3A3F,
                        i % 5 == 0 ? 4 : 2);
        lv_line_set_points(s_ui.clock_ticks[i], s_ui.clock_tick_points[i], 2);
    }

    static const char *clock_number_text[12] = {
        "60", "5", "10", "15", "20", "25", "30", "35", "40", "45", "50", "55",
    };
    for (uint8_t i = 0; i < 12; ++i) {
        float angle = (float)i * (2.0f * NEST_UI_PI / 12.0f) - NEST_UI_PI / 2.0f;
        int32_t x = (int32_t)lroundf(cosf(angle) * 126.0f);
        int32_t y = (int32_t)lroundf(sinf(angle) * 126.0f);
        s_ui.clock_numbers[i] = make_label(s_ui.pages[NEST_PAGE_TIME], clock_number_text[i], 0xF2F2F7,
                                            &lv_font_montserrat_24);
        lv_obj_set_style_text_align(s_ui.clock_numbers[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(s_ui.clock_numbers[i], LV_ALIGN_CENTER, x, y);
    }

    s_ui.clock_hands[0] = make_hand(s_ui.pages[NEST_PAGE_TIME], 0xD9D9DE, 7,
                                    NEST_UI_CLOCK_HAND_HOUR_PX, s_ui.clock_hand_points[0]);
    s_ui.clock_hands[1] = make_hand(s_ui.pages[NEST_PAGE_TIME], 0x3A3A3F, 5,
                                    NEST_UI_CLOCK_HAND_MINUTE_PX, s_ui.clock_hand_points[1]);
    /* Not make_hand(): the second hand is the bank of baked lines above. */
    s_ui.clock_hands[2] = make_second_hand(s_ui.pages[NEST_PAGE_TIME], 0xFF8C2B, 2);

    /* No butterfly environment on this world any more. The temperature /
     * humidity pair used to sit at (-68,-46) / (68,-46), but the values came
     * from the connected butterfly's BLE status packet (K-06) - the Nest has
     * no sensor of its own - so the dial was showing a butterfly reading next
     * to the clock. Manual §2.1 keeps TIME down to personal information only,
     * and networked weather is a separate product change; when it lands it
     * gets its own element rather than these two slots back. */

    /* Wi-Fi status icon (three arcs + dot, apex up). */
    static const int32_t wifi_arc_sizes[] = { 12, 20, 28 };
    for (uint8_t i = 0; i < 3; ++i) {
        lv_obj_t *arc = lv_arc_create(s_ui.pages[NEST_PAGE_TIME]);
        lv_obj_remove_style(arc, NULL, LV_PART_KNOB | LV_STATE_ANY);
        lv_obj_remove_style(arc, NULL, LV_PART_INDICATOR | LV_STATE_ANY);
        lv_obj_set_size(arc, wifi_arc_sizes[i], wifi_arc_sizes[i]);
        lv_arc_set_bg_angles(arc, 225, 315);
        lv_obj_set_style_arc_width(arc, 2, LV_PART_MAIN);
        lv_obj_set_style_arc_color(arc, lv_color_hex(0x4A5262), LV_PART_MAIN);
        lv_obj_set_style_arc_opa(arc, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_clear_flag(arc, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(arc, LV_ALIGN_CENTER, 0, -95);
        s_ui.wifi_arcs[i] = arc;
    }
    s_ui.wifi_dot = lv_obj_create(s_ui.pages[NEST_PAGE_TIME]);
    lv_obj_remove_style_all(s_ui.wifi_dot);
    lv_obj_set_size(s_ui.wifi_dot, 5, 5);
    lv_obj_set_style_radius(s_ui.wifi_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_ui.wifi_dot, lv_color_hex(0x4A5262), 0);
    lv_obj_set_style_bg_opa(s_ui.wifi_dot, LV_OPA_COVER, 0);
    lv_obj_align(s_ui.wifi_dot, LV_ALIGN_CENTER, 0, -95);

    /* Red bang for the failed state (§2.3). Sits just right of the icon and
     * starts hidden; the animation timer is the only thing that shows it. */
    s_ui.wifi_bang = make_label(s_ui.pages[NEST_PAGE_TIME], "!", NEST_UI_WIFI_BANG_COLOR,
                                &lv_font_montserrat_20);
    lv_obj_align(s_ui.wifi_bang, LV_ALIGN_CENTER, NEST_UI_WIFI_ICON_CX - 180 + 26,
                 NEST_UI_WIFI_ICON_CY - 180);
    lv_obj_add_flag(s_ui.wifi_bang, LV_OBJ_FLAG_HIDDEN);

    /* clock_time stays hidden: manual §2.1 strips the dial down to time +
     * Wi-Fi, so there is no top bar and no device name or MAC on this world,
     * and D-61 keeps the "invite a butterfly" hint off page 1 entirely. Only
     * clock_date carries content. */
    s_ui.clock_time = make_label(s_ui.pages[NEST_PAGE_TIME], "", 0x000000, &lv_font_montserrat_14);
    s_ui.clock_date = make_label(s_ui.pages[NEST_PAGE_TIME], "--/--", NEST_UI_C_INK_SECONDARY,
                              &lv_font_montserrat_20);
    lv_obj_set_style_text_align(s_ui.clock_date, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_ui.clock_date, LV_ALIGN_CENTER, 0, NEST_UI_CLOCK_DATE_Y);
    lv_obj_add_flag(s_ui.clock_time, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *clock_hub = make_ring(s_ui.pages[NEST_PAGE_TIME], 9, 0, 0xFF8C2B, LV_OPA_COVER);
    lv_obj_set_style_bg_opa(clock_hub, LV_OPA_COVER, 0);
    lv_obj_center(clock_hub);
    s_ui.clock_hub = clock_hub;

    /* S5 (§10.7): every world sleeps behind the SAME central butterfly, so this
     * layer belongs to the screen, not to the TIME page. It used to hang off
     * pages[TIME], which meant COSMOS/NATURE/MUSIC went asleep with nothing on
     * screen but still swallowed the first tap - the failure mode S5 exists to
     * prevent, and exactly what drove the temporary gate in app_main.c.
     *
     * move_foreground is called even though the creation order already puts it
     * above every page: the relative order of five pages and one veil is not
     * something to rely on staying true whoever adds the sixth world. */
    s_ui.sleep_layer = make_fullscreen_panel(s_ui.screen);
    lv_obj_move_foreground(s_ui.sleep_layer);
    lv_obj_set_style_bg_color(s_ui.sleep_layer, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_ui.sleep_layer, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(s_ui.sleep_layer, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_ui.sleep_layer, LV_OBJ_FLAG_HIDDEN);

    s_ui.sleep_butterfly = lv_image_create(s_ui.sleep_layer);
    lv_image_set_src(s_ui.sleep_butterfly, &butterfly_color);
    lv_image_set_pivot(s_ui.sleep_butterfly, 100, 100);
    lv_obj_set_style_transform_pivot_x(s_ui.sleep_butterfly, 100, 0);
    lv_obj_set_style_transform_pivot_y(s_ui.sleep_butterfly, 100, 0);
    lv_obj_set_style_transform_zoom(s_ui.sleep_butterfly, NEST_UI_SLEEP_BUTTERFLY_ZOOM, 0);
    lv_obj_set_style_opa(s_ui.sleep_butterfly, LV_OPA_TRANSP, 0);
    lv_obj_center(s_ui.sleep_butterfly);
    lv_obj_clear_flag(s_ui.sleep_butterfly, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_ui.sleep_butterfly, LV_OBJ_FLAG_HIDDEN);

    const int32_t orbit_sizes[] = { 108, 136, 164, 192, 224, 252, 280 };
    for (uint8_t i = 0; i < NEST_UI_COUNT_OF(orbit_sizes); ++i) {
        lv_obj_t *orbit = make_ring(s_ui.pages[NEST_PAGE_COSMOS], orbit_sizes[i], 1, 0x26313D, LV_OPA_50);
        lv_obj_center(orbit);
    }
    lv_obj_t *sun = lv_obj_create(s_ui.pages[NEST_PAGE_COSMOS]);
    lv_obj_remove_style_all(sun);
    lv_obj_set_size(sun, 36, 36);
    lv_obj_set_style_radius(sun, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(sun, lv_color_hex(0xFF5D6C), 0);
    lv_obj_set_style_bg_opa(sun, LV_OPA_COVER, 0);
    lv_obj_center(sun);
    s_ui.effect_status = make_label(s_ui.pages[NEST_PAGE_COSMOS], "水星", 0xFF5D6C, &nest_font_planet_20);
    lv_obj_set_style_text_align(s_ui.effect_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_ui.effect_status, LV_ALIGN_BOTTOM_MID, 0, -22);
    for (uint8_t i = 0; i < 9; ++i) {
        float angle = ((float)i / 9.0f) * 2.0f * NEST_UI_PI - NEST_UI_PI / 2.0f;
        int32_t x = (int32_t)lroundf(cosf(angle) * s_planet_radii[i]);
        int32_t y = (int32_t)lroundf(sinf(angle) * s_planet_radii[i]);
        s_ui.planet_images[i] = make_image(s_ui.pages[NEST_PAGE_COSMOS], s_planet_sources[i]);
        lv_obj_align(s_ui.planet_images[i], LV_ALIGN_CENTER, x, y);
        set_obj_transform(s_ui.planet_images[i], 0, s_planet_base_zooms[i]);
        s_ui.planet_labels[i] = make_label(s_ui.pages[NEST_PAGE_COSMOS], s_planet_names[i],
                                           s_planet_label_colors[i], &nest_font_planet_20);
        lv_obj_set_style_text_align(s_ui.planet_labels[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(s_ui.planet_labels[i], LV_ALIGN_CENTER, s_planet_label_pos[i].x, s_planet_label_pos[i].y);
    }

    s_ui.palette_image = make_image(s_ui.color_overlay, &color_palette);
    lv_obj_set_pos(s_ui.palette_image, 0, 0);

    s_ui.color_core = lv_obj_create(s_ui.color_overlay);
    lv_obj_remove_style_all(s_ui.color_core);
    lv_obj_set_size(s_ui.color_core, 116, 116);
    lv_obj_set_style_radius(s_ui.color_core, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_ui.color_core, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_ui.color_core, 3, 0);
    lv_obj_set_style_border_color(s_ui.color_core, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_opa(s_ui.color_core, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(s_ui.color_core, 10, 0);
    lv_obj_set_style_shadow_ofs_y(s_ui.color_core, 3, 0);
    lv_obj_set_style_shadow_color(s_ui.color_core, lv_color_hex(0x000000), 0);
    lv_obj_set_style_shadow_opa(s_ui.color_core, 31, 0);
    lv_obj_set_flex_flow(s_ui.color_core, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_ui.color_core, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_ui.color_core, 3, 0);
    lv_obj_center(s_ui.color_core);

    s_ui.color_hex = make_label(s_ui.color_core, "", 0xFFFFFF, &lv_font_montserrat_14);
    lv_obj_set_style_text_align(s_ui.color_hex, LV_TEXT_ALIGN_CENTER, 0);

    s_ui.hue_marker = lv_obj_create(s_ui.color_overlay);
    lv_obj_remove_style_all(s_ui.hue_marker);
    lv_obj_set_size(s_ui.hue_marker, 18, 18);
    lv_obj_set_style_radius(s_ui.hue_marker, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_ui.hue_marker, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_opa(s_ui.hue_marker, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_ui.hue_marker, 2, 0);
    lv_obj_set_style_border_color(s_ui.hue_marker, lv_color_hex(0x0B0F16), 0);
    lv_obj_set_style_border_opa(s_ui.hue_marker, 89, 0);

    s_ui.bright_marker = lv_obj_create(s_ui.color_overlay);
    lv_obj_remove_style_all(s_ui.bright_marker);
    lv_obj_set_size(s_ui.bright_marker, 34, 34);
    lv_obj_set_style_radius(s_ui.bright_marker, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_ui.bright_marker, lv_color_hex(0x1A1D24), 0);
    lv_obj_set_style_bg_opa(s_ui.bright_marker, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_ui.bright_marker, 2, 0);
    lv_obj_set_style_border_color(s_ui.bright_marker, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_opa(s_ui.bright_marker, LV_OPA_COVER, 0);
    lv_obj_set_style_outline_width(s_ui.bright_marker, 2, 0);
    lv_obj_set_style_outline_color(s_ui.bright_marker, lv_color_hex(0x0B0F16), 0);
    lv_obj_set_style_outline_opa(s_ui.bright_marker, LV_OPA_COVER, 0);
    s_ui.bright_marker_value = make_label(s_ui.bright_marker, "", 0xFFFFFF, &lv_font_montserrat_14);
    lv_obj_center(s_ui.bright_marker_value);

    s_ui.toast = make_label(s_ui.screen, "", NEST_UI_C_INK_PRIMARY, NEST_UI_T_BODY_CJK);
    lv_obj_set_style_bg_color(s_ui.toast, lv_color_hex(0x161B25), 0);
    lv_obj_set_style_bg_opa(s_ui.toast, 230, 0);
    lv_obj_set_style_radius(s_ui.toast, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_top(s_ui.toast, 5, 0);
    lv_obj_set_style_pad_bottom(s_ui.toast, 5, 0);
    lv_obj_set_style_pad_left(s_ui.toast, 14, 0);
    lv_obj_set_style_pad_right(s_ui.toast, 14, 0);
    lv_obj_add_flag(s_ui.toast, LV_OBJ_FLAG_HIDDEN);
    lv_obj_align(s_ui.toast, LV_ALIGN_TOP_MID, 0, 54);
    s_ui.toast_timer = lv_timer_create(toast_hide_cb, NEST_UI_TOAST_MS, NULL);
    lv_timer_pause(s_ui.toast_timer);

    s_ui.hue = 174;
    s_ui.bright_angle = (1.0f - (float)s_light_brightness / 255.0f) * 180.0f;

    s_ui.page = NEST_PAGE_TIME;
    set_page_visible_locked(s_ui.page);
    update_clock_page();
    update_effect_page();
    update_color_page();
}

static void hide_boot_overlay(void)
{
    set_obj_alpha(s_ui.boot_layer, LV_OPA_TRANSP);
    set_obj_alpha(s_ui.boot_dial, LV_OPA_TRANSP);
    set_obj_alpha(s_ui.boot_glow, LV_OPA_TRANSP);
}

static void pause_boot_timer(void)
{
    if (s_ui.boot_timer) {
        lv_timer_pause(s_ui.boot_timer);
    }
    if (s_guard_timer) {
        lv_timer_pause(s_guard_timer);
    }
}

/* The page's entrance animations. lv_anim_start() hands LVGL a pointer it keeps
 * on its own list, so these have to outlive boot_finish() - declared on the
 * stack they were somebody else's memory by the time the first frame ran, which
 * left the dial half-faded or drawn without its hands, depending on what reused
 * that stack space. Same reason s_hand_fade_anim above is static. */
static lv_anim_t s_page_enter_anim[2];

static void boot_finish(void)
{
    if (s_ui.boot_finished) {
        return;
    }
    s_ui.boot_finished = true;
    s_ui.boot_phase = NEST_UI_BOOT_COMPLETE;
    hide_boot_overlay();
    pause_boot_timer();

    lv_obj_set_style_translate_y(s_ui.pages[NEST_PAGE_TIME], 24, 0);
    lv_obj_set_style_opa(s_ui.pages[NEST_PAGE_TIME], LV_OPA_TRANSP, 0);

    lv_anim_t *translate_anim = &s_page_enter_anim[0];
    lv_anim_init(translate_anim);
    lv_anim_set_var(translate_anim, s_ui.pages[NEST_PAGE_TIME]);
    lv_anim_set_values(translate_anim, 24, 0);
    lv_anim_set_duration(translate_anim, 650);
    lv_anim_set_path_cb(translate_anim, lv_anim_path_ease_out);
    lv_anim_set_exec_cb(translate_anim, page_enter_translate_cb);
    lv_anim_start(translate_anim);

    lv_anim_t *alpha_anim = &s_page_enter_anim[1];
    lv_anim_init(alpha_anim);
    lv_anim_set_var(alpha_anim, s_ui.pages[NEST_PAGE_TIME]);
    lv_anim_set_values(alpha_anim, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_duration(alpha_anim, 650);
    lv_anim_set_path_cb(alpha_anim, lv_anim_path_ease_out);
    lv_anim_set_exec_cb(alpha_anim, page_enter_alpha_cb);
    lv_anim_start(alpha_anim);
    ESP_LOGI(TAG, "boot sequence completed");
}

static nest_ui_boot_phase_t boot_phase_from_time(float t_s)
{
    if (t_s < 7.0f) {
        return NEST_UI_BOOT_FLY_IN;
    }
    if (t_s < 12.0f) {
        return NEST_UI_BOOT_LANDING;
    }
    if (t_s < 14.5f) {
        return NEST_UI_BOOT_BREATHING;
    }
    if (t_s < 17.0f) {
        return NEST_UI_BOOT_FLY_OUT;
    }
    return NEST_UI_BOOT_FADE;
}

static void boot_update_phase(float t_s)
{
    (void)t_s;
}

static void boot_update_dark_rings(float t_s)
{
    float reveal = clamp_f((t_s - 12.0f) / 2.5f, 0.0f, 1.0f);
    if (t_s < 12.0f) {
        reveal = 0.0f;
    }

    for (uint32_t i = 0; i < NEST_UI_COUNT_OF(s_ui.dark_ring); ++i) {
        lv_opa_t opa = (lv_opa_t)clamp_i32((int32_t)lroundf(reveal * 160.0f), 0, LV_OPA_COVER);
        set_obj_alpha(s_ui.dark_ring[i], opa);
    }
}

static void boot_update_butterfly(float t_s)
{
    float x = NEST_UI_BOOT_START_X;
    float y = NEST_UI_BOOT_START_Y;
    float angle = 0.0f;
    float white_zoom = NEST_UI_BOOT_BUTTERFLY_ZOOM;
    float color_zoom = NEST_UI_BOOT_COLOR_ZOOM;
    float white_opa = 255.0f;
    float color_opa = 0.0f;
    float glow_opa = 0.0f;

    if (t_s < 7.0f) {
        float p = smoothstepf(t_s / 7.0f);
        float u = 1.0f - p;
        float wave = NEST_UI_BOOT_WAVE_AMP * sinf(p * NEST_UI_BOOT_WAVE_WARP + 1.1f);
        wave *= powf(1.0f - p, 0.7f);

        x = u * u * NEST_UI_BOOT_START_X + 2.0f * u * p * NEST_UI_BOOT_CTRL_X + p * p * NEST_UI_BOOT_END_X;
        y = u * u * NEST_UI_BOOT_START_Y + 2.0f * u * p * NEST_UI_BOOT_CTRL_Y + p * p * NEST_UI_BOOT_END_Y + wave;

        float dx = 2.0f * u * (NEST_UI_BOOT_CTRL_X - NEST_UI_BOOT_START_X) +
                   2.0f * p * (NEST_UI_BOOT_END_X - NEST_UI_BOOT_CTRL_X);
        float dy = 2.0f * u * (NEST_UI_BOOT_CTRL_Y - NEST_UI_BOOT_START_Y) +
                   2.0f * p * (NEST_UI_BOOT_END_Y - NEST_UI_BOOT_CTRL_Y);
        angle = atan2f(dx, -dy) * 180.0f / NEST_UI_PI + 16.0f * sinf(p * 11.0f);

        float flap_period = 0.18f + 0.42f * p;
        if (p > 0.7f) {
            flap_period = 0.18f + (p - 0.7f) / 0.3f * 1.72f;
        }
        flap_period = clamp_f(flap_period, 0.18f, 1.9f);
        float flap = fast_lift_slow_fall(t_s / flap_period);
        white_zoom += 14.0f * flap;
        angle += 4.0f * sinf(t_s * 2.0f * NEST_UI_PI / flap_period);
    } else if (t_s < 12.0f) {
        float p = smoothstepf((t_s - 7.0f) / 5.0f);
        x = NEST_UI_BOOT_END_X;
        y = NEST_UI_BOOT_END_Y + 3.5f * sinf((t_s - 7.0f) * 2.1f + 0.5f);
        angle = 0.0f;
        white_zoom += 5.0f * sinf((t_s - 7.0f) * 2.0f * NEST_UI_PI / 2.1f);
        color_zoom += 10.0f * sinf((t_s - 7.0f) * 2.0f * NEST_UI_PI / 2.1f);
        white_opa = 255.0f * (1.0f - p);
        color_opa = 255.0f * p;
        glow_opa = 0.0f;
    } else if (t_s < 14.5f) {
        float breath = 1.0f + 0.05f * sinf((t_s - 12.0f) * 2.0f * NEST_UI_PI / 2.1f);
        x = NEST_UI_BOOT_END_X;
        y = NEST_UI_BOOT_END_Y;
        angle = 0.0f;
        white_zoom = NEST_UI_BOOT_BUTTERFLY_ZOOM * breath;
        color_zoom = NEST_UI_BOOT_COLOR_ZOOM * breath;
        color_opa = 255.0f;
        glow_opa = 0.0f;
    } else if (t_s < 17.0f) {
        float p = smoothstepf((t_s - 14.5f) / 2.5f);
        float u = 1.0f - p;
        x = u * u * NEST_UI_BOOT_END_X + 2.0f * u * p * NEST_UI_BOOT_EXIT_CTRL_X + p * p * NEST_UI_BOOT_EXIT_END_X;
        y = u * u * NEST_UI_BOOT_END_Y + 2.0f * u * p * NEST_UI_BOOT_EXIT_CTRL_Y + p * p * NEST_UI_BOOT_EXIT_END_Y;
        float dx = 2.0f * u * (NEST_UI_BOOT_EXIT_CTRL_X - NEST_UI_BOOT_END_X) +
                   2.0f * p * (NEST_UI_BOOT_EXIT_END_X - NEST_UI_BOOT_EXIT_CTRL_X);
        float dy = 2.0f * u * (NEST_UI_BOOT_EXIT_CTRL_Y - NEST_UI_BOOT_END_Y) +
                   2.0f * p * (NEST_UI_BOOT_EXIT_END_Y - NEST_UI_BOOT_EXIT_CTRL_Y);
        angle = atan2f(dx, -dy) * 180.0f / NEST_UI_PI + 16.0f * sinf(p * 10.0f) * (1.0f - p);
        float flap_period = 0.20f + 0.12f * p;
        float flap = fast_lift_slow_fall((t_s - 14.5f) / flap_period);
        white_zoom = NEST_UI_BOOT_BUTTERFLY_ZOOM - 18.0f * p + 12.0f * flap;
        color_zoom = NEST_UI_BOOT_COLOR_ZOOM - 18.0f * p + 12.0f * flap;
        color_opa = 255.0f;
        glow_opa = 0.0f;
    } else if (t_s < 18.0f) {
        float fade = clamp_f((t_s - 17.0f) / 1.0f, 0.0f, 1.0f);
        color_opa = 255.0f * (1.0f - fade);
        glow_opa = 0.0f;
        angle = 45.0f;
        white_zoom = NEST_UI_BOOT_BUTTERFLY_ZOOM - 18.0f;
        color_zoom = NEST_UI_BOOT_COLOR_ZOOM - 18.0f;
        x = NEST_UI_BOOT_EXIT_END_X;
        y = NEST_UI_BOOT_EXIT_END_Y;
    }

    int32_t position_x = (int32_t)lroundf(x);
    int32_t position_y = (int32_t)lroundf(y);
    int32_t angle_tenths = (int32_t)lroundf(angle * 10.0f);
    if (white_opa > 0.0f) {
        set_image_position(s_ui.butterfly_white, position_x, position_y);
        set_obj_transform(s_ui.butterfly_white, angle_tenths, (int32_t)lroundf(white_zoom));
    }
    if (color_opa > 0.0f) {
        set_image_position(s_ui.butterfly_color, position_x, position_y);
        set_obj_transform(s_ui.butterfly_color, angle_tenths, (int32_t)lroundf(color_zoom));
    }
    set_obj_alpha(s_ui.butterfly_white, (lv_opa_t)clamp_i32((int32_t)lroundf(white_opa), 0, LV_OPA_COVER));
    set_obj_alpha(s_ui.butterfly_color, (lv_opa_t)clamp_i32((int32_t)lroundf(color_opa), 0, LV_OPA_COVER));
    set_obj_alpha(s_ui.boot_glow, (lv_opa_t)clamp_i32((int32_t)lroundf(glow_opa), 0, LV_OPA_COVER));
}

static void boot_frame(void)
{
    if (!s_ui.boot_ready || s_ui.boot_finished) {
        return;
    }

    float t_s = (float)(esp_timer_get_time() - s_ui.boot_t0_us) / 1000000.0f;
    if (t_s < 0.0f) {
        t_s = 0.0f;
    }

    s_ui.boot_phase = boot_phase_from_time(t_s);

    boot_update_butterfly(t_s);
    boot_update_dark_rings(t_s);
    boot_update_phase(t_s);

    if (s_ui.boot_skip_requested || t_s >= (float)NEST_UI_BOOT_DURATION_MS / 1000.0f) {
        boot_finish();
    }
}

static void boot_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (!s_lvgl_ready) {
        return;
    }
    boot_frame();
}

static void guard_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (!s_lvgl_ready) {
        return;
    }
    if (!s_ui.boot_ready || s_ui.boot_finished) {
        return;
    }
    boot_frame();
}

static void skip_boot_event_cb(lv_event_t *event)
{
    (void)event;
    s_ui.boot_skip_requested = true;
}

static void boot_layer_setup(void)
{
    s_ui.screen = make_fullscreen_panel(lv_screen_active());
    setup_pages();

    s_ui.boot_layer = make_fullscreen_panel(s_ui.screen);
    lv_obj_add_event_cb(s_ui.boot_layer, skip_boot_event_cb, LV_EVENT_CLICKED, NULL);

    s_ui.boot_dial = lv_obj_create(s_ui.boot_layer);
    lv_obj_remove_style_all(s_ui.boot_dial);
    lv_obj_set_size(s_ui.boot_dial, 360, 360);
    lv_obj_set_style_bg_opa(s_ui.boot_dial, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(s_ui.boot_dial, LV_OBJ_FLAG_SCROLLABLE);

    s_ui.boot_glow = make_ring(s_ui.boot_layer, 218, 3, 0x33C7FF, LV_OPA_TRANSP);
    lv_obj_center(s_ui.boot_glow);
    lv_obj_set_style_shadow_width(s_ui.boot_glow, 24, 0);
    lv_obj_set_style_shadow_spread(s_ui.boot_glow, 4, 0);
    lv_obj_set_style_shadow_opa(s_ui.boot_glow, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_color(s_ui.boot_glow, lv_color_hex(0x4FCBFF), 0);

    for (uint32_t i = 0; i < NEST_UI_COUNT_OF(s_ui.dark_ring); ++i) {
        int32_t size = 162 + (int32_t)i * 4;
        int32_t width = (i % 2) ? 1 : 2;
        lv_opa_t opa = (i < 6) ? LV_OPA_TRANSP : 0;
        s_ui.dark_ring[i] = make_ring(s_ui.boot_layer, size, width, 0x1F2430, opa);
        lv_obj_center(s_ui.dark_ring[i]);
    }

    s_ui.landing_shadow = make_ring(s_ui.boot_layer, 124, 14, 0x000000, LV_OPA_40);
    lv_obj_center(s_ui.landing_shadow);

    s_ui.butterfly_white = make_image(s_ui.boot_layer, &butterfly_white);
    s_ui.butterfly_color = make_image(s_ui.boot_layer, &butterfly_color);
    lv_obj_center(s_ui.butterfly_white);
    lv_obj_center(s_ui.butterfly_color);
    lv_obj_set_style_opa(s_ui.butterfly_white, LV_OPA_COVER, 0);
    lv_obj_set_style_opa(s_ui.butterfly_color, LV_OPA_TRANSP, 0);
    lv_obj_set_style_transform_pivot_x(s_ui.butterfly_white, 100, 0);
    lv_obj_set_style_transform_pivot_y(s_ui.butterfly_white, 100, 0);
    lv_obj_set_style_transform_pivot_x(s_ui.butterfly_color, 100, 0);
    lv_obj_set_style_transform_pivot_y(s_ui.butterfly_color, 100, 0);

    s_ui.boot_ready = true;
    s_ui.boot_t0_us = esp_timer_get_time();
    hide_boot_overlay();
    set_obj_alpha(s_ui.boot_layer, LV_OPA_COVER);
    set_obj_alpha(s_ui.boot_dial, LV_OPA_COVER);
    boot_frame();
}

void nest_ui_init(void)
{
    if (s_lvgl_ready) {
        return;
    }

    if (!nest_lcd_ready()) {
        ESP_LOGW(TAG, "LCD not ready; UI init deferred");
        return;
    }

    if (!nest_lcd_lock(1000)) {
        ESP_LOGW(TAG, "LVGL lock unavailable during UI init");
        return;
    }

    if (s_ui.screen == NULL) {
        boot_layer_setup();
    }

    s_lvgl_ready = true;
    if (s_ui.boot_timer == NULL) {
        s_ui.boot_timer = lv_timer_create(boot_timer_cb, 25, NULL);
    }
    if (s_ui.page_timer == NULL) {
        s_ui.page_timer = lv_timer_create(page_timer_cb, 500, NULL);
    }
    if (s_ui.hub_tilt_timer == NULL) {
        /* 33 ms = 30 Hz, which is what the comment on the callback has always
         * claimed it ran at - it was created at 50 Hz ms and the two disagreed.
         * 30 Hz also matches the IMU's 40 Hz sampling: the ball never redraws
         * twice off the same sample, and it never waits a whole 50 ms for a
         * new one. */
        s_ui.hub_tilt_timer = lv_timer_create(hub_tilt_timer_cb, 50, NULL);
    }
    if (s_guard_timer == NULL) {
        s_guard_timer = lv_timer_create(guard_timer_cb, 500, NULL);
    }
    /* Created paused: the icon is static grey until a state that animates it
     * arrives, and a 100 ms tick that runs for nothing is exactly the kind of
     * background cost this screen cannot afford. */
    if (s_ui.wifi_anim_timer == NULL) {
        s_ui.wifi_anim_timer = lv_timer_create(wifi_anim_timer_cb, NEST_UI_WIFI_ANIM_TICK_MS, NULL);
        lv_timer_pause(s_ui.wifi_anim_timer);
    }
    lv_timer_resume(s_ui.boot_timer);
    lv_timer_resume(s_guard_timer);
    lv_timer_resume(s_ui.page_timer);
    lv_refr_now(nest_lcd_display());
    nest_lcd_unlock();
    vTaskDelay(pdMS_TO_TICKS(60));
    nest_lcd_set_backlight(70);
}

void nest_ui_show_boot(void)
{
    if (!s_lvgl_ready) {
        ESP_LOGW(TAG, "show_boot requested before UI ready");
        return;
    }

    if (!nest_lcd_lock(1000)) {
        return;
    }

    if (!s_ui.boot_ready) {
        boot_layer_setup();
    }

    s_ui.boot_finished = false;
    s_ui.boot_skip_requested = false;
    s_ui.boot_t0_us = esp_timer_get_time();
    lv_timer_resume(s_ui.boot_timer);
    lv_timer_resume(s_guard_timer);
    set_obj_alpha(s_ui.boot_layer, LV_OPA_COVER);
    set_obj_alpha(s_ui.boot_dial, LV_OPA_COVER);
    set_obj_alpha(s_ui.boot_glow, LV_OPA_TRANSP);
    lv_obj_move_foreground(s_ui.boot_layer);
    boot_frame();
    nest_lcd_unlock();
}

/* The device snapshot that used to live here is gone along with the dial's
 * temperature / humidity pair: with those removed, everything this painted
 * (env readings, MAC suffix, connection state) either landed on a hidden label
 * or on an element that no longer exists. Brightness below is the one device
 * value the UI still pulls, and page_timer_cb() reaches it directly - the
 * public nest_ui_show_device_snapshot() hook went away with the snapshot. */

void nest_ui_update_wifi_state(nest_ui_wifi_state_t state)
{
    if (!nest_lcd_lock(1000)) {
        return;
    }
    /* app_main already de-duplicates on the driver state, but the animation is
     * phased from this timestamp, so a repeat call must not restart it - the
     * breathe would freeze at full alpha if the caller polled every tick. */
    bool changed = (s_ui.wifi_state != state);
    s_ui.wifi_state = state;
    if (changed) {
        s_ui.wifi_state_since_ms = esp_timer_get_time() / 1000;
    }
    update_wifi_icon();

    /* The 30 s bang timeout is still animation-driven, so FAILED keeps ticking.
     * PROVISIONING does not: it is amber and steady (H5-a), and resuming the
     * timer for it would only give the old breathe a place to come back. */
    bool animated = (state == NEST_UI_WIFI_FAILED);
    if (s_ui.wifi_anim_timer) {
        if (animated) {
            lv_timer_resume(s_ui.wifi_anim_timer);
        } else {
            lv_timer_pause(s_ui.wifi_anim_timer);
        }
    }
    nest_lcd_unlock();
}

/* Formerly nest_ui_on_device_updated(), pushed from the NimBLE callbacks. Now
 * pulled from the store by page_timer_cb(), so it runs on the LVGL task that
 * already owns the lock instead of stalling the BLE host task for up to 1 s.
 * Brightness lives in two places - the file-level value the ring writes and the
 * marker angle LVGL draws - so the 3 s echo guard stays: a status packet can
 * still echo the pre-drag value right after a local edit. */
static void sync_brightness_from_device_locked(void)
{
    const nest_device_t *device = nest_device_store_current();
    if (!device || !device->has_status) {
        return;
    }

    /* Skip status echoes that race the user's finger on the brightness ring. */
    int64_t now_ms = esp_timer_get_time() / 1000;
    if (now_ms - s_brightness_local_ms < NEST_UI_BRIGHT_ECHO_GUARD_MS) {
        return;
    }

    uint8_t remote = device->status.brightness;
    if (remote == s_light_brightness) {
        return;
    }

    s_light_brightness = remote;
    /* Inverse of brightness_from_angle(): park the marker on the right half. */
    s_ui.bright_angle = 180.0f * (1.0f - (float)remote / 255.0f);
    update_color_page();

    ESP_LOGI(TAG, "brightness synced from butterfly: %u", remote);
}

void nest_ui_show_toast(const char *text)
{
    if (!nest_lcd_lock(1000)) {
        return;
    }
    lv_label_set_text(s_ui.toast, text);
    lv_obj_clear_flag(s_ui.toast, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_ui.toast);
    lv_obj_align(s_ui.toast, LV_ALIGN_TOP_MID, 0, 54);
    lv_timer_reset(s_ui.toast_timer);
    lv_timer_resume(s_ui.toast_timer);
    nest_lcd_unlock();
}

nest_page_t nest_ui_get_page(void)
{
    return s_ui.page;
}

void nest_ui_set_page(nest_page_t page)
{
    if (page >= NEST_UI_COUNT_OF(s_ui.pages)) {
        return;
    }
    /* Worlds own a timer, so leaving one has to stop it - and entering one has
     * to start it. Both calls sit outside the LVGL lock: they touch BLE through
     * nest_effect, and a transport round trip must never happen under the
     * display lock. */
    if (s_ui.page != page && s_ui.page == NEST_PAGE_NATURE) {
        nest_world_nature_exit();
    }
    if (s_ui.page != page && s_ui.page == NEST_PAGE_RHYTHM) {
        nest_world_rhythm_exit();
    }

    if (!nest_lcd_lock(1000)) {
        return;
    }
    s_ui.page = page;
    set_page_visible_locked(page);
    nest_lcd_unlock();

    /* Leaving MUSIC stops the track (裁定 2026-10-31, T53).
     *
     * Manual §7.11 used to let SD playback survive a move to TIME / COSMOS /
     * NATURE - "a song becomes a habitat" read as the song outliving the page
     * it started on. In use that rule only produced music with no visible
     * state and no way to stop it: §7.11 also collapses the MUSIC sound field
     * and hands butterfly response to the world you moved to, so the only
     * trace left was the sound itself, and reaching it again meant swiping
     * back. Superseded - see T53.
     *
     * It sits here and not in app_main's page-change block so the stop is
     * queued before the world enter hooks below run.
     *
     * That ordering is necessary but NOT sufficient, and the distinction bit
     * us: the stop goes to the decode task's command queue while a microphone
     * request goes to the arbiter's request queue, and two different consumers
     * means enqueue order guarantees nothing about execution order. Measured
     * on hardware, the arbiter won every time - it granted MIC mid-ramp, the
     * player lost the path and stopped with "source_write failed" instead of
     * stopping on purpose. What actually makes the handover safe is the wait
     * on the other side: RHYTHM does not request the microphone on entry, it
     * opens a handover window and lets its 80 ms poll ask once the player has
     * really returned to IDLE (nest_world_rhythm.c). Wait on state, not on
     * elapsed time.
     *
     * app_main is still the wrong place: it only notices the page moved on its
     * next 5 ms pass, by which point RHYTHM has already had a turn.
     *
     * Screensavers overlay rather than change page, so they never reach this
     * call and §10.7 S6 still holds: a MUSIC screensaver keeps playing. */
    if (page != NEST_PAGE_MUSIC) {
        nest_player_stop();
    }

    if (page == NEST_PAGE_NATURE) {
        nest_world_nature_enter();
    }
    if (page == NEST_PAGE_RHYTHM) {
        nest_world_rhythm_enter();
    }
}

/* ---- T2/T6: the per-frame half of a world switch ---------------------------
 *
 * nest_transition owns the numbers and never touches LVGL; this side owns the
 * objects and is the only place those numbers become styles. The expensive part
 * is the full-screen transform_zoom - one per participating page per frame - so
 * it is deliberately confined to one function: if the frame budget ever says
 * no, deleting the two zoom lines leaves a working cross-fade. */

/* A transition frame is worth skipping, never worth waiting for: the next tick
 * is 5 ms away and will draw a newer position anyway. The rest of the UI waits
 * 1000 ms because a dropped clock tick there would leave the dial wrong. */
#define NEST_UI_TRANSITION_LOCK_MS 20

/* Set when a reset (post-transition) frame fails to take the LVGL lock and is
 * therefore dropped. The caller keeps re-calling nest_ui_apply_transition() until
 * this clears, so a page can never be left parked at its slide offset. */
static bool s_reset_pending;

static void transition_style_locked(nest_page_t page, bool running)
{
    lv_obj_t *obj = s_ui.pages[page];
    if (!obj) {
        return;
    }
    if (running) {
        /* T6: slide, do not scale. LVGL invalidates the intersection of the
         * object with the panel, so a page standing half outside it only costs
         * half a screen of pixels - and the strip it does paint is an integer
         * translation, not a resample. The two participants are placed edge to
         * edge, so between them they always cover the panel exactly. */
        lv_obj_set_pos(obj, (lv_coord_t)nest_transition_offset_x(page), 0);
        set_obj_alpha(obj, (lv_opa_t)nest_transition_opacity(page));
        return;
    }
    /* Reset both, or the page that came to rest off-panel stays parked there
     * the next time it is shown. */
    lv_obj_set_pos(obj, 0, 0);
    set_obj_alpha(obj, LV_OPA_COVER);
}

void nest_ui_apply_transition(void)
{
    const bool running = nest_transition_active();

    /* An animation frame is skippable (NEST_UI_TRANSITION_LOCK_MS): the next tick
     * redraws a newer position anyway. The trailing reset frame is NOT - if it
     * loses the LVGL lock race the to_page stays parked at its slide offset with
     * the from_page still visible, i.e. the exact "stuck mid-switch" state seen on
     * the NATURE -> MUSIC slide. The caller's `was_running || running` gate never
     * retries that dropped frame, so it must wait the lock out here (1000 ms, the
     * same budget as any other UI update). s_reset_pending keeps the caller
     * calling until it lands even if this attempt is squeezed out too. */
    const uint32_t lock_ms = running ? NEST_UI_TRANSITION_LOCK_MS : 1000;
    if (!nest_lcd_lock(lock_ms)) {
        if (!running) {
            s_reset_pending = true;
        }
        return;
    }

    const transition_context_t *ctx = nest_transition_context();

    transition_style_locked(ctx->from_page, running);
    transition_style_locked(ctx->to_page, running);

    if (!running) {
        /* The clock has stopped, so collapse back to one visible page. This is
         * the only place the outgoing page is hidden again - which is exactly
         * what lets set_page_visible_locked() show two while it runs. */
        set_page_visible_locked(s_ui.page);
        s_reset_pending = false;
    }

    nest_lcd_unlock();
}

bool nest_ui_transition_reset_pending(void)
{
    return s_reset_pending;
}

static nest_ui_control_t control_at_locked(uint16_t x, uint16_t y, uint8_t *index)
{
    if (index) {
        *index = 0;
    }
    int32_t dx = (int32_t)x - 180;
    int32_t dy = (int32_t)y - 180;
    int32_t distance_sq = dx * dx + dy * dy;

    /* COLOR is an overlay now: while it is open the palette owns the hit test
     * regardless of which world is underneath. */
    if (s_ui.color_overlay_visible) {
        if (distance_sq <= NEST_UI_PALETTE_HUE_R_INNER * NEST_UI_PALETTE_HUE_R_INNER) {
            return NEST_UI_CONTROL_COLOR_SYNC;
        }
        if (distance_sq <= NEST_UI_PALETTE_HUE_R_OUTER * NEST_UI_PALETTE_HUE_R_OUTER) {
            return NEST_UI_CONTROL_HUE;
        }
        if (distance_sq >= NEST_UI_PALETTE_BRIGHT_R_INNER * NEST_UI_PALETTE_BRIGHT_R_INNER &&
            distance_sq <= NEST_UI_PALETTE_BRIGHT_R_OUTER * NEST_UI_PALETTE_BRIGHT_R_OUTER) {
            return NEST_UI_CONTROL_BRIGHTNESS;
        }
        /* The white gap ring (132-140) is a dead zone. */
    } else if (s_ui.page == NEST_PAGE_TIME) {
        int32_t wx = (int32_t)x - NEST_UI_WIFI_ICON_CX;
        int32_t wy = (int32_t)y - NEST_UI_WIFI_ICON_CY;
        if (wx * wx + wy * wy <= NEST_UI_WIFI_ICON_HIT_R * NEST_UI_WIFI_ICON_HIT_R) {
            return NEST_UI_CONTROL_WIFI_CONFIG;
        }
    } else if (s_ui.page == NEST_PAGE_COSMOS) {
        int8_t nearest = -1;
        int32_t nearest_dist_sq = INT32_MAX;
        for (uint8_t i = 0; i < NEST_UI_COUNT_OF(s_planet_sources); ++i) {
            float angle = (float)i / (float)NEST_UI_COUNT_OF(s_planet_sources) * 2.0f * NEST_UI_PI - NEST_UI_PI / 2.0f;
            int32_t cx = (int32_t)lroundf(180.0f + cosf(angle) * s_planet_radii[i]);
            int32_t cy = (int32_t)lroundf(180.0f + sinf(angle) * s_planet_radii[i]);
            int32_t ddx = (int32_t)x - cx;
            int32_t ddy = (int32_t)y - cy;
            int32_t d2 = ddx * ddx + ddy * ddy;
            if (d2 < nearest_dist_sq) {
                nearest_dist_sq = d2;
                nearest = (int8_t)i;
            }
        }

        uint8_t chosen = UINT8_MAX;
        int32_t hit_radius = 26;
        if (nearest >= 0) {
            const lv_image_dsc_t *src = s_planet_sources[nearest];
            int32_t half_displayed = (int32_t)((float)LV_MAX(src->header.w, src->header.h) / 2.0f *
                                               (float)s_planet_base_zooms[nearest] / 256.0f);
            hit_radius = LV_MAX(hit_radius, half_displayed + 14);
        }
        if (nearest >= 0 && nearest_dist_sq <= hit_radius * hit_radius) {
            chosen = (uint8_t)nearest;
            ESP_LOGI(TAG, "effect hit x=%u y=%u nearest_dist=%d index=%u", x, y,
                     (int)sqrtf((float)nearest_dist_sq), chosen);
        } else {
            /* Icon miss: accept taps aimed along the planet's ray (angle within +-12 deg,
             * radius within orbit + 100 px, capped at the screen edge). */
            float tap_angle = atan2f((float)dy, (float)dx);
            float tap_dist = sqrtf((float)distance_sq);
            const float sector_half_angle = 12.0f * NEST_UI_PI / 180.0f;
            if (tap_dist >= 30.0f && tap_dist <= 185.0f) {
                for (uint8_t i = 0; i < NEST_UI_COUNT_OF(s_planet_sources); ++i) {
                    float planet_angle = (float)i / (float)NEST_UI_COUNT_OF(s_planet_sources) * 2.0f * NEST_UI_PI -
                                         NEST_UI_PI / 2.0f;
                    float delta = tap_angle - planet_angle;
                    if (delta > NEST_UI_PI) {
                        delta -= 2.0f * NEST_UI_PI;
                    } else if (delta < -NEST_UI_PI) {
                        delta += 2.0f * NEST_UI_PI;
                    }
                    if (fabsf(delta) <= sector_half_angle && tap_dist <= (float)s_planet_radii[i] + 100.0f) {
                        chosen = i;
                        break;
                    }
                }
            }
            if (chosen != UINT8_MAX) {
                ESP_LOGI(TAG, "effect hit x=%u y=%u sector index=%u", x, y, chosen);
            }
        }
        if (chosen != UINT8_MAX) {
            if (index) {
                *index = chosen;
            }
            s_ui.effect_index = chosen;
            update_effect_page();
            return NEST_UI_CONTROL_EFFECT;
        }
        ESP_LOGW(TAG, "effect miss x=%u y=%u dist_sq=%d", x, y, (int)distance_sq);
    } else if (s_ui.page == NEST_PAGE_MUSIC) {
        switch (nest_music_control_at(x, y)) {
        case NEST_MUSIC_CONTROL_PREV:
            return NEST_UI_CONTROL_MUSIC_PREV;
        case NEST_MUSIC_CONTROL_PLAY_TOGGLE:
            return NEST_UI_CONTROL_MUSIC_PLAY;
        case NEST_MUSIC_CONTROL_NEXT:
            return NEST_UI_CONTROL_MUSIC_NEXT;
        default:
            break;
        }
    }

    return NEST_UI_CONTROL_NONE;
}

nest_ui_control_t nest_ui_control_at(uint16_t x, uint16_t y, uint8_t *index)
{
    if (!nest_lcd_lock(1000)) {
        return NEST_UI_CONTROL_NONE;
    }
    nest_ui_control_t control = control_at_locked(x, y, index);
    nest_lcd_unlock();
    return control;
}

uint8_t nest_ui_brightness_from_point(uint16_t x, uint16_t y)
{
    float angle = angle_from_point(x, y);
    uint8_t brightness = brightness_from_angle(angle);
    if (!nest_lcd_lock(1000)) {
        return s_light_brightness;
    }
    s_brightness_local_ms = esp_timer_get_time() / 1000;
    s_light_brightness = brightness;
    s_ui.bright_angle = angle;
    update_color_page();
    nest_lcd_unlock();
    return s_light_brightness;
}

uint16_t nest_ui_hue_from_point(uint16_t x, uint16_t y)
{
    uint16_t hue = ((uint16_t)lroundf(angle_from_point(x, y))) % 360;
    if (!nest_lcd_lock(1000)) {
        return s_ui.hue;
    }
    s_ui.hue = hue;
    update_color_page();
    nest_lcd_unlock();
    return s_ui.hue;
}

uint16_t nest_ui_get_hue(void)
{
    return s_ui.hue;
}

void nest_ui_set_hue(uint16_t hue)
{
    if (!nest_lcd_lock(1000)) {
        return;
    }
    s_ui.hue = hue % 360;
    update_color_page();
    nest_lcd_unlock();
}

void nest_ui_get_current_color(nest_ui_light_color_t *out)
{
    if (!out) {
        return;
    }
    if (!nest_lcd_lock(1000)) {
        out->r = out->g = out->b = 0;
        return;
    }
    hsv_to_rgb(s_ui.hue, NEST_UI_PALETTE_SAT, 1.0f, &out->r, &out->g, &out->b);
    nest_lcd_unlock();
}

uint8_t nest_ui_get_light_brightness(void)
{
    return s_light_brightness;
}

void nest_ui_set_light_brightness(uint8_t brightness)
{
    if (!nest_lcd_lock(1000)) {
        return;
    }
    s_brightness_local_ms = esp_timer_get_time() / 1000;
    s_light_brightness = brightness;
    /* Inverse of brightness_from_angle(): park the marker on the right half. */
    s_ui.bright_angle = 180.0f * (1.0f - (float)brightness / 255.0f);
    update_color_page();
    nest_lcd_unlock();
}

const nest_ui_light_effect_t *nest_ui_select_light_effect(uint8_t index)
{
    if (index >= NEST_UI_COUNT_OF(s_effects)) {
        return NULL;
    }
    if (!nest_lcd_lock(1000)) {
        return NULL;
    }
    s_ui.effect_index = index;
    update_effect_page();
    nest_lcd_unlock();
    return &s_effects[index];
}

const nest_ui_light_effect_t *nest_ui_select_next_light_effect(int8_t direction)
{
    int8_t index = (int8_t)s_ui.effect_index + (direction > 0 ? 1 : -1);
    if (index < 0) {
        index = NEST_UI_COUNT_OF(s_effects) - 1;
    } else if (index >= NEST_UI_COUNT_OF(s_effects)) {
        index = 0;
    }
    if (!nest_lcd_lock(1000)) {
        return NULL;
    }
    s_ui.effect_index = (uint8_t)index;
    update_effect_page();
    nest_lcd_unlock();
    return &s_effects[index];
}

void nest_ui_handle_music_control(nest_ui_control_t control)
{
    nest_music_control_t music_control = NEST_MUSIC_CONTROL_NONE;
    switch (control) {
    case NEST_UI_CONTROL_MUSIC_PREV:
        music_control = NEST_MUSIC_CONTROL_PREV;
        break;
    case NEST_UI_CONTROL_MUSIC_PLAY:
        music_control = NEST_MUSIC_CONTROL_PLAY_TOGGLE;
        break;
    case NEST_UI_CONTROL_MUSIC_NEXT:
        music_control = NEST_MUSIC_CONTROL_NEXT;
        break;
    default:
        return;
    }
    nest_music_handle_control(music_control);
}

bool nest_ui_handle_music_touch(uint16_t x, uint16_t y, bool pressed)
{
    return nest_music_handle_touch(x, y, pressed);
}
