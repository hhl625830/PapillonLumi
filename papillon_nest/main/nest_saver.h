#pragma once

/* L2 SERVICE: screensaver arbitration (S1-S6, manual §10.7).
 *
 * The saver owns nothing but timers: it never touches the display and never
 * turns the panel off - "screensaver" here means "the UI paints one sleeping
 * butterfly", which is exactly why RHYTHM must not join in (S1: a black veil
 * would hide the fact that the microphone is listening).
 *
 * Rules implemented:
 *  S1  TIME / COSMOS / NATURE / MUSIC sleep; RHYTHM never does.
 *  S2  Each page times itself. Leaving a page clears it, entering starts it,
 *      any input resets the current page.
 *  S4  nest_saver_suspend(true) freezes timers (provisioning, H5-a); a state
 *      change that must be shown calls nest_saver_wake() first.
 *  S5  The saver only reports "asleep"; the breathing butterfly is UI work.
 *  S6  Nothing here touches playback: MUSIC keeps playing while asleep.
 */

#include <stdbool.h>
#include <stdint.h>

#include "nest_page_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* S2: five minutes of stillness (V3.0 manual §10.7 S2).
 *
 * Tunable ONLY via CONFIG_PAPILLON_NEST_SAVER_IDLE_MS, because bench runs
 * cannot afford five minutes of stillness per case while hard-editing this
 * constant is exactly how a test value ships to production. The product number
 * itself stays in sync with the manual; see Kconfig.projbuild for how to dial
 * it down locally.
 *
 * The fallback must equal the Kconfig default: every host test builds without a
 * generated sdkconfig header and asserts the five-minute figure (200 s awake,
 * 301 s asleep, elapsed 200000 ms). Let the two drift and the firmware and its
 * tests silently disagree about what "idle" means.
 */
#ifndef CONFIG_PAPILLON_NEST_SAVER_IDLE_MS
#define CONFIG_PAPILLON_NEST_SAVER_IDLE_MS (5u * 60u * 1000u)
#endif
#define NEST_SAVER_IDLE_MS ((uint32_t)(CONFIG_PAPILLON_NEST_SAVER_IDLE_MS))

void nest_saver_init(void);

/* Call when the foreground world changes. */
void nest_saver_notify_page(nest_page_t page);

/* Call for every user input (touch, gesture, control). */
void nest_saver_notify_input(void);

/* S4: freeze / unfreeze the timers. */
void nest_saver_suspend(bool suspended);

/* Wake now (S4: state changes are shown awake, not behind the veil). */
void nest_saver_wake(void);

/* Advance the clock. Returns true when the asleep state changed during this
 * tick, so the caller only touches the UI on an edge. */
bool nest_saver_tick(uint32_t dt_ms);

bool nest_saver_active(void);
bool nest_saver_suspended(void);

/* Elapsed idle time of a page, for diagnostics and tests. */
uint32_t nest_saver_elapsed_ms(nest_page_t page);

#ifdef __cplusplus
}
#endif
