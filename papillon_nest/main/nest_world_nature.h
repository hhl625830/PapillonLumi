#pragma once

/* L3 UI / WORLD: NATURE - "a year that breathes" (manual SS6).
 *
 * Layer status:
 *   Layer A  Nature Field           implemented - light, colour temperature,
 *                                   particle density, spatial breathing
 *   Layer B  Life Motion            carried by the field drift direction only
 *   Layer C  Microseason Event      implemented for the four autumn-winter
 *                                   classes (CLEAR / RAIN / FALLING / DORMANT):
 *                                   a brief, missable departure of the field,
 *                                   minutes apart, ending back at rest and
 *                                   surfacing the hou name. The spring-summer
 *                                   four are absent, not approximated.
 *   Layer D  Information Hint       implemented (T16) - "惊蛰三候 · 鹰化为鸠",
 *                                   hidden by default, see the trigger rules in
 *                                   nest_world_nature.c
 *
 * The world never touches BLE or ESP-NOW: it produces a butterfly_response_t and
 * hands it to nest_effect, which owns translation, throttling and transport.
 *
 * Threading: every entry point below runs on the LVGL task (page manager, touch
 * dispatch timer) and may touch LVGL objects; call them with the LVGL lock held.
 */

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "nest_response.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Builds the field inside `parent` (the NATURE page container). Call once, from
 * nest_ui, while the LVGL lock is free; the internal 50 ms timer starts paused
 * so an off-screen world costs nothing. */
void nest_world_nature_create(lv_obj_t *parent);

/* Page manager hooks: the timer only runs while the world is on screen. Also
 * owns the "once per calendar day" trigger of the information hint. */
void nest_world_nature_enter(void);
void nest_world_nature_exit(void);

/* Manual SS6.10: a tap is a disturbance, not a menu. The field reacts and
 * settles back to the seasonal state on its own. Manual SS6.2 Layer D makes the
 * same tap an "Attention" trigger for the information hint. */
void nest_world_nature_disturb(uint16_t x, uint16_t y);

/* Latest semantic response for the butterflies. Returns false before the first
 * successful season evaluation. */
bool nest_world_nature_response(butterfly_response_t *out);

#ifdef __cplusplus
}
#endif
