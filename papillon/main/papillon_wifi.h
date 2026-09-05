/* Papillon Wi-Fi — minimal STA connect for OTA.
 *
 * In normal operation the device talks to the mini program over BLE and to
 * the control terminal over ESP-NOW; it never associates to an AP. Wi-Fi STA
 * is only brought up on demand when an OTA is requested: the phone writes the
 * SSID/password over the WIFI_CRED characteristic and then sends START_OTA.
 *
 * This module owns the STA netif, the connection state, and the NVS-backed
 * credential store. It tolerates the Wi-Fi driver already being initialised
 * by papillon_espnow_init() (both share the same C3 radio in STA mode). */

#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Create the STA netif and bring up the Wi-Fi driver (idempotent). */
esp_err_t papillon_wifi_init(void);

/* Load saved credentials from NVS. Returns false if none are stored. */
bool papillon_wifi_load_credentials(char *ssid, size_t ssid_cap, char *password, size_t pass_cap);

/* Persist credentials to NVS for the next OTA (and keep them in RAM). */
esp_err_t papillon_wifi_save_credentials(const char *ssid, const char *password);

/* Connect to the given AP and wait up to timeout_ms for an IP address. */
esp_err_t papillon_wifi_connect(const char *ssid, const char *password, uint32_t timeout_ms);

bool papillon_wifi_is_connected(void);

/* Tear down the STA connection (e.g. after a failed OTA). */
esp_err_t papillon_wifi_disconnect(void);

#ifdef __cplusplus
}
#endif
