#pragma once

#include "driver/gpio.h"
#include "sdkconfig.h"

#define BOARD_WS2812_GROUP_A_GPIO GPIO_NUM_3
#define BOARD_WS2812_GROUP_B_GPIO GPIO_NUM_4
#define BOARD_BLUE_LED_1_GPIO GPIO_NUM_5
#define BOARD_BLUE_LED_2_GPIO GPIO_NUM_6
#define BOARD_HDC1080_I2C_SDA_GPIO GPIO_NUM_7
#define BOARD_HDC1080_I2C_SCL_GPIO GPIO_NUM_8

#define BOARD_WS2812_LEDS_PER_GROUP 12
#define BOARD_WS2812_RMT_RESOLUTION_HZ 10000000
#define BOARD_WS2812_RMT_MEM_BLOCK_SYMBOLS 48

/* Global LED current ceiling. 24 WS2812 LEDs at full white draw roughly
 * 480 mA, so this is the single biggest power lever in the design. Default
 * 180 (~70% PWM) is the USB/bench value driven by the user-visible
 * "肉眼清晰可见" requirement on AURORA_WANDER: with cap=48 every effect on
 * every mode saturated at ≤ 18% PWM and the 60 s aurora loop looked dark for
 * the first 5~7 s before the brightness envelope caught up. With cap=180
 * the aurora band still leaves a hard ceiling (peak ≈ 180/255, never fully
 * white), and per-mode brightness scaling keeps the over-current budget
 * within reason. Drop to 48–96 if you later run this on battery and the
 * 24-LED full-fade frames get warm. Set via menuconfig -> Papillon
 * Configuration -> Power management. */
#ifndef CONFIG_PAPILLON_WS2812_MAX_BRIGHTNESS
#define BOARD_WS2812_MAX_BRIGHTNESS 180
#else
#define BOARD_WS2812_MAX_BRIGHTNESS CONFIG_PAPILLON_WS2812_MAX_BRIGHTNESS
#endif
