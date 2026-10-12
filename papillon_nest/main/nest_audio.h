#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Audio output path: I2S0 (master, TX only) -> PCM5101A DAC -> APA2068A amp.
 *
 * Hardware facts come from AGENTS.md §1.1 (authoritative, README is stale):
 *   BCK=IO48, WS=IO38, DOUT=IO47. There is no I2C codec on this board -
 *   ES8311 / ES7210 / NS4150B are all absent. A NAK from those addresses is
 *   correct hardware feedback, not a fault, and must never be "fixed" by
 *   touching I2C timing.
 *
 * The PCM5101A is clock-self-synchronising: it recovers its master clock from
 * BCK, so no MCLK is routed and there is no register file to program. That has
 * one consequence worth knowing: volume has no hardware register either, so it
 * is applied in software on the PCM stream (see nest_audio.c).
 *
 * Record is a separate path - I2S1 with the **ICS-43434** (the MSM261S4030H0R
 * named in older BOMs is discontinued and is not what the Rev 2.0 board
 * carries) - and is not part of this module. Its microphone-side gate is now
 * resolved (T26); use 16-bit / 48 kHz / mclk_multiple 256, never 24-bit.
 */

/*
 * Prepare the audio path: claim the amp enable pin when one is configured and
 * leave the amp off. There is no codec to probe.
 */
esp_err_t nest_audio_init(void);

/*
 * Start/switch the output stream at the given sample rate.
 * Safe to call repeatedly; only reconfigures clocks when the rate changes.
 * Enables the I2S TX channel, lets the DAC lock onto BCK, then enables PA.
 */
esp_err_t nest_audio_start(uint32_t sample_rate);

/*
 * Blocking write of interleaved stereo 16-bit frames.
 * `frames` is the number of stereo frame pairs (i.e. 4 bytes each).
 * Software volume is applied here, so the buffer is never modified in place.
 */
esp_err_t nest_audio_write(const int16_t *pcm, size_t frames);

/* Disable PA, stop the I2S channel. There is no codec to suspend. */
esp_err_t nest_audio_stop(void);

/*
 * Volume 0..100 percent, applied in software on the next write. Persists while
 * stopped. 0 still clocks out silence rather than muting the DAC, because the
 * amp pop is worse than a zero-filled stream.
 */
esp_err_t nest_audio_set_volume(uint8_t percent);

uint8_t nest_audio_get_volume(void);

#ifdef __cplusplus
}
#endif
