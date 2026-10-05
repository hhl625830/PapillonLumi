#pragma once

/* L1 DOMAIN: frozen RHYTHM roost geometry from product manual §8.5.2.
 * Pure computation only: no LVGL or ESP-IDF dependencies. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NEST_RHYTHM_LAYOUT_SLOT_COUNT         9U
#define NEST_RHYTHM_LAYOUT_SCREEN_SIZE_PX     360
#define NEST_RHYTHM_LAYOUT_CENTER_X_PX        180
#define NEST_RHYTHM_LAYOUT_CENTER_Y_PX        180
#define NEST_RHYTHM_LAYOUT_SAFE_RADIUS_PX     168
#define NEST_RHYTHM_LAYOUT_BUTTERFLY_SIZE_PX  32
#define NEST_RHYTHM_LAYOUT_MIN_SPACING_PX     32

typedef struct {
    int16_t x;
    int16_t y;
} nest_rhythm_point_t;

/* Return the immutable 01..09 coordinate table and its length. */
const nest_rhythm_point_t *nest_rhythm_layout_points(size_t *count);

/* Copy one zero-based slot coordinate. */
bool nest_rhythm_layout_get(uint8_t slot, nest_rhythm_point_t *out);

/* Verify pair spacing and that every 32 px butterfly fits inside safe r=168. */
bool nest_rhythm_layout_selfcheck(void);

#ifdef __cplusplus
}
#endif
