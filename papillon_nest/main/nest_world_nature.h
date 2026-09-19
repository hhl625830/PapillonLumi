#pragma once

/* L3 UI / WORLD: NATURE - "a year that breathes" (manual SS6).
 *
 * Scope of this first cut (task T08 / Batch D):
 *   Layer A  Nature Field           implemented - light, colour temperature,
 *                                   particle density, spatial breathing
 *   Layer B  Life Motion            carried by the field drift direction only
 *   Layer C  Microseason Event      NOT implemented (T08 explicitly defers it)
 *   Layer D  Information Hint       NOT implemented - waits for the 20 missing
 *                                   glyphs (G14 / T14)
 *
 * The world never touches BLE or ESP-NOW: it produces a butterfly_response_t and
 * hands it to nest_effect, which owns translation, throttling and transport.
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

/* Page manager hooks: the timer only runs while the world is on screen. */
void nest_world_nature_enter(void);
void nest_world_nature_exit(void);

/* Manual SS6.10: a tap is a disturbance, not a menu. The field reacts and
 * settles back to the seasonal state on its own. */
void nest_world_nature_disturb(uint16_t x, uint16_t y);

/* Latest semantic response for the butterflies. Returns false before the first
 * successful season evaluation. */
bool nest_world_nature_response(butterfly_response_t *out);

#ifdef __cplusplus
}
#endif
