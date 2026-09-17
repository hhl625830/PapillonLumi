#pragma once

#include <stdint.h>

#include "nest_device_store.h"
#include "nest_papillon_protocol.h"
#include "nest_page_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The world list lives in nest_page_state.h (L1) so the page manager, the UI
 * and every future nest_world_* share one definition. Do not redeclare a
 * second page enum here. */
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
/* Page state is owned by nest_page_manager (L4); these are the render hooks it
 * drives. Anything that wants to switch worlds must go through the manager. */
nest_page_t nest_ui_get_page(void);
void nest_ui_set_page(nest_page_t page);

/* COLOR is no longer a world: the palette and the brightness ring live on a
 * cross-screen overlay so the same controls stay reachable from any world. */
bool nest_ui_color_overlay_visible(void);
void nest_ui_set_color_overlay(bool visible);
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
