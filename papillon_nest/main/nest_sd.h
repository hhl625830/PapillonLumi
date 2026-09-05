#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * TF card storage on the 1-bit SDMMC bus (CLK=GPIO14, CMD=GPIO17, D0=GPIO16).
 *
 * The card's CS line sits on the TCA9554 expander (EXIO3) which SDMMC mode
 * does not use at all - SDMMC needs no CS - so nothing has to be driven on
 * the expander for the card to work.
 *
 * M1 scope: mount + scan the card root for playable audio files
 * (.mp3/.wav, case-insensitive). Sub-directory scanning comes with the
 * playlist UI milestone.
 */

#define NEST_SD_MAX_TRACKS 128
#define NEST_SD_NAME_LEN 64

/* Mount FATFS at /sdcard and scan the root directory for audio files. */
esp_err_t nest_sd_init(void);

bool nest_sd_is_ready(void);

/* Number of playable tracks found on the card. */
size_t nest_sd_track_count(void);

/* Track display name without directory and extension ("song" for song.mp3). */
const char *nest_sd_track_name(size_t index);

/* Absolute VFS path ("/sdcard/song.mp3"). */
const char *nest_sd_track_path(size_t index);

uint32_t nest_sd_track_size(size_t index);

#ifdef __cplusplus
}
#endif
