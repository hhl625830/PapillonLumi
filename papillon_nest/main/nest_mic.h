#pragma once

/*
 * L0 HAL: microphone capture - ICS-43434 on I2S1 RX.
 *
 * Authoritative hardware facts come from AGENTS.md §5.4 and T26; the short
 * version, because getting any of it wrong costs a day:
 *
 *   - The fitted part is the **ICS-43434** (Rev 2.0 board). The
 *     MSM261S4030H0R in older BOMs is discontinued and is NOT pin-compatible.
 *   - Wiring: BCK=IO15 / WS=IO2 / DIN=IO39. No MCLK (the mic is a clock-less
 *     I2S slave) and no I2C control surface at all.
 *   - Frame: 24-bit word inside a 32-bit slot, 64 SCK per WS period.
 *   - **Read it at 16-bit**, never 24-bit. ESP-IDF forces mclk_multiple to a
 *     multiple of 3 for 24-bit, so it must be 384: 48000 * 384 = 18.432 MHz,
 *     which this chip (no APLL) cannot divide cleanly out of 160 MHz. The
 *     3.5 % error makes the RX sample point walk off the data word and every
 *     read comes back as a sliding full-scale square wave. 16-bit frees mclk
 *     from that rule: 256 -> a 0.16 % error and a locked sample point.
 *     Cost: the mic's low 8 bits are dropped, which is fine for level/beat.
 *
 * Output shape
 * ------------
 * Consumers get **mono int16** at the requested rate. The wire carries two
 * slots, but the mic is mono: its LR pin is pulled low internally, and
 * measurement shows both slots reading the same sample, so slot 0 is taken and
 * slot 1 is discarded. That is the same "first slot is the microphone"
 * assumption nest_beat already documents.
 *
 * Why a sink callback and not a direct nest_beat call
 * ---------------------------------------------------
 * This is L0; nest_beat is L2. A HAL that calls up into a service would be an
 * upward dependency and would also drag the beat detector's idea of a frame
 * into the driver. So this module hands PCM to an abstract sink and does not
 * know or care what the sink is - the L2 owner registers
 * (a wrapper around) nest_beat_push_pcm. Stop() keeps the same split: it is
 * the L2 owner's job to stop capture, not the sink's.
 *
 * Threading
 * ---------
 * In pumped mode one task owns the I2S read loop, mirroring how nest_beat
 * documents single-writer ownership. In polled mode the caller owns it;
 * nest_mic_read() is then not safe to call concurrently from two tasks.
 * Every wait is bounded (AGENTS.md SS6): portMAX_DELAY appears nowhere.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Default capture rate. 16 kHz is a deliberate match for
 * NEST_BEAT_DEFAULT_SAMPLE_RATE_HZ so a pump can wire capture to the detector
 * without resampling, and it lands inside the ICS-43434's low-power band
 * (6.25-18.75 kHz, SNR 64 dBA vs 65 dBA in high performance - a 1 dB
 * difference that beat detection cannot see). */
#define NEST_MIC_DEFAULT_SAMPLE_RATE_HZ 16000

/* Frames of mono audio per read. 512 samples at 16 kHz is 32 ms. */
#define NEST_MIC_BLOCK_FRAMES 512

/* Hand the captured PCM to whatever the L2 owner registered.
 * Called from the capture task, never from an ISR and never under an LVGL lock
 * (AGENTS.md R6), so a sink may do real work - but it should still be quick,
 * because the I2S DMA buffer is not drained while the sink runs. */
typedef void (*nest_mic_sink_fn)(const int16_t *mono, size_t frames, void *ctx);

/*
 * Open the capture path at `sample_rate_hz` and start the pump task, handing
 * every block to `sink`. `sink` may be NULL to capture with no consumer
 * (polled mode: use nest_mic_read()).
 *
 * Returns ESP_OK if capture is running afterwards. Starting while already
 * running restarts at the new rate, which is how a rate change is requested.
 */
esp_err_t nest_mic_start(uint32_t sample_rate_hz, nest_mic_sink_fn sink, void *ctx);

/*
 * Stop capture: signal the pump, wait (bounded) for it to leave the read loop,
 * then release the I2S channel and its DMA descriptors. Safe to call when
 * never started or already stopped.
 *
 * Releasing the channel properly matters: disabling alone leaves the GPIO
 * matrix routed and the descriptors allocated, which is what a later capture
 * or the playback path would collide with.
 */
void nest_mic_stop(void);

/* True while a capture stream is open. */
bool nest_mic_running(void);

/* The rate capture is running at; 0 when stopped. */
uint32_t nest_mic_sample_rate(void);

/*
 * Polled read: pull up to `frames` mono samples into `dst`.
 *
 * Returns the number of samples written, 0 on timeout or when stopped. Only
 * meaningful when started with sink == NULL - with a pump running, this would
 * race the pump for the same channel.
 */
size_t nest_mic_read(int16_t *dst, size_t frames, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif
