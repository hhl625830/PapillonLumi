/* Papillon device info — read-only device identity and health data.
 *
 * Exposed over BLE as a READ characteristic (UUID 9f7d0005...) so the
 * mini program can identify the firmware version before deciding whether
 * an OTA is needed, and monitor uptime / boot reason for diagnostics.
 *
 * Wire format (12 bytes, version 4):
 *   [0]        firmware major
 *   [1]        firmware minor
 *   [2]        firmware patch
 *   [3]        hardware model
 *   [4]        boot reason (esp_reset_reason_t)
 *   [5..8]     uptime seconds (little-endian uint32)
 *   [9..11]    reserved (0)
 */

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PAPILLON_DEVICE_INFO_VERSION 4
#define PAPILLON_DEVICE_INFO_PACKET_LEN 12

typedef struct {
    uint8_t version_major;
    uint8_t version_minor;
    uint8_t version_patch;
    uint8_t hardware_model;
    uint8_t boot_reason;
    uint32_t uptime_seconds;
} papillon_device_info_t;

/* Fill *info with the live device identity. Safe to call from the BLE
 * access callback (does not block, no allocation). */
void papillon_device_info_snapshot(papillon_device_info_t *info);

#ifdef __cplusplus
}
#endif