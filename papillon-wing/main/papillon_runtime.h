/* Papillon runtime state domain.
 *
 * Owns mutable application state shared by the command, renderer, BLE status,
 * Wi-Fi/OTA and idle paths. Callers use snapshots or typed setters instead of
 * reaching across modules with extern state variables.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "butterfly_leds.h"
#include "papillon_ble.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    papillon_ble_mode_t mode;
    rgb_t color;
    uint8_t brightness;
    uint8_t wifi_status;
    bool ota_in_progress;
} papillon_runtime_snapshot_t;

void papillon_runtime_init(void);
papillon_runtime_snapshot_t papillon_runtime_snapshot(void);

papillon_ble_mode_t papillon_runtime_get_mode(void);
rgb_t papillon_runtime_get_color(void);
uint8_t papillon_runtime_get_brightness(void);
uint8_t papillon_runtime_get_wifi_status(void);
bool papillon_runtime_is_ota_in_progress(void);

void papillon_runtime_set_mode(papillon_ble_mode_t mode);
void papillon_runtime_set_color(rgb_t color);
void papillon_runtime_set_brightness(uint8_t brightness);
void papillon_runtime_set_wifi_status_bits(uint8_t bits);
void papillon_runtime_clear_wifi_status_bits(uint8_t bits);
bool papillon_runtime_try_begin_ota(void);
void papillon_runtime_end_ota(void);

/* Returns true when the current mode should be considered eligible for the
 * five-minute disconnected idle timeout. The elapsed counter is owned here so
 * idle policy does not leak into app_main globals. */
bool papillon_runtime_idle_tick(uint32_t elapsed_ms, uint32_t timeout_ms, bool ble_connected);
void papillon_runtime_reset_idle(void);

#ifdef __cplusplus
}
#endif
