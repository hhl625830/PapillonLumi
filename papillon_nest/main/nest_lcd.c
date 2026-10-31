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

/* 4 lines. The LVGL draw buffers themselves live in PSRAM (see nest_lcd_init),
 * which keeps the scarce internal DRAM free for BLE/Wi-Fi. But the SPI master
 * driver cannot DMA straight out of PSRAM here (see psram_dma_direct below), so
 * for EVERY queued transaction it does
 *     spicommon_dma_setup_priv_buffer()  -> heap_caps_aligned_alloc(64, len,
 *                                            MALLOC_CAP_DMA|MALLOC_CAP_INTERNAL)
 *                                       -> memcpy  -> free
 * i.e. one internal bounce allocation and one full copy per flush
 * (spi_common.c:427-436). The request size is the transfer length, which is
 * bounded by max_transfer_sz below, so this line count directly caps how big a
 * contiguous internal DMA block every single flush must find.
 *
 * Measured 2026-10-18 with 20 lines (14.4 KB bounce requests):
 * "Failed to allocate priv TX buffer" 78x and "flush stuck (ISRAck missing)"
 * 77x in ~2 min - one-to-one. It is not the flush pipeline deadlocking: the
 * allocation fails, so the transaction never reaches the queue and the
 * completion interrupt can never fire, and the watchdog fires 90 ms later.
 * 8 lines -> 5.76 KB requests, roughly a third of the internal DRAM pressure
 * per flush and far more likely to be satisfiable in a fragmented heap.
 *
 * 2026-10-24: 8 lines turned out to be STILL too big, and the earlier "8 lines
 * is fine" reading was wrong because it compared against a 11-12 KB largest
 * block measured during INIT, not at runtime. Long-run serial capture on the
 * real device shows the steady-state picture:
 *     W (23960) heap low-water: intDMA 9199 B free / 5632 B largest
 *     W (28960) heap low-water: intDMA 9135 B free / 5632 B largest
 *     E (34679) Failed to allocate priv TX buffer   <- entering audio + Wi-Fi off
 * i.e. ~9 KB is FREE the whole time and the allocation still fails, because
 * the request needs 5760 B CONTIGUOUS and the largest block is 5632 B - short
 * by 128 bytes. It is pure fragmentation, not exhaustion, and the device sits
 * ON the edge from the moment it is idle, so any transient (entering
 * MUSIC/RHYTHM and tearing down the Wi-Fi association) pushes it over and the
 * screen freezes for good (every later flush fails the same way).
 *
 * 4 lines -> 2.88 KB requests, 78% headroom against the lowest largest block
 * ever observed at runtime (5120 B at t=159 s). The draw buffer row count and
 * max_transfer_sz are derived from this same macro, so one flush is still ONE
 * transaction - lowering it does NOT split flushes - and the extra transactions
 * cost nothing on the wire because the SPI clock is nowhere near saturated.
 *
 * psram_dma_direct (= SPI_TRANS_DMA_USE_PSRAM) is deliberately left OFF here.
 * It was historically avoided because on an earlier IDF it yielded a BLACK
 * SCREEN (GPDMA read PSRAM directly, saw not-yet-written-back cache lines).
 * T47 (2026-10-22) trialed flipping it back on under ESP-IDF v6.0.2, assuming
 * spi_common.c:438-439 does the C2M write-back itself - but on THIS board it
 * died at boot (DMA TX underflow / recycle spi transactions failed / reboot
 * loop), so the historical conclusion stands and the flag stays 0. The T47
 * root-cause fix therefore goes through M1 (draw buffer in internal
 * DMA-capable RAM, single buffer), not through eliminating the bounce. Until
 * M1 lands, NEST_LVGL_DRAW_BUF_LINES is what keeps the per-flush internal
 * bounce request inside the largest block runtime actually offers.
 *
 * 2026-10-24 (follow-up): that per-flush request is gone entirely. lvgl_flush_cb
 * now copies into s_flush_bounce, one buffer allocated once in internal DMA RAM,
 * so the pointer handed to the driver is esp_ptr_dma_capable() and
 * spicommon_dma_setup_priv_buffer() never allocates. NEST_LVGL_DRAW_BUF_LINES
 * now only sizes that resident bounce; it no longer has to fit inside whatever
 * largest block a fragmented heap happens to offer, and shrinking it further is
 * no longer a fix for anything. */
#define NEST_LVGL_DRAW_BUF_LINES 4

/* nest_dma_budget.h is what the OTA modules read (they are L0 and must not pull
 * in LVGL, so they cannot use this file's constants). This assert is what keeps
 * the two from drifting: raising NEST_LVGL_DRAW_BUF_LINES until a single flush
 * asks for more than the OTA guard reserves becomes a BUILD ERROR here, instead
 * of a screen that only tears while a download is running. Change both together. */
#include "nest_dma_budget.h"
_Static_assert(NEST_LCD_SPI_MAX_TRANSFER_SIZE <= NEST_LCD_FLUSH_DMA_BUDGET_BYTES,
               "A single LCD flush can request more internal DMA than the OTA guard "
               "reserves: lower NEST_LVGL_DRAW_BUF_LINES or raise "
               "NEST_LCD_FLUSH_DMA_BUDGET_BYTES (see nest_dma_budget.h)");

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
/* M3 (T47): only WARN when the largest contiguous internal-DMA block drops
 * below this. The flush path no longer borrows internal DRAM (M2), but some
 * other subsystem may still be eating it - this catches WHO, without spamming
 * the console at INFO and risking the USB-CDC write-block hang (T46 lesson). */
#define NEST_LCD_PROBE_LOW_WATER_B 8192U
static uint32_t s_flush_seq = 0;
static bool s_flush_acked = true;
/* Issues that have not been acked by the completion ISR yet. Read in the flush
 * watchdog log: a count >> 1 means transfers are piling up, 1 means this frame
 * alone never completed. */
static volatile uint32_t s_flush_outstanding;
static esp_timer_handle_t s_flush_wdt = NULL;

/* Step 0 perf probe: flush latency, accumulated on every flush and logged
 * periodically by s_flush_stats_timer (non-ISR - logging from the SPI
 * completion ISR is unsafe). */
static int64_t  s_flush_start_us;
static uint32_t s_flush_px;

/* 常驻 internal-DMA bounce 缓冲（2026-10-24：切页死屏的根治）。
 *
 * 帧缓冲在 PSRAM，SPI 不能直发，于是 spi_common.c 每次事务都要临时申请一块
 * 连续的 internal DMA 缓冲再释放（spicommon_dma_setup_priv_buffer）。稳态下
 * intDMA 只剩 ~9 KB 空闲、最大连续块 5120 B，而 8 行时每次要 5760 B —— 申请
 * 必然失败，事务根本没进队列，完成中断永不来，屏幕就此冻住（日志里
 * "Failed to allocate priv TX buffer" 和 "flush stuck" 一一对应）。
 * 缩小行数只是把申请压进最大块以内，仍在反复申请/释放、仍在碎片化。
 *
 * 根治办法是自己持有一块 internal DMA 缓冲：刷屏前把 PSRAM 里的渲染结果拷
 * 进来，交给驱动的指针本身就是 internal DMA，esp_ptr_dma_capable() 为真，
 * need_malloc 为假，驱动一次都不再申请。代价是一次 memcpy，与它原本要做的
 * bounce 拷贝同量级，且拷到 internal 之后再做字节交换比在 PSRAM 上快。
 *
 * 独占性成立：LVGL 在 draw_buf_flush()/refr_area_part() 里都会先
 * wait_for_flushing()，任一时刻只有一笔事务在飞，所以复用同一块缓冲安全。
 * 大小取 NEST_LCD_SPI_MAX_TRANSFER_SIZE（= 一次刷屏的最大字节数），越界时
 * 退回原来的直传路径，绝不越界写。 */
static uint8_t *s_flush_bounce = NULL;
static uint32_t s_flush_count, s_flush_full_count;
static uint64_t s_flush_sum_us, s_flush_full_sum_us;
static uint32_t s_flush_max_us, s_flush_full_max_us;
static esp_timer_handle_t s_flush_stats_timer;
/* Draw-load probe: every flush pushes exactly the pixels LVGL redrew this
 * round, so summing flush AREAS (not just their durations) tells us how much
 * the software renderer actually had to produce per second. That is the number
 * behind "lvgl eats 66% CPU", and the one to compare before/after cutting the
 * amount of redraw work. Windowed (reset each report) so before/after diffs
 * are readable. */
static uint64_t s_flush_px_sum;
static int64_t  s_flush_win_start_us;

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

/* Deep-idle power lever: when the screensaver engages we put the ST77916 into
 * sleep (SLPIN) and switch the backlight fully off. The panel retains its GRAM,
 * so on wake (SLPOUT + the 120 ms the controller needs before commands, then
 * DISPON) the last frame is still there. The 120 ms is taken from the vendor
 * init table's {0x11, ..., 120} entry - the controller ignores traffic sent
 * before it.
 *
 * Re-entry is guarded so a steady-state screensaver tick never re-pokes the
 * controller. set_backlight() still ramps independently, so the two move
 * together on the saver edge without fighting. */
static bool s_display_sleeping = false;

esp_err_t nest_lcd_display_sleep(bool sleep)
{
    if (!s_panel || !s_panel_io || !s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (sleep == s_display_sleeping) {
        return ESP_OK;
    }
    if (sleep) {
        esp_lcd_panel_io_tx_param(s_panel_io, 0x10, NULL, 0); /* SLPIN */
        vTaskDelay(pdMS_TO_TICKS(5));
        esp_lcd_panel_disp_on_off(s_panel, false);            /* DISPOFF */
    } else {
        esp_lcd_panel_io_tx_param(s_panel_io, 0x11, NULL, 0); /* SLPOUT */
        vTaskDelay(pdMS_TO_TICKS(120));                       /* tSLPOUT */
        esp_lcd_panel_disp_on_off(s_panel, true);             /* DISPON */
    }
    s_display_sleeping = sleep;
    ESP_LOGI(TAG, "display %s", sleep ? "sleep" : "wake");
    return ESP_OK;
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
            /* M2 (T47) REVERTED 2026-10-22: psram_dma_direct=1 was trialed on
             * ESP-IDF v6.0.2 assuming spi_common.c:438-439 does the cache
             * write-back (esp_cache_msync C2M) itself. It does NOT save this
             * board: the flashed firmware died at boot with
             *   "DMA TX underflow" / "recycle spi transactions failed" /
             *   "draw_bitmap failed" / "flush stuck (ISRAck missing)" and a
             * rst:0x15 reboot loop - i.e. worse than the old "black screen".
             * So the historical conclusion stands: the QSPI ST77916 path cannot
             * DMA straight out of PSRAM on this board. Keep 0 (the proven
             * internal-bounce path). The T47 root-cause fix now goes through M1
             * (move the LVGL draw buffer into internal DMA-capable RAM, single
             * buffer) instead of eliminating the bounce. */
            .psram_dma_direct = 0,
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

/* Wipe the whole panel GRAM to black exactly once at init.
 *
 * LVGL renders in PARTIAL mode with 20-line bands, so it only ever writes the
 * dirty rectangles. Any region that is never dirtied keeps whatever the panel
 * GRAM held from before - on a freshly flashed board that is the Waveshare
 * factory demo ("ESP32-S3-Touch-LCD-1.85 Test" / "SD Card"). That ghost only
 * becomes visible when a flush gets dropped, e.g. when the SPI DMA bounce
 * buffer allocation fails under OTA memory pressure (boot log:
 * "Failed to allocate priv TX buffer"). Painting the full panel black once
 * removes the factory image for good and turns any future dropped flush into
 * black instead of a stale demo screenshot.
 *
 * Called from init_lvgl() right after the LVGL flush callback is registered and
 * before the lvgl task exists, so it reuses notify_lvgl_flush_ready() through
 * the s_gram_wipe_active flag rather than registering a second callback (double
 * registration makes ESP-IDF log "Callback on_color_trans_done was already set").
 * nest_lcd_init() then enables the backlight, so the wipe itself is invisible. */
static volatile bool s_gram_wipe_active;
static volatile bool s_gram_wipe_ack;

static esp_err_t clear_panel_black(void)
{
    const int band_lines = NEST_LVGL_DRAW_BUF_LINES;
    const size_t band_bytes = (size_t)NEST_LCD_H_RES * (size_t)band_lines * sizeof(uint16_t);
    uint16_t *band = heap_caps_malloc(band_bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (band == NULL) {
        ESP_LOGW(TAG, "GRAM wipe: no internal DMA buffer (%u B); skipping", (unsigned)band_bytes);
        return ESP_ERR_NO_MEM;
    }
    memset(band, 0, band_bytes);

    s_gram_wipe_active = true;
    esp_err_t err = ESP_OK;
    for (int y = 0; y < NEST_LCD_V_RES; y += band_lines) {
        const int y_end = MIN(y + band_lines, NEST_LCD_V_RES);
        s_gram_wipe_ack = false;
        err = esp_lcd_panel_draw_bitmap(s_panel, 0, y, NEST_LCD_H_RES, y_end, band);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "GRAM wipe: band y=%d failed (%s)", y, esp_err_to_name(err));
            break;
        }
        /* Wait for this band's DMA to land before reusing `band`. A timeout is
         * harmless: the buffer is all zeros, so the next band re-sends the same
         * bytes. */
        const int64_t deadline = esp_timer_get_time() + 100 * 1000;
        while (!s_gram_wipe_ack && esp_timer_get_time() < deadline) {
            vTaskDelay(1);
        }
        if (!s_gram_wipe_ack) {
            ESP_LOGW(TAG, "GRAM wipe: band y=%d completion timeout", y);
        }
    }
    s_gram_wipe_active = false;
    heap_caps_free(band);

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "panel GRAM wiped to black (%dx%d, %d-line bands)",
                 NEST_LCD_H_RES, NEST_LCD_V_RES, band_lines);
    }
    return err;
}

static bool notify_lvgl_flush_ready(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_io_event_data_t *edata,
                                    void *user_ctx)
{
    (void)panel_io;
    (void)edata;

    /* GRAM wipe in progress (clear_panel_black): acknowledge the band transfer
     * without touching LVGL's flush state machine. */
    if (s_gram_wipe_active) {
        s_gram_wipe_ack = true;
        return false;
    }

    lv_display_t *display = (lv_display_t *)user_ctx;
    lv_display_flush_ready(display);
    s_flush_acked = true;   /* real ISR completed this flush -> invalidate the watchdog */
    if (s_flush_outstanding > 0) {
        s_flush_outstanding--;
    }

    /* Step 0 probe: accumulate flush latency (byte swap + DMA arm + bus
     * transfer). s_flush_start_us is set in lvgl_flush_cb. */
    int64_t dt = esp_timer_get_time() - s_flush_start_us;
    if (dt >= 0) {
        s_flush_px_sum += s_flush_px;
        s_flush_count++;
        s_flush_sum_us += (uint64_t)dt;
        if ((uint32_t)dt > s_flush_max_us) {
            s_flush_max_us = (uint32_t)dt;
        }
        if (s_flush_px >= (uint32_t)(NEST_LCD_H_RES * NEST_LCD_V_RES)) {
            s_flush_full_count++;
            s_flush_full_sum_us += (uint64_t)dt;
            if ((uint32_t)dt > s_flush_full_max_us) {
                s_flush_full_max_us = (uint32_t)dt;
            }
        }
    }
    return false;
}

/* Step 0 probe: periodic, non-ISR log of accumulated flush latency. */
static void flush_stats_timer_cb(void *arg)
{
    (void)arg;
    if (s_flush_count == 0) {
        return;
    }
    const int64_t now = esp_timer_get_time();
    int64_t win_us = now - s_flush_win_start_us;
    if (win_us <= 0) {
        win_us = 1;
    }
    const uint64_t panel_px = (uint64_t)NEST_LCD_H_RES * (uint64_t)NEST_LCD_V_RES;
    const uint64_t px_per_s = (s_flush_px_sum * 1000000ULL) / (uint64_t)win_us;
    const uint64_t px_per_flush = s_flush_px_sum / s_flush_count;
    /* Every flush has to find ONE contiguous internal DMA block to bounce the
     * frame through (see NEST_LVGL_DRAW_BUF_LINES), so these two say whether a
     * failed flush was fragmentation (largest small, total still large) or
     * genuine exhaustion (both small). */
    const size_t dma_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    const size_t dma_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);

    ESP_LOGI(TAG, "flush probe: n=%u avg=%uus max=%uus | load %llu px/s (%u%% panel/s), "
                  "avg %llu px/flush | full(%ux%u) n=%u avg=%uus max=%uus | "
                  "intDMA %uB free / %uB largest",
             s_flush_count, (unsigned)(s_flush_sum_us / s_flush_count), s_flush_max_us,
             (unsigned long long)px_per_s,
             (unsigned)((px_per_s * 100) / panel_px),
             (unsigned long long)px_per_flush,
             NEST_LCD_H_RES, NEST_LCD_V_RES,
             s_flush_full_count,
             s_flush_full_count ? (unsigned)(s_flush_full_sum_us / s_flush_full_count) : 0,
             s_flush_full_max_us,
             (unsigned)dma_free, (unsigned)dma_largest);

    /* M3 (T47): event-triggered only. With M2 the flush no longer depends on
     * this block, but if a separate subsystem transiently eats internal DRAM we
     * still want to know WHO - and only when it actually dips, never on the
     * normal 5 s tick (avoids the INFO write-block hang from T46). */
    if (dma_largest < NEST_LCD_PROBE_LOW_WATER_B) {
        ESP_LOGW(TAG, "heap low-water: intDMA %u B free / %u B largest (threshold %u B)",
                 (unsigned)dma_free, (unsigned)dma_largest,
                 (unsigned)NEST_LCD_PROBE_LOW_WATER_B);
    }

    /* Reset the window so consecutive reports are comparable (before/after a
     * UI change) instead of a lifetime average. */
    s_flush_count = 0;
    s_flush_sum_us = 0;
    s_flush_max_us = 0;
    s_flush_full_count = 0;
    s_flush_full_sum_us = 0;
    s_flush_full_max_us = 0;
    s_flush_px_sum = 0;
    s_flush_win_start_us = now;
}

static void lvgl_flush_cb(lv_display_t *display, const lv_area_t *area, uint8_t *px_map)
{
    int offsetx1 = area->x1;
    int offsetx2 = area->x2;
    int offsety1 = area->y1;
    int offsety2 = area->y2;

    uint32_t px_cnt = (uint32_t)(offsetx2 + 1 - offsetx1) * (uint32_t)(offsety2 + 1 - offsety1);
    /* An empty redraw ships nothing: esp_lcd has no bytes to push, so it never
     * arms the DMA and never raises the completion interrupt - the flush
     * watchdog would then report a phantom "stuck" for a frame that was simply
     * never sent. Toggling the second-hand lines can produce exactly this: the
     * clipped area collapses to nothing. Complete it here instead. */
    if (px_cnt == 0) {
        lv_display_flush_ready(display);
        return;
    }

    s_flush_start_us = esp_timer_get_time();
    s_flush_px = px_cnt;

    /* Per-pixel byte swap. LVGL emits native RGB565, but the ST77916 expects the
     * two bytes of every pixel swapped on the wire. It has to stay on the CPU:
     *   - esp_lcd_panel_io_spi's flags have no swap_color_bytes - that field only
     *     exists on the I80 bus (esp_lcd_io_i80.h) and does not compile here;
     *   - LVGL 9 dropped LV_COLOR_16_SWAP, so the renderer cannot be asked to
     *     emit the swapped byte order directly either.
     * The scan is therefore unavoidable, and it is part of what the Step 0
     * flush probe below measures. */
    /* 拷进常驻 internal DMA bounce 再做交换（有 bounce 时）：交给驱动的指针
     * 必须是 internal DMA，否则驱动每次都要自己申请/释放一块临时缓冲。
     * 字节交换放在 internal 上做，比在 PSRAM 上原地扫一遍更快。 */
    uint8_t *tx_buf = px_map;
    const size_t tx_bytes = (size_t)px_cnt * 2u;   /* RGB565 */
    if (s_flush_bounce != NULL && tx_bytes <= NEST_LCD_SPI_MAX_TRANSFER_SIZE) {
        memcpy(s_flush_bounce, px_map, tx_bytes);
        lv_draw_sw_rgb565_swap(s_flush_bounce, px_cnt);
        tx_buf = s_flush_bounce;
    } else {
        lv_draw_sw_rgb565_swap(px_map, px_cnt);
    }

    /* Step 0 probe: sample the dirty rect every 32 flushes (~once a second at
     * idle). Pixel counts alone say HOW MUCH is redrawn; the coordinates say
     * WHAT, which is what identifies a redraw source parked at idle. */
    if ((s_flush_seq & 0x1F) == 0) {
        ESP_LOGI(TAG, "dirty: (%d,%d)-(%d,%d) %ux%u = %u px",
                 offsetx1, offsety1, offsetx2, offsety2,
                 (unsigned)(offsetx2 + 1 - offsetx1),
                 (unsigned)(offsety2 + 1 - offsety1), px_cnt);
    }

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
    /* Arm the expectation of an ack BEFORE queueing the transfer.
     *
     * esp_lcd_panel_draw_bitmap() is asynchronous: the DMA can finish and its
     * completion ISR can run *while the call is still returning*. Clearing
     * s_flush_acked afterwards therefore threw away an ack that had already
     * arrived, and the watchdog then fired 90 ms later reporting a transfer that
     * had in fact succeeded - every "stuck (ISRAck missing)" line in the log was
     * this race, not a stuck SPI bus. Small dirty rects complete in microseconds
     * and so hit it constantly, which is why it got louder as redraw areas
     * shrank (and why it looked core-affinity related: anything that changes how
     * soon the ISR lands changes how often the ack is clobbered).
     *
     * Order matters: arm first, then queue. Nothing below re-clears the flag. */
    s_flush_acked = false;
    s_flush_outstanding++;
    if (s_flush_wdt) {
        esp_timer_stop(s_flush_wdt);
        esp_timer_start_once(s_flush_wdt, NEST_LCD_FLUSH_WDT_TIMEOUT_MS * 1000);
    }

    esp_err_t ret = ESP_FAIL;
    for (int attempt = 0; attempt < 3; ++attempt) {
        ret = esp_lcd_panel_draw_bitmap(s_panel, offsetx1, offsety1,
                                        offsetx2 + 1, offsety2 + 1, tx_buf);
        if (ret == ESP_OK) {
            break;
        }
        ESP_LOGW(TAG, "draw_bitmap attempt %d failed (%s); retrying",
                 attempt, esp_err_to_name(ret));
        vTaskDelay(pdMS_TO_TICKS(2));
    }

    if (ret == ESP_OK) {
        s_flush_seq++;
    } else {
        /* Synchronous failure: drop the frame ourselves so LVGL can continue. */
        ESP_LOGW(TAG, "draw_bitmap gave up (%s); dropping frame to avoid flush deadlock",
                 esp_err_to_name(ret));
        lv_display_flush_ready(display);
        s_flush_acked = true;   /* nothing left in flight */
        if (s_flush_outstanding > 0) {
            s_flush_outstanding--;   /* nothing was actually queued */
        }
        if (s_flush_wdt) {
            esp_timer_stop(s_flush_wdt);
        }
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
        ESP_LOGW(TAG, "flush %u stuck (ISRAck missing) -> force flush_ready"
                      " [outstanding=%u px=%u]",
                 s_flush_seq, (unsigned)s_flush_outstanding, (unsigned)s_flush_px);
        /* Whatever was in flight is being abandoned; do not let it leak into
         * the next window's accounting. */
        s_flush_outstanding = 0;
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
        /* The internal-DRAM fallbacks must stay SMALL. These buffers are then
         * also the thing each flush gets bounced through, so an oversized one
         * here is what used to starve every later flush (see the note above
         * NEST_LVGL_DRAW_BUF_LINES). */
        const uint8_t lines = use_psram ? NEST_LVGL_DRAW_BUF_LINES
                                        : (attempt == 1 ? 4 : 2);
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

    /* 常驻 bounce：此刻（BLE/Wi-Fi 起来之前）internal DRAM 还有 ~227 KB，
     * 一次性拿走 NEST_LCD_SPI_MAX_TRANSFER_SIZE 换掉之后每一次刷屏的临时申请。
     * 拿不到就照旧走驱动自己的分配路径并告警，而不是起不来。 */
    s_flush_bounce = heap_caps_aligned_alloc(NEST_LCD_DMA_ALIGN,
                                             NEST_LCD_SPI_MAX_TRANSFER_SIZE,
                                             MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (s_flush_bounce != NULL) {
        ESP_LOGI(TAG, "flush bounce %u B resident in internal DRAM (no per-flush alloc)",
                 (unsigned)NEST_LCD_SPI_MAX_TRANSFER_SIZE);
    } else {
        ESP_LOGW(TAG, "flush bounce alloc failed (%u B internal DMA) - falling back to "
                      "per-flush priv TX allocation",
                 (unsigned)NEST_LCD_SPI_MAX_TRANSFER_SIZE);
    }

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

    /* Step 0 perf probe: log flush latency every 5 s from a timer task (not the
     * SPI completion ISR, where logging is unsafe). */
    const esp_timer_create_args_t stats_timer_args = {
        .callback = flush_stats_timer_cb,
        .name = "lcd_flush_stats",
    };
    ESP_RETURN_ON_ERROR(esp_timer_create(&stats_timer_args, &s_flush_stats_timer), TAG,
                        "create LCD flush stats timer failed");
    s_flush_win_start_us = esp_timer_get_time();
    ESP_RETURN_ON_ERROR(esp_timer_start_periodic(s_flush_stats_timer, 5000000), TAG,
                        "start LCD flush stats timer failed");

    const esp_lcd_panel_io_callbacks_t callbacks = {
        .on_color_trans_done = notify_lvgl_flush_ready,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_panel_io_register_event_callbacks(s_panel_io, &callbacks, s_display), TAG,
                        "register LVGL flush callback failed");

    /* Wipe the panel GRAM while the backlight is still off (nest_lcd_init enables
     * it after this) and before the lvgl task starts drawing. */
    (void)clear_panel_black();

    /* SMP affinity must be explicit, NOT left at tskNO_AFFINITY.
     *
     * app_main is pinned to core1 (CONFIG_ESP_MAIN_TASK_AFFINITY_CPU1), so a bare
     * xTaskCreate() here inherits core1 - where the other heavy producers already
     * live. Measured on this board (2026-10-18): with lvgl on core1 the SPI
     * transfer-complete ISR occasionally takes >90 ms to ack, tripping the flush
     * watchdog ("stuck (ISRAck missing)") about once every 2.5 s even though
     * nothing is actually broken - roughly every fourth frame force-completes.
     * Pinned to core0 it is clean. Do not unpin this again. */
    BaseType_t task_created =
        xTaskCreatePinnedToCore(lvgl_task, "lvgl", NEST_LVGL_TASK_STACK_SIZE, NULL,
                                NEST_LVGL_TASK_PRIORITY, NULL, 0);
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
    /* Backlight stays off until after init_lvgl(): the one-shot GRAM wipe inside
     * init_lvgl() then runs invisibly, so the factory demo image that a freshly
     * flashed panel still holds is never visible. */
    ESP_RETURN_ON_ERROR(init_lvgl(), TAG, "initialize LVGL failed");
    ESP_RETURN_ON_ERROR(init_backlight(), TAG, "initialize backlight failed");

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
