#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "papillon_ble.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Wire format (must stay in sync with papillon_nest/main/nest_espnow.c):
 *
 *   offset 0..1  magic 0x50 0x4e  ("PN")
 *   offset 2     frame version
 *   offset 3..   Papillon command payload, byte-identical to the BLE
 *                command characteristic value
 */
#define PAPILLON_ESPNOW_MAGIC0 0x50
#define PAPILLON_ESPNOW_MAGIC1 0x4e
#define PAPILLON_ESPNOW_FRAME_VERSION 1
#define PAPILLON_ESPNOW_HEADER_LEN 3
#define PAPILLON_ESPNOW_MAX_PAYLOAD 8
#define PAPILLON_ESPNOW_MAX_FRAME_LEN (PAPILLON_ESPNOW_HEADER_LEN + PAPILLON_ESPNOW_MAX_PAYLOAD)

/* Commands arrive on the BLE command queue, so the callback is invoked from the
 * Wi-Fi task and must not touch the LED strip directly. */
esp_err_t papillon_espnow_init(papillon_ble_command_cb_t command_cb, void *command_ctx);

bool papillon_espnow_is_ready(void);

/* Channel the receiver is currently parked on; 0 while it is still hopping. */
uint8_t papillon_espnow_get_channel(void);

/* Stop / restart channel hopping. Suspend is called before a Wi-Fi STA
 * connect (OTA) so the hop timer doesn't keep ripping the radio off the AP
 * channel; resume re-enables hopping if OTA fails before the reboot. */
void papillon_espnow_suspend(void);
void papillon_espnow_resume(void);

#ifdef __cplusplus
}
#endif
