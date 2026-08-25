#include "nest_ui.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "nest_lcd.h"

static const char *TAG = "nest_ui";

#define NEST_UI_TEMP_WARN_X100 3000
#define NEST_UI_HUMIDITY_WARN_X100 6000
#define NEST_UI_PAGE_COUNT 3
#define NEST_UI_LIGHT_EFFECT_COUNT 9
#define NEST_UI_LIGHT_COLOR_COUNT 6
#define NEST_UI_SCREEN_CENTER_X 180
#define NEST_UI_SCREEN_CENTER_Y 180
#define NEST_UI_BRIGHTNESS_CENTER_X 180
#define NEST_UI_BRIGHTNESS_CENTER_Y 172
#define NEST_UI_BRIGHTNESS_RING_MARKER_RADIUS 96
#define NEST_UI_BRIGHTNESS_RING_HIT_INNER 62
#define NEST_UI_BRIGHTNESS_RING_HIT_OUTER 124
#define NEST_UI_LIGHT_COLOR_Y 292
#define NEST_UI_LIGHT_DOT_SPACING 42
#define NEST_UI_BOOT_DURATION_MS 1200
#define NEST_UI_BOOT_BUTTERFLY_W 88
#define NEST_UI_BOOT_BUTTERFLY_H 62
#define NEST_UI_BOOT_WING_COUNT 4
#define NEST_UI_BOOT_TRAIL_COUNT 3
#define NEST_UI_DIAL_TICK_COUNT 24
#define NEST_UI_PI 3.14159265358979323846f

typedef struct {
    nest_ui_light_effect_t value;
    const char *name;
    uint32_t color_hex;
    int16_t x;
    int16_t y;
    uint8_t size;
    uint8_t hit_radius;
} light_effect_option_t;

typedef struct {
    nest_ui_light_color_t value;
    uint32_t color_hex;
} light_color_option_t;

typedef struct {
    lv_obj_t *screen;
    lv_obj_t *env_page;
    lv_obj_t *effect_page;
    lv_obj_t *color_page;
    lv_obj_t *boot_layer;
    lv_obj_t *boot_butterfly;
    lv_obj_t *boot_body;
    lv_obj_t *boot_wings[NEST_UI_BOOT_WING_COUNT];
    lv_obj_t *boot_trail[NEST_UI_BOOT_TRAIL_COUNT];
    lv_obj_t *device_name;
    lv_obj_t *device_suffix;
    lv_obj_t *state;
    lv_obj_t *dial_face;
    lv_obj_t *dial_ticks[NEST_UI_DIAL_TICK_COUNT];
    lv_obj_t *temp_hand;
    lv_obj_t *humidity_hand;
    lv_obj_t *center_dot;
    lv_point_precise_t dial_tick_points[NEST_UI_DIAL_TICK_COUNT][2];
    lv_point_precise_t temp_hand_points[2];
    lv_point_precise_t humidity_hand_points[2];
    lv_obj_t *temp_arc;
    lv_obj_t *humidity_arc;
    lv_obj_t *temp_value;
    lv_obj_t *humidity_value;
    lv_obj_t *temp_dot;
    lv_obj_t *humidity_dot;
    lv_obj_t *slot_dots[CONFIG_PAPILLON_NEST_MAX_DEVICES];
    lv_obj_t *page_dots[NEST_UI_PAGE_COUNT];
    lv_obj_t *effect_halo;
    lv_obj_t *effect_core;
    lv_obj_t *effect_name;
    lv_obj_t *effect_dots[NEST_UI_LIGHT_EFFECT_COUNT];
    lv_obj_t *brightness_arc;
    lv_obj_t *brightness_marker;
    lv_obj_t *brightness_value;
    lv_obj_t *selected_color_dot;
    lv_obj_t *color_dots[NEST_UI_LIGHT_COLOR_COUNT];
} nest_ui_view_t;

static nest_ui_view_t s_view;
static bool s_lvgl_ready;
static nest_ui_page_t s_page = NEST_UI_PAGE_ENV;
static uint8_t s_selected_effect;
static uint8_t s_selected_color;
static uint8_t s_light_brightness = 255;

static const light_effect_option_t s_effects[NEST_UI_LIGHT_EFFECT_COUNT] = {
    { { NEST_PAPILLON_CMD_PLANET_MERCURY, 6 }, "MERC", 0xA4AEBC, 72, 112, 14, 28 },
    { { NEST_PAPILLON_CMD_PLANET_VENUS, 7 }, "VENUS", 0xFFDD9A, 126, 84, 24, 32 },
    { { NEST_PAPILLON_CMD_PLANET_EARTH, 8 }, "EARTH", 0x529CFF, 218, 96, 26, 34 },
    { { NEST_PAPILLON_CMD_PLANET_MARS, 9 }, "MARS", 0xFF6F4E, 288, 132, 18, 30 },
    { { NEST_PAPILLON_CMD_PLANET_JUPITER, 10 }, "JUP", 0xFFB86F, 194, 166, 46, 40 },
    { { NEST_PAPILLON_CMD_PLANET_SATURN, 11 }, "SAT", 0xEECE8E, 94, 194, 40, 38 },
    { { NEST_PAPILLON_CMD_PLANET_URANUS, 12 }, "URAN", 0x68E1DA, 270, 216, 28, 34 },
    { { NEST_PAPILLON_CMD_PLANET_NEPTUNE, 13 }, "NEPT", 0x4C76FF, 166, 252, 27, 34 },
    { { NEST_PAPILLON_CMD_PLANET_PLUTO, 14 }, "PLUTO", 0xBE96FF, 280, 278, 16, 28 },
};

static const light_color_option_t s_colors[NEST_UI_LIGHT_COLOR_COUNT] = {
    { { 255, 107, 122 }, 0xFF6B7A },
    { { 255, 179, 128 }, 0xFFB380 },
    { { 56, 198, 167 }, 0x38C6A7 },
    { { 76, 154, 255 }, 0x4C9AFF },
    { { 168, 120, 255 }, 0xA878FF },
    { { 255, 255, 255 }, 0xFFFFFF },
};

static const char *state_name(nest_device_state_t state)
{
    switch (state) {
    case NEST_DEVICE_STATE_DISCOVERED:
        return "discovered";
    case NEST_DEVICE_STATE_CONNECTING:
        return "connecting";
    case NEST_DEVICE_STATE_CONNECTED:
        return "connected";
    case NEST_DEVICE_STATE_READY:
        return "ready";
    case NEST_DEVICE_STATE_DISCONNECTED:
        return "disconnected";
    case NEST_DEVICE_STATE_EMPTY:
    default:
        return "empty";
    }
}

static lv_color_t temp_color(int16_t temp_x100)
{
    if (temp_x100 >= 3300) {
        return lv_color_hex(0xE42B3A);
    }
    if (temp_x100 >= 3000) {
        return lv_color_hex(0xFF6B6B);
    }
    if (temp_x100 >= 2700) {
        return lv_color_hex(0xFF9AAE);
    }
    return lv_color_hex(0xD9DEE8);
}

static lv_color_t humidity_color(uint16_t humidity_x100)
{
    if (humidity_x100 >= 7500) {
        return lv_color_hex(0x155EEF);
    }
    if (humidity_x100 >= 6500) {
        return lv_color_hex(0x247CFF);
    }
    if (humidity_x100 >= 6000) {
        return lv_color_hex(0x6BB7FF);
    }
    return lv_color_hex(0xD9DEE8);
}

static bool device_temperature_alert(const nest_device_t *device)
{
    if (!device || !device->has_status) {
        return false;
    }
    if (device->status.env_alert_flags & NEST_PAPILLON_ENV_ALERT_TEMPERATURE_ACTIVE) {
        return true;
    }
    return device->status.temperature_c_x100 >= NEST_UI_TEMP_WARN_X100;
}

static bool device_humidity_alert(const nest_device_t *device)
{
    if (!device || !device->has_status) {
        return false;
    }
    if (device->status.env_alert_flags & NEST_PAPILLON_ENV_ALERT_HUMIDITY_ACTIVE) {
        return true;
    }
    return device->status.humidity_percent_x100 >= NEST_UI_HUMIDITY_WARN_X100;
}

static bool device_fast_flash(const nest_device_t *device)
{
    return device && device->has_status &&
           (device->status.env_alert_flags & NEST_PAPILLON_ENV_ALERT_FAST_FLASH) != 0;
}

static lv_color_t slot_color(uint8_t slot)
{
    switch (slot % 6) {
    case 0:
        return lv_color_hex(0x22C7B8);
    case 1:
        return lv_color_hex(0xFF5D6C);
    case 2:
        return lv_color_hex(0xF5C84C);
    case 3:
        return lv_color_hex(0x7C8CFF);
    case 4:
        return lv_color_hex(0xFF9F43);
    default:
        return lv_color_hex(0x9AD966);
    }
}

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

static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    lv_obj_set_style_text_letter_space(label, 0, 0);
    lv_obj_set_style_bg_opa(label, LV_OPA_TRANSP, 0);
    return label;
}

static lv_obj_t *make_dot(lv_obj_t *parent, int32_t size)
{
    lv_obj_t *dot = lv_obj_create(parent);
    lv_obj_remove_style_all(dot);
    lv_obj_set_size(dot, size, size);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(dot, lv_color_hex(0x313846), 0);
    lv_obj_set_style_border_opa(dot, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(dot, 0, 0);
    return dot;
}

static lv_obj_t *make_panel(lv_obj_t *parent, int32_t width, int32_t height, int32_t radius, uint32_t color_hex)
{
    lv_obj_t *panel = lv_obj_create(parent);
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel, width, height);
    lv_obj_set_style_radius(panel, radius, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(panel, lv_color_hex(color_hex), 0);
    lv_obj_set_style_border_opa(panel, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(panel, 0, 0);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    return panel;
}

static lv_obj_t *make_line(lv_obj_t *parent, const lv_point_precise_t *points, uint32_t point_count, int32_t width,
                           uint32_t color_hex)
{
    lv_obj_t *line = lv_line_create(parent);
    lv_line_set_points(line, points, point_count);
    lv_obj_set_style_line_width(line, width, 0);
    lv_obj_set_style_line_color(line, lv_color_hex(color_hex), 0);
    lv_obj_set_style_line_rounded(line, true, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_TRANSP, 0);
    return line;
}

static lv_obj_t *make_metric_arc(lv_obj_t *parent, int32_t size, int32_t rotation, int32_t end_angle,
                                 int32_t width, lv_color_t color)
{
    lv_obj_t *arc = lv_arc_create(parent);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(arc, size, size);
    lv_arc_set_rotation(arc, rotation);
    lv_arc_set_bg_angles(arc, 0, end_angle);
    lv_arc_set_range(arc, 0, 100);
    lv_obj_set_style_arc_width(arc, width, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, lv_color_hex(0x252B36), LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, width, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, color, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_pad_all(arc, 0, LV_PART_KNOB);
    return arc;
}

static lv_obj_t *make_page(lv_obj_t *parent)
{
    lv_obj_t *page = lv_obj_create(parent);
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, NEST_LCD_H_RES, NEST_LCD_V_RES);
    lv_obj_align(page, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    return page;
}

static lv_obj_t *make_brightness_arc(lv_obj_t *parent)
{
    lv_obj_t *arc = lv_arc_create(parent);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(arc, 236, 236);
    lv_arc_set_rotation(arc, 270);
    lv_arc_set_bg_angles(arc, 0, 360);
    lv_arc_set_range(arc, 0, 255);
    lv_obj_set_style_arc_width(arc, 12, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, lv_color_hex(0x252B36), LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, 12, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, lv_color_hex(0xF4F7FB), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_pad_all(arc, 0, LV_PART_KNOB);
    return arc;
}

static lv_obj_t *make_ring(lv_obj_t *parent, int32_t size, uint32_t color_hex, lv_opa_t opa, int32_t width)
{
    lv_obj_t *ring = lv_obj_create(parent);
    lv_obj_remove_style_all(ring);
    lv_obj_set_size(ring, size, size);
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(ring, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(ring, width, 0);
    lv_obj_set_style_border_opa(ring, opa, 0);
    lv_obj_set_style_border_color(ring, lv_color_hex(color_hex), 0);
    lv_obj_clear_flag(ring, LV_OBJ_FLAG_SCROLLABLE);
    return ring;
}

static void set_polar_points(lv_point_precise_t points[2], int32_t inner_radius, int32_t outer_radius, float degrees)
{
    float radians = degrees * NEST_UI_PI / 180.0f;
    points[0].x = NEST_UI_SCREEN_CENTER_X + lroundf(sinf(radians) * (float)inner_radius);
    points[0].y = NEST_UI_SCREEN_CENTER_Y - lroundf(cosf(radians) * (float)inner_radius);
    points[1].x = NEST_UI_SCREEN_CENTER_X + lroundf(sinf(radians) * (float)outer_radius);
    points[1].y = NEST_UI_SCREEN_CENTER_Y - lroundf(cosf(radians) * (float)outer_radius);
}

static void update_hand(lv_obj_t *hand, lv_point_precise_t points[2], int32_t value, int32_t min_value,
                        int32_t max_value, float start_degrees, float sweep_degrees, int32_t radius,
                        lv_color_t color)
{
    int32_t clamped = clamp_i32(value, min_value, max_value);
    float degrees = start_degrees +
                    ((float)(clamped - min_value) * sweep_degrees / (float)(max_value - min_value));

    set_polar_points(points, 12, radius, degrees);
    lv_line_set_points(hand, points, 2);
    lv_obj_set_style_line_color(hand, color, 0);
}

static void boot_layer_x_exec(void *obj, int32_t value)
{
    lv_obj_set_x((lv_obj_t *)obj, value);
}

static void boot_wing_scale_exec(void *obj, int32_t value)
{
    lv_obj_set_style_transform_scale_y((lv_obj_t *)obj, value, 0);
}

static void boot_layer_opa_exec(void *obj, int32_t value)
{
    lv_obj_set_style_opa((lv_obj_t *)obj, (lv_opa_t)value, 0);
}

static void boot_layer_complete_cb(lv_anim_t *anim)
{
    lv_obj_t *layer = (lv_obj_t *)lv_anim_get_user_data(anim);

    if (layer && lv_obj_is_valid(layer)) {
        lv_obj_delete_async(layer);
    }

    if (s_view.boot_layer == layer) {
        s_view.boot_layer = NULL;
        s_view.boot_butterfly = NULL;
        s_view.boot_body = NULL;
        memset(s_view.boot_wings, 0, sizeof(s_view.boot_wings));
        memset(s_view.boot_trail, 0, sizeof(s_view.boot_trail));
    }
}

static void start_obj_anim(lv_obj_t *obj, lv_anim_exec_xcb_t exec_cb, int32_t start, int32_t end, uint32_t duration,
                           uint32_t delay, lv_anim_path_cb_t path_cb)
{
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, obj);
    lv_anim_set_exec_cb(&anim, exec_cb);
    lv_anim_set_values(&anim, start, end);
    lv_anim_set_duration(&anim, duration);
    lv_anim_set_delay(&anim, delay);
    if (path_cb) {
        lv_anim_set_path_cb(&anim, path_cb);
    }
    lv_anim_start(&anim);
}

static lv_obj_t *make_boot_wing(lv_obj_t *parent, int32_t width, int32_t height, uint32_t color_hex, lv_opa_t opa)
{
    lv_obj_t *wing = make_panel(parent, width, height, LV_RADIUS_CIRCLE, color_hex);
    lv_obj_set_style_bg_opa(wing, opa, 0);
    lv_obj_set_style_border_width(wing, 1, 0);
    lv_obj_set_style_border_opa(wing, LV_OPA_30, 0);
    lv_obj_set_style_border_color(wing, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_transform_pivot_x(wing, width / 2, 0);
    lv_obj_set_style_transform_pivot_y(wing, height, 0);
    return wing;
}

static void create_boot_animation_locked(void)
{
    static const lv_point_precise_t antenna_l[] = { { 44, 28 }, { 33, 13 }, { 24, 9 } };
    static const lv_point_precise_t antenna_r[] = { { 44, 28 }, { 55, 13 }, { 64, 9 } };

    if (s_view.boot_layer && lv_obj_is_valid(s_view.boot_layer)) {
        lv_obj_delete_async(s_view.boot_layer);
    }

    s_view.boot_layer = make_page(s_view.screen);
    lv_obj_set_style_bg_opa(s_view.boot_layer, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_view.boot_layer, lv_color_hex(0x0A0D12), 0);
    lv_obj_move_to_index(s_view.boot_layer, -1);

    s_view.boot_butterfly = make_page(s_view.boot_layer);
    lv_obj_set_size(s_view.boot_butterfly, NEST_UI_BOOT_BUTTERFLY_W, NEST_UI_BOOT_BUTTERFLY_H);
    lv_obj_set_pos(s_view.boot_butterfly, -NEST_UI_BOOT_BUTTERFLY_W, 136);

    s_view.boot_trail[0] = make_dot(s_view.boot_butterfly, 8);
    lv_obj_set_style_bg_color(s_view.boot_trail[0], lv_color_hex(0x38C6A7), 0);
    lv_obj_set_style_bg_opa(s_view.boot_trail[0], LV_OPA_50, 0);
    lv_obj_set_pos(s_view.boot_trail[0], 0, 34);

    s_view.boot_trail[1] = make_dot(s_view.boot_butterfly, 6);
    lv_obj_set_style_bg_color(s_view.boot_trail[1], lv_color_hex(0x4C9AFF), 0);
    lv_obj_set_style_bg_opa(s_view.boot_trail[1], LV_OPA_40, 0);
    lv_obj_set_pos(s_view.boot_trail[1], 10, 44);

    s_view.boot_trail[2] = make_dot(s_view.boot_butterfly, 5);
    lv_obj_set_style_bg_color(s_view.boot_trail[2], lv_color_hex(0xA878FF), 0);
    lv_obj_set_style_bg_opa(s_view.boot_trail[2], LV_OPA_30, 0);
    lv_obj_set_pos(s_view.boot_trail[2], 18, 27);

    s_view.boot_wings[0] = make_boot_wing(s_view.boot_butterfly, 32, 26, 0xFF6B7A, LV_OPA_80);
    lv_obj_set_pos(s_view.boot_wings[0], 18, 6);
    lv_obj_set_style_transform_rotation(s_view.boot_wings[0], -260, 0);

    s_view.boot_wings[1] = make_boot_wing(s_view.boot_butterfly, 32, 26, 0x4C9AFF, LV_OPA_80);
    lv_obj_set_pos(s_view.boot_wings[1], 38, 6);
    lv_obj_set_style_transform_rotation(s_view.boot_wings[1], 260, 0);

    s_view.boot_wings[2] = make_boot_wing(s_view.boot_butterfly, 24, 20, 0xFFB380, LV_OPA_70);
    lv_obj_set_pos(s_view.boot_wings[2], 24, 32);
    lv_obj_set_style_transform_rotation(s_view.boot_wings[2], 270, 0);

    s_view.boot_wings[3] = make_boot_wing(s_view.boot_butterfly, 24, 20, 0x38C6A7, LV_OPA_70);
    lv_obj_set_pos(s_view.boot_wings[3], 40, 32);
    lv_obj_set_style_transform_rotation(s_view.boot_wings[3], -270, 0);

    s_view.boot_body = make_panel(s_view.boot_butterfly, 8, 34, LV_RADIUS_CIRCLE, 0xF4F7FB);
    lv_obj_align(s_view.boot_body, LV_ALIGN_TOP_MID, 0, 22);

    make_line(s_view.boot_butterfly, antenna_l, 3, 2, 0xD9DEE8);
    make_line(s_view.boot_butterfly, antenna_r, 3, 2, 0xD9DEE8);

    start_obj_anim(s_view.boot_butterfly, boot_layer_x_exec, -NEST_UI_BOOT_BUTTERFLY_W, NEST_LCD_H_RES + 18,
                   NEST_UI_BOOT_DURATION_MS, 0, lv_anim_path_ease_in_out);

    for (uint8_t i = 0; i < NEST_UI_BOOT_WING_COUNT; ++i) {
        lv_anim_t wing_anim;
        lv_anim_init(&wing_anim);
        lv_anim_set_var(&wing_anim, s_view.boot_wings[i]);
        lv_anim_set_exec_cb(&wing_anim, boot_wing_scale_exec);
        lv_anim_set_values(&wing_anim, 190, 82);
        lv_anim_set_duration(&wing_anim, 150);
        lv_anim_set_delay(&wing_anim, i < 2 ? 0 : 50);
        lv_anim_set_playback_duration(&wing_anim, 150);
        lv_anim_set_repeat_count(&wing_anim, 3);
        lv_anim_start(&wing_anim);
    }

    lv_anim_t fade;
    lv_anim_init(&fade);
    lv_anim_set_var(&fade, s_view.boot_layer);
    lv_anim_set_exec_cb(&fade, boot_layer_opa_exec);
    lv_anim_set_values(&fade, LV_OPA_COVER, LV_OPA_TRANSP);
    lv_anim_set_duration(&fade, 260);
    lv_anim_set_delay(&fade, NEST_UI_BOOT_DURATION_MS - 220);
    lv_anim_set_user_data(&fade, s_view.boot_layer);
    lv_anim_set_completed_cb(&fade, boot_layer_complete_cb);
    lv_anim_start(&fade);
}

static void set_obj_hidden(lv_obj_t *obj, bool hidden)
{
    if (!obj) {
        return;
    }
    if (hidden) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

static int32_t dot_x(uint8_t index, uint8_t count)
{
    return NEST_UI_SCREEN_CENTER_X - ((int32_t)(count - 1) * NEST_UI_LIGHT_DOT_SPACING) / 2 +
           (int32_t)index * NEST_UI_LIGHT_DOT_SPACING;
}

static uint32_t distance_sq_i32(int32_t dx, int32_t dy)
{
    return (uint32_t)(dx * dx + dy * dy);
}

static uint8_t effect_index_for_mode(uint8_t mode)
{
    for (uint8_t i = 0; i < NEST_UI_LIGHT_EFFECT_COUNT; ++i) {
        if (s_effects[i].value.mode == mode) {
            return i;
        }
    }
    return s_selected_effect;
}

static bool valid_page(nest_ui_page_t page)
{
    return page >= NEST_UI_PAGE_ENV && page <= NEST_UI_PAGE_COLOR;
}

static void render_page_dots_locked(void)
{
    const int32_t start_x = -((NEST_UI_PAGE_COUNT - 1) * 18) / 2;

    for (uint8_t i = 0; i < NEST_UI_PAGE_COUNT; ++i) {
        bool selected = (i == (uint8_t)s_page);
        lv_obj_set_size(s_view.page_dots[i], selected ? 10 : 7, selected ? 10 : 7);
        lv_obj_set_style_bg_color(s_view.page_dots[i], selected ? lv_color_hex(0xF4F7FB) : lv_color_hex(0x313846),
                                  0);
        lv_obj_align(s_view.page_dots[i], LV_ALIGN_BOTTOM_MID, start_x + i * 18, -13);
    }
}

static void render_page_visibility_locked(void)
{
    set_obj_hidden(s_view.env_page, s_page != NEST_UI_PAGE_ENV);
    set_obj_hidden(s_view.effect_page, s_page != NEST_UI_PAGE_EFFECT);
    set_obj_hidden(s_view.color_page, s_page != NEST_UI_PAGE_COLOR);
    render_page_dots_locked();
}

static void render_env_empty_locked(const char *state)
{
    lv_label_set_text(s_view.state, state);
    lv_label_set_text(s_view.temp_value, "--");
    lv_label_set_text(s_view.humidity_value, "--");
    lv_arc_set_value(s_view.temp_arc, 0);
    lv_arc_set_value(s_view.humidity_arc, 0);
    lv_obj_set_style_arc_color(s_view.temp_arc, lv_color_hex(0x313846), LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_view.humidity_arc, lv_color_hex(0x313846), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_view.temp_dot, lv_color_hex(0x313846), 0);
    lv_obj_set_style_bg_color(s_view.humidity_dot, lv_color_hex(0x313846), 0);
    update_hand(s_view.temp_hand, s_view.temp_hand_points, 1500, 1500, 4000, -145.0f, 110.0f, 88,
                lv_color_hex(0x313846));
    update_hand(s_view.humidity_hand, s_view.humidity_hand_points, 0, 0, 10000, 35.0f, 110.0f, 88,
                lv_color_hex(0x313846));
    lv_obj_set_style_bg_color(s_view.center_dot, lv_color_hex(0x98A2B3), 0);
}

static void render_light_controls_locked(const nest_device_t *device)
{
    if (device && device->has_status) {
        s_selected_effect = effect_index_for_mode(device->status.mode);
        s_light_brightness = device->status.brightness;
    }

    const light_effect_option_t *effect = &s_effects[s_selected_effect];
    const light_color_option_t *color = &s_colors[s_selected_color];

    lv_label_set_text(s_view.effect_name, effect->name);
    lv_obj_set_style_text_color(s_view.effect_name, lv_color_hex(effect->color_hex), 0);

    uint8_t halo_size = effect->size + 18;
    lv_obj_set_size(s_view.effect_halo, halo_size, halo_size);
    lv_obj_set_pos(s_view.effect_halo, effect->x - halo_size / 2, effect->y - halo_size / 2);
    lv_obj_set_style_bg_color(s_view.effect_halo, lv_color_hex(effect->color_hex), 0);
    lv_obj_set_style_border_color(s_view.effect_halo, lv_color_hex(effect->color_hex), 0);

    lv_obj_set_style_bg_color(s_view.effect_core, lv_color_hex(effect->color_hex), 0);
    lv_obj_set_style_shadow_color(s_view.effect_core, lv_color_hex(effect->color_hex), 0);

    for (uint8_t i = 0; i < NEST_UI_LIGHT_EFFECT_COUNT; ++i) {
        bool selected = i == s_selected_effect;
        int32_t size = s_effects[i].size + (selected ? 9 : 0);
        lv_obj_set_size(s_view.effect_dots[i], size, size);
        lv_obj_set_style_bg_color(s_view.effect_dots[i], lv_color_hex(s_effects[i].color_hex), 0);
        lv_obj_set_style_bg_opa(s_view.effect_dots[i], selected ? LV_OPA_COVER : LV_OPA_90, 0);
        lv_obj_set_style_border_width(s_view.effect_dots[i], selected ? 3 : 1, 0);
        lv_obj_set_style_border_opa(s_view.effect_dots[i], selected ? LV_OPA_COVER : LV_OPA_40, 0);
        lv_obj_set_style_border_color(s_view.effect_dots[i],
                                      selected ? lv_color_hex(0xF4F7FB) : lv_color_hex(0x222936), 0);
        lv_obj_set_style_shadow_width(s_view.effect_dots[i], selected ? 18 : 8, 0);
        lv_obj_set_style_shadow_opa(s_view.effect_dots[i], selected ? LV_OPA_50 : LV_OPA_20, 0);
        lv_obj_set_style_shadow_color(s_view.effect_dots[i], lv_color_hex(s_effects[i].color_hex), 0);
        lv_obj_set_pos(s_view.effect_dots[i], s_effects[i].x - size / 2, s_effects[i].y - size / 2);
    }

    lv_arc_set_value(s_view.brightness_arc, s_light_brightness);
    lv_label_set_text_fmt(s_view.brightness_value, "%u", s_light_brightness);

    float radians = ((float)s_light_brightness * 360.0f / 255.0f) * NEST_UI_PI / 180.0f;
    int32_t marker_x =
        NEST_UI_BRIGHTNESS_CENTER_X + (int32_t)lroundf(sinf(radians) * NEST_UI_BRIGHTNESS_RING_MARKER_RADIUS);
    int32_t marker_y =
        NEST_UI_BRIGHTNESS_CENTER_Y - (int32_t)lroundf(cosf(radians) * NEST_UI_BRIGHTNESS_RING_MARKER_RADIUS);
    lv_obj_set_pos(s_view.brightness_marker, marker_x - 8, marker_y - 8);

    lv_obj_set_style_bg_color(s_view.selected_color_dot, lv_color_hex(color->color_hex), 0);
    lv_obj_set_style_arc_color(s_view.brightness_arc, lv_color_hex(color->color_hex), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_view.brightness_marker, lv_color_hex(color->color_hex), 0);

    for (uint8_t i = 0; i < NEST_UI_LIGHT_COLOR_COUNT; ++i) {
        bool selected = i == s_selected_color;
        lv_obj_set_size(s_view.color_dots[i], selected ? 28 : 20, selected ? 28 : 20);
        lv_obj_set_style_bg_color(s_view.color_dots[i], lv_color_hex(s_colors[i].color_hex), 0);
        lv_obj_set_style_border_width(s_view.color_dots[i], selected ? 3 : 1, 0);
        lv_obj_set_style_border_opa(s_view.color_dots[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(s_view.color_dots[i], selected ? lv_color_hex(0xF4F7FB) : lv_color_hex(0x313846),
                                      0);
        lv_obj_align(s_view.color_dots[i], LV_ALIGN_TOP_LEFT,
                     dot_x(i, NEST_UI_LIGHT_COLOR_COUNT) - (selected ? 14 : 10),
                     NEST_UI_LIGHT_COLOR_Y - (selected ? 14 : 10));
    }
}

static void create_effect_page(lv_obj_t *screen)
{
    s_view.effect_page = make_page(screen);

    lv_obj_t *outer_orbit = make_ring(s_view.effect_page, 244, 0x222936, LV_OPA_40, 1);
    lv_obj_align(outer_orbit, LV_ALIGN_CENTER, 0, 8);

    lv_obj_t *inner_orbit = make_ring(s_view.effect_page, 146, 0x222936, LV_OPA_30, 1);
    lv_obj_align(inner_orbit, LV_ALIGN_CENTER, 0, 10);

    s_view.effect_halo = make_panel(s_view.effect_page, 32, 32, LV_RADIUS_CIRCLE, s_effects[s_selected_effect].color_hex);
    lv_obj_set_style_bg_opa(s_view.effect_halo, LV_OPA_10, 0);
    lv_obj_set_style_border_width(s_view.effect_halo, 2, 0);
    lv_obj_set_style_border_opa(s_view.effect_halo, LV_OPA_50, 0);

    s_view.effect_core = make_panel(s_view.effect_page, 54, 54, LV_RADIUS_CIRCLE, s_effects[s_selected_effect].color_hex);
    lv_obj_set_style_bg_opa(s_view.effect_core, LV_OPA_80, 0);
    lv_obj_set_style_shadow_width(s_view.effect_core, 18, 0);
    lv_obj_set_style_shadow_opa(s_view.effect_core, LV_OPA_40, 0);
    lv_obj_set_style_shadow_color(s_view.effect_core, lv_color_hex(s_effects[s_selected_effect].color_hex), 0);
    lv_obj_align(s_view.effect_core, LV_ALIGN_TOP_MID, 0, 136);
    lv_obj_add_flag(s_view.effect_core, LV_OBJ_FLAG_HIDDEN);

    s_view.effect_name = make_label(s_view.effect_page, &lv_font_montserrat_20, lv_color_hex(0xF4F7FB));
    lv_obj_set_width(s_view.effect_name, 92);
    lv_obj_set_style_text_align(s_view.effect_name, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_view.effect_name, LV_ALIGN_TOP_MID, 0, 198);
    lv_obj_add_flag(s_view.effect_name, LV_OBJ_FLAG_HIDDEN);

    for (uint8_t i = 0; i < NEST_UI_LIGHT_EFFECT_COUNT; ++i) {
        s_view.effect_dots[i] = make_dot(s_view.effect_page, s_effects[i].size);
    }
}

static void create_color_page(lv_obj_t *screen)
{
    s_view.color_page = make_page(screen);

    s_view.brightness_arc = make_brightness_arc(s_view.color_page);
    lv_obj_align(s_view.brightness_arc, LV_ALIGN_TOP_MID, 0, 54);

    s_view.selected_color_dot = make_dot(s_view.color_page, 56);
    lv_obj_set_style_border_width(s_view.selected_color_dot, 2, 0);
    lv_obj_set_style_border_opa(s_view.selected_color_dot, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_view.selected_color_dot, lv_color_hex(0xF4F7FB), 0);
    lv_obj_align(s_view.selected_color_dot, LV_ALIGN_TOP_MID, 0, 118);

    s_view.brightness_value = make_label(s_view.color_page, &lv_font_montserrat_24, lv_color_hex(0xF4F7FB));
    lv_obj_set_width(s_view.brightness_value, 84);
    lv_obj_set_style_text_align(s_view.brightness_value, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_view.brightness_value, LV_ALIGN_TOP_MID, 0, 190);

    s_view.brightness_marker = make_dot(s_view.color_page, 16);
    lv_obj_set_style_border_width(s_view.brightness_marker, 2, 0);
    lv_obj_set_style_border_opa(s_view.brightness_marker, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_view.brightness_marker, lv_color_hex(0x0A0D12), 0);

    for (uint8_t i = 0; i < NEST_UI_LIGHT_COLOR_COUNT; ++i) {
        s_view.color_dots[i] = make_dot(s_view.color_page, 20);
    }
}

static void create_ui(void)
{
    lv_obj_t *screen = lv_screen_active();
    s_view.screen = screen;
    lv_obj_remove_style_all(screen);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x0A0D12), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    s_view.env_page = make_page(screen);
    create_effect_page(screen);
    create_color_page(screen);

    s_view.device_name = make_label(screen, &lv_font_montserrat_20, lv_color_hex(0xF4F7FB));
    lv_obj_set_width(s_view.device_name, 210);
    lv_obj_set_style_text_align(s_view.device_name, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_view.device_name, LV_LABEL_LONG_DOT);
    lv_obj_align(s_view.device_name, LV_ALIGN_TOP_MID, 0, 24);

    s_view.device_suffix = make_label(screen, &lv_font_montserrat_20, lv_color_hex(0x22C7B8));
    lv_obj_set_width(s_view.device_suffix, 160);
    lv_obj_set_style_text_align(s_view.device_suffix, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_view.device_suffix, LV_LABEL_LONG_CLIP);
    lv_obj_align(s_view.device_suffix, LV_ALIGN_TOP_MID, 0, 50);

    s_view.dial_face = make_ring(s_view.env_page, 230, 0x222936, LV_OPA_80, 2);
    lv_obj_align(s_view.dial_face, LV_ALIGN_CENTER, 0, 4);

    for (uint8_t i = 0; i < NEST_UI_DIAL_TICK_COUNT; ++i) {
        float degrees = (float)i * 360.0f / (float)NEST_UI_DIAL_TICK_COUNT;
        int32_t inner = (i % 6) == 0 ? 96 : 102;
        int32_t outer = 111;
        set_polar_points(s_view.dial_tick_points[i], inner, outer, degrees);
        s_view.dial_ticks[i] =
            make_line(s_view.env_page, s_view.dial_tick_points[i], 2, (i % 6) == 0 ? 3 : 1,
                      (i % 6) == 0 ? 0xD9DEE8 : 0x313846);
    }

    s_view.temp_arc = make_metric_arc(s_view.env_page, 266, 212, 112, 8, lv_color_hex(0xFF6B6B));
    lv_obj_align(s_view.temp_arc, LV_ALIGN_CENTER, 0, 4);

    s_view.humidity_arc = make_metric_arc(s_view.env_page, 266, 36, 112, 8, lv_color_hex(0x6BB7FF));
    lv_obj_align(s_view.humidity_arc, LV_ALIGN_CENTER, 0, 4);

    s_view.temp_hand = make_line(s_view.env_page, s_view.temp_hand_points, 2, 4, 0xFF6B6B);
    s_view.humidity_hand = make_line(s_view.env_page, s_view.humidity_hand_points, 2, 4, 0x6BB7FF);

    s_view.center_dot = make_dot(s_view.env_page, 16);
    lv_obj_set_style_bg_color(s_view.center_dot, lv_color_hex(0xF4F7FB), 0);
    lv_obj_set_style_border_width(s_view.center_dot, 2, 0);
    lv_obj_set_style_border_opa(s_view.center_dot, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_view.center_dot, lv_color_hex(0x0A0D12), 0);
    lv_obj_set_pos(s_view.center_dot, NEST_UI_SCREEN_CENTER_X - 8, NEST_UI_SCREEN_CENTER_Y - 8);

    s_view.temp_value = make_label(s_view.env_page, &lv_font_montserrat_24, lv_color_hex(0xF4F7FB));
    lv_obj_set_width(s_view.temp_value, 86);
    lv_obj_set_style_text_align(s_view.temp_value, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_view.temp_value, LV_ALIGN_LEFT_MID, 28, -24);

    s_view.humidity_value = make_label(s_view.env_page, &lv_font_montserrat_24, lv_color_hex(0xF4F7FB));
    lv_obj_set_width(s_view.humidity_value, 86);
    lv_obj_set_style_text_align(s_view.humidity_value, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_view.humidity_value, LV_ALIGN_RIGHT_MID, -28, -24);

    s_view.temp_dot = make_dot(s_view.env_page, 18);
    lv_obj_align(s_view.temp_dot, LV_ALIGN_LEFT_MID, 62, 28);

    s_view.humidity_dot = make_dot(s_view.env_page, 18);
    lv_obj_align(s_view.humidity_dot, LV_ALIGN_RIGHT_MID, -62, 28);

    s_view.state = make_label(s_view.env_page, &lv_font_montserrat_14, lv_color_hex(0x98A2B3));
    lv_obj_align(s_view.state, LV_ALIGN_BOTTOM_MID, 0, -58);

    int32_t start_x = -((CONFIG_PAPILLON_NEST_MAX_DEVICES - 1) * 22) / 2;
    for (uint8_t i = 0; i < CONFIG_PAPILLON_NEST_MAX_DEVICES; ++i) {
        s_view.slot_dots[i] = make_dot(s_view.env_page, 10);
        lv_obj_align(s_view.slot_dots[i], LV_ALIGN_BOTTOM_MID, start_x + i * 22, -36);
    }

    for (uint8_t i = 0; i < NEST_UI_PAGE_COUNT; ++i) {
        s_view.page_dots[i] = make_dot(screen, 8);
    }

    render_light_controls_locked(NULL);
    render_env_empty_locked("scanning");
    render_page_visibility_locked();
}

static void set_slot_dot(lv_obj_t *dot, bool in_use, bool selected, bool temp_alert, bool humidity_alert,
                         lv_color_t color)
{
    int32_t size = selected ? 16 : 10;
    lv_obj_set_size(dot, size, size);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(dot, selected ? 2 : 0, 0);
    lv_obj_set_style_border_opa(dot, selected ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(dot, lv_color_hex(0xF4F7FB), 0);

    if (!in_use) {
        lv_obj_set_style_bg_color(dot, lv_color_hex(0x252B36), 0);
        lv_obj_set_style_border_opa(dot, LV_OPA_TRANSP, 0);
        return;
    }

    if (temp_alert && humidity_alert) {
        lv_obj_set_style_bg_color(dot, lv_color_hex(0xE42B3A), 0);
        lv_obj_set_style_border_width(dot, selected ? 3 : 2, 0);
        lv_obj_set_style_border_opa(dot, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(dot, lv_color_hex(0x6BB7FF), 0);
        return;
    }

    if (temp_alert) {
        lv_obj_set_style_bg_color(dot, lv_color_hex(0xE42B3A), 0);
        return;
    }

    if (humidity_alert) {
        lv_obj_set_style_bg_color(dot, lv_color_hex(0x247CFF), 0);
        return;
    }

    lv_obj_set_style_bg_color(dot, color, 0);
}

static void render_slot_dots(uint8_t selected_slot)
{
    int32_t start_x = -((CONFIG_PAPILLON_NEST_MAX_DEVICES - 1) * 22) / 2;

    for (uint8_t i = 0; i < CONFIG_PAPILLON_NEST_MAX_DEVICES; ++i) {
        const nest_device_t *device = nest_device_store_get_slot(i);
        bool in_use = device && device->in_use;
        set_slot_dot(s_view.slot_dots[i], in_use, in_use && i == selected_slot, device_temperature_alert(device),
                     device_humidity_alert(device), slot_color(i));
        lv_obj_align(s_view.slot_dots[i], LV_ALIGN_BOTTOM_MID, start_x + i * 22, -36);
    }
}

static void compact_device_name(const nest_device_t *device, char *out, size_t out_len)
{
    if (!out || out_len == 0) {
        return;
    }

    const char *name = device && device->name[0] ? device->name : "PAPILLON";
    const char *dash = strrchr(name, '-');
    if (dash && dash > name) {
        size_t prefix_len = (size_t)(dash - name);
        if (prefix_len >= out_len) {
            prefix_len = out_len - 1;
        }
        memcpy(out, name, prefix_len);
        out[prefix_len] = '\0';
        return;
    }

    snprintf(out, out_len, "%s", name);
}

static void render_no_device(void)
{
    lv_label_set_text(s_view.device_name, "PAPILLON Nest");
    lv_label_set_text(s_view.device_suffix, "--");
    lv_obj_set_style_text_color(s_view.device_suffix, lv_color_hex(0x22C7B8), 0);
    render_env_empty_locked("scanning");

    for (uint8_t i = 0; i < CONFIG_PAPILLON_NEST_MAX_DEVICES; ++i) {
        set_slot_dot(s_view.slot_dots[i], false, false, false, false, lv_color_hex(0x313846));
    }
    render_light_controls_locked(NULL);
}

static void render_device(const nest_device_t *device)
{
    char name[NEST_DEVICE_NAME_LEN] = { 0 };
    compact_device_name(device, name, sizeof(name));
    lv_label_set_text(s_view.device_name, name);
    lv_label_set_text(s_view.device_suffix, device->mac_suffix[0] ? device->mac_suffix : "------");
    lv_obj_set_style_text_color(s_view.device_suffix, slot_color(device->slot), 0);
    render_slot_dots(device->slot);

    if (!device->has_status) {
        render_env_empty_locked(state_name(device->state));
        render_light_controls_locked(NULL);
        return;
    }

    int32_t temp_c = device->status.temperature_c_x100 / 100;
    int32_t temp_progress = clamp_i32((device->status.temperature_c_x100 - 1800) * 100 / 2000, 0, 100);
    int32_t humidity = device->status.humidity_percent_x100 / 100;
    int32_t humidity_progress = clamp_i32(device->status.humidity_percent_x100, 0, 10000) / 100;

    lv_color_t t_color = temp_color(device->status.temperature_c_x100);
    lv_color_t h_color = humidity_color(device->status.humidity_percent_x100);
    bool temp_alert = device_temperature_alert(device);
    bool humidity_alert = device_humidity_alert(device);
    bool fast_flash = device_fast_flash(device);
    const char *ui_state = state_name(device->state);

    if (temp_alert && humidity_alert) {
        ui_state = fast_flash ? "alert +" : "alert";
    } else if (temp_alert) {
        ui_state = fast_flash ? "temp +" : "temp";
    } else if (humidity_alert) {
        ui_state = fast_flash ? "humid +" : "humid";
    }

    lv_label_set_text_fmt(s_view.temp_value, "%" PRId32 "C", temp_c);
    lv_label_set_text_fmt(s_view.humidity_value, "%" PRId32 "%%", humidity);
    lv_label_set_text(s_view.state, ui_state);
    lv_arc_set_value(s_view.temp_arc, temp_progress);
    lv_arc_set_value(s_view.humidity_arc, humidity_progress);
    lv_obj_set_style_arc_color(s_view.temp_arc, t_color, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_view.humidity_arc, h_color, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_view.temp_dot, t_color, 0);
    lv_obj_set_style_bg_color(s_view.humidity_dot, h_color, 0);
    update_hand(s_view.temp_hand, s_view.temp_hand_points, device->status.temperature_c_x100, 1500, 4000, -145.0f,
                110.0f, 88, t_color);
    update_hand(s_view.humidity_hand, s_view.humidity_hand_points, device->status.humidity_percent_x100, 0, 10000,
                35.0f, 110.0f, 88, h_color);
    lv_obj_set_style_bg_color(s_view.center_dot, lv_color_hex(0xF4F7FB), 0);
    render_light_controls_locked(device);
}

static void render_current(void)
{
    if (!s_lvgl_ready || !nest_lcd_lock(100)) {
        return;
    }

    const nest_device_t *current = nest_device_store_current();
    if (current) {
        render_device(current);
    } else {
        render_no_device();
    }

    render_page_visibility_locked();
    nest_lcd_unlock();
}

static void log_device(const nest_device_t *device, void *ctx)
{
    (void)ctx;
    if (!device) {
        return;
    }

    if (device->has_status) {
        ESP_LOGI(TAG, "[%u] %s rssi=%d state=%s temp=%.1fC humidity=%.0f%% brightness=%u alerts=0x%02x",
                 device->slot, device->name, device->rssi, state_name(device->state),
                 (double)device->status.temperature_c_x100 / 100.0,
                 (double)device->status.humidity_percent_x100 / 100.0, device->status.brightness,
                 device->status.env_alert_flags);
    } else {
        ESP_LOGI(TAG, "[%u] %s rssi=%d state=%s", device->slot, device->name, device->rssi,
                 state_name(device->state));
    }
}

void nest_ui_init(void)
{
    esp_err_t ret = nest_lcd_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "LCD UI init failed: %s; serial logs remain active", esp_err_to_name(ret));
        return;
    }

    if (nest_lcd_lock(1000)) {
        create_ui();
        s_lvgl_ready = true;
        nest_lcd_unlock();
    }

    ESP_LOGI(TAG, "UI adapter initialized with LVGL9 display");
}

void nest_ui_show_boot(void)
{
    ESP_LOGI(TAG, "Papillon Nest V0 booting");

    if (!s_lvgl_ready || !nest_lcd_lock(100)) {
        render_current();
        return;
    }

    render_page_visibility_locked();
    create_boot_animation_locked();
    nest_lcd_unlock();
}

void nest_ui_show_device_snapshot(void)
{
    nest_device_store_for_each(log_device, NULL);
    render_current();
}

void nest_ui_on_device_updated(const nest_device_t *device)
{
    log_device(device, NULL);
    render_current();
}

nest_ui_page_t nest_ui_get_page(void)
{
    return s_page;
}

void nest_ui_set_page(nest_ui_page_t page)
{
    if (!valid_page(page)) {
        return;
    }

    s_page = page;
    render_current();
}

void nest_ui_next_page(int8_t direction)
{
    if (direction == 0) {
        return;
    }

    int8_t next = (int8_t)s_page + (direction > 0 ? 1 : -1);
    while (next < 0) {
        next += NEST_UI_PAGE_COUNT;
    }
    s_page = (nest_ui_page_t)(next % NEST_UI_PAGE_COUNT);
    render_current();
}

nest_ui_control_t nest_ui_control_at(uint16_t x, uint16_t y, uint8_t *index)
{
    if (index) {
        *index = 0;
    }

    if (s_page == NEST_UI_PAGE_EFFECT) {
        for (uint8_t i = 0; i < NEST_UI_LIGHT_EFFECT_COUNT; ++i) {
            int32_t dot_dx = (int32_t)x - s_effects[i].x;
            int32_t dot_dy = (int32_t)y - s_effects[i].y;
            uint32_t hit_radius_sq = (uint32_t)s_effects[i].hit_radius * s_effects[i].hit_radius;
            if (distance_sq_i32(dot_dx, dot_dy) <= hit_radius_sq) {
                if (index) {
                    *index = i;
                }
                return NEST_UI_CONTROL_EFFECT;
            }
        }
        return NEST_UI_CONTROL_NONE;
    }

    if (s_page != NEST_UI_PAGE_COLOR) {
        return NEST_UI_CONTROL_NONE;
    }

    for (uint8_t i = 0; i < NEST_UI_LIGHT_COLOR_COUNT; ++i) {
        int32_t dot_dx = (int32_t)x - dot_x(i, NEST_UI_LIGHT_COLOR_COUNT);
        int32_t dot_dy = (int32_t)y - NEST_UI_LIGHT_COLOR_Y;
        if (distance_sq_i32(dot_dx, dot_dy) <= 30 * 30) {
            if (index) {
                *index = i;
            }
            return NEST_UI_CONTROL_COLOR;
        }
    }

    int32_t dx = (int32_t)x - NEST_UI_BRIGHTNESS_CENTER_X;
    int32_t dy = (int32_t)y - NEST_UI_BRIGHTNESS_CENTER_Y;
    uint32_t radius_sq = distance_sq_i32(dx, dy);
    if (radius_sq >= (uint32_t)(NEST_UI_BRIGHTNESS_RING_HIT_INNER * NEST_UI_BRIGHTNESS_RING_HIT_INNER) &&
        radius_sq <= (uint32_t)(NEST_UI_BRIGHTNESS_RING_HIT_OUTER * NEST_UI_BRIGHTNESS_RING_HIT_OUTER)) {
        return NEST_UI_CONTROL_BRIGHTNESS;
    }

    return NEST_UI_CONTROL_NONE;
}

uint8_t nest_ui_brightness_from_point(uint16_t x, uint16_t y)
{
    float dx = (float)((int32_t)x - NEST_UI_BRIGHTNESS_CENTER_X);
    float dy = (float)((int32_t)y - NEST_UI_BRIGHTNESS_CENTER_Y);
    float degrees = atan2f(dx, -dy) * 180.0f / NEST_UI_PI;
    if (degrees < 0.0f) {
        degrees += 360.0f;
    }

    return (uint8_t)clamp_i32((int32_t)lroundf(degrees * 255.0f / 360.0f), 0, 255);
}

uint8_t nest_ui_get_light_brightness(void)
{
    return s_light_brightness;
}

void nest_ui_set_light_brightness(uint8_t brightness)
{
    s_light_brightness = brightness;
    if (!s_lvgl_ready || !nest_lcd_lock(100)) {
        return;
    }
    render_light_controls_locked(NULL);
    nest_lcd_unlock();
}

const nest_ui_light_effect_t *nest_ui_select_light_effect(uint8_t index)
{
    if (index >= NEST_UI_LIGHT_EFFECT_COUNT) {
        return NULL;
    }

    s_selected_effect = index;
    if (s_lvgl_ready && nest_lcd_lock(100)) {
        render_light_controls_locked(NULL);
        nest_lcd_unlock();
    }
    return &s_effects[s_selected_effect].value;
}

const nest_ui_light_effect_t *nest_ui_select_next_light_effect(int8_t direction)
{
    if (direction == 0) {
        return &s_effects[s_selected_effect].value;
    }

    int16_t next = (int16_t)s_selected_effect + (direction > 0 ? 1 : -1);
    while (next < 0) {
        next += NEST_UI_LIGHT_EFFECT_COUNT;
    }
    next %= NEST_UI_LIGHT_EFFECT_COUNT;
    return nest_ui_select_light_effect((uint8_t)next);
}

const nest_ui_light_color_t *nest_ui_select_light_color(uint8_t index)
{
    if (index >= NEST_UI_LIGHT_COLOR_COUNT) {
        return NULL;
    }

    s_selected_color = index;
    if (s_lvgl_ready && nest_lcd_lock(100)) {
        render_light_controls_locked(NULL);
        nest_lcd_unlock();
    }
    return &s_colors[s_selected_color].value;
}
