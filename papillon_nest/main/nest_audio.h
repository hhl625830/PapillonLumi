#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Audio output path: I2S (master, MCLK-driven) -> ES8311 DAC -> PA (GPIO15).
 *
 * The ES8311 sits on the shared I2C bus owned by nest_lcd; register access
 * goes through nest_lcd_i2c_write_reg()/read_reg() so the bus stays single
 * owner. Playback PCM format is fixed: 16-bit, interleaved stereo.
 *
 * M1 scope: DAC playback only (ES7210 record path not wired).
 */

/*
 * Prepare the audio path (probe ES8311, run the power-up register sequence,
 * configure the PA pin as output but keep the amp disabled).
 * Must be called after nest_lcd_init().
 */
esp_err_t nest_audio_init(void);

/*
 * Start/switch the output stream at the given sample rate.
 * Safe to call repeatedly; only reconfigures clocks when the rate changes.
 * Enables the I2S TX channel, wakes the codec and unmutes, then enables PA.
 */
esp_err_t nest_audio_start(uint32_t sample_rate);

/*
 * Blocking write of interleaved stereo 16-bit frames.
 * `frames` is the number of stereo frame pairs (i.e. 4 bytes each).
 */
esp_err_t nest_audio_write(const int16_t *pcm, size_t frames);

/* Mute, disable PA, suspend the codec and stop the I2S channel. */
esp_err_t nest_audio_stop(void);

/* Volume 0..100 percent, applied on the ES8311 DAC. Persists while stopped. */
esp_err_t nest_audio_set_volume(uint8_t percent);

uint8_t nest_audio_get_volume(void);

#ifdef __cplusplus
}
#endif
