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

esp_err_t nest_effect_apply_simple(nest_papillon_command_id_t id);
esp_err_t nest_effect_apply_brightness(uint8_t brightness);
esp_err_t nest_effect_apply_color(uint8_t r, uint8_t g, uint8_t b);
esp_err_t nest_effect_apply_music_active(bool active);
esp_err_t nest_effect_apply_music_energy(uint8_t energy);

#ifdef __cplusplus
}
#endif
