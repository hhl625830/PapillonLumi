#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "nest_papillon_protocol.h"
#include "nest_response.h"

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

/* Send one protocol-level effect through the transport selected by group mode:
 * SOLO uses BLE unicast, everything else uses ESP-NOW broadcast. Routing is
 * binary - the radio never reads the 1/2/3+ count semantics. */
esp_err_t nest_radio_send_effect(const nest_butterfly_effect_t *effect,
                                 butterfly_group_mode_t mode);

/* Current group mode as seen by the transport layer, for callers that are not a
 * world (UI light controls) and therefore have no response of their own. */
butterfly_group_mode_t nest_radio_group_mode(void);

#ifdef __cplusplus
}
#endif
