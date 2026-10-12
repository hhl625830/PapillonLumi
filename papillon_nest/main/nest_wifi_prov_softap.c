#include "nest_wifi_prov_softap.h"

#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "network_provisioning/manager.h"
#include "network_provisioning/scheme_softap.h"
#include "nest_wifi.h"
#include "nest_wifi_prov.h"

static const char *TAG = "nest_wifi_prov_softap";

/* Security decision worth stating out loud, because the code makes it look like
 * an oversight rather than a ruling:
 *
 * NETWORK_PROV_SECURITY_0 means NO protection whatsoever. Anybody who can join
 * the hotspot can POST a credential, and the clerk rewriting the terminal's
 * network while the user is looking at the dial is not a stretch - it is the
 * default outcome. The accepted alternative was security 1 (a shared POP / PIN)
 * or 2 (Curve25519), and both were rejected for one reason: they need the PIN
 * rendered on this 360 px round panel, which means a numeric pad, which means
 * putting back exactly the full-screen overlay this whole batch deleted. So the
 * product chose to spend the risk elsewhere - the real exposure was never "no
 * PIN", it was a window that could be renewed forever. That is fixed at the
 * source (nest_radio_coex's single clock).
 *
 * What is left unprotected by this choice, honestly:
 *   - while the hotspot is up, anybody in RF range can write a credential;
 *   - they have to do it inside one 180 s window that the user opened by hand;
 *   - there is no confidentiality on the link itself.
 * If that residual is ever unacceptable the fix is protectomm security 1/2 with
 * the POP printed on the packing slip - not a keyboard on this screen.
 *
 * Note that protectomm's link protects the *credential transfer*, not the
 * hotspot join itself: the SoftAP stays open, exactly like the reference
 * design. Closing that too would mean publishing a hotspot password on the
 * same screen we just refused to put a keyboard on. */

/* Short-lived hand-off buffers. The manager's event callbacks run on its own
 * task, so anything it hands us is copied out here and applied later, from
 * nest_wifi_prov_softap_poll() on the app task.
 *
 * `volatile`, not a mutex: single writer (the callback), single reader (the
 * poll), and both are word-sized. A mutex would add a lock-ordering hazard with
 * the manager's own internal lock for no additional guarantee. */
static char s_ssid[NEST_WIFI_SSID_LEN];
static char s_password[NEST_WIFI_PASS_LEN];
static volatile bool s_credentials_pending;
/* Set from the manager task when a submitted credential failed to join, drained
 * by nest_wifi_prov_softap_poll() on the app task. The reset has to happen off
 * the manager's own task: it is a manager API and calling it from inside the
 * manager's event callback risks taking its lock on a path that already holds
 * it, which is a deadlock rather than a slower reset. */
static volatile bool s_sm_reset_pending;

static bool s_initialised;
static bool s_running;
static bool s_available = true;
/* The AP interface's esp-netif. nest_wifi only ever creates the STA one (this
 * product is a clock, it associates to sync time and nothing else), and the
 * Wi-Fi driver needs an AP netif to exist before it will bring SoftAP up:
 * without it esp_wifi_set_mode(WIFI_MODE_APSTA) reaches
 * ieee80211_hostap_attach() with no interface attached and panics with a
 * LoadProhibited inside the driver - measured on the board, not inferred.
 *
 * Created on the first start and kept: esp_netif_new() with an interface key
 * that already exists does not hand back the same object, so this is created
 * once, and destroying it on stop would be exchanging a small, known allocation
 * for a use-after-free shaped hole in the teardown path. */
static esp_netif_t *s_ap_netif;

/* ------------------------------------------------------------------ lifecycle */

/* This callback - unlike every write above it - runs on the manager's task, not
 * on the app task. Anything that touches flash or the Wi-Fi driver from here
 * would stall the very link the phone is mid-way through using, so all of it is
 * deferred into nest_wifi_prov_softap_poll(). */
static void manager_event_cb(void *user_data, network_prov_cb_event_t event, void *event_data)
{
    (void)user_data;

    switch (event) {
    case NETWORK_PROV_WIFI_CRED_RECV: {
        const wifi_sta_config_t *cfg = (const wifi_sta_config_t *)event_data;
        if (!cfg) {
            break;
        }
        /* Truncate rather than assert: the protocol lets a phone send more than
         * NEST_WIFI's arrays can hold, and a too-long SSID must be reported as
         * "that network did not work", not as a crash at the reception desk. */
        snprintf(s_ssid, sizeof(s_ssid), "%s", (const char *)cfg->ssid);
        snprintf(s_password, sizeof(s_password), "%s", (const char *)cfg->password);
        s_credentials_pending = true;
        ESP_LOGI(TAG, "credential received for \"%s\"", s_ssid);
        break;
    }
    case NETWORK_PROV_WIFI_CRED_FAIL:
        ESP_LOGW(TAG, "join failed (reason %d)", event_data ? *(int *)event_data : -1);
        /* The manager refuses further credentials once one has failed - it
         * keeps serving but stops accepting, so the panel's "再试一次" would
         * look alive while the phone's submit is silently dropped. Clearing the
         * manager's state machine is what makes a corrected password land
         * without a reboot. Drained from the app task, not here. */
        s_sm_reset_pending = true;
        break;
    case NETWORK_PROV_WIFI_CRED_SUCCESS:
        ESP_LOGI(TAG, "credential accepted by the driver");
        break;
    case NETWORK_PROV_END:
        /* Also fires when the manager auto-stops itself after a good join
         * (CONFIG_NETWORK_PROV_AUTOSTOP_TIMEOUT). The service is gone either
         * way, so the bookkeeping has to follow it or the panel would sit there
         * describing a hotspot that no longer exists. */
        s_running = false;
        ESP_LOGI(TAG, "provisioning service ended");
        break;
    case NETWORK_PROV_DEINIT:
        s_initialised = false;
        break;
    default:
        break;
    }
}

esp_err_t nest_wifi_prov_softap_start(void)
{
    if (s_running) {
        return ESP_OK;
    }

    /* The manager is initialised lazily, on the first request, and torn down
     * again in stop(). Doing it at boot instead would take this board's single
     * scarcest resource - internal DRAM, whose largest free block is ~6 KB
     * once everything else is up - permanently, for a feature that may never
     * be used. That trade is not available here: this board's history includes
     * `BLE_INIT: hci inits failed` from exactly this kind of headroom loss. */
    if (!s_ap_netif) {
        s_ap_netif = esp_netif_create_default_wifi_ap();
        if (!s_ap_netif) {
            ESP_LOGE(TAG, "no AP netif: cannot offer the hotspot this boot");
            s_available = false;
            return ESP_ERR_NO_MEM;
        }
    }

    if (!s_initialised) {
        network_prov_mgr_config_t config = {
            .scheme = network_prov_scheme_softap,
            .scheme_event_handler = NETWORK_PROV_EVENT_HANDLER_NONE,
            .app_event_handler = { .event_cb = manager_event_cb, .user_data = NULL },
        };
        esp_err_t ret = network_prov_mgr_init(config);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "manager init failed: %s", esp_err_to_name(ret));
            s_available = false;
            return ret;
        }
        s_initialised = true;
    }

    const char *name = nest_wifi_prov_device_name();
    esp_err_t ret = network_prov_mgr_start_provisioning(NETWORK_PROV_SECURITY_0, NULL, name, NULL);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "start provisioning failed: %s", esp_err_to_name(ret));
        s_available = false;
        return ret;
    }

    s_running = true;
    ESP_LOGI(TAG, "hotspot \"%s\" up", name);
    return ESP_OK;
}

void nest_wifi_prov_softap_stop(void)
{
    if (!s_initialised) {
        s_running = false;
        return;
    }

    network_prov_mgr_stop_provisioning();
    network_prov_mgr_wait();
    esp_err_t ret = network_prov_mgr_deinit();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "manager deinit failed: %s", esp_err_to_name(ret));
    }
    s_running = false;
    s_initialised = false;
    s_credentials_pending = false;
    memset(s_ssid, 0, sizeof(s_ssid));
    memset(s_password, 0, sizeof(s_password));

    /* deinit() stops the service but does not put the mode back, and leaving
     * the radio in APSTA would keep acting as an access point. nest_wifi owns
     * STA; restore what it expects. A failure here is reported, not retried:
     * the next nest_wifi_connect() reconfigures the STA interface anyway, and a
     * retry loop belongs to whoever owns the policy, not to a teardown path. */
    ret = esp_wifi_set_mode(WIFI_MODE_STA);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "restore STA mode failed: %s", esp_err_to_name(ret));
    } else {
        ESP_LOGI(TAG, "hotspot down, Wi-Fi back to station mode");
    }
}

bool nest_wifi_prov_softap_running(void)
{
    return s_running;
}

bool nest_wifi_prov_softap_available(void)
{
    return s_available;
}

const char *nest_wifi_prov_softap_name(void)
{
    return nest_wifi_prov_device_name();
}

void nest_wifi_prov_softap_poll(void)
{
    if (s_sm_reset_pending) {
        s_sm_reset_pending = false;
        esp_err_t reset_ret = network_prov_mgr_reset_wifi_sm_state_on_failure();
        if (reset_ret == ESP_OK) {
            ESP_LOGI(TAG, "ready for a corrected password");
        } else {
            ESP_LOGW(TAG, "could not re-arm provisioning: %s", esp_err_to_name(reset_ret));
        }
    }

    if (!s_credentials_pending) {
        return;
    }
    s_credentials_pending = false;

    /* Two credential stores are written here on purpose and it is not
     * redundancy:
     *
     *   1. the manager has already handed the credential to the driver and told
     *      it to keep them in the Wi-Fi driver's own flash storage, so the
     *      association comes up on its own;
     *   2. everything above the driver - nest_wifi_has_saved_credentials(),
     *      nest_wifi_forget(), and through those the coex unlock counter and
     *      the panel's first line - reads NEST_WIFI's own namespace instead.
     *
     * Skipping (2) would leave the terminal associated but still "unprovisioned"
     * to every query it can answer: coerced into always advertising, never
     * admitting it has a network, unable to forget one. That is the failure
     * this batch exists to remove, so it is done explicitly.
     *
     * nest_wifi_connect() also dials, which means the driver gets a second
     * esp_wifi_connect() for a network it is already joining. That is a no-op
     * at the driver level and worth it for having one dial path that every
     * channel shares. */
    esp_err_t ret = nest_wifi_connect(s_ssid, s_password);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "could not remember \"%s\": %s", s_ssid, esp_err_to_name(ret));
        return;
    }
    ESP_LOGI(TAG, "credentials stored, dialling \"%s\"", s_ssid);
}
