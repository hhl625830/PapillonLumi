#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NEST_LCD_H_RES 360
#define NEST_LCD_V_RES 360

esp_err_t nest_lcd_init(void);
bool nest_lcd_ready(void);
bool nest_lcd_lock(uint32_t timeout_ms);
void nest_lcd_unlock(void);
lv_display_t *nest_lcd_display(void);

#ifdef __cplusplus
}
#endif
