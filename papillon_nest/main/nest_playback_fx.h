/*
 * nest_playback_fx - playback-chain audio effects (L2 SERVICE).
 *
 * Wraps espressif/esp_audio_effects for the SD playback path only. The first
 * revision enables a short fade on start / fade-out on stop to kill the DAC
 * pop caused by the PCM5101A having no hardware volume register and the amp
 * being switched with the stream (see nest_audio.c write_scaled).
 *
 * Design (T49 §11):
 *   - Fade-in on every stream open, then PASS-THROUGH once the ramp finishes
 *     (so steady playback pays no processing cost and cannot wrap its weight).
 *   - Fade-out on stop / track switch: the caller keeps decoding and feeding
 *     real PCM until nest_playback_fx_begin_fadeout()'s returned frame budget
 *     is spent, then closes the stream.
 *   - EQ / ALC are intentionally NOT opened in this revision - they stay
 *     bypassed. This keeps the default behaviour a pure pop fix with no gain
 *     staging against the existing software volume in nest_audio.c.
 *
 * Layer: L2. Includes only esp_ae_* + C standard; no LVGL, no nest_audio.h
 * (R2/R3/R4 - I2S ownership stays with nest_audio_source). Interleaved stereo
 * 16-bit only, processed IN PLACE (out_samples may equal in_samples).
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/* Open/reset the chain to fade-in at `sample_rate` (16-bit stereo). Call once
 * right after nest_audio_source_open() succeeds. Re-opening is safe. */
esp_err_t nest_playback_fx_begin(uint32_t sample_rate);

/* Process `frames` interleaved stereo frame pairs in place. No-op once the
 * fade-in ramp has completed. On an esp_ae error the buffer is left as-is
 * (pass-through) and a single warning is logged. */
void nest_playback_fx_process(int16_t *pcm, size_t frames);

/* Switch to fade-out. Returns how many stereo frames the caller should still
 * write before closing the stream (roughly FADE_MS worth at the open rate). */
size_t nest_playback_fx_begin_fadeout(void);

/* Release the handles. Safe to call when nothing is open. */
void nest_playback_fx_end(void);
