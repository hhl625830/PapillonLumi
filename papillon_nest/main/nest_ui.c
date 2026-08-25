#include "nest_ui.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "nest_lcd.h"

static const char *TAG = "nest_ui";

#define NEST_UI_TEMP_WARN_X100 3000
#define NEST_UI_HUMIDITY_WARN_X100 6000

typedef struct {
    lv_obj_t *screen;
    lv_obj_t *device_name;
    lv_obj_t *device_suffix;
    lv_obj_t *state;
    lv_obj_t *temp_arc;
    lv_obj_t *humidity_arc;
    lv_obj_t *temp_value;
    lv_obj_t *humidity_value;
    lv_obj_t *temp_dot;
    lv_obj_t *humidity_dot;
    lv_obj_t *slot_dots[CONFIG_PAPILLON_NEST_MAX_DEVICES];
} nest_ui_view_t;

static nest_ui_view_t s_view;
static bool s_lvgl_ready;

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

static lv_obj_t *make_arc(lv_obj_t *parent, int32_t size, int32_t rotation, lv_color_t color)
{
    lv_obj_t *arc = lv_arc_create(parent);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(arc, size, size);
    lv_arc_set_rotation(arc, rotation);
    lv_arc_set_bg_angles(arc, 0, 300);
    lv_arc_set_range(arc, 0, 100);
    lv_obj_set_style_arc_width(arc, 12, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, lv_color_hex(0x252B36), LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, 12, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, color, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_pad_all(arc, 0, LV_PART_KNOB);
    return arc;
}

static void create_ui(void)
{
    lv_obj_t *screen = lv_screen_active();
    s_view.screen = screen;
    lv_obj_remove_style_all(screen);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x0A0D12), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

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

    s_view.temp_arc = make_arc(screen, 156, 210, lv_color_hex(0xFF6B6B));
    lv_obj_align(s_view.temp_arc, LV_ALIGN_CENTER, -78, -2);

    s_view.humidity_arc = make_arc(screen, 156, 210, lv_color_hex(0x6BB7FF));
    lv_obj_align(s_view.humidity_arc, LV_ALIGN_CENTER, 78, -2);

    s_view.temp_value = make_label(screen, &lv_font_montserrat_24, lv_color_hex(0xF4F7FB));
    lv_obj_align_to(s_view.temp_value, s_view.temp_arc, LV_ALIGN_CENTER, 0, -6);

    s_view.humidity_value = make_label(screen, &lv_font_montserrat_24, lv_color_hex(0xF4F7FB));
    lv_obj_align_to(s_view.humidity_value, s_view.humidity_arc, LV_ALIGN_CENTER, 0, -6);

    s_view.temp_dot = make_dot(screen, 18);
    lv_obj_align_to(s_view.temp_dot, s_view.temp_arc, LV_ALIGN_CENTER, 0, 46);

    s_view.humidity_dot = make_dot(screen, 18);
    lv_obj_align_to(s_view.humidity_dot, s_view.humidity_arc, LV_ALIGN_CENTER, 0, 46);

    s_view.state = make_label(screen, &lv_font_montserrat_14, lv_color_hex(0x98A2B3));
    lv_obj_align(s_view.state, LV_ALIGN_BOTTOM_MID, 0, -58);

    int32_t start_x = -((CONFIG_PAPILLON_NEST_MAX_DEVICES - 1) * 22) / 2;
    for (uint8_t i = 0; i < CONFIG_PAPILLON_NEST_MAX_DEVICES; ++i) {
        s_view.slot_dots[i] = make_dot(screen, 10);
        lv_obj_align(s_view.slot_dots[i], LV_ALIGN_BOTTOM_MID, start_x + i * 22, -36);
    }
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
    lv_label_set_text(s_view.state, "scanning");
    lv_label_set_text(s_view.temp_value, "--");
    lv_label_set_text(s_view.humidity_value, "--");
    lv_arc_set_value(s_view.temp_arc, 0);
    lv_arc_set_value(s_view.humidity_arc, 0);
    lv_obj_set_style_arc_color(s_view.temp_arc, lv_color_hex(0x313846), LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_view.humidity_arc, lv_color_hex(0x313846), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_view.temp_dot, lv_color_hex(0x313846), 0);
    lv_obj_set_style_bg_color(s_view.humidity_dot, lv_color_hex(0x313846), 0);

    for (uint8_t i = 0; i < CONFIG_PAPILLON_NEST_MAX_DEVICES; ++i) {
        set_slot_dot(s_view.slot_dots[i], false, false, false, false, lv_color_hex(0x313846));
    }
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
        lv_label_set_text(s_view.state, state_name(device->state));
        lv_label_set_text(s_view.temp_value, "--");
        lv_label_set_text(s_view.humidity_value, "--");
        lv_arc_set_value(s_view.temp_arc, 0);
        lv_arc_set_value(s_view.humidity_arc, 0);
        lv_obj_set_style_arc_color(s_view.temp_arc, lv_color_hex(0x313846), LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(s_view.humidity_arc, lv_color_hex(0x313846), LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(s_view.temp_dot, lv_color_hex(0x313846), 0);
        lv_obj_set_style_bg_color(s_view.humidity_dot, lv_color_hex(0x313846), 0);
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
    render_current();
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
