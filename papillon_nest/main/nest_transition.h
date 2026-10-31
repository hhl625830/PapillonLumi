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
/* Restored to 260 on 2026-10-31 (T51 review,主理人裁定 A).
 *
 * It had drifted to 200 in e00abb1 (T43/T44/T45, the switch from zoom to a
 * horizontal slide) while this comment, scripts/test_nest_transition.c and
 * T45's own acceptance note (§"切页观感: 260 ms 内应明显比 zoom 版跟手") all
 * still said 260 - so 200 was the outlier, not the spec. The original design
 * was sized around 260: the since-removed EXIT_MS 156 and ENTRY_START_MS 104
 * were 60 % and 40 % of it.
 *
 * Do NOT shorten this for "snappiness" without moving the comment, the test and
 * T45's criterion together - a lone constant edit is what silently broke the
 * suite for the whole period it sat at 200. */
#define NEST_TRANSITION_DURATION_MS 260
#define NEST_TRANSITION_COOLDOWN_MS 80

/* T6, revised 2026-10-18 (was a zoom): the pages TRANSLATE horizontally.
 *
 * A zoom kept both 360x360 layers inside the viewport for the entire run, so
 * every animation frame painted two complete screens - and the outgoing one was
 * hidden behind the arriving page's 1.04 scale anyway, i.e. half the pixels
 * were drawn and then overdrawn. A slide leaves all but a strip of each page
 * outside the panel, where LVGL clips it: one screen of pixels per frame
 * instead of two, and an integer translation instead of scale resampling.
 * This is the single biggest term in how smooth a page change feels, because
 * the panel is on an 80 MHz SPI link where a full 360x360x2 frame costs ~26 ms.
 *
 * Both page layers stay fully opaque throughout, as they did: blending two
 * different scenes reads as a ghost. The alpha query therefore reports layer
 * visibility, not an animated fade. */
#define NEST_TRANSITION_SLIDE_PX 360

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

/* T6: what the UI should paint for one page right now. offset_x is the page's
 * x position in screen coordinates: 0 at rest, +-SLIDE_PX entirely off-screen.
 * The two participants always sit edge to edge, so between them they cover the
 * panel exactly - there is no gap for a background rim to show through. */
int16_t nest_transition_offset_x(nest_page_t page);
uint8_t nest_transition_opacity(nest_page_t page);

const transition_context_t *nest_transition_context(void);

/* Progress of the current transition, 0..1000 permille. */
int16_t nest_transition_progress_permille(void);

#ifdef __cplusplus
}
#endif
