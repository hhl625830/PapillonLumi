#pragma once

/* L3 UI / WORLD: RHYTHM - "the room's own pulse, shared with the butterflies".
 *
 * Manual §8 is the whole of this world, and §8.1 is emphatic about ownership:
 * listening, beat analysis, butterfly connection, count, numbering 01-09,
 * connection confirmation, joint rhythm and the 1 -> 2 -> many join sequence
 * ALL belong to Screen 5 and to nothing else. Screen 1 does not own them.
 *
 * Layer rules, inherited from the architecture and not negotiable here:
 *   - the world produces a butterfly_response_t and hands it to nest_effect (L2),
 *     which owns translation, throttling and transport. No BLE, no ESP-NOW.
 *   - no LVGL object is ever held across a transport call.
 *
 * ------------------------------------------------------------------
 * WHAT IS FROZEN AND WHAT IS NOT
 * ------------------------------------------------------------------
 * Frozen by the manual and implemented as specified:
 *   §8.6  the five technical states IDLE / LISTENING / BEAT / RESONANCE / EXIT
 *   §8.5  numbering 01-09
 *   §8.4  1 butterfly = BLE unicast, 2-9 = ESP-NOW broadcast
 *   §8.7  TAP interrupts the resonance and re-focuses; it is not a device command
 *   §8.8  HOLD 3 s leaves for MUSIC with MIC OFF / Beat OFF / radio off / SD back
 *   §8.8  HOLD 5 s is a separate ending ritual, NOT an ordinary exit
 *
 * NOT frozen - §19.2 H4 explicitly defers these until prototype measurement:
 *   the energy -> visual curve, the visual response to an onset, the BPM and
 *   phase mapping, the 1/2/9 spatial distribution, the resonance animation.
 *
 * Every one of those is a named constant in nest_world_rhythm.c under the H4
 * banner, so the later tuning pass is a table edit rather than a rewrite, and
 * so nobody can mistake a guess for a specification. The defaults here are
 * placeholders chosen to be *legible*, not to be correct.
 *
 * ------------------------------------------------------------------
 * WHY THE BEAT INPUT IS INJECTABLE
 * ------------------------------------------------------------------
 * H1 is still open (docs/PLAN/H1_H2_硬件门禁结论_2026-09-19.md §2): the net
 * I2S0DIN sits on IO47 while the firmware drives IO47 as playback DOUT, so the
 * record direction has not been settled with a logic analyser. There is
 * therefore no PCM to feed a real detector yet.
 *
 * Rather than fake a tempo inside this file - which would bake a guessed
 * rhythm into the one module whose entire job is to report the truth about
 * rhythm - the world takes its beat frames from outside. nest_world_rhythm_set_frame()
 * is the seam. When H1 closes, batch 2 points an I2S read callback at
 * nest_beat_push_pcm() and this world's timer starts pulling real frames; the
 * synthetic source is compiled out at that point and no rendering code changes.
 *
 * Threading: every entry point runs on the LVGL task with the lock held, like
 * nest_world_nature. The frame setter is the exception - it is called from the
 * beat producer - so it only writes a plain struct and the private timer picks
 * it up, which keeps the LVGL lock off the capture path.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"
#include "nest_beat.h"
#include "nest_response.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Manual §8.6, verbatim order. EXIT is a transition, not a resting place: it is
 * entered for one beat of the handover and then the page is left. */
typedef enum {
    NEST_RHYTHM_STATE_IDLE = 0,
    NEST_RHYTHM_STATE_LISTENING,
    NEST_RHYTHM_STATE_BEAT,
    NEST_RHYTHM_STATE_RESONANCE,
    NEST_RHYTHM_STATE_EXIT,
} nest_rhythm_state_t;

#define NEST_RHYTHM_NUMBER_MIN 1  /* §8.5: 01 */
#define NEST_RHYTHM_NUMBER_MAX 9  /* §8.5: 09 */

/* The butterflies. Both are generated assets already compiled into the firmware
 * by nest_ui.c, which includes their .c files as translation units - so they
 * are DECLARED here rather than included, because including a second time would
 * define the same descriptor in two objects and the link would fail on a
 * duplicate symbol.
 *
 * butterfly_color is 200x200, butterfly_white is 128x128, both ARGB8888 (see
 * the generated descriptors under main/assets). */
extern const lv_image_dsc_t butterfly_color;
extern const lv_image_dsc_t butterfly_white;

/* Build the world inside `parent` (the RHYTHM page container). Call once from
 * nest_ui while the LVGL lock is free; the private timer starts paused so an
 * off-screen world costs nothing. */
void nest_world_rhythm_create(lv_obj_t *parent);

/* Page manager hooks: the timer only runs while the world is on screen.
 * Entering starts listening, leaving stops it and releases the beat. */
void nest_world_rhythm_enter(void);
void nest_world_rhythm_exit(void);

/* Manual §8.7: a tap breaks the current resonance and re-focuses. It is
 * explicitly not a device command, so this does not reach nest_effect. */
void nest_world_rhythm_disturb(uint16_t x, uint16_t y);

/* Manual §8.8 HOLD 3 s. The press has to be timed here rather than taken from
 * the touch driver, because the existing LONG_PRESS event is a 700 ms release
 * and this needs three seconds of *held* time with visible progress in between.
 *
 * The split is deliberate: app_main owns the press geometry (it already
 * distinguishes a tap from a swipe by how far the finger travelled) and calls
 * hold_begin / hold_end around it, then asks hold(held_ms) when the finger comes
 * up. Returns true when the three seconds completed and the caller should leave
 * for MUSIC. */
void nest_world_rhythm_hold_begin(void);
void nest_world_rhythm_hold_end(void);
bool nest_world_rhythm_hold(uint32_t held_ms);

/* Beat seam. Copies the frame in; the world's own timer consumes it on the LVGL
 * task. Safe to call from the capture task. */
void nest_world_rhythm_set_frame(const nest_beat_frame_t *frame);

/* Current technical state, for the serial log (T11 acceptance wants the five
 * states observable without relying on the screen). */
nest_rhythm_state_t nest_world_rhythm_state(void);
const char *nest_world_rhythm_state_name(void);

/* §8.1 numbering as the manual writes it: two digits, zero padded. Out-of-range
 * values clamp rather than returning an empty string, so a caller can always
 * format without a validity branch. Writes at most 3 bytes plus NUL. */
void nest_world_rhythm_format_number(uint8_t number_1_based, char *out, size_t out_size);

/* True once per completed HOLD 3 s, and the caller is expected to act on it by
 * leaving for MUSIC through the page manager.
 *
 * This exists instead of a page call because a world is L3 and the page manager
 * is L4: reaching upward would invert the layering. The flag is also what keeps
 * the response release and the page change ordered - the world releases the
 * butterflies, then app_main changes the page, on the same task. */
bool nest_world_rhythm_take_exit_request(void);

/* Latest semantic response for the butterflies. Returns false before the first
 * frame arrives, so a caller can tell "nothing heard yet" from "silent room". */
bool nest_world_rhythm_response(butterfly_response_t *out);

#ifdef __cplusplus
}
#endif
