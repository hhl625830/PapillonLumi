#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NEST_LCD_H_RES 360
#define NEST_LCD_V_RES 360

esp_err_t nest_lcd_init(void);
bool nest_lcd_ready(void);
void nest_lcd_set_backlight(uint8_t percent);
bool nest_lcd_lock(uint32_t timeout_ms);
void nest_lcd_unlock(void);
lv_display_t *nest_lcd_display(void);
esp_err_t nest_lcd_set_touch_reset(bool level);

/*
 * Put the ST77916 into / out of sleep for deep idle (screensaver). On sleep the
 * panel keeps its GRAM; wake needs a 120 ms settle before the display is turned
 * back on. Re-entry is a no-op. Pair with a backlight that dims to 0 % so the
 * LED itself is off too.
 */
esp_err_t nest_lcd_display_sleep(bool sleep);

#ifdef __cplusplus
}
#endif
