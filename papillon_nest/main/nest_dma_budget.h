#pragma once

/* One number, shared by the LCD driver and the OTA guard.
 *
 * WHY THIS IS ITS OWN HEADER
 * --------------------------
 * Every LCD flush USED to borrow ONE contiguous internal-DMA block to bounce the
 * frame through: the LVGL draw buffer lives in PSRAM, and the SPI master driver
 * copied each transaction into an internal buffer before handing it to GDMA
 * (esp_driver_spi/src/gpspi/spi_common.c -> spicommon_dma_setup_priv_buffer() -
 * PER TRANSACTION, not per bus). If that allocation failed, the transaction never
 * reached the queue, the completion interrupt never fired, and the frame was
 * dropped. Measured on this board (2026-10-19):
 *     "Failed to allocate priv TX buffer"   78x
 *     "flush stuck (ISRAck missing)"         77x
 * one-to-one, and when it happens repeatedly the screen visibly tears (the
 * earlier "the screen broke" report was the same mechanism, just severe).
 *
 * T47 (2026-10-22) TRIED to flip psram_dma_direct ON, assuming ESP-IDF v6.0.2
 * writes the TX buffer back to PSRAM via esp_cache_msync(C2M) itself. It was
 * REVERTED: on this board the flag dies at boot (DMA TX underflow / recycle spi
 * transactions failed / rst:0x15 reboot loop). So the bounce below is live, not
 * historical, and this header is an ACTIVE guard - not defense-in-depth. Any
 * future reader who assumes "the bounce is already gone" is wrong; check
 * io_config.flags.psram_dma_direct in nest_lcd.c, which is 0.
 *
 * Measured steady state at RUNTIME (2026-10-24, serial long run, after BLE and
 * Wi-Fi have taken their share):
 *     intDMA 9199 B free / 5632 B largest   (idle, t=24 s)
 *     intDMA 9135 B free / 5632 B largest   (idle, t=29 s)
 *     intDMA 9007 B free / 5120 B largest   (after entering audio, t=159 s)
 * NOTE: an earlier note here claimed 11776 B largest. That figure was an
 * INIT-time measurement and is ~2x optimistic; do NOT use it to size anything.
 * The number that matters is 5120 B - the lowest largest block actually
 * observed while the device was running. A single flush allocation above that
 * will fail the moment the heap happens to be split that way, which is exactly
 * how the screen froze on 2026-10-24 (5760 B requested vs 5632 B available).
 *
 * The OTA paths must therefore refuse to start (or at least warn) when the
 * headroom has already fallen below what one flush needs: a download pushes
 * internal DRAM lower still, and the visible result is a broken screen for the
 * entire transfer. That is a worse outcome than a refused OTA.
 *
 * This header deliberately depends on NOTHING - not even esp_err.h - so the OTA
 * modules can include it. nest_ota.c is L0 and must not pull in LVGL, which
 * nest_lcd.h does. nest_lcd.c asserts at COMPILE time that its own derived
 * transfer size still fits this budget, so the two cannot silently drift apart. */

/* Largest contiguous internal-DMA block a single LCD flush will ever request.
 * Derived from NEST_LCD_H_RES * NEST_LVGL_DRAW_BUF_LINES * 2 = 360 * 4 * 2. */
#define NEST_LCD_FLUSH_DMA_BUDGET_BYTES 2880U

/* Extra headroom the OTA guard wants on top of the budget, to cover the 64-byte
 * alignment and heap header of a bounce allocation plus a second in-flight
 * transfer. Below the budget alone is a HARD refusal; below budget+margin is
 * only a warning and the transfer proceeds. */
#define NEST_LCD_FLUSH_DMA_MARGIN_BYTES 2048U
