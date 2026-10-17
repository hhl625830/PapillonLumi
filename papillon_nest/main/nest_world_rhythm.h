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
 * V3.1: WHAT THIS WORLD DECIDES AND WHAT IT DOES NOT
 * ------------------------------------------------------------------
 * It decides nothing. V3.1 moved every judgement about "what is happening" into
 * nest_rhythm_phase (L2), and every judgement about where a butterfly is into
 * nest_rhythm_flight and nest_rhythm_orbit (L1). This file reads their outputs
 * and writes LVGL styles. That split is not tidiness: three state machines
 * deciding the same question from the same energy disagree with each other, and
 * the disagreement shows on the glass.
 *
 * Three objects, two roles at the centre (T29 §2.1):
 *   - the COLOUR butterfly is the default occupant of the centre seat and the
 *     one that flies when there is music;
 *   - the CORE WHITE butterfly is the guardian that holds the seat while the
 *     colour one is away. It is not a permanent resident - it appears when the
 *     colour butterfly leaves and yields when it comes back.
 *   - nine WHITE butterflies around them.
 *
 * HOLD is gone (T31 §3): both the 3 s exit and the 5 s ending ritual. Page
 * changes are swipes. The API that used to exist here is deleted rather than
 * left unreferenced, because an unreferenced exit path is a path someone will
 * wire back up.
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
#include "nest_rhythm_flight.h"
#include "nest_rhythm_orbit.h"
#include "nest_rhythm_phase.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Manual §8.6, verbatim order. EXIT is a transition, not a resting place: it is
 * entered for one beat of the handover and then the page is left.
 *
 * V3.1 keeps this enum as the LOG and legacy-render vocabulary while the L2
 * arbiter (nest_rhythm_phase.h) owns the product semantics. Renaming it now
 * would break every serial script that greps these names; the mapping lives in
 * nest_world_rhythm.c and both are logged every time the state changes. */
typedef enum {
    NEST_RHYTHM_STATE_IDLE = 0,
    NEST_RHYTHM_STATE_LISTENING,
    NEST_RHYTHM_STATE_BEAT,
    NEST_RHYTHM_STATE_RESONANCE,
    NEST_RHYTHM_STATE_EXIT,
} nest_rhythm_state_t;

#define NEST_RHYTHM_NUMBER_MIN 1  /* §8.5: 01 */
#define NEST_RHYTHM_NUMBER_MAX 9  /* §8.5: 09 */

/* Manual §8.5.2 ⑤: the fly-in is 900 ms. Not a new number - the manual froze
 * it, so reusing it is the only way the three-state butterfly (grey -> arriving
 * -> white) does not invent a fourth timing. */
#define NEST_RHYTHM_FLY_IN_MS 900

extern const lv_image_dsc_t butterfly_color;
extern const lv_image_dsc_t butterfly_white;

/* Build the world inside `parent` (the RHYTHM page container). Call once from
 * nest_ui while the LVGL lock is free; the private timer starts paused so an
 * off-screen world costs nothing. */
void nest_world_rhythm_create(lv_obj_t *parent);

/* Page manager hooks: the timer only runs while the world is on screen.
 *
 * Entering does NOT restart the room. T29 §7.5: leaving freezes and coming back
 * continues the same space - the drift clock, the AGC calibration and the
 * butterflies' positions all survive a page change. Resetting them on entry is
 * what made "continue" impossible. */
void nest_world_rhythm_enter(void);
void nest_world_rhythm_exit(void);

/* T29 §23.2. What a tap does depends on who is in the centre seat:
 *   - colour butterfly at home (no music) -> it shivers once, and nothing else
 *     changes state;
 *   - core white (music playing)          -> one faster heartbeat;
 *   - the flying colour butterfly         -> nothing. Being able to "catch" it
 *     would make it a game character;
 *   - a white butterfly                   -> nothing. It is a galaxy, not a
 *     button;
 *   - anywhere else                       -> nothing, except that a tap while
 *     the microphone is down asks for the microphone again (§8.6 requires an
 *     active retry to exist). */
void nest_world_rhythm_disturb(uint16_t x, uint16_t y);

/* T42 (2026-10-17) · tilt play, "no butterfly connected" only.
 *
 * This world never decides WHEN tilt play is allowed - the app does, because
 * "is a wing peripheral connected" is not this world's to answer. It is handed
 * a lean vector in permille (+-1000) and adds it to wherever the flight model
 * put the colour butterfly, clamped to the safe circle.
 *
 * Safe to call from the app task: it writes two int16 and nothing else. */
void nest_world_rhythm_set_tilt(int16_t x_permille, int16_t y_permille);

/* Beat seam. Copies the frame in; the world's own timer consumes it on the LVGL
 * task. Safe to call from the capture task. */
void nest_world_rhythm_set_frame(const nest_beat_frame_t *frame);

/* Current legacy state, for the serial log (T11 acceptance wants the five
 * states observable without relying on the screen). */
nest_rhythm_state_t nest_world_rhythm_state(void);
const char *nest_world_rhythm_state_name(void);

/* The V3.1 arbiter's state, for the serial log. This is the one that says what
 * the room is actually doing. */
nest_rhythm_phase_state_t nest_world_rhythm_phase_state(void);

/* §8.1 numbering as the manual writes it: two digits, zero padded. Out-of-range
 * values clamp rather than returning an empty string, so a caller can always
 * format without a validity branch. Writes at most 3 bytes plus NUL. */
void nest_world_rhythm_format_number(uint8_t number_1_based, char *out, size_t out_size);

/* Latest semantic response for the butterflies. Returns false before the first
 * frame arrives, so a caller can tell "nothing heard yet" from "silent room". */
bool nest_world_rhythm_response(butterfly_response_t *out);

#ifdef __cplusplus
}
#endif
