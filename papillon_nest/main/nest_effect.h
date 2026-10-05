#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "nest_papillon_protocol.h"
#include "nest_response.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Readiness, split by what it actually means (G-C):
 *  - broadcast_ready: the ESP-NOW group path is up. This is what the old,
 *    misleadingly named group-ready predicate actually reported.
 *  - current_ready: the butterfly currently in focus is connected and READY
 *    over BLE, i.e. unicast has somewhere to go. */
bool nest_effect_broadcast_ready(void);
bool nest_effect_current_ready(void);

/* The semantic entry point: worlds describe a response, this translates it. */
esp_err_t nest_effect_apply_response(const butterfly_response_t *response);

/* Per-source transition weights. Values are clamped so the configured total
 * never exceeds 1000 permille. An unset source preserves pre-T02 full-weight
 * behavior until the transition engine explicitly supplies its weight. */
void nest_effect_set_response_weight(butterfly_response_source_t source,
                                     uint16_t permille);
uint16_t nest_effect_get_response_weight(butterfly_response_source_t source);


#ifdef __cplusplus
}
#endif
