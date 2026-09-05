#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "nest_touch.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Fullscreen on-screen Wi-Fi setup overlay (SSID list + soft keyboard).
 * Lives above the four pages; while open, page swipes are suppressed. */

bool nest_wifi_ui_is_open(void);

/* Open the overlay (starts an AP scan in the background). */
void nest_wifi_ui_open(void);

void nest_wifi_ui_close(void);

/* Feed a touch event into the overlay.
 * Returns true when the touch was consumed. No-op when closed. */
bool nest_wifi_ui_touch(const nest_touch_event_t *event);

#ifdef __cplusplus
}
#endif
