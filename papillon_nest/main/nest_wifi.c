#include "nest_wifi.h"

#include <string.h>

#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "nvs_flash.h"
#include "wifi_config.h"

#define NEST_WIFI_NVS_NAMESPACE "nestwifi"
#define NEST_WIFI_NVS_KEY_SSID "ssid"
#define NEST_WIFI_NVS_KEY_PASS "pass"
#define NEST_WIFI_CONNECTED_BIT BIT0
#define NEST_WIFI_FAIL_BIT BIT1

static const char *TAG = "nest_wifi";

/* Fill a STA config from a credential pair. threshold.authmode is the MINIMUM
 * authmode accepted from the AP, so pinning it to WPA2_PSK (the old constant)
 * made every open network undialable: with an empty password esp_wifi_connect()
 * has nothing to negotiate and the association never leaves the driver. Open
 * networks are legal - the mini program may not offer them yet, but the overlay
 * does (crypted delegate tap) and the BLE peer already allows a zero-length
 * password - so the threshold follows the password instead of fighting it. */
static void fill_sta_config(wifi_config_t *config, const char *ssid, const char *password)
{
    strlcpy((char *)config->sta.ssid, ssid, sizeof(config->sta.ssid));
    strlcpy((char *)config->sta.password, password, sizeof(config->sta.password));
    config->sta.threshold.authmode = config->sta.password[0] == '\0' ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
    config->sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
}

static EventGroupHandle_t s_wifi_events;
static nest_wifi_state_t s_state = NEST_WIFI_STATE_DISABLED;
static char s_active_ssid[NEST_WIFI_SSID_LEN];
static int s_retry_count;
static bool s_netif_ready;
static bool s_wifi_started;
/* "Down, and a nest_wifi_resume() is owed" - the flag that makes the
 * suspend/resume pair auditable from the outside. Kept separate from
 * s_wifi_started on purpose: both are false before nest_wifi_init() has run,
 * and a caller that cannot tell those two apart would try to start a driver
 * that was never initialised. */
static bool s_wifi_suspended;
static bool s_scan_in_flight;
/* Set by nest_wifi_disconnect() and cleared by the next connect attempt.
 *
 * Why it exists: dropping the association on purpose (audio scope, end of a
 * sync window) still makes the driver emit WIFI_EVENT_STA_DISCONNECTED. The
 * handler used to treat every such event as a join attempt that ran out of
 * retries - because disconnect() parks s_retry_count at MAX_RETRY to suppress
 * the driver's own reconnect loop - and landed on NEST_WIFI_STATE_FAILED.
 * nest_radio_coex counts FAILED edges, so three page changes into MUSIC were
 * enough to unlock the provisioning entry over perfectly good credentials.
 *
 * A deliberate drop is not a failed join, and the two must be distinguishable
 * downstream. See AGENTS.md §10.4 (comments say why). */
static bool s_user_disconnect;

static void set_state(nest_wifi_state_t state)
{
    if (s_state == state) {
        return;
    }
    s_state = state;
    ESP_LOGI(TAG, "state -> %d", (int)state);
}

static esp_err_t init_nvs_once(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_RETURN_ON_ERROR(nvs_flash_erase(), TAG, "erase NVS failed");
        ret = nvs_flash_init();
    }
    return ret == ESP_ERR_INVALID_STATE ? ESP_OK : ret;
}

static esp_err_t init_netif_once(void)
{
    if (s_netif_ready) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "esp_netif_init failed");
    esp_err_t ret = esp_event_loop_create_default();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_RETURN_ON_ERROR(ret, TAG, "create default event loop failed");
    }

    s_netif_ready = true;
    return ESP_OK;
}

static bool load_credentials(char *ssid, size_t ssid_len, char *password, size_t pass_len)
{
    nvs_handle_t handle;
    if (nvs_open(NEST_WIFI_NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        return false;
    }

    bool ok = false;
    size_t len = ssid_len;
    if (nvs_get_str(handle, NEST_WIFI_NVS_KEY_SSID, ssid, &len) == ESP_OK && len > 1) {
        len = pass_len;
        if (nvs_get_str(handle, NEST_WIFI_NVS_KEY_PASS, password, &len) == ESP_OK) {
            ok = ssid[0] != '\0';
        }
    }
    nvs_close(handle);
    return ok;
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    (void)arg;

    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        /* A scan disconnects first, which can surface a stale STA_START; do not
         * auto-connect while a scan owns the radio or it re-enters the very
         * connecting loop that makes esp_wifi_scan_start() fail forever. */
        if (s_scan_in_flight) {
            return;
        }
        (void)esp_wifi_connect();
        return;
    }

    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        /* While an AP scan is in flight we deliberately disconnect and must NOT
         * auto-reconnect: a reconnect loop holds the radio and makes
         * esp_wifi_scan_start() fail with ESP_ERR_WIFI_STATE forever. */
        if (s_scan_in_flight) {
            return;
        }
        if (s_user_disconnect) {
            /* Ours, not the AP's: park in IDLE rather than FAILED so the
             * failure counters upstream stay honest. */
            s_user_disconnect = false;
            s_retry_count = 0;
            set_state(NEST_WIFI_STATE_IDLE);
            return;
        }
        if (s_state == NEST_WIFI_STATE_CONNECTED) {
            ESP_LOGW(TAG, "Wi-Fi dropped, reconnecting");
            s_retry_count = 0;
        }
        if (s_retry_count < PAPILLON_WIFI_MAX_RETRY) {
            s_retry_count++;
            ESP_LOGI(TAG, "Wi-Fi reconnect attempt %d", s_retry_count);
            /* Dial first, then claim the state - and do not claim it at all
             * when the driver refuses the call. esp_wifi_connect() fails when
             * the driver is stopped or a connect is already in flight, and in
             * both cases no event will ever arrive for this attempt: leaving
             * the state at CONNECTING parks the machine on a join that does
             * not exist, and the icon spins forever.
             *
             * This is an event callback, so it cannot sleep to space the
             * attempts out - the way to stop hammering the AP is to stop
             * pretending an attempt is running. The exponential window in
             * nest_radio_coex decides when the next one is worth making. */
            esp_err_t err = esp_wifi_connect();
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "reconnect attempt %d refused: %s", s_retry_count,
                         esp_err_to_name(err));
                set_state(NEST_WIFI_STATE_FAILED);
                if (s_wifi_events) {
                    xEventGroupSetBits(s_wifi_events, NEST_WIFI_FAIL_BIT);
                }
                return;
            }
            set_state(NEST_WIFI_STATE_CONNECTING);
        } else {
            set_state(NEST_WIFI_STATE_FAILED);
            if (s_wifi_events) {
                xEventGroupSetBits(s_wifi_events, NEST_WIFI_FAIL_BIT);
            }
        }
        return;
    }

    if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = (const ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "Wi-Fi got IP: " IPSTR, IP2STR(&event->ip_info.ip));
        s_retry_count = 0;
        set_state(NEST_WIFI_STATE_CONNECTED);
        if (s_wifi_events) {
            xEventGroupSetBits(s_wifi_events, NEST_WIFI_CONNECTED_BIT);
        }
    }
}

static esp_err_t start_connect(const char *ssid, const char *password)
{
    wifi_config_t wifi_config = { 0 };
    fill_sta_config(&wifi_config, ssid, password);

    strlcpy(s_active_ssid, ssid, sizeof(s_active_ssid));
    s_retry_count = 0;
    /* A new credential is a real join attempt: it must be allowed to fail. */
    s_user_disconnect = false;
    set_state(NEST_WIFI_STATE_CONNECTING);

    if (s_wifi_started) {
        ESP_RETURN_ON_ERROR(esp_wifi_disconnect(), TAG, "disconnect before new config failed");
        ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &wifi_config), TAG, "set Wi-Fi config failed");
        ESP_RETURN_ON_ERROR(esp_wifi_connect(), TAG, "esp_wifi_connect failed");
    }
    return ESP_OK;
}

esp_err_t nest_wifi_init(void)
{
    if (s_wifi_started) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(init_nvs_once(), TAG, "NVS init failed");
    ESP_RETURN_ON_ERROR(init_netif_once(), TAG, "network init failed");

    s_wifi_events = xEventGroupCreate();
    ESP_RETURN_ON_FALSE(s_wifi_events, ESP_ERR_NO_MEM, TAG, "create Wi-Fi event group failed");

    esp_netif_create_default_wifi_sta();

    wifi_init_config_t wifi_init_config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&wifi_init_config), TAG, "Wi-Fi init failed");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL), TAG,
                        "register Wi-Fi handler failed");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL), TAG,
                        "register IP handler failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "set Wi-Fi STA mode failed");

    wifi_config_t wifi_config = { 0 };
    char ssid[NEST_WIFI_SSID_LEN] = { 0 };
    char password[NEST_WIFI_PASS_LEN] = { 0 };
    bool have_credentials = load_credentials(ssid, sizeof(ssid), password, sizeof(password));
    if (!have_credentials && PAPILLON_WIFI_SSID[0] != '\0') {
        strlcpy(ssid, PAPILLON_WIFI_SSID, sizeof(ssid));
        strlcpy(password, PAPILLON_WIFI_PASSWORD, sizeof(password));
        have_credentials = true;
        ESP_LOGI(TAG, "using compile-time Wi-Fi credentials (no NVS entry yet)");
    }

    if (have_credentials) {
        fill_sta_config(&wifi_config, ssid, password);
        strlcpy(s_active_ssid, ssid, sizeof(s_active_ssid));
        set_state(NEST_WIFI_STATE_CONNECTING);
    } else {
        set_state(NEST_WIFI_STATE_IDLE);
    }

    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &wifi_config), TAG, "set Wi-Fi config failed");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "start Wi-Fi failed");

    s_wifi_started = true;
    s_wifi_suspended = false;
    ESP_LOGI(TAG, "Wi-Fi STA started (%s)", have_credentials ? s_active_ssid : "no credentials");
    return ESP_OK;
}

nest_wifi_state_t nest_wifi_get_state(void)
{
    return s_state;
}

bool nest_wifi_is_connected(void)
{
    return s_state == NEST_WIFI_STATE_CONNECTED;
}

const char *nest_wifi_get_ssid(void)
{
    return s_active_ssid;
}

bool nest_wifi_get_rssi(int8_t *rssi)
{
    if (!rssi || s_state != NEST_WIFI_STATE_CONNECTED) {
        return false;
    }

    wifi_ap_record_t ap = { 0 };
    if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) {
        return false;
    }

    *rssi = ap.rssi;
    return true;
}

esp_err_t nest_wifi_connect(const char *ssid, const char *password)
{
    if (!ssid || ssid[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    const char *pass = password ? password : "";

    nvs_handle_t handle;
    esp_err_t ret = nvs_open(NEST_WIFI_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "open NVS namespace failed: %s", esp_err_to_name(ret));
        return ret;
    }
    ret = nvs_set_str(handle, NEST_WIFI_NVS_KEY_SSID, ssid);
    if (ret == ESP_OK) {
        ret = nvs_set_str(handle, NEST_WIFI_NVS_KEY_PASS, pass);
    }
    if (ret == ESP_OK) {
        ret = nvs_commit(handle);
    }
    nvs_close(handle);

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "save credentials failed: %s", esp_err_to_name(ret));
        return ret;
    }
    ESP_LOGI(TAG, "credentials saved for \"%s\"", ssid);

    if (!s_wifi_started) {
        ESP_RETURN_ON_ERROR(nest_wifi_init(), TAG, "late Wi-Fi init failed");
        /* nest_wifi_init already picked up the just-saved credentials. */
        return ESP_OK;
    }
    return start_connect(ssid, password ? password : "");
}

esp_err_t nest_wifi_connect_saved(void)
{
    char ssid[NEST_WIFI_SSID_LEN] = { 0 };
    char password[NEST_WIFI_PASS_LEN] = { 0 };
    if (!load_credentials(ssid, sizeof(ssid), password, sizeof(password))) {
        ESP_LOGW(TAG, "no saved credentials to reconnect");
        return ESP_ERR_NOT_FOUND;
    }

    /* Already dialling - or already up. nest_wifi_init() starts the saved
     * network on its own, so a caller that asks for it a moment later (coex's
     * boot sync window lands ~30 ms into that attempt) is asking for something
     * that is already happening. esp_wifi_connect() answers ESP_ERR_WIFI_CONN
     * for that, and reading it as a failure is how coex ended up logging
     * "radio coex init failed ... Wi-Fi stays unmanaged" on every boot with
     * credentials (measured 2026-10-12).
     *
     * The request is idempotent: what is wanted is the association, and it is
     * under way. Rearm the retry counter anyway - that is the part that decides
     * whether a later drop comes back - and report success. */
    if (s_state == NEST_WIFI_STATE_CONNECTING || s_state == NEST_WIFI_STATE_CONNECTED) {
        s_retry_count = 0;
        s_user_disconnect = false;
        ESP_LOGI(TAG, "join to \"%s\" already under way", ssid);
        return ESP_OK;
    }

    /* Suspended: nest_wifi_suspend() stopped the driver to reclaim its memory
     * for SOLO audio (see nest_radio_coex), and esp_wifi_connect() on a
     * stopped driver cannot work. Asking for the association back is the whole
     * point of the call - an upgrade trigger from the phone lands here - so
     * bring the driver back before dialling.
     *
     * Without this the call failed with the state left at CONNECTING: the OTA
     * poll then waited out its 25 s join window on a link that was never going
     * to come up and reported "not associated", and every later trigger failed
     * the same way. Entering MUSIC/RHYTHM suspends the driver by design, so
     * any upgrade started from those pages hit this. */
    if (s_wifi_suspended) {
        esp_err_t resume_err = nest_wifi_resume();
        if (resume_err != ESP_OK) {
            ESP_LOGW(TAG, "cannot reconnect \"%s\": driver suspended and resume failed: %s",
                     ssid, esp_err_to_name(resume_err));
            return resume_err;
        }
        ESP_LOGI(TAG, "driver resumed for the reconnect to \"%s\"", ssid);
    }

    /* nest_wifi_disconnect() parks s_retry_count at MAX_RETRY so the driver's
     * own reconnect loop stays off. Anything that wants the association back
     * has to rearm it here, otherwise esp_wifi_connect() associates once and
     * the next drop silently stays down. */
    s_retry_count = 0;
    s_user_disconnect = false;
    set_state(NEST_WIFI_STATE_CONNECTING);
    ESP_LOGI(TAG, "reconnecting saved network \"%s\"", ssid);
    return esp_wifi_connect();
}

bool nest_wifi_error_is_storage(esp_err_t err)
{
    return err >= ESP_ERR_NVS_BASE && err < ESP_ERR_NVS_BASE + 0x100;
}

bool nest_wifi_has_saved_credentials(void)
{
    char ssid[NEST_WIFI_SSID_LEN] = { 0 };
    char password[NEST_WIFI_PASS_LEN] = { 0 };
    return load_credentials(ssid, sizeof(ssid), password, sizeof(password));
}

esp_err_t nest_wifi_forget(void)
{
    nvs_handle_t handle;
    esp_err_t ret = nvs_open(NEST_WIFI_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "open NVS namespace failed: %s", esp_err_to_name(ret));
        return ret;
    }
    (void)nvs_erase_key(handle, NEST_WIFI_NVS_KEY_SSID);
    (void)nvs_erase_key(handle, NEST_WIFI_NVS_KEY_PASS);
    ret = nvs_commit(handle);
    nvs_close(handle);

    s_retry_count = PAPILLON_WIFI_MAX_RETRY; /* suppress auto reconnect */
    s_active_ssid[0] = '\0';
    set_state(NEST_WIFI_STATE_IDLE);
    if (s_wifi_started) {
        (void)esp_wifi_disconnect();
    }
    ESP_LOGI(TAG, "stored Wi-Fi credentials cleared");
    return ret;
}

esp_err_t nest_wifi_disconnect(void)
{
    if (!s_wifi_started) {
        /* Already down - either never initialised, or suspended on the way
         * into an audio page (§12.5 A7). What the caller wants is "the radio is
         * not being held", and with the driver stopped that is already true,
         * so this is a no-op success rather than a failure.
         *
         * It used to answer ESP_ERR_INVALID_STATE, and nest_radio_coex counts
         * a non-OK here as a disconnect failure. Entering an audio page
         * suspends the driver, so every entry from then on counted another
         * failure: three in a row tripped NEST_COEX_DISCONNECT_FAIL_MAX,
         * which set s_skip_disconnect and stopped disconnecting for good. The
         * next genuinely associated session then kept the radio up through the
         * very page it was supposed to yield to - the break this mechanism
         * exists to prevent, caused by the mechanism itself.
         *
         * The bookkeeping still has to run: with the driver stopped there is
         * no STA_DISCONNECTED coming to clear these. */
        s_retry_count     = PAPILLON_WIFI_MAX_RETRY; /* stay parked */
        s_user_disconnect = true;
        set_state(NEST_WIFI_STATE_IDLE);
        return ESP_OK;
    }
    s_retry_count = PAPILLON_WIFI_MAX_RETRY; /* suppress auto reconnect */
    /* Arm before the driver emits STA_DISCONNECTED for this very call, so the
     * handler can tell "we let go" apart from "the AP refused us". */
    s_user_disconnect = true;
    set_state(NEST_WIFI_STATE_IDLE);
    return esp_wifi_disconnect();
}

esp_err_t nest_wifi_suspend(void)
{
    if (!s_wifi_started) {
        /* Already down - either never initialised or stopped earlier. Nothing
         * to pair up later, so this is deliberately not an error: callers ask
         * for "the radio is not holding memory", not for a state transition. */
        return ESP_OK;
    }

    esp_err_t ret = esp_wifi_stop();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "esp_wifi_stop failed: %s", esp_err_to_name(ret));
        return ret;
    }
    s_wifi_started = false;
    s_wifi_suspended = true;
    /* The driver is gone, so nothing is associated any more. Without this the
     * state machine keeps reporting CONNECTED while the radio is off and every
     * consumer - the icon, the sync window, the restore logic - plans around a
     * link that cannot carry a packet. */
    set_state(NEST_WIFI_STATE_IDLE);
    ESP_LOGI(TAG, "Wi-Fi driver suspended");
    return ESP_OK;
}

esp_err_t nest_wifi_resume(void)
{
    if (!s_wifi_suspended) {
        return ESP_OK;
    }

    esp_err_t ret = esp_wifi_start();
    if (ret != ESP_OK) {
        /* Degraded, not dead: the driver stays down and the caller keeps its
         * "no Wi-Fi" behaviour. Explicitly not ESP_ERROR_CHECK - AGENTS.md
         * §6.3 forbids it for anything that can degrade. */
        ESP_LOGW(TAG, "esp_wifi_start failed: %s", esp_err_to_name(ret));
        return ret;
    }
    s_wifi_suspended = false;
    s_wifi_started = true;

    /* Re-arm both counters the way nest_wifi_connect_saved() does, for the same
     * reason: the path that suspended us (nest_wifi_disconnect()) parks
     * s_retry_count at MAX_RETRY to stop the driver's own reconnect loop, and
     * esp_wifi_start() re-emits STA_START, which dials immediately. Leaving
     * the counter parked would make that first attempt also the last one - the
     * driver would go straight to FAILED and coex would count it as a bad
     * credential. */
    s_retry_count = 0;
    s_user_disconnect = false;
    ESP_LOGI(TAG, "Wi-Fi driver resumed");
    return ESP_OK;
}

bool nest_wifi_is_suspended(void)
{
    return s_wifi_suspended;
}

/* Drop an incomplete UTF-8 sequence left at the end by an SSID truncation,
 * otherwise LVGL renders a stray byte as a missing glyph (looks like mojibake).
 * Shared rather than private: every place that hands an SSID to something other
 * than LVGL needs the same trimming, and a copy is a second parser drifting
 * away from this one. Works in place on a NUL-terminated buffer. */
void nest_wifi_trim_partial_utf8(char *s)
{
    size_t n = strlen(s);
    while (n > 0) {
        size_t start = n - 1;
        while (start > 0 && ((unsigned char)s[start] & 0xC0) == 0x80) {
            start--;
        }

        unsigned char lead = (unsigned char)s[start];
        size_t need;
        if ((lead & 0x80) == 0x00) {
            need = 1;
        } else if ((lead & 0xE0) == 0xC0) {
            need = 2;
        } else if ((lead & 0xF0) == 0xE0) {
            need = 3;
        } else if ((lead & 0xF8) == 0xF0) {
            need = 4;
        } else {
            s[start] = '\0'; /* stray continuation byte */
            n = start;
            continue;
        }

        if (start + need == n) {
            return; /* tail is a complete sequence */
        }
        s[start] = '\0';
        n = start;
    }
}

esp_err_t nest_wifi_scan(nest_wifi_ap_t *aps, uint8_t max, uint8_t *count)
{
    if (!aps || max == 0 || !count) {
        return ESP_ERR_INVALID_ARG;
    }
    *count = 0;
    if (!s_wifi_started) {
        return ESP_ERR_INVALID_STATE;
    }

    /* A station stuck in a "connect -> fail -> reconnect" loop holds the radio,
     * so esp_wifi_scan_start() fails immediately with ESP_ERR_WIFI_STATE (this
     * is documented IDF behaviour, not a quirk). To guarantee a clean scan we
     * must (1) suppress every auto-reconnect path and (2) wait until the driver
     * has actually left the connecting state before starting the scan. */
    ESP_LOGI(TAG, "scan: begin (state=%d)", (int)s_state);
    s_scan_in_flight = true;

    /* Stop any in-flight connection and, crucially, disarm the retry counter so
     * the disconnect event does not schedule another esp_wifi_connect(). */
    s_retry_count = PAPILLON_WIFI_MAX_RETRY;
    (void)esp_wifi_disconnect();

    /* esp_wifi_disconnect() is asynchronous: the driver stays in the connecting
     * state until the disconnect is fully applied. Starting a scan too early is
     * exactly the documented "scan fails because connecting" failure. Give the
     * driver a solid beat (longer than the old 150 ms, which was too short) so
     * it has left the connection state machine before we scan. */
    vTaskDelay(pdMS_TO_TICKS(600));

    wifi_scan_config_t scan_config = {
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
        .scan_time.active.min = 120,
        .scan_time.active.max = 300,
        .scan_time.passive = 120,
    };
    esp_err_t ret = esp_wifi_scan_start(&scan_config, true);
    s_scan_in_flight = false;

    /* Always try to restore the previous connection, no matter how we exit,
     * so the watch face does not silently lose Wi-Fi after a failed scan. */
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "scan start failed: %s", esp_err_to_name(ret));
        if (s_active_ssid[0] != '\0') {
            s_retry_count = 0;
            (void)esp_wifi_connect();
        }
        return ret;
    }
    ESP_LOGI(TAG, "scan: completed, reading AP list");

    uint16_t ap_count = 0;
    ret = esp_wifi_scan_get_ap_num(&ap_count);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "scan get ap num failed: %s", esp_err_to_name(ret));
        if (s_active_ssid[0] != '\0') {
            s_retry_count = 0;
            (void)esp_wifi_connect();
        }
        return ret;
    }
    if (ap_count == 0) {
        ESP_LOGI(TAG, "scan: 0 APs found");
        if (s_active_ssid[0] != '\0') {
            s_retry_count = 0;
            (void)esp_wifi_connect();
        }
        return ESP_OK;
    }
    if (ap_count > 30) {
        ap_count = 30;
    }

    wifi_ap_record_t records[30];
    uint16_t record_count = ap_count;
    ret = esp_wifi_scan_get_ap_records(&record_count, records);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "scan get ap records failed: %s", esp_err_to_name(ret));
        if (s_active_ssid[0] != '\0') {
            s_retry_count = 0;
            (void)esp_wifi_connect();
        }
        return ret;
    }

    /* Records are RSSI-sorted by default; deduplicate by SSID. */
    for (uint16_t i = 0; i < record_count && *count < max; ++i) {
        /* ssid[33] is NUL-terminated by the driver, but a 32-byte SSID can end
         * in the middle of a multi-byte UTF-8 character, which LVGL would
         * render as a missing glyph. Trim that stray byte sequence. */
        char name[NEST_WIFI_SSID_LEN];
        strlcpy(name, (const char *)records[i].ssid, sizeof(name));
        nest_wifi_trim_partial_utf8(name);
        if (name[0] == '\0') {
            continue; /* hidden network */
        }

        bool dup = false;
        for (uint8_t j = 0; j < *count; ++j) {
            if (strcmp(aps[j].ssid, name) == 0) {
                dup = true;
                break;
            }
        }
        if (dup) {
            continue;
        }
        strlcpy(aps[*count].ssid, name, sizeof(aps[0].ssid));
        aps[*count].rssi = records[i].rssi;
        aps[*count].encrypted = records[i].authmode != WIFI_AUTH_OPEN;
        (*count)++;
    }

    ESP_LOGI(TAG, "scan: found %u AP(s)", (unsigned)*count);

    /* Resume a connection with the previously stored credentials if we had
     * dropped it to scan; otherwise the watch face loses Wi-Fi until the user
     * manually reconnects. */
    if (s_active_ssid[0] != '\0') {
        s_retry_count = 0;
        (void)esp_wifi_connect();
    }
    return ESP_OK;
}
