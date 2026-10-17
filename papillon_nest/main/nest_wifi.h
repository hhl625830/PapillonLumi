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

/* Suspend / resume the Wi-Fi driver - the pair that exists so the audio scope
 * can reclaim the ~56 KB esp_wifi_init/start allocated (T03A §6.2).
 *
 * Pairing is the contract, not a detail: stop() without a matching start()
 * leaves the driver down for good, and the damage is silent - provisioning
 * "succeeds" but never associates, the 24 h NTP window never fires again, and
 * ESP-NOW stays dead because it needs the radio started
 * (main/nest_espnow.c:86). Only a reboot brings it back.
 *
 * nest_wifi_suspend()/resume() are the ONLY way to move the driver in and out
 * of that state; every other module calls these rather than esp_wifi_stop()
 * so that s_wifi_started cannot drift away from what the driver is actually
 * doing. Failures are reported, never fatal: a missing radio is a degraded
 * device, not a broken one (AGENTS.md §6.3). */
esp_err_t nest_wifi_suspend(void);
esp_err_t nest_wifi_resume(void);

/* True while the driver is down because *we* stopped it and it has not been
 * brought back - i.e. while a nest_wifi_resume() is owed. False both when the
 * radio is up and before nest_wifi_init() has ever succeeded: "never started"
 * is not the same thing as "suspended", and callers must not try to resume
 * out of the former. */
bool nest_wifi_is_suspended(void);

/* Blocking scan (~1.5 s). Results are RSSI-sorted, deduplicated. */
esp_err_t nest_wifi_scan(nest_wifi_ap_t *aps, uint8_t max, uint8_t *count);

#ifdef __cplusplus
}
#endif
