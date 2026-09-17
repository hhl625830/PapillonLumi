#pragma once

/* L2 SERVICE: turns the raw RMS energy stream produced by nest_player into a
 * MUSIC butterfly_response_t and hands it to nest_effect.
 *
 * Why this layer exists: nest_player is a decoder, not a semanticist. It knows
 * "the current RMS is 0..255", it should not know "that means music mode plus
 * an energy broadcast". Keeping the mapping here also keeps the broadcast
 * running off the player's own task, so music keeps driving the butterflies
 * after the user swipes away from the MUSIC world.
 *
 * Throttling / debouncing / transport choice belong to nest_effect, not here.
 */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Feed one sample of the player state. Call it on every sync tick while
 * playing and once on every play/stop transition:
 *   - `playing` true  -> music mode on, `energy` drives the stream
 *   - `playing` false -> one release response (music mode off)
 * Returns whatever nest_effect_apply_response() returned, or
 * ESP_ERR_INVALID_STATE when there is nothing to emit this tick. */
esp_err_t nest_music_profile_feed(uint8_t energy, bool playing);

/* Forget the latched play state without emitting anything (e.g. after a
 * transport reset, so the next feed re-announces music mode). */
void nest_music_profile_reset(void);

#ifdef __cplusplus
}
#endif
