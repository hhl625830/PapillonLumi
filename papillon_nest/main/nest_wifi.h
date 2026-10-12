#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NEST_WIFI_MAX_AP 10
#define NEST_WIFI_SSID_LEN 33
#define NEST_WIFI_PASS_LEN 65

typedef struct {
    char ssid[NEST_WIFI_SSID_LEN];
    int8_t rssi;
    bool encrypted;
} nest_wifi_ap_t;

typedef enum {
    NEST_WIFI_STATE_DISABLED = 0,
    NEST_WIFI_STATE_IDLE,
    NEST_WIFI_STATE_CONNECTING,
    NEST_WIFI_STATE_CONNECTED,
    NEST_WIFI_STATE_FAILED,
} nest_wifi_state_t;

/* Bring up the Wi-Fi STA stack (netif + event loop + esp_wifi + start).
 * Connects with NVS-stored credentials first, then falls back to the
 * compile-time PAPILLON_WIFI_SSID when no credentials were saved yet.
 * Always starts the radio even without credentials so ESP-NOW and the
 * on-screen Wi-Fi setup stay usable. */
esp_err_t nest_wifi_init(void);

nest_wifi_state_t nest_wifi_get_state(void);
bool nest_wifi_is_connected(void);

/* SSID of the active/last connection attempt; empty string when unknown. */
const char *nest_wifi_get_ssid(void);

/* Trim an incomplete trailing UTF-8 sequence IN PLACE. A 32-byte SSID can end in
 * the middle of a multi-byte character; every consumer that renders or forwards
 * it has to drop that partial sequence or it shows up as a stray byte. */
void nest_wifi_trim_partial_utf8(char *s);

/* RSSI (dBm) of the current association. Returns false - leaving *rssi
 * untouched - when not connected or when the driver has no figure yet; callers
 * that need a wire value must pick their own "unknown" sentinel rather than
 * inventing one out of a stale reading. */
bool nest_wifi_get_rssi(int8_t *rssi);

/* Save credentials to NVS and start connecting.
 * Returns an ESP_ERR_NVS_* code when the credentials could not be stored; in
 * that case no connection is started, because the user would otherwise believe
 * the network is remembered while the next boot falls back to the old one. */
esp_err_t nest_wifi_connect(const char *ssid, const char *password);

/* True when err came from the credential store rather than the Wi-Fi driver,
 * i.e. the network was not remembered. */
bool nest_wifi_error_is_storage(esp_err_t err);

/* True when both SSID and password are present in NVS. */
bool nest_wifi_has_saved_credentials(void);

/* Reconnect the network already stored in NVS.
 *
 * nest_wifi_connect() cannot do this: it takes an SSID and its contract is
 * "remember this new network", so there is no way to ask for the saved one.
 * Calling esp_wifi_connect() straight from a caller would work only until the
 * next disconnect, because nest_wifi_disconnect() arms s_retry_count to
 * suppress the driver's auto-reconnect and nothing outside this file may clear
 * it - hence this entry point. Failure to load credentials is reported, not
 * worked around: there is no other network to fall back to. */
esp_err_t nest_wifi_connect_saved(void);

/* Erase stored credentials; the current connection is dropped. */
esp_err_t nest_wifi_forget(void);

esp_err_t nest_wifi_disconnect(void);

/* Blocking scan (~1.5 s). Results are RSSI-sorted, deduplicated. */
esp_err_t nest_wifi_scan(nest_wifi_ap_t *aps, uint8_t max, uint8_t *count);

#ifdef __cplusplus
}
#endif
