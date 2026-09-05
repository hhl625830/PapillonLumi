#pragma once

#include <stdint.h>

#include "nest_device_store.h"
#include "nest_papillon_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NEST_UI_PAGE_ENV = 0,
    NEST_UI_PAGE_EFFECT,
    NEST_UI_PAGE_COLOR,
    NEST_UI_PAGE_MUSIC,
} nest_ui_page_t;

typedef enum {
    NEST_UI_CONTROL_NONE = 0,
    NEST_UI_CONTROL_BRIGHTNESS,
    NEST_UI_CONTROL_EFFECT,
    NEST_UI_CONTROL_HUE,
    NEST_UI_CONTROL_COLOR_SYNC,
    NEST_UI_CONTROL_MUSIC_PREV,
    NEST_UI_CONTROL_MUSIC_PLAY,
    NEST_UI_CONTROL_MUSIC_NEXT,
    NEST_UI_CONTROL_WIFI_CONFIG,
} nest_ui_control_t;

typedef struct {
    nest_papillon_command_id_t command_id;
    uint8_t mode;
} nest_ui_light_effect_t;

typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} nest_ui_light_color_t;

void nest_ui_init(void);
void nest_ui_show_boot(void);
void nest_ui_show_device_snapshot(void);
void nest_ui_on_device_updated(const nest_device_t *device);
nest_ui_page_t nest_ui_get_page(void);
void nest_ui_set_page(nest_ui_page_t page);
void nest_ui_next_page(int8_t direction);
nest_ui_control_t nest_ui_control_at(uint16_t x, uint16_t y, uint8_t *index);
uint8_t nest_ui_brightness_from_point(uint16_t x, uint16_t y);
uint8_t nest_ui_get_light_brightness(void);
void nest_ui_set_light_brightness(uint8_t brightness);
uint16_t nest_ui_hue_from_point(uint16_t x, uint16_t y);
uint16_t nest_ui_get_hue(void);
void nest_ui_set_hue(uint16_t hue);
void nest_ui_get_current_color(nest_ui_light_color_t *out);
void nest_ui_show_toast(const char *text);
void nest_ui_update_wifi_state(bool connected);
void nest_ui_handle_music_control(nest_ui_control_t control);
const nest_ui_light_effect_t *nest_ui_select_light_effect(uint8_t index);
const nest_ui_light_effect_t *nest_ui_select_next_light_effect(int8_t direction);

#ifdef __cplusplus
}
#endif
