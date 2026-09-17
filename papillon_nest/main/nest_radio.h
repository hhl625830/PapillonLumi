#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "nest_papillon_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* G-C: "group" used to mean one thing and report another.
 *  - broadcast_ready: the ESP-NOW group path is up - which is all the old
 *    single predicate ever checked, despite its broader name.
 *  - current_ready:   the butterfly currently in focus is connected + READY,
 *                     i.e. a BLE unicast has somewhere to go. */
bool nest_radio_broadcast_ready(void);
bool nest_radio_current_ready(void);
esp_err_t nest_radio_request_current_status(void);
esp_err_t nest_radio_send_current_simple(nest_papillon_command_id_t id);
esp_err_t nest_radio_send_current_brightness(uint8_t brightness);
esp_err_t nest_radio_send_current_color(uint8_t r, uint8_t g, uint8_t b);
esp_err_t nest_radio_broadcast_simple(nest_papillon_command_id_t id);
esp_err_t nest_radio_broadcast_music_energy(uint8_t energy);

#ifdef __cplusplus
}
#endif
