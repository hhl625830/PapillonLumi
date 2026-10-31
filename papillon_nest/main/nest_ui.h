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
/* Manual §2.3 - the Wi-Fi icon is a four-state indicator, not a connected flag.
 * Deliberately its own enum rather than nest_wifi_state_t: the UI must not
 * depend on the Wi-Fi driver's state machine (architecture §9.7), so app_main
 * maps driver state -> visual state at the call site. */
typedef enum {
    NEST_UI_WIFI_UNPROVISIONED = 0, /* grey - factory fresh or credentials lost */
    /* C22: this used to read "grey + 0.5 Hz breathe", which quoted nothing in
     * the frozen manual. §4.1 H5-a freezes provisioning as amber 0xFF8C2B,
     * steady. */
    NEST_UI_WIFI_PROVISIONING,      /* amber 0xFF8C2B, steady (H5-a) */
    NEST_UI_WIFI_CONNECTED,         /* white */
    NEST_UI_WIFI_FAILED,            /* grey + red bang blinking for 30 s */
    /* T03A §2.3 (2026-10-05): credentials ARE in NVS, the device is simply not
     * associated because Wi-Fi is按需 (time sync only). Renders as grey - the
     * same pixels as UNPROVISIONED but a different meaning, which is exactly
     * why it is its own value: the tap behaviour forks on it. */
    NEST_UI_WIFI_PROVISIONED_OFFLINE,
} nest_ui_wifi_state_t;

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
/* Page state is owned by nest_page_manager (L4); these are the render hooks it
 * drives. Anything that wants to switch worlds must go through the manager. */
nest_page_t nest_ui_get_page(void);
void nest_ui_set_page(nest_page_t page);

/* T2/T6: paint one frame of the running world transition. nest_transition owns
 * the clock, app_main ticks it, and this applies the result to the two pages
 * involved. Call it while a transition runs and once more after it ends - the
 * final call is what hides the outgoing page and resets both pages' zoom and
 * opacity, so skipping it leaves the dial with two live worlds.
 *
 * Safe to call when nothing is running: that is the settle path. */
void nest_ui_apply_transition(void);
/* True while a post-transition reset frame is still pending because it could not
 * take the LVGL lock. The caller keeps calling nest_ui_apply_transition() until
 * this clears, so a page is never left parked at its slide offset. */
bool nest_ui_transition_reset_pending(void);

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
void nest_ui_update_wifi_state(nest_ui_wifi_state_t state);

/* Manual §2.6/§2.7: five minutes without input puts the dial to sleep and any
 * touch wakes it. Only the hands go - date, Wi-Fi icon and page dots stay, so
 * the dial still reads as a clock. The 400 ms figure is the fade, not a delay.
 *
 * Ownership: app_main owns the idle timer and decides when to call this; the UI
 * only knows how to render asleep vs awake. */
void nest_ui_set_screensaver(bool on);
bool nest_ui_screensaver_active(void);
/* Called from the LVGL task's touch dispatch. */
void nest_ui_handle_music_control(nest_ui_control_t control);
bool nest_ui_handle_music_touch(uint16_t x, uint16_t y, bool pressed);
const nest_ui_light_effect_t *nest_ui_select_light_effect(uint8_t index);
const nest_ui_light_effect_t *nest_ui_select_next_light_effect(int8_t direction);

#ifdef __cplusplus
}
#endif
