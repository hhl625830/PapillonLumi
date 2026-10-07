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

/* T2: 260 ms total, ease-out. T3: the cancel window is the first half of the
 * run, counted on elapsed time. T4: 80 ms cooldown.
 *
 * T3's boundary is measured in time, not in eased progress, and that is a
 * revision of §10.9. Ease-out is front-loaded: it crosses half its travel 54 ms
 * into the 260 ms. nest_gesture emits a page step only on release, so a reverse
 * gesture cannot arrive inside a 54 ms window - the feature would never fire.
 * Half the time is 130 ms, which a deliberate reverse flick does reach.
 * NEST_TRANSITION_REVERSE_BOUNDARY_PERMILLE (500) stays the half marker. */
#define NEST_TRANSITION_DURATION_MS 260
#define NEST_TRANSITION_COOLDOWN_MS 80
/* T6: the exit zoom spans the first 60% of the run. Both page layers remain
 * opaque while the zoom runs; page-level alpha blending made different scenes
 * overlap as a visible ghost. The alpha query therefore only reports layer
 * visibility, not an animated fade. */
#define NEST_TRANSITION_EXIT_MS 156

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

/* T3: cancel a running switch. The clock unwinds towards where it started
 * rather than restarting in the other direction, so progress and zoom retrace
 * instead of jumping; from_page and to_page keep their roles, and the caller
 * puts the logical page back on from_page itself. Returns false when
 * there is nothing to cancel or the run is already past the window. */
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
