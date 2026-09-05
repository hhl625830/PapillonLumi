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
esp_err_t nest_lcd_i2c_write_reg(uint8_t device_addr, uint8_t reg_addr, const uint8_t *data, size_t data_len);
esp_err_t nest_lcd_i2c_read_reg(uint8_t device_addr, uint8_t reg_addr, uint8_t *data, size_t data_len);

#ifdef __cplusplus
}
#endif
