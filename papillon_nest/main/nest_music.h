#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NEST_MUSIC_CONTROL_NONE = 0,
    NEST_MUSIC_CONTROL_PREV,
    NEST_MUSIC_CONTROL_PLAY_TOGGLE,
    NEST_MUSIC_CONTROL_NEXT,
    NEST_MUSIC_CONTROL_PLAYLIST,
} nest_music_control_t;

/* Build the music player page inside `parent` (a full-screen page panel).
 * The LVGL lock must already be held by the caller (nest_ui). */
void nest_music_create(lv_obj_t *parent);

/* Hit-test a touch point against the player controls.
 * The LVGL lock must already be held by the caller (nest_ui). */
nest_music_control_t nest_music_control_at(uint16_t x, uint16_t y);

/* Run a player control (prev / play-pause / next).
 * The LVGL lock must already be held by the caller (nest_ui). */
void nest_music_handle_control(nest_music_control_t control);

/* Handle MUSIC-only touch regions. Returns true when the event belongs to a
 * playlist or volume control and must not become a page gesture. */
bool nest_music_handle_touch(uint16_t x, uint16_t y, bool pressed);

/* Pause or resume the spectrum animation while the page is hidden or shown.
 * The user's play/pause state is preserved across visibility changes.
 * The LVGL lock must already be held by the caller (nest_ui). */
void nest_music_set_visible(bool visible);

#ifdef __cplusplus
}
#endif
