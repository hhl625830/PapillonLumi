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

/* 20 lines. The LVGL draw buffers themselves live in PSRAM (see nest_lcd_init),
 * which keeps the scarce internal DRAM free for BLE/Wi-Fi. But the SPI LCD panel
 * driver, when NOT using psram_dma_direct, copies each flush into an INTERNAL
 * DMA bounce buffer sized to the transfer. At 40 lines that bounce buffer is
 * 28.8 KB, which exceeds the largest contiguous internal DMA block once
 * BLE/Wi-Fi/BT have carved the reserved 32K pool -> every flush fails to
 * allocate the priv TX buffer -> on_color_trans_done never fires -> LVGL busy-
 * waits in wait_for_flushing() -> WDT reset (the original "won't boot" bug).
 * 20 lines -> 14.4 KB bounce buffer, which fits comfortably (largest internal
 * block stays ~36 KB at run time).
 *
 * psram_dma_direct (= SPI_TRANS_DMA_USE_PSRAM) was tried as an alternative that
 * streams the frame straight out of PSRAM, but on this QSPI panel it yields a
 * BLACK SCREEN: GPDMA reads PSRAM directly and sees the not-yet-written-back
 * cache lines (the CPU's lv_draw_sw_rgb565_swap output), so garbage/zeros go to
 * the panel. The internal-bounce path is the proven, correct one - keep it. */
#define NEST_LVGL_DRAW_BUF_LINES 20
/* DMA buffers start on a cache line because the SPI peripheral streams them
 * straight out of memory. */
#define NEST_LCD_DMA_ALIGN 64
#define NEST_LVGL_TICK_PERIOD_MS 2
#define NEST_LVGL_TASK_MAX_DELAY_MS 500
#define NEST_LVGL_TASK_MIN_DELAY_MS (1000 / CONFIG_FREERTOS_HZ)
/* 6 -> 10 KiB: the LVGL task also runs the worlds' draw events, and MUSIC's
 * full-screen spectrum draws its bars through a deep call chain (draw event ->
 * lv_draw_triangle -> mask + blend) that took the high-water mark to 540 bytes
 * free of 6 KiB - close enough to overflow that any deeper artwork would crash.
 * 10 KiB is the headroom the draw path actually needs; the 4 KiB costs little
 * against the draw buffers this file already shrank to give back 28.8 KiB. */
#define NEST_LVGL_TASK_STACK_SIZE (10 * 1024)
#define NEST_LVGL_TASK_PRIORITY 2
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

/* Flush-completion watchdog (see lvgl_flush_cb / flush_wdt_cb).
 * The SPI LCD colour transfer can momentarily fail to allocate its internal DMA
 * private buffer under Wi-Fi/BLE/BT memory pressure ("Failed to allocate priv
 * TX buffer" in the boot log). That failure is asynchronous: draw_bitmap()
 * still returns ESP_OK but the DMA transaction is never queued, so
 * on_color_trans_done never fires and LVGL's flush state machine stays in
 * "flushing" forever -> the LVGL task busy-waits and the task watchdog resets
 * the chip (the "won't boot" symptom). The watchdog force-completes any flush
 * whose ISR ack is missing, bounding the stall to FLUSH_WDT_TIMEOUT_MS. The
 * value has to clear a FULL-SCREEN flush, not just a small dirty rect: a page
 * slide invalidates the whole 360x360 panel (259 KB RGB565), and software
 * render + SPI transfer of that can run past 40 ms. The original 40 ms was sized
 * for idle/partial updates and silently dropped frames during a slide, which read
 * as ghosting/smear that cleared once the page settled. 90 ms still catches a
 * genuinely stuck SPI (the LVGL task watchdog is far longer) while letting a
 * heavy full-screen flush complete. */
#define NEST_LCD_FLUSH_WDT_TIMEOUT_MS 90
static uint32_t s_flush_seq = 0;
static bool s_flush_acked = true;
static esp_timer_handle_t s_flush_wdt = NULL;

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

    ESP_RETURN_ON_ERROR(nest_i2c_add_device(NEST_I2C_BUS_MAIN, NEST_TCA9554_ADDR,
                                           nest_i2c_bus_speed_hz(NEST_I2C_BUS_MAIN), &s_tca9554),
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
            /* NOTE: do NOT set .psram_dma_direct here. On this QSPI panel it makes
             * GPDMA read the LVGL draw buffer straight out of PSRAM, but PSRAM is
             * cacheable and the CPU's pixel writes (lv_draw_sw_rgb565_swap) sit in
             * the cache, so the DMA sees stale/zero lines -> black screen. The
             * internal-bounce-buffer path (default, since 20 draw-buffer lines fit
             * internal DMA) copies correctly via the cache and is the working one. */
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
    lv_display_flush_ready(display);
    s_flush_acked = true;   /* real ISR completed this flush -> invalidate the watchdog */
    return false;
}

static void lvgl_flush_cb(lv_display_t *display, const lv_area_t *area, uint8_t *px_map)
{
    int offsetx1 = area->x1;
    int offsetx2 = area->x2;
    int offsety1 = area->y1;
    int offsety2 = area->y2;

    uint32_t px_cnt = (uint32_t)(offsetx2 + 1 - offsetx1) * (uint32_t)(offsety2 + 1 - offsety1);
    lv_draw_sw_rgb565_swap(px_map, px_cnt);

    /* The SPI colour transfer can momentarily fail to allocate its internal DMA
     * private buffer under Wi-Fi/BLE/BT memory pressure (boot log:
     * "Failed to allocate priv TX buffer"). The failure is asynchronous:
     * esp_lcd_panel_draw_bitmap() still returns ESP_OK, but the DMA transaction
     * is never actually queued, so on_color_trans_done never fires and
     * lv_display_flush_ready() is never called. LVGL's flush state machine then
     * stays in "flushing" forever -> the LVGL task busy-waits in
     * wait_for_flushing() and the task watchdog resets the chip (the "won't boot"
     * symptom). A synchronous ESP_FAIL (rare) has the same effect.
     *
     * We never trust the transfer to complete on its own: every flush arms a
     * one-shot watchdog (flush_wdt_cb). If the real ISR acks first, the watchdog
     * is a no-op; if it does not (dropped frame), the watchdog force-calls
     * lv_display_flush_ready() so LVGL makes progress. The lost frame is
     * repainted on the next tick. Worst-case stall is bounded by the timeout,
     * far below the watchdog period. */
    esp_err_t ret = ESP_FAIL;
    for (int attempt = 0; attempt < 3; ++attempt) {
        ret = esp_lcd_panel_draw_bitmap(s_panel, offsetx1, offsety1,
                                        offsetx2 + 1, offsety2 + 1, px_map);
        if (ret == ESP_OK) {
            break;
        }
        ESP_LOGW(TAG, "draw_bitmap attempt %d failed (%s); retrying",
                 attempt, esp_err_to_name(ret));
        vTaskDelay(pdMS_TO_TICKS(2));
    }

    if (ret == ESP_OK) {
        s_flush_seq++;
        s_flush_acked = false;
        if (s_flush_wdt) {
            esp_timer_stop(s_flush_wdt);
            esp_timer_start_once(s_flush_wdt, NEST_LCD_FLUSH_WDT_TIMEOUT_MS * 1000);
        }
    } else {
        /* Synchronous failure: drop the frame ourselves so LVGL can continue. */
        ESP_LOGW(TAG, "draw_bitmap gave up (%s); dropping frame to avoid flush deadlock",
                 esp_err_to_name(ret));
        lv_display_flush_ready(display);
        s_flush_acked = true;
    }
}

/* One-shot watchdog for an in-flight LCD flush. Runs in the esp_timer task/ISR
 * context; lv_display_flush_ready() is the same call the SPI completion ISR
 * makes, so it is safe from here. Only force-completes if the real ISR has not
 * acked the flush (the dropped-frame case) - a normal completion makes this a
 * no-op, so there is never a spurious second flush_ready. */
static void flush_wdt_cb(void *arg)
{
    (void)arg;
    if (!s_flush_acked && s_display) {
        ESP_LOGW(TAG, "flush %u stuck (ISRAck missing) -> force flush_ready", s_flush_seq);
        lv_display_flush_ready(s_display);
        s_flush_acked = true;
    }
}

static void increase_lvgl_tick(void *arg)
{
    (void)arg;
    lv_tick_inc(NEST_LVGL_TICK_PERIOD_MS);
}

/* The LVGL task's own wait for the display lock. Bounded rather than
 * portMAX_DELAY (AGENTS.md §6.2); 1000 ms is the project's stated ceiling for
 * this lock (§6.4). This task is the one that must hold the lock to render, and
 * the app task only ever holds it briefly, so hitting the ceiling means a holder
 * is stuck - not that we are merely contending. */
#define NEST_LVGL_LOCK_WAIT_MS 1000

static void lvgl_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "LVGL task started");
    while (true) {
        uint32_t wait_ms = NEST_LVGL_TASK_MIN_DELAY_MS;
        if (xSemaphoreTakeRecursive(s_lvgl_lock, pdMS_TO_TICKS(NEST_LVGL_LOCK_WAIT_MS)) != pdTRUE) {
            /* Degrade by skipping this round: rendering without the lock would
             * race the app task, and waiting forever would take the whole UI
             * down with the stuck holder. Skipping still sleeps below, so this
             * cannot spin. */
            ESP_LOGW(TAG, "LVGL lock held longer than %d ms - skipping this tick",
                     NEST_LVGL_LOCK_WAIT_MS);
        } else {
            wait_ms = lv_timer_handler();
            xSemaphoreGiveRecursive(s_lvgl_lock);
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

    /* Draw buffers: PSRAM first (keeps the scarce internal DRAM free for
     * BLE/Wi-Fi, which is what actually ran the board out of memory before),
     * then a shrinking internal-DRAM fallback rather than an outright abort.
     *
     * ESP32-S3's GDMA reads PSRAM through the cache when
     * CONFIG_SOC_PSRAM_DMA_CAPABLE is set, so the SPI peripheral can stream the
     * frame straight out of it - this is the normal, recommended LVGL-ESP32
     * setup and the common case here. The fallback only matters if PSRAM is
     * somehow unavailable (heap fragmentation, a board with dead PSRAM): a
     * 10-line internal buffer is strictly better than a board that will not
     * boot. At this point in init (before BLE/Wi-Fi) internal DRAM still has
     * ~227 KB free, so even the smallest attempt is safe. */
    size_t draw_buffer_sz = 0;
    void *buf1 = NULL;
    void *buf2 = NULL;
    uint8_t used_lines = NEST_LVGL_DRAW_BUF_LINES;
    const char *alloc_site = "PSRAM";

    for (int attempt = 0; attempt < 3 && !(buf1 && buf2); ++attempt) {
        const bool use_psram = (attempt == 0);
        const uint8_t lines = use_psram ? NEST_LVGL_DRAW_BUF_LINES
                                        : (attempt == 1 ? 20 : 10);
        const uint32_t caps = use_psram ? (MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA)
                                        : (MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
        const size_t sz = NEST_LCD_H_RES * lines * sizeof(lv_color16_t);
        void *b1 = heap_caps_aligned_alloc(NEST_LCD_DMA_ALIGN, sz, caps);
        void *b2 = heap_caps_aligned_alloc(NEST_LCD_DMA_ALIGN, sz, caps);
        if (b1 && b2) {
            buf1 = b1;
            buf2 = b2;
            draw_buffer_sz = sz;
            used_lines = lines;
            alloc_site = use_psram ? "PSRAM" : "internal DRAM (fallback)";
            break;
        }
        if (b1) {
            heap_caps_free(b1);
        }
        if (b2) {
            heap_caps_free(b2);
        }
        ESP_LOGW(TAG, "draw buffer alloc failed: %u lines in %s", lines,
                 use_psram ? "PSRAM" : "internal DRAM");
    }
    ESP_RETURN_ON_FALSE(buf1 && buf2, ESP_ERR_NO_MEM, TAG,
                       "allocate LVGL draw buffers failed in PSRAM and internal DRAM");
    ESP_LOGI(TAG, "draw buffers %u B x2 (%u lines) in %s", (unsigned)draw_buffer_sz,
             used_lines, alloc_site);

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

    const esp_timer_create_args_t wdt_timer_args = {
        .callback = flush_wdt_cb,
        .name = "lcd_flush_wdt",
    };
    ESP_RETURN_ON_ERROR(esp_timer_create(&wdt_timer_args, &s_flush_wdt), TAG,
                        "create LCD flush watchdog failed");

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
