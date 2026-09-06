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
 * 480 mA, so this is the single biggest power lever in the design: 48 (~19%)
 * is the USB/bench value, drop to 32 or lower for battery builds. Set in
 * menuconfig -> Papillon Configuration -> Power management. */
#ifndef CONFIG_PAPILLON_WS2812_MAX_BRIGHTNESS
#define BOARD_WS2812_MAX_BRIGHTNESS 48
#else
#define BOARD_WS2812_MAX_BRIGHTNESS CONFIG_PAPILLON_WS2812_MAX_BRIGHTNESS
#endif
