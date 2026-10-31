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

/*
 * Persist the current volume to NVS.
 *
 * Call this from a task context and never from inside the LVGL lock - AGENTS.md
 * R6 lists NVS writes as a hardware side effect, and the volume slider is
 * dragged from the touch-dispatch path. nest_audio_set_volume() only marks the
 * value dirty; this performs the deferred write, and only once the value has
 * been stable for NEST_AUDIO_VOLUME_SETTLE_MS so one drag is one flash write.
 */
esp_err_t nest_audio_volume_commit(void);

/*
 * Bench-only probe switch.
 *
 * This lives in the HEADER on purpose. The call site is in app_main.c, and a
 * macro defined only inside nest_audio.c is invisible there - so
 * `#if NEST_AUDIO_SELFTEST_AT_BOOT` in app_main.c silently evaluated to 0 and
 * the probe never ran while the switch looked like it was on. Both translation
 * units have to see the same value, so the switch belongs here.
 *
 * Default 0 (production). Set to 1 on the bench to chirp at boot, then revert.
 */
#ifndef NEST_AUDIO_SELFTEST_AT_BOOT
#define NEST_AUDIO_SELFTEST_AT_BOOT 0
#endif

/*
 * Diagnostic only. Emits a short 1 kHz tone at 8 kHz down the I2S0 -> PCM5101A
 * path so a "no audio" report can be isolated to the DAC/I2S hardware versus the
 * SD/decoder/UI stack. Gated by NEST_AUDIO_SELFTEST_AT_BOOT (default off) - see
 * nest_audio.c; do not call in production builds.
 */
esp_err_t nest_audio_selftest(void);

#ifdef __cplusplus
}
#endif
