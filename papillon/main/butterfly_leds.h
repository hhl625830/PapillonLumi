#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "board_config.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} rgb_t;

esp_err_t butterfly_leds_init(void);
esp_err_t butterfly_leds_show(const rgb_t group_a[BOARD_WS2812_LEDS_PER_GROUP],
                              const rgb_t group_b[BOARD_WS2812_LEDS_PER_GROUP]);
esp_err_t butterfly_leds_clear(void);
rgb_t butterfly_leds_hsv(uint16_t hue, uint8_t saturation, uint8_t value);

/* Self-heal: release both RMT TX channels + encoders and re-initialize.
 * Called when a bounded transmit timeout is hit, so a stuck RMT peripheral
 * recovers without a full reboot. */
esp_err_t butterfly_leds_reset(void);

/* Cumulative count of transmit faults (timeouts) since boot. */
uint32_t butterfly_leds_fault_count(void);

#ifdef __cplusplus
}
#endif
