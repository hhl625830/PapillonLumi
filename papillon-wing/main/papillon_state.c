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
#include "papillon_ble.h"
#include "sdkconfig.h"

/* Externs: app_main.c owns these. Defined in app_main.c without `static`
 * so the linker can resolve them here. */
extern papillon_ble_mode_t s_mode;
extern uint8_t s_brightness;
extern uint8_t s_current_led_a;
extern uint8_t s_current_led_b;
extern int16_t s_temperature_offset_x100;
extern int16_t s_humidity_offset_x100;
extern uint8_t s_wifi_status;     /* PAPILLON_BLE_WIFI_STATUS_* bitfield */

extern int16_t sample_temperature_x100(void);
extern uint16_t sample_humidity_x100(void);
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
    return (papillon_ble_status_t) {
        .mode = s_mode,
        .brightness = s_brightness,
        .current_led_a = s_current_led_a,
        .current_led_b = s_current_led_b,
        .temperature_c_x100 = sample_temperature_x100(),
        .humidity_percent_x100 = sample_humidity_x100(),
        .flags = status_flags(),
        .temperature_offset_x100 = s_temperature_offset_x100,
        .humidity_offset_x100 = s_humidity_offset_x100,
        .env_alert_flags = env_alert_flags(),
        .wifi_status = s_wifi_status,
        .fw_major = CONFIG_PAPILLON_FIRMWARE_VERSION_MAJOR,
        .fw_minor = CONFIG_PAPILLON_FIRMWARE_VERSION_MINOR,
        .fw_patch = CONFIG_PAPILLON_FIRMWARE_VERSION_PATCH,
        .battery_percent = battery_percent_byte(),
    };
}