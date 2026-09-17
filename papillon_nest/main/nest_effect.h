#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "nest_papillon_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

bool nest_effect_group_ready(void);
esp_err_t nest_effect_apply_simple(nest_papillon_command_id_t id);
esp_err_t nest_effect_apply_brightness(uint8_t brightness);
esp_err_t nest_effect_apply_color(uint8_t r, uint8_t g, uint8_t b);
esp_err_t nest_effect_apply_music_active(bool active);
esp_err_t nest_effect_apply_music_energy(uint8_t energy);

#ifdef __cplusplus
}
#endif
