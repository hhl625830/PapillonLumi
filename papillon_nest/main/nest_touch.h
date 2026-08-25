#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NEST_TOUCH_EVENT_NONE = 0,
    NEST_TOUCH_EVENT_DOWN,
    NEST_TOUCH_EVENT_MOVE,
    NEST_TOUCH_EVENT_UP,
    NEST_TOUCH_EVENT_SWIPE_UP,
    NEST_TOUCH_EVENT_SWIPE_DOWN,
    NEST_TOUCH_EVENT_SWIPE_LEFT,
    NEST_TOUCH_EVENT_SWIPE_RIGHT,
    NEST_TOUCH_EVENT_SINGLE_CLICK,
    NEST_TOUCH_EVENT_DOUBLE_CLICK,
    NEST_TOUCH_EVENT_LONG_PRESS,
} nest_touch_event_type_t;

typedef struct {
    nest_touch_event_type_t type;
    uint16_t x;
    uint16_t y;
    uint16_t start_x;
    uint16_t start_y;
    uint32_t duration_ms;
    uint8_t points;
} nest_touch_event_t;

esp_err_t nest_touch_init(void);
bool nest_touch_poll(nest_touch_event_t *event);
const char *nest_touch_event_name(nest_touch_event_type_t type);

#ifdef __cplusplus
}
#endif
