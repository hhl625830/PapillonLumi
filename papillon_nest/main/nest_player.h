#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Playback state machine + decode task (M1: SD card source only).
 *
 * The decode task owns the audio path; UI (and later BLE) only posts
 * commands and reads state - the same "callbacks never touch LVGL" contract
 * the BLE modules already follow.
 */

typedef enum {
    NEST_PLAYER_STATE_IDLE = 0,
    NEST_PLAYER_STATE_PLAYING,
    NEST_PLAYER_STATE_PAUSED,
} nest_player_state_t;

typedef enum {
    NEST_PLAYER_CMD_PLAY_INDEX = 0, /* payload: track index */
    NEST_PLAYER_CMD_TOGGLE,
    NEST_PLAYER_CMD_NEXT,
    NEST_PLAYER_CMD_PREV,
    NEST_PLAYER_CMD_STOP,
} nest_player_cmd_t;

/* Spin up the decode task (pinned to the core LVGL does not use). */
esp_err_t nest_player_init(void);

bool nest_player_is_ready(void);

/* Command helpers - safe from LVGL/touch context. */
void nest_player_play_index(size_t index);
void nest_player_toggle(void);
void nest_player_next(void);
void nest_player_prev(void);
void nest_player_stop(void);

/* State queries. */
nest_player_state_t nest_player_get_state(void);
size_t nest_player_get_current_index(void);
size_t nest_player_get_track_count(void);

/* Display name of a track in the active playlist ("" when out of range). */
const char *nest_player_track_name(size_t index);

/* Seconds of audio played in the current track (for the UI slider). */
uint32_t nest_player_get_position_s(void);

/* Total duration estimate of the current track in seconds (0 = unknown). */
uint32_t nest_player_get_duration_s(void);

/* Latest PCM energy (0-255) of the audio being played, computed by the decode
 * task. Used by the music sync path to broadcast the 律动 stream. */
uint8_t nest_player_get_music_energy(void);

#ifdef __cplusplus
}
#endif
