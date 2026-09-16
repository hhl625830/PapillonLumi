/* Papillon sunrise/sunset autonomous scheduler.
 *
 * The butterfly has no battery-backed RTC, so it cannot keep time across a
 * reboot on its own. The mini program pushes the current Unix epoch (plus the
 * day's sunrise/sunset local times) every time a butterfly is first connected.
 * We seed a "soft clock" from that epoch and advance it with the high-resolution
 * esp_timer, then compare the local wall-clock time (in the configured TZ) against
 * the configured event times. When the local time crosses sunrise or sunset (and
 * that event has not already played today) we ask app_main to switch into the
 * matching effect mode. The effect renderer itself reverts to the default mode
 * once the ramp finishes (see check_sun_effect_timeout), so the butterfly returns
 * to its idle look after the show with no extra logic here.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "papillon_ble.h" /* papillon_ble_mode_t */

#ifdef __cplusplus
extern "C" {
#endif

/* Load persisted sunrise/sunset times + soft clock base from NVS. Call once at
 * boot, before the render/idle tasks start. Safe to call even when nothing has
 * ever been configured. */
void papillon_sun_schedule_init(void);

/* Configure the local sunrise/sunset times (24h) and (re)seed the device soft
 * clock from the supplied Unix epoch seconds. Persists everything to NVS. Times
 * are rejected if out of range; the clock is only updated when epoch is sane. */
void papillon_sun_schedule_set(uint8_t sunrise_h, uint8_t sunrise_m,
                               uint8_t sunset_h,  uint8_t sunset_m,
                               uint32_t epoch_utc);

/* Called periodically (cheap). Returns the mode to switch into when the local
 * time has just crossed a configured event and it has not yet played today:
 * PAPILLON_BLE_MODE_SUNRISE, PAPILLON_BLE_MODE_SUNSET, or 0 for "nothing". */
papillon_ble_mode_t papillon_sun_schedule_check(void);

/* True once valid sunrise/sunset times have been configured at least once. */
bool papillon_sun_schedule_has_times(void);

/* ---------------------------------------------------------------------------
 * Clock + day-phase query API (added for the day/night sleep scheduler)
 * ------------------------------------------------------------------------ */

/* Where the local wall clock currently sits relative to sunrise/sunset.
 *
 * The three known phases tile the whole 24 h day with no gaps, and the
 * boundaries are computed modulo 1440 so a sunrise at 00:20 or a sunset at
 * 23:50 wrap correctly:
 *
 *   [sunrise,          sunset)          -> DAY
 *   [sunrise - N,      sunrise)         -> PREDAWN   (N = predawn_minutes)
 *   [sunset,           sunrise - N)     -> NIGHT
 *
 * UNKNOWN means "we do not trust the clock", which is the state right after a
 * cold boot before the phone has pushed an epoch, and also the state when no
 * sunrise/sunset times were ever configured. Callers must treat UNKNOWN as
 * "do not make any sleep decision" — see papillon_daynight.c. */
typedef enum {
    PAPILLON_SUN_PHASE_UNKNOWN = 0,
    PAPILLON_SUN_PHASE_NIGHT,
    PAPILLON_SUN_PHASE_PREDAWN,
    PAPILLON_SUN_PHASE_DAY,
} papillon_sun_phase_t;

/* (Re)seed the soft clock from the supplied Unix epoch seconds, without
 * touching the configured sunrise/sunset times. This is the "phone just
 * connected, calibrate me" entry point: the 0x23 SET_SUN_TIMES frame always
 * carries an epoch, so the mini program re-pushing it on every connect is all
 * it takes to keep the device clock honest. Persists to NVS and marks the
 * clock fresh. */
void papillon_sun_schedule_set_clock(uint32_t epoch_utc);

/* True when the soft clock has ever been seeded (including from NVS at boot).
 * Good enough to fire sunrise/sunset effects. */
bool papillon_sun_schedule_clock_set(void);

/* True only when the clock was seeded *during this power cycle* by the phone.
 *
 * A persisted epoch survives a reboot, but the wall-clock time that elapsed
 * while the device was off does not — so after a reboot the soft clock is
 * always behind by the outage duration, and we have no way to measure it.
 * Anything that must not misfire on a stale clock (deciding it is night and
 * safe to sleep, for instance) has to gate on this instead of clock_set(). */
bool papillon_sun_schedule_clock_fresh(void);

/* Minute-of-day (0..1439) in the configured timezone, or -1 when the clock is
 * not usable. Provided for logging and for the OTA/phone status path. */
int papillon_sun_schedule_local_minute(void);

/* Minutes until the next sunrise, 1..1440, or -1 when unknown. This is the
 * only number the deep-sleep wakeup timer needs, so it lives here next to the
 * phase logic that computes it the same way. */
int papillon_sun_schedule_minutes_until_sunrise(void);

/* Current day phase, or UNKNOWN when the clock or the times are unusable.
 * `predawn_minutes` is the size of the pre-dawn wake window before sunrise;
 * pass 0 to disable the PREDAWN phase entirely. */
papillon_sun_phase_t papillon_sun_schedule_phase(uint16_t predawn_minutes);

/* Periodic housekeeping from a low-priority task. Rewrites the current epoch
 * back to NVS every CONFIG_PAPILLON_CLOCK_PERSIST_MINUTES so a sudden power
 * loss costs at most that much clock, instead of the whole uptime. Cheap: it
 * does nothing at all until the interval expires and the clock is set. */
void papillon_sun_schedule_tick(uint32_t elapsed_ms);

#ifdef __cplusplus
}
#endif
