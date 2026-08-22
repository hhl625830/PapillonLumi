#include "blue_leds.h"

#include "board_config.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#define FAST_FLASH_INTERVAL_MS 100
#define FAST_FLASH_STEPS 6
#define NORMAL_BLINK_INTERVAL_MS 500

static int s_last_fast_minute = -1;
static int64_t s_fast_flash_start_ms = -1;

static int active_level(void)
{
#if CONFIG_PAPILLON_BLUE_LED_ACTIVE_HIGH
    return 1;
#else
    return 0;
#endif
}

static void write_blue_leds(bool on)
{
    int level = on ? active_level() : !active_level();
    gpio_set_level(BOARD_BLUE_LED_1_GPIO, level);
    gpio_set_level(BOARD_BLUE_LED_2_GPIO, level);
}

esp_err_t blue_leds_init(void)
{
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << BOARD_BLUE_LED_1_GPIO) | (1ULL << BOARD_BLUE_LED_2_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t ret = gpio_config(&io_conf);
    if (ret == ESP_OK) {
        write_blue_leds(false);
    }
    return ret;
}

void blue_leds_tick(bool time_valid, const struct tm *timeinfo)
{
    int64_t now_ms = esp_timer_get_time() / 1000;

    if (time_valid && timeinfo && timeinfo->tm_sec == 0 && s_last_fast_minute != timeinfo->tm_min) {
        s_last_fast_minute = timeinfo->tm_min;
        s_fast_flash_start_ms = now_ms;
    }

    if (s_fast_flash_start_ms >= 0) {
        int64_t elapsed_ms = now_ms - s_fast_flash_start_ms;
        int step = elapsed_ms / FAST_FLASH_INTERVAL_MS;
        if (step < FAST_FLASH_STEPS) {
            write_blue_leds((step % 2) == 0);
            return;
        }
        s_fast_flash_start_ms = -1;
    }

    write_blue_leds(((now_ms / NORMAL_BLINK_INTERVAL_MS) % 2) == 0);
}
