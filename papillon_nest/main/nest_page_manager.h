#pragma once

/* L4 APP: the single entry point for world switching.
 *
 * Nothing outside this module is allowed to move the UI to another world:
 * `app_main` reports gestures, the manager decides, `nest_ui` renders.
 */

#include <stdbool.h>
#include <stdint.h>

#include "nest_page_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Adopt whatever world nest_ui already shows. Call once after nest_ui_init(). */
void nest_page_manager_init(void);

/* Current world. This is the authoritative page state for the app layer. */
nest_page_t nest_page_manager_get_page(void);

/* Step to the neighbouring world. `direction` > 0 moves forward through the
 * world list, < 0 backward. The list is linear (N5), so this returns false at
 * the two edges. Equivalent to request_next_ex(dir, NULL). */
bool nest_page_manager_request_next(int8_t direction);

/* N5 (§10.6): the world list is linear and does not wrap, so stepping past
 * either end is not a switch. Returns false at the two edges - the caller gives
 * the single edge rebound. `direction` > 0 moves forward through the world
 * list, < 0 backward. */
bool nest_page_manager_can_step(int8_t direction);

/* Same as above but carrying the seven-field T1 transition context. Returns
 * false (and changes nothing) when the step would leave the list. Pass NULL for
 * a keyboard/menu style switch with no gesture attached. */
bool nest_page_manager_request_next_ex(int8_t direction, const transition_context_t *gesture);

/* Jump straight to a world. Returns false if `page` is out of range. */
bool nest_page_manager_request_page(nest_page_t page);

/* T3: cancel the switch that is running by unwinding it back to the page it
 * started from. Returns false when there is nothing to cancel, or when the run
 * is already past its first half - past that point the switch completes. */
bool nest_page_manager_reverse(void);

/* Read-only view of the last transition, for the future animation engine. */
const transition_context_t *nest_page_manager_context(void);

/* "TIME" / "COSMOS" / ... - logging and placeholder copy only. */
const char *nest_page_name(nest_page_t page);

#ifdef __cplusplus
}
#endif
