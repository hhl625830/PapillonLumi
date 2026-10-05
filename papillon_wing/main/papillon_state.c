/* Papillon state implementation.
 *
 * Bridges the app's runtime state (owned by app_main.c) and the BLE wire
 * format (papillon_ble_status_t). Protocol code in papillon_ble.c only
 * ever sees the wire format; app_main.c can reorganize its state freely
 * as long as the snapshot contract holds.
 *
 * Linkage: app_main.c defines the state and the helper functions as
 * non-static so they have external linkage. Only this module reads them,
 * so the symbol leakage is bounded — every other consumer goes through
 * papillon_state_snapshot(). */

#include "papillon_state.h"

#include <stdint.h>

#include "papillon_battery.h"
#include "papillon_sensor.h"
#include "papillon_runtime.h"
#include "papillon_effects.h"
#include "papillon_ble.h"
#include "sdkconfig.h"

extern uint8_t status_flags(void);
extern uint8_t env_alert_flags(void);

/* -1 from the battery monitor (unknown) travels on the wire as 0xFF so a
 * board without a divider can be told apart from an empty battery. */
static uint8_t battery_percent_byte(void)
{
    int percent = papillon_battery_percent();
    if (percent < 0) {
        return PAPILLON_BLE_BATTERY_UNKNOWN;
    }
    if (percent > 100) {
        return 100;
    }
    return (uint8_t)percent;
}

papillon_ble_status_t papillon_state_snapshot(void)
{
    papillon_runtime_snapshot_t runtime = papillon_runtime_snapshot();
    uint8_t current_led_a = 0xFF;
    uint8_t current_led_b = 0xFF;
    papillon_effects_current_leds(&current_led_a, &current_led_b);
    papillon_sensor_calibration_t calibration;
    papillon_sensor_get_calibration(&calibration);

    return (papillon_ble_status_t) {
        .mode = runtime.mode,
        .brightness = runtime.brightness,
        .current_led_a = current_led_a,
        .current_led_b = current_led_b,
        .temperature_c_x100 = papillon_sensor_temperature_x100(),
        .humidity_percent_x100 = papillon_sensor_humidity_x100(),
        .flags = status_flags(),
        .temperature_offset_x100 = calibration.temperature_offset_x100,
        .humidity_offset_x100 = calibration.humidity_offset_x100,
        .env_alert_flags = env_alert_flags(),
        .wifi_status = runtime.wifi_status,
        .fw_major = CONFIG_PAPILLON_FIRMWARE_VERSION_MAJOR,
        .fw_minor = CONFIG_PAPILLON_FIRMWARE_VERSION_MINOR,
        .fw_patch = CONFIG_PAPILLON_FIRMWARE_VERSION_PATCH,
        .battery_percent = battery_percent_byte(),
    };
}