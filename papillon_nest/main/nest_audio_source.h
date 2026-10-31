#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Audio source arbitration (T09 / G08).
 *
 * The output path - I2S TX -> ES8311 -> PA - is one piece of hardware. Two
 * sources writing to it at once produces a mix nobody asked for, and reconciling
 * it later means touching every caller. So exactly one source may hold it, and
 * this module is the only one allowed to take it away.
 *
 * AUDIO_SD  - TF card decode owns I2S0 TX
 * AUDIO_MIC - digital MEMS capture owns I2S1 RX (H2-gated)
 *
 * The rule is SD XOR MIC: never both, never half of each. Ownership is granted
 * here rather than asserted by whichever producer happens to be active.
 *
 * Layer: L2 SERVICE. It may call the L0/HAL audio driver; it may not include
 * any UI/LVGL header.
 */

typedef enum {
    NEST_AUDIO_SOURCE_OFF = 0, /* nobody owns the path */
    NEST_AUDIO_SOURCE_SD,      /* TF card decode owns it */
    NEST_AUDIO_SOURCE_MIC,     /* reserved for T10 (Beat); no owner yet */
} nest_audio_source_t;

/*
 * Start the arbiter task.
 *
 * Must run after nest_audio_init() (the device must exist before anyone asks
 * for it) and before any nest_audio_source_request() call.
 */
esp_err_t nest_audio_source_init(void);

/*
 * Ask the arbiter to hand the output path to `source`.
 *
 * Non-blocking: the request is queued and the expensive part - muting the codec,
 * dropping the PA, disabling the I2S channel - happens on the arbiter task. That
 * matters because a future UI control (the plan's IG15 source toggle) will call
 * this from an LVGL event handler, and nest_audio_stop() alone sleeps ~40 ms.
 *
 * Switching is always two-phase: the current owner is dropped to OFF first, then
 * the target is granted. Skipping the OFF step would leave the old source's DMA
 * descriptors live while the new source reconfigures the clocks.
 */
esp_err_t nest_audio_source_request(nest_audio_source_t source);

/*
 * Call sites use this macro, never nest_audio_source_request() directly.
 *
 * Criterion 4 of T09 used to make AUDIO_MIC a build error here: while the H1/H2
 * hardware questions were open there was no MIC owner, so asking for it had to
 * fail on the developer's screen rather than on a device nobody was watching.
 *
 * That reason is gone. H1 closed with T24 (the PA has no enable GPIO at all)
 * and H2's capture question closed with T26, which measured a working listen
 * chain at 16-bit / 48 kHz / mclk 256 and left the configuration in nest_mic.h.
 * A MIC owner now exists in this module, so the compile-time block would only
 * be refusing a path that works. It is removed rather than left as a warning:
 * a guard whose justification expired is a guard that will be routed around.
 */
#define NEST_AUDIO_SOURCE_REQUEST(source) nest_audio_source_request(source)

/*
 * Ownership queries. `current` is the source holding the path right now;
 * `is_granted` answers "may this one talk?" for the owner's own checks.
 *
 * `peek` is the lock-free counterpart to `current`, and the one to call from
 * anything on a redraw deadline - an LVGL timer above all. `current` takes the
 * arbiter lock, and the owner holds that lock across an I2S write (200 ms per
 * chunk, several chunks per MP3 frame), so a timer calling it stalls touch
 * dispatch and every redraw for that long - and on the 500 ms timeout it only
 * gets a stale answer anyway. `peek` may be one switch stale; that is the
 * right trade for never blocking the UI.
 */
nest_audio_source_t nest_audio_source_current(void);
nest_audio_source_t nest_audio_source_peek(void);
bool nest_audio_source_is_granted(nest_audio_source_t source);

/* Capability query for UI degradation. SD becomes available only after the
 * playback HAL and arbiter initialized successfully; MIC remains unavailable
 * until the H2-gated capture owner is implemented. */
bool nest_audio_source_is_available(nest_audio_source_t source);

const char *nest_audio_source_name(nest_audio_source_t source);

/*
 * Ownership-checked access to the shared stream. These replace the direct
 * nest_audio_start/write/stop calls an owner used to make: the device is owned
 * by the arbiter, so an opener that has no grant is refused instead of
 * hijacking the path.
 *
 * open()  - configure the stream at `sample_rate` (idempotent at the same rate).
 * write() - blocking write of interleaved stereo frames. Returns an error once
 *           the grant is gone, which is how an owner notices being switched out.
 * close() - release the stream. Safe to call after being revoked: the arbiter
 *           already stopped the hardware, so this is a no-op rather than an error.
 *
 * None of these is safe to call from an ISR.
 */
esp_err_t nest_audio_source_open(nest_audio_source_t who, uint32_t sample_rate);
esp_err_t nest_audio_source_write(nest_audio_source_t who, const int16_t *pcm, size_t frames);
esp_err_t nest_audio_source_close(nest_audio_source_t who);

#ifdef __cplusplus
}
#endif
