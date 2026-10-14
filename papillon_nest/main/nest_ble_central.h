#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "nest_papillon_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t nest_ble_central_init(void);
esp_err_t nest_ble_central_start_scan(void);

/* BLE identity type (public / random) chosen on host sync. The provisioning
 * advertiser needs it so the peripheral role answers on the same address as
 * the central role. Valid only after sync; 0 (public) before that. */
uint8_t nest_ble_central_own_addr_type(void);
esp_err_t nest_ble_central_request_current_status(void);
/* Write one already-serialized Papillon command to the focused READY device. */
esp_err_t nest_ble_central_send_current_command(const uint8_t *command, size_t command_len);
esp_err_t nest_ble_central_send_current_simple(nest_papillon_command_id_t id);
/* Every connected butterfly, not just the current one. For facts about the
 * room (RHYTHM) rather than settings aimed at one device. See the note in
 * nest_ble_central.c: the butterflies in the field are BLE-only. */
esp_err_t nest_ble_central_send_all_command(const uint8_t *command, size_t command_len);
esp_err_t nest_ble_central_set_current_brightness(uint8_t brightness);
esp_err_t nest_ble_central_set_current_color(uint8_t r, uint8_t g, uint8_t b);

#ifdef __cplusplus
}
#endif
