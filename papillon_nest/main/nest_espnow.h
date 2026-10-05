#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "nest_papillon_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ESP-NOW broadcast frame (nest -> all butterflies):
 *
 *   byte 0     0x50 'P'
 *   byte 1     0x4E 'N'
 *   byte 2     frame version (1)
 *   byte 3..   payload = the exact bytes of the BLE command packet
 *              (simple command / SET_BRIGHTNESS / SET_COLOR, see
 *               nest_papillon_protocol.h)
 *
 * Butterflies accept the same command ids over ESP-NOW as over the BLE
 * command characteristic; status reporting stays on BLE. */

#define NEST_ESPNOW_FRAME_VERSION 1
#define NEST_ESPNOW_MAX_PAYLOAD 16

esp_err_t nest_espnow_init(void);
bool nest_espnow_is_ready(void);

/* Send already-serialized Papillon command bytes. Continuous frames bypass the
 * two-second reliability burst used for discrete commands. */
esp_err_t nest_espnow_send_command(const uint8_t *command, size_t command_len,
                                   bool continuous);

/* Broadcast a simple command (effect / off / request status ...). */
esp_err_t nest_espnow_send_simple(nest_papillon_command_id_t id);

esp_err_t nest_espnow_send_brightness(uint8_t brightness);

esp_err_t nest_espnow_send_color(uint8_t r, uint8_t g, uint8_t b);

/* Continuous, best-effort music energy (0-255). Bypasses the burst queue —
 * see nest_espnow.c for why. */
esp_err_t nest_espnow_send_music_energy(uint8_t energy);

/* Start a wave across the group (butterflies derive their phase from MAC). */
esp_err_t nest_espnow_send_wave(void);

#ifdef __cplusplus
}
#endif
