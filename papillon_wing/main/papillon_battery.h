/* Battery monitor.
 *
 * Optional: the board only reports a state of charge when
 * CONFIG_PAPILLON_BATTERY_ENABLE is set and a resistor divider is wired to an
 * ADC1 channel. Everything else in the firmware treats "unknown" (a negative
 * percentage) as "never block on battery", so a USB powered board behaves
 * exactly as before. */

#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Configures the ADC channel. Safe to call on boards without the divider:
 * initialisation fails, every reading then stays "unknown". */
esp_err_t papillon_battery_init(void);

/* Periodic housekeeping. Call from a low priority task; it re-samples at most
 * once every few seconds and does nothing in between, so the ADC never becomes
 * a measurable part of the power budget. */
void papillon_battery_tick(void);

/* State of charge in percent, or -1 when unknown (disabled, not initialised,
 * or no valid reading yet). */
int papillon_battery_percent(void);

/* Last measured battery voltage in mV, or -1 when unknown. */
int papillon_battery_voltage_mv(void);

/* True when a real reading exists and it is at or above the configured OTA
 * floor. Returns true when the battery is unknown, so boards without a
 * divider are never blocked from updating. */
bool papillon_battery_allows_ota(void);

#ifdef __cplusplus
}
#endif
