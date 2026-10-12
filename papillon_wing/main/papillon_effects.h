/* Papillon effect renderer.
 *
 * Owns the WS2812 frame buffers and every animation's phase state. Runtime
 * mode/color/brightness are consumed through papillon_runtime snapshots rather
 * than cross-module extern variables.
 *
 * Linkage note: s_current_led_a / s_current_led_b are now renderer-private
 * (static) state — every external reader goes through
 * papillon_effects_current_leds(). s_sun_transition_start_us is still
 * exported because app_main's timeout policy reads it directly. */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "board_config.h"
#include "butterfly_leds.h" /* rgb_t */
#include "papillon_ble.h"   /* papillon_ble_mode_t */

#ifdef __cplusplus
extern "C" {
#endif

/* Environment-alert wire flags (status packet [14]). Exported so app_main's
 * diagnostic log can decode env_alert_flags() without reaching into the
 * renderer's internal state. */
#define PAPILLON_ENV_ALERT_FLAG_TEMPERATURE_ACTIVE 0x01
#define PAPILLON_ENV_ALERT_FLAG_HUMIDITY_ACTIVE    0x02
#define PAPILLON_ENV_ALERT_FLAG_FAST_FLASH         0x04
#define PAPILLON_ENV_ALERT_FLAG_SENSOR_FAULT       0x08

/* Highlighted LED per wing, or 0xff when none. Read by
 * papillon_state_snapshot(); written only by the renderer. */
void papillon_effects_current_leds(uint8_t *led_a, uint8_t *led_b);

/* Wall-clock start of the current sunrise/sunset ramp, in microseconds.
 * Read by app_main's check_sun_effect_timeout(). */
extern int64_t s_sun_transition_start_us;

/* Hash the Wi-Fi STA MAC into a stable per-device wave phase offset. Call
 * once after ESP-NOW (Wi-Fi) is up. */
void init_wave_phase(void);

/* Reset every effect's animation phase to zero. Called on mode change. */
void reset_effect_phase(void);

/* Render and push the current frame to the strips. Called by the render
 * task and eagerly by command handlers that change colour stops. */
void render_current_mode(void);

/* Stretched animation cadence for the current mode, in ms. */
uint32_t frame_interval_ms(void);

/* Configured duration for the selected sunrise/sunset effect, in ms. */
uint32_t papillon_sun_effect_duration_ms(papillon_ble_mode_t mode);

/* Push a fresh music-energy sample (0-255) from the nest over ESP-NOW/BLE.
 * Pass 0 on entering MUSIC mode to reset the renderer's decay state. The
 * renderer decays energy to the floor when the stream stops. */
void papillon_effects_set_music_energy(uint8_t energy);

/* Ceiling on the effective brightness used while rendering, 0 = no ceiling.
 *
 * Set by the day/night scheduler for the pre-dawn window ("awake but very
 * dim"). It is mutually exclusive with the per-mode visibility floor — see
 * refresh_frame_brightness() in papillon_effects.c — because a floor and a
 * ceiling express opposite intents and applying both would let the floor win
 * every time. Not persisted, not reported to the phone: it is presentation
 * policy, not user state. */
void papillon_effects_set_brightness_cap(uint8_t cap);

/* Read back the ceiling above. Diagnostic only: the one-line snapshot the
 * command handler prints after applying a command needs it to tell "the user
 * asked for dark" apart from "the effect is broken". */
uint8_t papillon_effects_get_brightness_cap(void);

/* Drive the environment-alert state machine from the latest sensor reading.
 * Called by the idle task. */
void update_env_alert_state(void);

/* Bitfield of environment-alert flags for status packet [14]. */
uint8_t env_alert_flags(void);

/* Which alert ramp a colour-stop update targets. The two ramps (temperature
 * and humidity) are internal state of the renderer; callers select by enum
 * instead of handing over a raw array pointer. */
typedef enum {
    ENV_COLOR_STOP_TEMPERATURE = 0,
    ENV_COLOR_STOP_HUMIDITY,
} env_color_stop_target_t;

/* Update one colour stop on the temperature or humidity alert ramp.
 * Returns false on out-of-range index or non-monotonic bound; the caller
 * ACKs accordingly. */
bool set_env_color_stop(env_color_stop_target_t which, uint8_t index, int16_t upper_bound_x100, rgb_t color);

#ifdef __cplusplus
}
#endif
