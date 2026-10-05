/* Papillon day/night schedule — should the butterfly be awake right now?
 *
 * The butterfly runs its own soft clock (papillon_sun_schedule.c) and decides
 * from local sunrise/sunset whether it is day or night. At night it is allowed
 * to go quiet: after a configurable period with no state change and no peer
 * attached (mini program over BLE, or the nest terminal over ESP-NOW) it turns
 * the LEDs off and stops burning current on them. It wakes again either when a
 * peer attaches, or on its own at a configurable window before sunrise.
 *
 * What this module deliberately does NOT do:
 *
 *   - It never writes mode/color/brightness. That stays with cmd_task, the
 *     single writer of the state domain (V43.2 boundary). This module only
 *     *answers* "wake" or "sleep"; app_main performs the set_mode().
 *   - It never decides *what* to render. It only clamps brightness during the
 *     pre-dawn window, through the renderer's own cap API.
 *   - It never sleeps the CPU by default. Turning the LEDs off removes ~95% of
 *     the board's load; the deep-sleep path is behind an explicit Kconfig
 *     because it needs hardware this board does not have yet (see below).
 *
 * Why the default "sleep" is only "lights out":
 *   ESP32-C3 here runs CONFIG_RTC_CLK_SRC_INT_RC — there is no external
 *   32.768 kHz crystal, so the only clock that survives deep sleep is the
 *   internal RC at roughly ±5%. Over an 8-hour night that is tens of minutes
 *   of wakeup error, and while the chip is in deep sleep the radio is off, so
 *   the phone cannot reach the device at all. Keeping the CPU up costs a few
 *   tens of mA against ~500 mA of LEDs, and it keeps esp_timer running so the
 *   soft clock stays accurate to a couple of seconds per day.
 *
 * Deep sleep is wired but disabled (PAPILLON_NIGHT_DEEP_SLEEP). Enabling it on
 * this hardware trades away phone reachability and adds wakeup error; it only
 * makes sense once an external 32 kHz crystal and a wake source (button or
 * charge-detect GPIO — board_config.h currently defines neither) exist.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "papillon_ble.h" /* papillon_ble_mode_t */

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PAPILLON_DN_UNKNOWN = 0, /* clock not trustworthy — no sleep decisions */
    PAPILLON_DN_DAY,
    PAPILLON_DN_NIGHT,
    PAPILLON_DN_ASLEEP,
} papillon_daynight_phase_t;

typedef enum {
    PAPILLON_DN_ACT_NONE = 0,
    PAPILLON_DN_ACT_WAKE,  /* leave the quiet state, restore the saved mode */
    PAPILLON_DN_ACT_SLEEP, /* save the current mode and go dark */
} papillon_daynight_action_t;

/* Call once at boot after papillon_sun_schedule_init(). No threads, no
 * allocation: every decision is made synchronously in tick(). */
void papillon_daynight_init(void);

/* Periodic decision point. Call from a low-priority task about once a second;
 * `elapsed_ms` is the real interval since the previous call.
 *
 * `peer_connected` must be true when either the mini program (BLE) or the nest
 * terminal (ESP-NOW) is attached — a connected peer means the user is right
 * there, so the device must never go quiet underneath them.
 *
 * Returns the one action the caller should take on the state domain, or NONE.
 * The returned action is edge-triggered: it is produced once, on the tick
 * where the condition first becomes true, not on every tick while it holds. */
papillon_daynight_action_t papillon_daynight_tick(uint32_t elapsed_ms, bool peer_connected);

/* Record that a human did something: any BLE command, or a peer attaching.
 * Resets the night quiet timer and wakes the device if it was asleep. Safe to
 * call from any task context. */
void papillon_daynight_notify_activity(void);

/* Mode to restore on wake — captured at the moment the device went to sleep.
 * Only meaningful after a PAPILLON_DN_ACT_WAKE has been returned. */
papillon_ble_mode_t papillon_daynight_resume_mode(void);

papillon_daynight_phase_t papillon_daynight_phase(void);
bool papillon_daynight_is_asleep(void);

/* Current phase as a printable string ("day" / "night" / "asleep" /
 * "unknown"). For log lines only — never branch on the text. */
const char *papillon_daynight_phase_name(void);

/* Actually put the chip into the configured sleep state. Called by app_main
 * after it has turned the LEDs off and flushed the status notify, so the phone
 * receives the "I am going dark" status before the radio disappears.
 *
 * With the default configuration this is a no-op and returns ESP_OK: the
 * device stays connectable and the soft clock keeps running. Under
 * PAPILLON_NIGHT_DEEP_SLEEP it arms the RTC timer for the pre-dawn window and
 * does not return. */
esp_err_t papillon_daynight_arm_sleep(void);

#ifdef __cplusplus
}
#endif
