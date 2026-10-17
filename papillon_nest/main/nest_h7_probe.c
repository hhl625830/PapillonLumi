/*
 * H7 board-level measurement probe (added 2026-10-17, QA). See the header for
 * why this exists and why it prints numbers instead of verdicts.
 *
 * MEASUREMENT RULES TAKEN FROM H7_实测判据表_2026-10-11.md
 * -------------------------------------------------------
 * 1. `free` and `max_blk` only. NOT `esp_get_minimum_free_heap_size()`: its
 *    MALLOC_CAP_DEFAULT includes the 8 MB PSRAM (CONFIG_SPIRAM_USE_MALLOC=y),
 *    so it is a PSRAM watermark and says nothing about internal DRAM
 *    (H7 §0.3).
 * 2. Every number here is MALLOC_CAP_INTERNAL / MALLOC_CAP_DMA.
 * 3. Disconnect events land asynchronously, so M1 samples at +1 s AND +5 s
 *    and the delta is taken from the later one (H7 §1).
 * 4. Read the noise spread before trusting any delta: H7 §0.4 replaces the
 *    4 KB band with the measured spread N if N > 4 KB. This probe does not
 *    measure N - do that separately before reading these numbers as signal.
 *
 * NUMBERS IN THIS FILE (all measured on this board, 2026-10-17, 150 s run):
 *   steady state        internal=18339  max_blk=10752  dma=11419
 *   Wi-Fi associated    internal=17187  max_blk=10752  dma=11303   (t=7848)
 *   after disconnect    internal=17523  max_blk=10752  dma=11359   (t=8349)
 *   => the one delta observed so far is +56 B, i.e. indistinguishable from
 *      noise, consistent with "disconnect frees 0 bytes". ONE sample only.
 *   CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL = 1024 (sdkconfig:2482); it was 16384
 *      until 2026-10-12 (sdkconfig.defaults:112).
 *   Anchor A = 56 KB (Wi-Fi total internal cost, app_main.c:693-697).
 *   Anchor C = 32 KB (NimBLE controller needs > 31 KB contiguous; measured
 *      max_blk=31744 at heap[wifi], and 10752 in steady state).
 */

#include "sdkconfig.h"

#include "nest_h7_probe.h"

#if defined(CONFIG_PAPILLON_NEST_RADIO_COEX_TEST) && CONFIG_PAPILLON_NEST_RADIO_COEX_TEST

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "nest_wifi.h"

static const char *TAG = "papillon_nest";

/* Bounded waits only (AGENTS.md §6.2 bans portMAX_DELAY). 20 s is longer than
 * the manual §10.10 15 s association timeout, so a slow AP is not mistaken for
 * a dead one. */
#define H7_ASSOC_POLL_MS   500
#define H7_ASSOC_TRIES     40                       /* 40 x 500 ms = 20 s */
#define H7_SETTLE_SHORT_MS 1000                     /* H7 §1: t+1 s        */
#define H7_SETTLE_LONG_MS  5000                     /* H7 §1: t+5 s        */
#define H7_CYCLES          5                        /* H7 §2: five rounds  */

static void h7_snap(const char *label)
{
    ESP_LOGI(TAG,
             "[H7] %-16s internal=%u max_blk=%u dma=%u spiram=%u", label,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

static void h7_wait_ms(uint32_t ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms));
}

/* Bring the association up without touching the coex policy: connect_saved()
 * is the L0 call that lifts the reconnect suppression that
 * nest_wifi_disconnect() installs (nest_wifi.c:333-341). Calling
 * esp_wifi_connect() directly would leave the driver refusing to associate. */
static bool h7_associate(void)
{
    const esp_err_t ret = nest_wifi_connect_saved();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "[H7] connect_saved ret=%d (%s)", (int)ret,
                 esp_err_to_name(ret));
    }
    for (int i = 0; i < H7_ASSOC_TRIES; ++i) {
        if (nest_wifi_is_connected()) {
            return true;
        }
        h7_wait_ms(H7_ASSOC_POLL_MS);
    }
    return false;
}

void nest_h7_probe_m1(void)
{
    ESP_LOGI(TAG, "[H7] M1 begin");

    if (!h7_associate()) {
        ESP_LOGE(TAG, "[H7] M1 associated=0 - no delta, fix association first");
        return;
    }
    ESP_LOGI(TAG, "[H7] M1 associated=1");

    const size_t free_assoc = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const size_t blk_assoc = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    const size_t dma_assoc = heap_caps_get_free_size(MALLOC_CAP_DMA);
    h7_snap("M1.t1_associated");

    const esp_err_t ret = nest_wifi_disconnect();
    ESP_LOGI(TAG, "[H7] M1 disconnect ret=%d (%s)", (int)ret, esp_err_to_name(ret));

    h7_wait_ms(H7_SETTLE_SHORT_MS);
    h7_snap("M1.t2_post_1s");
    h7_wait_ms(H7_SETTLE_LONG_MS);
    h7_snap("M1.t3_post_5s");

    const size_t free_after = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const size_t blk_after = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    const size_t dma_after = heap_caps_get_free_size(MALLOC_CAP_DMA);

    /* Signed: a negative delta (memory got worse) is a legitimate answer and
     * must not be hidden by unsigned subtraction. */
    ESP_LOGI(TAG, "[H7] M1 d_internal=%d d_max_blk=%d d_dma=%d",
             (int)free_after - (int)free_assoc,
             (int)blk_after - (int)blk_assoc,
             (int)dma_after - (int)dma_assoc);
    ESP_LOGI(TAG, "[H7] M1 end - compare against the noise spread, not 4 KB");
}

void nest_h7_probe_m2_burst(void)
{
    ESP_LOGI(TAG, "[H7] M2 begin (%d cycles)", (int)H7_CYCLES);

    if (!h7_associate()) {
        ESP_LOGE(TAG, "[H7] M2 base associated=0 - no delta, fix association first");
        return;
    }

    const size_t free_base = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const size_t dma_base = heap_caps_get_free_size(MALLOC_CAP_DMA);
    h7_snap("M2.base");

    for (int cyc = 1; cyc <= H7_CYCLES; ++cyc) {
        const esp_err_t rs = esp_wifi_stop();
        ESP_LOGI(TAG, "[H7] M2 cyc=%d stop ret=%d (%s)", cyc, (int)rs,
                 esp_err_to_name(rs));
        h7_wait_ms(H7_SETTLE_SHORT_MS);
        h7_snap("M2.stopped");

        const esp_err_t rr = esp_wifi_start();
        ESP_LOGI(TAG, "[H7] M2 cyc=%d start ret=%d (%s)", cyc, (int)rr,
                 esp_err_to_name(rr));
        h7_wait_ms(H7_SETTLE_SHORT_MS);

        /* start() raises WIFI_EVENT_STA_START, which nest_wifi.c:124 turns
         * into an automatic esp_wifi_connect(); wait for it rather than
         * dialling again. */
        bool back = false;
        for (int i = 0; i < H7_ASSOC_TRIES && !back; ++i) {
            back = nest_wifi_is_connected();
            if (!back) {
                h7_wait_ms(H7_ASSOC_POLL_MS);
            }
        }
        ESP_LOGI(TAG, "[H7] M2 cyc=%d re-associated=%d", cyc, (int)back);
        h7_snap("M2.restarted");
    }

    const size_t free_final = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const size_t dma_final = heap_caps_get_free_size(MALLOC_CAP_DMA);
    h7_snap("M2.final");

    ESP_LOGI(TAG, "[H7] M2 d_internal=%d d_dma=%d (leak = final - base)",
             (int)free_final - (int)free_base, (int)dma_final - (int)dma_base);
    ESP_LOGI(TAG, "[H7] M2 end - read the M2.stopped series for a monotonic "
                  "decline; that is the leak criterion, not this single delta");
}

#endif /* CONFIG_PAPILLON_NEST_RADIO_COEX_TEST */
