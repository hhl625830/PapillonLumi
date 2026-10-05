#pragma once

/* L3 UI/WORLD: the transition clock behind T2-T6 (manual §10.9).
 *
 * This module owns "how far through the switch we are". It is deliberately free
 * of LVGL: it produces numbers (progress, weights, zoom, opacity) and the UI
 * applies them to whatever objects it owns. That keeps the whole timing
 * behaviour host-testable (scripts/test_nest_transition.c).
 *
 * T5 weights are *exposed*, not pushed: R5 forbids L2 from calling up, so the
 * L4/L3 caller reads nest_transition_weight() and hands it to
 * nest_effect_set_response_weight().
 */

#include <stdbool.h>
#include <stdint.h>

#include "nest_page_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* T2: 260 ms total, ease-out. T3: 0.5 reverse boundary. T4: 80 ms cooldown. */
#define NEST_TRANSITION_DURATION_MS 260
#define NEST_TRANSITION_COOLDOWN_MS 80
/* T6: the two halves overlap by ~40%, so each spans 60% of the total. */
#define NEST_TRANSITION_EXIT_MS 156
#define NEST_TRANSITION_ENTRY_START_MS 104

/* T6 zoom, in permille. */
#define NEST_TRANSITION_EXIT_ZOOM_PM 960
#define NEST_TRANSITION_ENTRY_ZOOM_PM 1040

void nest_transition_init(void);

/* Start a committed switch. */
void nest_transition_begin(nest_page_t from, nest_page_t to,
                           nest_transition_direction_t direction);

/* Advance the clock. Returns true while the transition is still running. */
bool nest_transition_tick(uint32_t dt_ms);

bool nest_transition_active(void);

/* T3: reverse a running transition (progress already past the boundary flips
 * the direction instead). Returns false when there is nothing to reverse. */
bool nest_transition_reverse(void);

/* T4: SETTLING locks TAP/HOLD; the 80 ms that follow ignore new presses. */
bool nest_transition_input_locked(void);

/* T5: crossfade weight in permille for one page. Non-participating pages get 0
 * while a transition runs, so two worlds never both emit at full strength. */
uint16_t nest_transition_weight(nest_page_t page);

/* T6: what the UI should paint for one page right now. */
uint16_t nest_transition_zoom_permille(nest_page_t page);
uint8_t nest_transition_opacity(nest_page_t page);

const transition_context_t *nest_transition_context(void);

/* Progress of the current transition, 0..1000 permille. */
int16_t nest_transition_progress_permille(void);

#ifdef __cplusplus
}
#endif
