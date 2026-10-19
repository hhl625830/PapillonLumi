#pragma once

/* One number, shared by the LCD driver and the OTA guard.
 *
 * WHY THIS IS ITS OWN HEADER
 * --------------------------
 * Every LCD flush has to borrow ONE contiguous internal-DMA block to bounce the
 * frame through: the LVGL draw buffer lives in PSRAM, and the SPI master driver
 * copies each transaction into an internal buffer before handing it to GDMA
 * (esp_driver_spi/src/gpspi/spi_common.c -> spicommon_dma_setup_priv_buffer() -
 * PER TRANSACTION, not per bus). If that allocation fails, the transaction never
 * reaches the queue, the completion interrupt never fires, and the frame is
 * dropped. Measured on this board (2026-10-19):
 *     "Failed to allocate priv TX buffer"   78x
 *     "flush stuck (ISRAck missing)"         77x
 * one-to-one, and when it happens repeatedly the screen visibly tears (the
 * earlier "the screen broke" report was the same mechanism, just severe).
 *
 * Measured steady state: the largest internal DMA block sits at 11776 B once
 * BLE/Wi-Fi have taken their reserved share. Any single allocation above that
 * can never succeed - which is why NEST_LVGL_DRAW_BUF_LINES in nest_lcd.c is
 * what it is, and why it must not be raised casually.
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
 * Derived from NEST_LCD_H_RES * NEST_LVGL_DRAW_BUF_LINES * 2 = 360 * 8 * 2. */
#define NEST_LCD_FLUSH_DMA_BUDGET_BYTES 5760U

/* Extra headroom the OTA guard wants on top of the budget, to cover the 64-byte
 * alignment and heap header of a bounce allocation plus a second in-flight
 * transfer. Below the budget alone is a HARD refusal; below budget+margin is
 * only a warning and the transfer proceeds. */
#define NEST_LCD_FLUSH_DMA_MARGIN_BYTES 2048U
