#include "nest_lcd.h"

#include <assert.h>
#include <string.h>
#include <sys/lock.h>
#include <sys/param.h>
#include <unistd.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "nest_i2c.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lcd_driver/esp_lcd_st77916/esp_lcd_st77916.h"

#define NEST_LCD_HOST SPI2_HOST

#define NEST_LCD_SPI_CLK_HZ (80 * 1000 * 1000)
#define NEST_LCD_SPI_INIT_CLK_HZ (3 * 1000 * 1000)
#define NEST_LCD_SPI_QUEUE_DEPTH 10
#define NEST_LCD_SPI_CMD_BITS 32
#define NEST_LCD_SPI_PARAM_BITS 8
/* Must be at least one full LVGL draw buffer (H_RES * DRAW_BUF_LINES * 2).
 * Anything smaller makes esp_lcd split every flush into many transactions and
 * stall waiting for the queue, which is what made the overlay feel sluggish. */
#define NEST_LCD_SPI_MAX_TRANSFER_SIZE (NEST_LCD_H_RES * NEST_LVGL_DRAW_BUF_LINES * 2)

#define NEST_LCD_PIN_SCLK GPIO_NUM_40
#define NEST_LCD_PIN_DATA0 GPIO_NUM_46
#define NEST_LCD_PIN_DATA1 GPIO_NUM_45
#define NEST_LCD_PIN_DATA2 GPIO_NUM_42
#define NEST_LCD_PIN_DATA3 GPIO_NUM_41
#define NEST_LCD_PIN_CS GPIO_NUM_21
#define NEST_LCD_PIN_BACKLIGHT GPIO_NUM_5

#define NEST_I2C_FREQ_HZ 400000
#define NEST_TCA9554_ADDR 0x20
#define NEST_TCA9554_INPUT_REG 0x00
#define NEST_TCA9554_OUTPUT_REG 0x01
#define NEST_TCA9554_CONFIG_REG 0x03
#define NEST_TCA9554_EXIO_TOUCH_RST BIT(0)
#define NEST_TCA9554_EXIO_LCD_RST BIT(1)

#define NEST_LCD_BACKLIGHT_TIMER LEDC_TIMER_0
#define NEST_LCD_BACKLIGHT_CHANNEL LEDC_CHANNEL_0
#define NEST_LCD_BACKLIGHT_MODE LEDC_LOW_SPEED_MODE
#define NEST_LCD_BACKLIGHT_RES LEDC_TIMER_13_BIT
#define NEST_LCD_BACKLIGHT_MAX_DUTY ((1 << NEST_LCD_BACKLIGHT_RES) - 1)
#define NEST_LCD_BACKLIGHT_DEFAULT 70

/* 40 -> 20: internal DRAM is the binding constraint on this board, not bandwidth.
 *
 * Heap tracing in app_main shows internal starting at 227 KB, with BLE (~68 KB)
 * and Wi-Fi (~46 KB) leaving only ~819 B free and a 384 B largest block while
 * 8 MB of PSRAM sits idle. That is what made `esp_timer_create` and the BLE
 * controller's HCI init fail with NO_MEM and abort the board ~3 s after
 * power-up. CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16384 forces every allocation
 * <= 16 KB onto internal, so PSRAM cannot relieve it - these two draw buffers
 * (2 x H_RES x LINES x 2, DMA-capable internal) are the one large chunk we own.
 * 20 lines gives back 28.8 KB.
 *
 * The cost is real: a full 360x360 refresh is 18 flushes instead of 9 and each
 * one waits for on_color_trans_done. Watch the "lvgl diag: flush_ready=+N"
 * counter - it should roughly double (was ~598 per 5 s at 40 lines). Far below
 * double means SPI turnaround has become the bottleneck and this must go up. */
#define NEST_LVGL_DRAW_BUF_LINES 20
#define NEST_LVGL_TICK_PERIOD_MS 2
#define NEST_LVGL_TASK_MAX_DELAY_MS 500
#define NEST_LVGL_TASK_MIN_DELAY_MS (1000 / CONFIG_FREERTOS_HZ)
#define NEST_LVGL_TASK_STACK_SIZE (6 * 1024)
#define NEST_LVGL_TASK_PRIORITY 2
/* Boot diagnostics. `lv_timer_handler()` normally returns in a few ms; a long
 * run means it is stuck in `wait_for_flushing()` (spins on `disp->flushing`) or
 * the software renderer is the bottleneck. Both look identical from the outside
 * - "nothing on screen" - so they get separate counters: one counts how long
 * the handler ran, the other counts how many times `on_color_trans_done`
 * actually fired. */
#define NEST_LVGL_TASK_SLOW_HANDLER_US (200 * 1000)
#define NEST_LVGL_TASK_DIAG_PERIOD_US (5 * 1000 * 1000)

#define LCD_OPCODE_READ_CMD (0x0BULL)

static const char *TAG = "nest_lcd";

static esp_lcd_panel_handle_t s_panel;
static esp_lcd_panel_io_handle_t s_panel_io;
static i2c_master_dev_handle_t s_tca9554;
static lv_display_t *s_display;
/* Recursive on purpose: touch handling now runs inside the LVGL task (already
 * holding the lock) and calls UI helpers that lock again on their own. Espressif's
 * esp_lvgl_port uses a recursive mutex for exactly the same reason. */
static SemaphoreHandle_t s_lvgl_lock;
static bool s_ready;
static volatile uint32_t s_flush_ready_cnt;

static const st77916_lcd_init_cmd_t s_vendor_init_new[] = {
    {0xF0, (uint8_t[]){0x28}, 1, 0},
    {0xF2, (uint8_t[]){0x28}, 1, 0},
    {0x73, (uint8_t[]){0xF0}, 1, 0},
    {0x7C, (uint8_t[]){0xD1}, 1, 0},
    {0x83, (uint8_t[]){0xE0}, 1, 0},
    {0x84, (uint8_t[]){0x61}, 1, 0},
    {0xF2, (uint8_t[]){0x82}, 1, 0},
    {0xF0, (uint8_t[]){0x00}, 1, 0},
    {0xF0, (uint8_t[]){0x01}, 1, 0},
    {0xF1, (uint8_t[]){0x01}, 1, 0},
    {0xB0, (uint8_t[]){0x56}, 1, 0},
    {0xB1, (uint8_t[]){0x4D}, 1, 0},
    {0xB2, (uint8_t[]){0x24}, 1, 0},
    {0xB4, (uint8_t[]){0x87}, 1, 0},
    {0xB5, (uint8_t[]){0x44}, 1, 0},
    {0xB6, (uint8_t[]){0x8B}, 1, 0},
    {0xB7, (uint8_t[]){0x40}, 1, 0},
    {0xB8, (uint8_t[]){0x86}, 1, 0},
    {0xBA, (uint8_t[]){0x00}, 1, 0},
    {0xBB, (uint8_t[]){0x08}, 1, 0},
    {0xBC, (uint8_t[]){0x08}, 1, 0},
    {0xBD, (uint8_t[]){0x00}, 1, 0},
    {0xC0, (uint8_t[]){0x80}, 1, 0},
    {0xC1, (uint8_t[]){0x10}, 1, 0},
    {0xC2, (uint8_t[]){0x37}, 1, 0},
    {0xC3, (uint8_t[]){0x80}, 1, 0},
    {0xC4, (uint8_t[]){0x10}, 1, 0},
    {0xC5, (uint8_t[]){0x37}, 1, 0},
    {0xC6, (uint8_t[]){0xA9}, 1, 0},
    {0xC7, (uint8_t[]){0x41}, 1, 0},
    {0xC8, (uint8_t[]){0x01}, 1, 0},
    {0xC9, (uint8_t[]){0xA9}, 1, 0},
    {0xCA, (uint8_t[]){0x41}, 1, 0},
    {0xCB, (uint8_t[]){0x01}, 1, 0},
    {0xD0, (uint8_t[]){0x91}, 1, 0},
    {0xD1, (uint8_t[]){0x68}, 1, 0},
    {0xD2, (uint8_t[]){0x68}, 1, 0},
    {0xF5, (uint8_t[]){0x00, 0xA5}, 2, 0},
    {0xDD, (uint8_t[]){0x4F}, 1, 0},
    {0xDE, (uint8_t[]){0x4F}, 1, 0},
    {0xF1, (uint8_t[]){0x10}, 1, 0},
    {0xF0, (uint8_t[]){0x00}, 1, 0},
    {0xF0, (uint8_t[]){0x02}, 1, 0},
    {0xE0, (uint8_t[]){0xF0, 0x0A, 0x10, 0x09, 0x09, 0x36, 0x35, 0x33, 0x4A, 0x29, 0x15, 0x15, 0x2E, 0x34}, 14, 0},
    {0xE1, (uint8_t[]){0xF0, 0x0A, 0x0F, 0x08, 0x08, 0x05, 0x34, 0x33, 0x4A, 0x39, 0x15, 0x15, 0x2D, 0x33}, 14, 0},
    {0xF0, (uint8_t[]){0x10}, 1, 0},
    {0xF3, (uint8_t[]){0x10}, 1, 0},
    {0xE0, (uint8_t[]){0x07}, 1, 0},
    {0xE1, (uint8_t[]){0x00}, 1, 0},
    {0xE2, (uint8_t[]){0x00}, 1, 0},
    {0xE3, (uint8_t[]){0x00}, 1, 0},
    {0xE4, (uint8_t[]){0xE0}, 1, 0},
    {0xE5, (uint8_t[]){0x06}, 1, 0},
    {0xE6, (uint8_t[]){0x21}, 1, 0},
    {0xE7, (uint8_t[]){0x01}, 1, 0},
    {0xE8, (uint8_t[]){0x05}, 1, 0},
    {0xE9, (uint8_t[]){0x02}, 1, 0},
    {0xEA, (uint8_t[]){0xDA}, 1, 0},
    {0xEB, (uint8_t[]){0x00}, 1, 0},
    {0xEC, (uint8_t[]){0x00}, 1, 0},
    {0xED, (uint8_t[]){0x0F}, 1, 0},
    {0xEE, (uint8_t[]){0x00}, 1, 0},
    {0xEF, (uint8_t[]){0x00}, 1, 0},
    {0xF8, (uint8_t[]){0x00}, 1, 0},
    {0xF9, (uint8_t[]){0x00}, 1, 0},
    {0xFA, (uint8_t[]){0x00}, 1, 0},
    {0xFB, (uint8_t[]){0x00}, 1, 0},
    {0xFC, (uint8_t[]){0x00}, 1, 0},
    {0xFD, (uint8_t[]){0x00}, 1, 0},
    {0xFE, (uint8_t[]){0x00}, 1, 0},
    {0xFF, (uint8_t[]){0x00}, 1, 0},
    {0x60, (uint8_t[]){0x40}, 1, 0},
    {0x61, (uint8_t[]){0x04}, 1, 0},
    {0x62, (uint8_t[]){0x00}, 1, 0},
    {0x63, (uint8_t[]){0x42}, 1, 0},
    {0x64, (uint8_t[]){0xD9}, 1, 0},
    {0x65, (uint8_t[]){0x00}, 1, 0},
    {0x66, (uint8_t[]){0x00}, 1, 0},
    {0x67, (uint8_t[]){0x00}, 1, 0},
    {0x68, (uint8_t[]){0x00}, 1, 0},
    {0x69, (uint8_t[]){0x00}, 1, 0},
    {0x6A, (uint8_t[]){0x00}, 1, 0},
    {0x6B, (uint8_t[]){0x00}, 1, 0},
    {0x70, (uint8_t[]){0x40}, 1, 0},
    {0x71, (uint8_t[]){0x03}, 1, 0},
    {0x72, (uint8_t[]){0x00}, 1, 0},
    {0x73, (uint8_t[]){0x42}, 1, 0},
    {0x74, (uint8_t[]){0xD8}, 1, 0},
    {0x75, (uint8_t[]){0x00}, 1, 0},
    {0x76, (uint8_t[]){0x00}, 1, 0},
    {0x77, (uint8_t[]){0x00}, 1, 0},
    {0x78, (uint8_t[]){0x00}, 1, 0},
    {0x79, (uint8_t[]){0x00}, 1, 0},
    {0x7A, (uint8_t[]){0x00}, 1, 0},
    {0x7B, (uint8_t[]){0x00}, 1, 0},
    {0x80, (uint8_t[]){0x48}, 1, 0},
    {0x81, (uint8_t[]){0x00}, 1, 0},
    {0x82, (uint8_t[]){0x06}, 1, 0},
    {0x83, (uint8_t[]){0x02}, 1, 0},
    {0x84, (uint8_t[]){0xD6}, 1, 0},
    {0x85, (uint8_t[]){0x04}, 1, 0},
    {0x86, (uint8_t[]){0x00}, 1, 0},
    {0x87, (uint8_t[]){0x00}, 1, 0},
    {0x88, (uint8_t[]){0x48}, 1, 0},
    {0x89, (uint8_t[]){0x00}, 1, 0},
    {0x8A, (uint8_t[]){0x08}, 1, 0},
    {0x8B, (uint8_t[]){0x02}, 1, 0},
    {0x8C, (uint8_t[]){0xD8}, 1, 0},
    {0x8D, (uint8_t[]){0x04}, 1, 0},
    {0x8E, (uint8_t[]){0x00}, 1, 0},
    {0x8F, (uint8_t[]){0x00}, 1, 0},
    {0x90, (uint8_t[]){0x48}, 1, 0},
    {0x91, (uint8_t[]){0x00}, 1, 0},
    {0x92, (uint8_t[]){0x0A}, 1, 0},
    {0x93, (uint8_t[]){0x02}, 1, 0},
    {0x94, (uint8_t[]){0xDA}, 1, 0},
    {0x95, (uint8_t[]){0x04}, 1, 0},
    {0x96, (uint8_t[]){0x00}, 1, 0},
    {0x97, (uint8_t[]){0x00}, 1, 0},
    {0x98, (uint8_t[]){0x48}, 1, 0},
    {0x99, (uint8_t[]){0x00}, 1, 0},
    {0x9A, (uint8_t[]){0x0C}, 1, 0},
    {0x9B, (uint8_t[]){0x02}, 1, 0},
    {0x9C, (uint8_t[]){0xDC}, 1, 0},
    {0x9D, (uint8_t[]){0x04}, 1, 0},
    {0x9E, (uint8_t[]){0x00}, 1, 0},
    {0x9F, (uint8_t[]){0x00}, 1, 0},
    {0xA0, (uint8_t[]){0x48}, 1, 0},
    {0xA1, (uint8_t[]){0x00}, 1, 0},
    {0xA2, (uint8_t[]){0x05}, 1, 0},
    {0xA3, (uint8_t[]){0x02}, 1, 0},
    {0xA4, (uint8_t[]){0xD5}, 1, 0},
    {0xA5, (uint8_t[]){0x04}, 1, 0},
    {0xA6, (uint8_t[]){0x00}, 1, 0},
    {0xA7, (uint8_t[]){0x00}, 1, 0},
    {0xA8, (uint8_t[]){0x48}, 1, 0},
    {0xA9, (uint8_t[]){0x00}, 1, 0},
    {0xAA, (uint8_t[]){0x07}, 1, 0},
    {0xAB, (uint8_t[]){0x02}, 1, 0},
    {0xAC, (uint8_t[]){0xD7}, 1, 0},
    {0xAD, (uint8_t[]){0x04}, 1, 0},
    {0xAE, (uint8_t[]){0x00}, 1, 0},
    {0xAF, (uint8_t[]){0x00}, 1, 0},
    {0xB0, (uint8_t[]){0x48}, 1, 0},
    {0xB1, (uint8_t[]){0x00}, 1, 0},
    {0xB2, (uint8_t[]){0x09}, 1, 0},
    {0xB3, (uint8_t[]){0x02}, 1, 0},
    {0xB4, (uint8_t[]){0xD9}, 1, 0},
    {0xB5, (uint8_t[]){0x04}, 1, 0},
    {0xB6, (uint8_t[]){0x00}, 1, 0},
    {0xB7, (uint8_t[]){0x00}, 1, 0},
    {0xB8, (uint8_t[]){0x48}, 1, 0},
    {0xB9, (uint8_t[]){0x00}, 1, 0},
    {0xBA, (uint8_t[]){0x0B}, 1, 0},
    {0xBB, (uint8_t[]){0x02}, 1, 0},
    {0xBC, (uint8_t[]){0xDB}, 1, 0},
    {0xBD, (uint8_t[]){0x04}, 1, 0},
    {0xBE, (uint8_t[]){0x00}, 1, 0},
    {0xBF, (uint8_t[]){0x00}, 1, 0},
    {0xC0, (uint8_t[]){0x10}, 1, 0},
    {0xC1, (uint8_t[]){0x47}, 1, 0},
    {0xC2, (uint8_t[]){0x56}, 1, 0},
    {0xC3, (uint8_t[]){0x65}, 1, 0},
    {0xC4, (uint8_t[]){0x74}, 1, 0},
    {0xC5, (uint8_t[]){0x88}, 1, 0},
    {0xC6, (uint8_t[]){0x99}, 1, 0},
    {0xC7, (uint8_t[]){0x01}, 1, 0},
    {0xC8, (uint8_t[]){0xBB}, 1, 0},
    {0xC9, (uint8_t[]){0xAA}, 1, 0},
    {0xD0, (uint8_t[]){0x10}, 1, 0},
    {0xD1, (uint8_t[]){0x47}, 1, 0},
    {0xD2, (uint8_t[]){0x56}, 1, 0},
    {0xD3, (uint8_t[]){0x65}, 1, 0},
    {0xD4, (uint8_t[]){0x74}, 1, 0},
    {0xD5, (uint8_t[]){0x88}, 1, 0},
    {0xD6, (uint8_t[]){0x99}, 1, 0},
    {0xD7, (uint8_t[]){0x01}, 1, 0},
    {0xD8, (uint8_t[]){0xBB}, 1, 0},
    {0xD9, (uint8_t[]){0xAA}, 1, 0},
    {0xF3, (uint8_t[]){0x01}, 1, 0},
    {0xF0, (uint8_t[]){0x00}, 1, 0},
    {0x21, (uint8_t[]){0x00}, 0, 0},
    {0x11, (uint8_t[]){0x00}, 0, 120},
    {0x29, (uint8_t[]){0x00}, 0, 0},
};

static esp_err_t tca9554_write_reg(uint8_t reg, uint8_t data)
{
    uint8_t payload[2] = {reg, data};
    return i2c_master_transmit(s_tca9554, payload, sizeof(payload), 1000);
}

static esp_err_t tca9554_read_reg(uint8_t reg, uint8_t *data)
{
    return i2c_master_transmit_receive(s_tca9554, &reg, 1, data, 1, 1000);
}

static esp_err_t tca9554_set_bits(uint8_t mask, bool level)
{
    uint8_t output = 0;
    ESP_RETURN_ON_ERROR(tca9554_read_reg(NEST_TCA9554_OUTPUT_REG, &output), TAG, "read TCA9554 output failed");
    output = level ? (output | mask) : (output & ~mask);
    return tca9554_write_reg(NEST_TCA9554_OUTPUT_REG, output);
}

static esp_err_t init_i2c_and_expander(void)
{
    /* The bus no longer belongs here - see nest_i2c. The LCD is just one of
     * three devices on it (TCA9554 / PCF85063 / ES8311). */
    ESP_RETURN_ON_ERROR(nest_i2c_init(), TAG, "shared I2C bus unavailable");

    ESP_RETURN_ON_ERROR(nest_i2c_add_device(NEST_I2C_BUS_MAIN, NEST_TCA9554_ADDR, NEST_I2C_FREQ_HZ,
                                           &s_tca9554),
                        TAG, "add TCA9554 failed");
    ESP_RETURN_ON_ERROR(tca9554_write_reg(NEST_TCA9554_CONFIG_REG, 0x00), TAG, "configure TCA9554 failed");
    return ESP_OK;
}

static esp_err_t reset_lcd_panel(void)
{
    ESP_RETURN_ON_ERROR(tca9554_set_bits(NEST_TCA9554_EXIO_LCD_RST, false), TAG, "set LCD reset low failed");
    vTaskDelay(pdMS_TO_TICKS(10));
    ESP_RETURN_ON_ERROR(tca9554_set_bits(NEST_TCA9554_EXIO_LCD_RST, true), TAG, "set LCD reset high failed");
    vTaskDelay(pdMS_TO_TICKS(50));
    return ESP_OK;
}

static void set_backlight(uint8_t percent)
{
    if (percent > 100) {
        percent = 100;
    }
    uint32_t duty = percent == 0 ? 0 : (NEST_LCD_BACKLIGHT_MAX_DUTY - (81 * (100 - percent)));
    ledc_set_duty(NEST_LCD_BACKLIGHT_MODE, NEST_LCD_BACKLIGHT_CHANNEL, duty);
    ledc_update_duty(NEST_LCD_BACKLIGHT_MODE, NEST_LCD_BACKLIGHT_CHANNEL);
}

static esp_err_t init_backlight(void)
{
    gpio_config_t bk_gpio_config = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = 1ULL << NEST_LCD_PIN_BACKLIGHT,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&bk_gpio_config), TAG, "configure backlight GPIO failed");

    ledc_timer_config_t ledc_timer = {
        .speed_mode = NEST_LCD_BACKLIGHT_MODE,
        .duty_resolution = NEST_LCD_BACKLIGHT_RES,
        .timer_num = NEST_LCD_BACKLIGHT_TIMER,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&ledc_timer), TAG, "configure backlight timer failed");

    ledc_channel_config_t ledc_channel = {
        .gpio_num = NEST_LCD_PIN_BACKLIGHT,
        .speed_mode = NEST_LCD_BACKLIGHT_MODE,
        .channel = NEST_LCD_BACKLIGHT_CHANNEL,
        .timer_sel = NEST_LCD_BACKLIGHT_TIMER,
        .duty = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&ledc_channel), TAG, "configure backlight channel failed");
    set_backlight(0);
    return ESP_OK;
}

void nest_lcd_set_backlight(uint8_t percent)
{
    set_backlight(percent);
}

static esp_err_t install_lcd_io(uint32_t pclk_hz, esp_lcd_panel_io_handle_t *io_handle)
{
    esp_lcd_panel_io_spi_config_t io_config = {
        .cs_gpio_num = NEST_LCD_PIN_CS,
        .dc_gpio_num = -1,
        .spi_mode = 0,
        .pclk_hz = pclk_hz,
        .trans_queue_depth = NEST_LCD_SPI_QUEUE_DEPTH,
        .lcd_cmd_bits = NEST_LCD_SPI_CMD_BITS,
        .lcd_param_bits = NEST_LCD_SPI_PARAM_BITS,
        .flags = {
            .quad_mode = 1,
        },
    };
    return esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)NEST_LCD_HOST, &io_config, io_handle);
}

static esp_err_t probe_panel_id(esp_lcd_panel_io_handle_t io_handle, uint8_t out_id[4])
{
    int lcd_cmd = 0x04;
    lcd_cmd &= 0xff;
    lcd_cmd <<= 8;
    lcd_cmd |= LCD_OPCODE_READ_CMD << 24;
    return esp_lcd_panel_io_rx_param(io_handle, lcd_cmd, out_id, 4);
}

static esp_err_t init_panel(void)
{
    spi_bus_config_t bus_config = {
        .sclk_io_num = NEST_LCD_PIN_SCLK,
        .data0_io_num = NEST_LCD_PIN_DATA0,
        .data1_io_num = NEST_LCD_PIN_DATA1,
        .data2_io_num = NEST_LCD_PIN_DATA2,
        .data3_io_num = NEST_LCD_PIN_DATA3,
        .data4_io_num = -1,
        .data5_io_num = -1,
        .data6_io_num = -1,
        .data7_io_num = -1,
        .max_transfer_sz = NEST_LCD_SPI_MAX_TRANSFER_SIZE,
        .flags = SPICOMMON_BUSFLAG_MASTER,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(NEST_LCD_HOST, &bus_config, SPI_DMA_CH_AUTO), TAG,
                        "initialize LCD SPI bus failed");

    esp_lcd_panel_io_handle_t probe_io = NULL;
    uint8_t id[4] = {0};
    esp_err_t probe_ret = install_lcd_io(NEST_LCD_SPI_INIT_CLK_HZ, &probe_io);
    if (probe_ret == ESP_OK) {
        probe_ret = probe_panel_id(probe_io, id);
        ESP_LOGI(TAG, "ST77916 ID probe: %02x %02x %02x %02x (%s)", id[0], id[1], id[2], id[3],
                 esp_err_to_name(probe_ret));
        esp_lcd_panel_io_del(probe_io);
    } else {
        ESP_LOGW(TAG, "ST77916 probe IO failed: %s", esp_err_to_name(probe_ret));
    }

    ESP_RETURN_ON_ERROR(install_lcd_io(NEST_LCD_SPI_CLK_HZ, &s_panel_io), TAG, "install LCD panel IO failed");

    st77916_vendor_config_t vendor_config = {
        .flags = {
            .use_qspi_interface = 1,
        },
    };
    if (id[0] == 0x00 && id[1] == 0x02 && id[2] == 0x7F && id[3] == 0x7F) {
        vendor_config.init_cmds = s_vendor_init_new;
        vendor_config.init_cmds_size = sizeof(s_vendor_init_new) / sizeof(s_vendor_init_new[0]);
        ESP_LOGI(TAG, "using Waveshare alternate ST77916 init table");
    }

    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = -1,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .vendor_config = &vendor_config,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st77916(s_panel_io, &panel_config, &s_panel), TAG,
                        "create ST77916 panel failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "software reset ST77916 failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "initialize ST77916 failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(s_panel, true), TAG, "turn display on failed");
    return ESP_OK;
}

static bool notify_lvgl_flush_ready(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_io_event_data_t *edata,
                                    void *user_ctx)
{
    (void)panel_io;
    (void)edata;
    lv_display_t *display = (lv_display_t *)user_ctx;
    /* Runs in the SPI ISR, so no logging here - just count. Aligned 32-bit
     * write, atomic on Xtensa. */
    s_flush_ready_cnt++;
    lv_display_flush_ready(display);
    return false;
}

static void lvgl_flush_cb(lv_display_t *display, const lv_area_t *area, uint8_t *px_map)
{
    int offsetx1 = area->x1;
    int offsetx2 = area->x2;
    int offsety1 = area->y1;
    int offsety2 = area->y2;

    lv_draw_sw_rgb565_swap(px_map, (offsetx2 + 1 - offsetx1) * (offsety2 + 1 - offsety1));
    esp_lcd_panel_draw_bitmap(s_panel, offsetx1, offsety1, offsetx2 + 1, offsety2 + 1, px_map);
}

static void increase_lvgl_tick(void *arg)
{
    (void)arg;
    lv_tick_inc(NEST_LVGL_TICK_PERIOD_MS);
}

static void lvgl_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "LVGL task started");
    int64_t diag_last_us = esp_timer_get_time();
    uint32_t diag_flush_last = s_flush_ready_cnt;
    /* Splits a frame into the two halves that need different fixes: `handler`
     * is render + waiting on the SPI flush, `loop` is the whole cycle including
     * whatever else gets scheduled in between. handler ~= loop means the panel
     * is the bottleneck; handler << loop means the LVGL task is being preempted
     * and no drawing optimisation will help. */
    uint32_t diag_runs = 0;
    uint64_t diag_handler_us_total = 0;
    int64_t diag_handler_max_us = 0;
    int64_t diag_loop_last_us = esp_timer_get_time();
    int64_t diag_loop_max_us = 0;
    while (true) {
        int64_t loop_start_us = esp_timer_get_time();
        int64_t loop_delta_us = loop_start_us - diag_loop_last_us;
        diag_loop_last_us = loop_start_us;
        if (loop_delta_us > diag_loop_max_us) {
            diag_loop_max_us = loop_delta_us;
        }
        xSemaphoreTakeRecursive(s_lvgl_lock, portMAX_DELAY);
        int64_t handler_start_us = esp_timer_get_time();
        uint32_t wait_ms = lv_timer_handler();
        int64_t handler_us = esp_timer_get_time() - handler_start_us;
        xSemaphoreGiveRecursive(s_lvgl_lock);
        diag_runs++;
        diag_handler_us_total += (uint64_t)handler_us;
        if (handler_us > diag_handler_max_us) {
            diag_handler_max_us = handler_us;
        }

        /* A stuck `while(disp->flushing)` pins the LVGL task and, because it
         * still owns the recursive mutex, makes every later nest_lcd_lock()
         * fail - which silently kills nest_ui_init()/nest_ui_show_boot(). */
        if (handler_us > NEST_LVGL_TASK_SLOW_HANDLER_US) {
            ESP_LOGW(TAG, "lv_timer_handler blocked %lld ms (flush_ready=%lu)", (long long)(handler_us / 1000),
                     (unsigned long)s_flush_ready_cnt);
        }

        int64_t now_us = esp_timer_get_time();
        if (now_us - diag_last_us >= NEST_LVGL_TASK_DIAG_PERIOD_US) {
            ESP_LOGI(TAG,
                     "lvgl diag: stack_free=%lu flush_ready=+%lu runs=%lu handler_avg=%llums "
                     "handler_max=%llums loop_max=%lldms",
                     (unsigned long)uxTaskGetStackHighWaterMark(NULL),
                     (unsigned long)(s_flush_ready_cnt - diag_flush_last), (unsigned long)diag_runs,
                     (unsigned long long)(diag_runs ? diag_handler_us_total / diag_runs / 1000 : 0),
                     (unsigned long long)(diag_handler_max_us / 1000), (long long)(diag_loop_max_us / 1000));
            diag_last_us = now_us;
            diag_flush_last = s_flush_ready_cnt;
            diag_runs = 0;
            diag_handler_us_total = 0;
            diag_handler_max_us = 0;
            diag_loop_max_us = 0;
        }

        wait_ms = MAX(wait_ms, NEST_LVGL_TASK_MIN_DELAY_MS);
        wait_ms = MIN(wait_ms, NEST_LVGL_TASK_MAX_DELAY_MS);
        usleep(1000 * wait_ms);
    }
}

static esp_err_t init_lvgl(void)
{
    if (!s_lvgl_lock) {
        s_lvgl_lock = xSemaphoreCreateRecursiveMutex();
        ESP_RETURN_ON_FALSE(s_lvgl_lock, ESP_ERR_NO_MEM, TAG, "create LVGL mutex failed");
    }

    lv_init();

    s_display = lv_display_create(NEST_LCD_H_RES, NEST_LCD_V_RES);
    ESP_RETURN_ON_FALSE(s_display, ESP_ERR_NO_MEM, TAG, "create LVGL display failed");

    size_t draw_buffer_sz = NEST_LCD_H_RES * NEST_LVGL_DRAW_BUF_LINES * sizeof(lv_color16_t);
    void *buf1 = spi_bus_dma_memory_alloc(NEST_LCD_HOST, draw_buffer_sz, 0);
    void *buf2 = spi_bus_dma_memory_alloc(NEST_LCD_HOST, draw_buffer_sz, 0);
    ESP_RETURN_ON_FALSE(buf1 && buf2, ESP_ERR_NO_MEM, TAG, "allocate LVGL draw buffers failed");

    lv_display_set_buffers(s_display, buf1, buf2, draw_buffer_sz, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_color_format(s_display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(s_display, lvgl_flush_cb);

    const esp_timer_create_args_t tick_timer_args = {
        .callback = increase_lvgl_tick,
        .name = "lvgl_tick",
    };
    esp_timer_handle_t tick_timer = NULL;
    ESP_RETURN_ON_ERROR(esp_timer_create(&tick_timer_args, &tick_timer), TAG, "create LVGL tick timer failed");
    ESP_RETURN_ON_ERROR(esp_timer_start_periodic(tick_timer, NEST_LVGL_TICK_PERIOD_MS * 1000), TAG,
                        "start LVGL tick timer failed");

    const esp_lcd_panel_io_callbacks_t callbacks = {
        .on_color_trans_done = notify_lvgl_flush_ready,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_panel_io_register_event_callbacks(s_panel_io, &callbacks, s_display), TAG,
                        "register LVGL flush callback failed");

    BaseType_t task_created =
        xTaskCreate(lvgl_task, "lvgl", NEST_LVGL_TASK_STACK_SIZE, NULL, NEST_LVGL_TASK_PRIORITY, NULL);
    ESP_RETURN_ON_FALSE(task_created == pdPASS, ESP_ERR_NO_MEM, TAG, "create LVGL task failed");
    return ESP_OK;
}

esp_err_t nest_lcd_init(void)
{
    if (s_ready) {
        return ESP_OK;
    }

    ESP_LOGI(TAG, "initialize Waveshare ESP32-S3-Touch-LCD-1.85 display");
    ESP_RETURN_ON_ERROR(init_i2c_and_expander(), TAG, "initialize I2C/EXIO failed");
    ESP_RETURN_ON_ERROR(reset_lcd_panel(), TAG, "hardware reset LCD failed");
    ESP_RETURN_ON_ERROR(init_panel(), TAG, "initialize LCD panel failed");
    ESP_RETURN_ON_ERROR(init_backlight(), TAG, "initialize backlight failed");
    ESP_RETURN_ON_ERROR(init_lvgl(), TAG, "initialize LVGL failed");

    s_ready = true;
    ESP_LOGI(TAG, "LCD UI ready");
    return ESP_OK;
}

bool nest_lcd_ready(void)
{
    return s_ready;
}

bool nest_lcd_lock(uint32_t timeout_ms)
{
    if (!s_ready || !s_lvgl_lock) {
        return false;
    }
    /* 0 keeps its historical try-lock meaning, but the lock is recursive, so a
     * caller that already owns it can never deadlock against itself. */
    TickType_t wait = timeout_ms == 0 ? 0 : pdMS_TO_TICKS(timeout_ms);
    return xSemaphoreTakeRecursive(s_lvgl_lock, wait) == pdTRUE;
}

void nest_lcd_unlock(void)
{
    if (s_lvgl_lock) {
        xSemaphoreGiveRecursive(s_lvgl_lock);
    }
}

lv_display_t *nest_lcd_display(void)
{
    return s_display;
}

esp_err_t nest_lcd_set_touch_reset(bool level)
{
    if (!s_tca9554) {
        return ESP_ERR_INVALID_STATE;
    }
    return tca9554_set_bits(NEST_TCA9554_EXIO_TOUCH_RST, level);
}
