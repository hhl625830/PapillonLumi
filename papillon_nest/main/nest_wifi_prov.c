#include "nest_wifi_prov.h"

#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_hs_adv.h"
#include "host/ble_hs_mbuf.h"
#include "host/ble_uuid.h"
#include "nest_ble_central.h"
#include "nest_radio_coex.h"
#include "nest_wifi.h"
#include "nest_wifi_ui.h"
#include "os/os_mbuf.h"
#include "services/gap/ble_svc_gap.h"

#ifndef CONFIG_PAPILLON_NEST_DEVICE_PREFIX
#define CONFIG_PAPILLON_NEST_DEVICE_PREFIX "PAPILLON-"
#endif

static const char *TAG = "nest_wifi_prov";

/* ---------------------------------------------------------------- protocol */

/* Same ceiling as papillon_wing so one mini-program implementation covers both.
 * The protocol's own maximum is 1 + 32 + 1 + 64 = 98 bytes (1-byte length
 * header + SSID + NUL + password); the chunk loop tolerates any split. */
#define NEST_PROV_CRED_MAX_LEN 128
#define NEST_PROV_STATUS_LEN 4
#define NEST_PROV_RSSI_UNKNOWN 0x7F

/* Reason the last credential blob was rejected, reported in byte 3 of the
 * 9f7d0012 status packet (it used to be a reserved 0). Why a fourth byte instead
 * of pretending nothing happened: the byte lengths NEST_WIFI_SSID_LEN /
 * NEST_WIFI_PASS_LEN are counted in BYTES while the mini program's input limits
 * are counted in CHARACTERS, so a Chinese SSID sails through the phone's own
 * validation and is rejected here on the last chunk. Without a distinguishing
 * code the phone can only say "sending failed" and the user retypes the same
 * too-long password forever. */
#define NEST_PROV_REJECT_NONE       0
#define NEST_PROV_REJECT_TOO_LONG   1   /* SSID >= 32 B or password >= 64 B */
#define NEST_PROV_REJECT_MALFORMED  2   /* no NUL between SSID and password  */

/* flags byte of the status packet */
#define NEST_PROV_FLAG_CRED_SAVED 0x01    /* bit0: NVS holds a usable credential */
#define NEST_PROV_FLAG_BLOB_RECEIVED 0x02 /* bit1: this blob arrived complete   */
#define NEST_PROV_FLAG_STORE_FAILED 0x04  /* bit2: NVS write failed, no connect */

/* An unfinished blob older than this is treated as abandoned: the next write
 * starts a fresh blob instead of being appended to the stale one. Without this
 * a single dropped chunk would poison every later attempt until reboot (the
 * butterfly has no such guard because it never sees repeated attempts). */
#define NEST_PROV_CHUNK_STALE_MS 5000

/* Advertising window while a provisioning session is open and no phone has
 * connected.
 *
 * T08-C: this module no longer *counts* that window. NEST_PROV_ADV_TIMEOUT_MS
 * used to live here and was reset on every client disconnect and on every
 * failed join, so an "advertising window" could be renewed from the outside for
 * as long as somebody kept poking it - which made the 180 s a suggestion rather
 * than a bound, on the one channel anybody can reach from the hallway.
 *
 * The single clock is nest_radio_coex's NEST_COEX_PROVISION_TIMEOUT_MS. When it
 * runs out it publishes one edge and its consumer calls
 * nest_wifi_prov_ble_stop_window() below. Re-opening the window needs a real
 * user gesture, which is the whole point. */

#define NEST_PROV_BLE_NAME_MAX 32

#define NEST_PROV_LOCK()                                                                           \
    do {                                                                                           \
        if (s_lock) {                                                                              \
            xSemaphoreTake(s_lock, portMAX_DELAY);                                                 \
        }                                                                                          \
    } while (0)
#define NEST_PROV_UNLOCK()                                                                         \
    do {                                                                                           \
        if (s_lock) {                                                                              \
            xSemaphoreGive(s_lock);                                                                \
        }                                                                                          \
    } while (0)

/* Canonical UUIDs: 9f7d00{seq}-3d5a-4f6b-9f8d-8b6f3a2c0001, same family and
 * tail as the butterfly (9f7d0001..0007) but a non-overlapping sequence range,
 * so "which device am I talking to" is answered by the UUID alone. */
#define NEST_PROV_UUID_INIT(seq)                                                                   \
    BLE_UUID128_INIT(0x01, 0x00, 0x2c, 0x3a, 0x6f, 0x8b, 0x8d, 0x9f, 0x6b, 0x4f, 0x5a, 0x3d, seq,   \
                     0x00, 0x7d, 0x9f)

static const ble_uuid128_t s_service_uuid = NEST_PROV_UUID_INIT(0x10);
static const ble_uuid128_t s_cred_uuid = NEST_PROV_UUID_INIT(0x11);
static const ble_uuid128_t s_status_uuid = NEST_PROV_UUID_INIT(0x12);
static const ble_uuid128_t s_ssid_uuid = NEST_PROV_UUID_INIT(0x13);

static uint16_t s_cred_handle;
static uint16_t s_status_handle;
static uint16_t s_ssid_handle;

/* -------------------------------------------------------------- module state */

static SemaphoreHandle_t s_lock;
static bool s_registered;
static char s_ble_name[NEST_PROV_BLE_NAME_MAX] = "PAPILLON-NEST";

/* Credential blob reassembly (BLE host task writes, app task consumes). */
static uint8_t s_cred_buf[NEST_PROV_CRED_MAX_LEN];
static size_t s_cred_len;
static size_t s_cred_pos;
static bool s_cred_active;
static int64_t s_cred_last_ms;

/* Cross-task flags, all guarded by s_lock. */
static bool s_blob_received;   /* a complete, well-formed blob is in s_cred_buf  */
static bool s_apply_pending;   /* the app task still has to act on it            */
static bool s_store_failed;    /* nest_wifi_connect() failed at the NVS step     */
static bool s_forced_failed;   /* connect call failed before the state machine
                                * could move (see apply_pending_credentials())   */
static uint8_t s_last_reject;  /* NEST_PROV_REJECT_*, reported in status byte 3 */

/* Client (phone) link. */
static uint16_t s_conn_handle = 0xFFFF;
static bool s_client_connected;
static bool s_notify_enabled;
static bool s_notify_dirty;

/* Advertising reconciliation. s_adv_on mirrors the radio; the poll compares it
 * against the *desired* state instead of starting/stopping on every event. */
static bool s_adv_on;
static bool s_mode;          /* user opened a provisioning session            */
static bool s_adv_stop;      /* one-shot: provisioned, cancelled or expired   */

static nest_wifi_state_t s_last_state = NEST_WIFI_STATE_DISABLED;

static int nest_prov_gap_event(struct ble_gap_event *event, void *arg);
static int nest_prov_access_cb(uint16_t conn_handle, uint16_t attr_handle,
                               struct ble_gatt_access_ctxt *ctxt, void *arg);

/* READ order matters for the WeChat mini program: the first notify/read
 * characteristic of a service can fail to reach
 * onBLECharacteristicValueChange, so the write-only credential channel is
 * placed first and the notify status channel second - exactly the workaround
 * papillon_ble.c uses (see its COMMAND/STATUS ordering comment). */
static const struct ble_gatt_svc_def s_gatt_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &s_service_uuid.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                /* 9f7d0011 - chunked [total_len]SSID\0PASSWORD */
                .uuid = &s_cred_uuid.u,
                .access_cb = nest_prov_access_cb,
                .val_handle = &s_cred_handle,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
            {
                /* 9f7d0012 - 4-byte provisioning status (notify + read). Kept
                 * at 4 bytes so it fits the default ATT MTU (23 -> 20 bytes)
                 * and never depends on MTU negotiation. */
                .uuid = &s_status_uuid.u,
                .access_cb = nest_prov_access_cb,
                .val_handle = &s_status_handle,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
            },
            {
                /* 9f7d0013 - current SSID, read-only. v1 optional: the mini
                 * program just wrote the SSID, but this lets a later version
                 * show "which network am I on" after a reboot. */
                .uuid = &s_ssid_uuid.u,
                .access_cb = nest_prov_access_cb,
                .val_handle = &s_ssid_handle,
                .flags = BLE_GATT_CHR_F_READ,
            },
            { 0 },
        },
    },
    { 0 },
};

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void build_ble_name(void)
{
    uint8_t mac[6] = { 0 };
    esp_err_t ret = esp_read_mac(mac, ESP_MAC_BT);
    if (ret != ESP_OK) {
        ret = esp_read_mac(mac, ESP_MAC_WIFI_STA);
    }

    if (ret == ESP_OK) {
        snprintf(s_ble_name, sizeof(s_ble_name), "%sNEST-%02X%02X%02X", CONFIG_PAPILLON_NEST_DEVICE_PREFIX, mac[3],
                 mac[4], mac[5]);
    } else {
        snprintf(s_ble_name, sizeof(s_ble_name), "%sNEST", CONFIG_PAPILLON_NEST_DEVICE_PREFIX);
        ESP_LOGW(TAG, "read MAC failed, using default BLE name");
    }
}

/* ------------------------------------------------------------- status packet */

/* Provisional layer safety net. nest_wifi_connect() stores credentials first
 * and only then dials, so an NVS error means no connection was ever attempted
 * (the phone must be told "not remembered", not "wrong password"). A failure
 * *after* that point is trickier: start_connect() has already moved the state
 * machine to CONNECTING, and if esp_wifi_set_config/connect then fails the
 * state machine parks there - the phone would wait forever. In that case we
 * report FAILED ourselves until the next attempt, without teaching nest_wifi.c
 * about a state it does not own. */
static uint8_t flags_snapshot(void)
{
    NEST_PROV_LOCK();
    uint8_t flags = 0;
    if (s_blob_received) {
        flags |= NEST_PROV_FLAG_BLOB_RECEIVED;
    }
    if (s_store_failed) {
        flags |= NEST_PROV_FLAG_STORE_FAILED;
    }
    NEST_PROV_UNLOCK();

    /* nest_wifi_has_saved_credentials() hits NVS, so it stays outside the lock:
     * holding the module lock across a flash read would stall the BLE host
     * task, which needs the same lock inside its write callback. */
    if (nest_wifi_has_saved_credentials()) {
        flags |= NEST_PROV_FLAG_CRED_SAVED;
    }
    return flags;
}

static uint8_t effective_state(void)
{
    bool forced;
    NEST_PROV_LOCK();
    forced = s_forced_failed;
    NEST_PROV_UNLOCK();

    return forced ? (uint8_t)NEST_WIFI_STATE_FAILED : (uint8_t)nest_wifi_get_state();
}

static void build_status_packet(uint8_t out[NEST_PROV_STATUS_LEN])
{
    int8_t rssi = 0;
    bool have_rssi = nest_wifi_get_rssi(&rssi);

    out[0] = effective_state();
    out[1] = flags_snapshot();
    out[2] = have_rssi ? (uint8_t)rssi : NEST_PROV_RSSI_UNKNOWN;

    uint8_t reject;
    NEST_PROV_LOCK();
    reject = s_last_reject;
    NEST_PROV_UNLOCK();
    out[3] = reject;
}

static void push_status(void)
{
    uint16_t conn;
    bool enabled;

    /* Snapshot first, then drop the lock: ble_gatts_notify_custom() grabs the
     * NimBLE host lock, and taking it while holding ours is one half of a
     * deadlock with the host task's write callback. */
    NEST_PROV_LOCK();
    conn = s_conn_handle;
    enabled = s_client_connected && s_notify_enabled;
    NEST_PROV_UNLOCK();

    if (!enabled) {
        return;
    }

    uint8_t packet[NEST_PROV_STATUS_LEN];
    build_status_packet(packet);

    struct os_mbuf *om = ble_hs_mbuf_from_flat(packet, sizeof(packet));
    if (!om) {
        ESP_LOGW(TAG, "notify: out of mbufs");
        return;
    }

    int rc = ble_gatts_notify_custom(conn, s_status_handle, om);
    if (rc != 0) {
        ESP_LOGW(TAG, "status notify failed: rc=%d", rc);
        return;
    }
    ESP_LOGI(TAG, "status -> state=%u flags=0x%02x rssi=%d", (unsigned)packet[0], packet[1],
             (int)(int8_t)packet[2]);
}

/* ------------------------------------------------------- credential handling */

static void cred_reset_locked(void)
{
    s_cred_active = false;
    s_cred_len = 0;
    s_cred_pos = 0;
}

/* Reassemble a chunked "[total_len]SSID\0PASSWORD" write. Runs on the NimBLE
 * host task, so it only touches RAM and flags - no NVS, no Wi-Fi calls. */
static int handle_cred_write(struct os_mbuf *om)
{
    uint8_t data[NEST_PROV_CRED_MAX_LEN + 1];
    uint16_t len = 0;
    uint16_t om_len = OS_MBUF_PKTLEN(om);

    if (om_len == 0 || om_len > sizeof(data)) {
        NEST_PROV_LOCK();
        cred_reset_locked();
        NEST_PROV_UNLOCK();
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }

    int rc = ble_hs_mbuf_to_flat(om, data, sizeof(data), &len);
    if (rc != 0 || len == 0) {
        return BLE_ATT_ERR_UNLIKELY;
    }

    int64_t t = now_ms();
    bool started_new = false;

    NEST_PROV_LOCK();

    /* A blob that has sat incomplete past the stale window is abandoned: treat
     * this write as the header of a new one instead of appending to garbage. */
    if (s_cred_active && t - s_cred_last_ms > NEST_PROV_CHUNK_STALE_MS) {
        ESP_LOGW(TAG, "credential blob timed out after %u byte(s), restarting", (unsigned)s_cred_pos);
        cred_reset_locked();
        /* An abandoned in-flight blob can no longer be applied: drop any pending
         * flag so apply_pending_credentials() does not act on stale data. */
        s_apply_pending = false;
    }

    if (!s_cred_active) {
        uint8_t total = data[0];
        if (total == 0 || total > NEST_PROV_CRED_MAX_LEN) {
            NEST_PROV_UNLOCK();
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        s_cred_len = total;
        s_cred_pos = 0;
        s_cred_active = true;
        /* A new blob invalidates the previous outcome. */
        s_blob_received = false;
        s_store_failed = false;
        s_forced_failed = false;
        s_last_reject = NEST_PROV_REJECT_NONE;
        /* Any pending apply from a prior blob must not point at the data we are
         * about to overwrite (TOCTOU guard). */
        s_apply_pending = false;
        started_new = true;
        memcpy(s_cred_buf, &data[1], len - 1);
        s_cred_pos = len - 1;
    } else {
        if (s_cred_pos + len > sizeof(s_cred_buf)) {
            cred_reset_locked();
            NEST_PROV_UNLOCK();
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        memcpy(&s_cred_buf[s_cred_pos], data, len);
        s_cred_pos += len;
    }
    s_cred_last_ms = t;

    bool complete = s_cred_pos >= s_cred_len;
    if (!complete) {
        NEST_PROV_UNLOCK();
        ESP_LOGI(TAG, "credential chunk %u/%u byte(s) (%s)", (unsigned)s_cred_pos, (unsigned)s_cred_len,
                 started_new ? "new blob" : "continuation");
        return 0;
    }

    /* The blob is complete: close the window for more chunks, but KEEP
     * s_cred_len / s_cred_pos - they are the only record of how long the blob
     * is, and both the shape check below and apply_pending_credentials() on the
     * app task still need that length. Zeroing it here (the obvious reading of
     * "reset") makes memchr() scan nothing, so every credential write would be
     * rejected as malformed. Only the failure paths may fully reset. */
    s_cred_active = false;

    /* Validate the SSID\0PASSWORD shape before reporting success - a malformed
     * blob (dropped chunk) must not be announced as "received" and then leave
     * the phone waiting for a connection that never starts. */
    const char *sep = (const char *)memchr(s_cred_buf, '\0', s_cred_len);
    bool ok = false;
    uint8_t reject = NEST_PROV_REJECT_NONE;
    if (sep) {
        size_t ssid_len = (size_t)(sep - (const char *)s_cred_buf);
        size_t pass_len = s_cred_len - ssid_len - 1;
        ok = ssid_len > 0 && ssid_len < NEST_WIFI_SSID_LEN && pass_len < NEST_WIFI_PASS_LEN;
        if (!ok) {
            /* Lengths here are BYTES. The phone counts CHARACTERS, so this branch
             * is what a multi-byte SSID or password lands in - the reason has to
             * reach it, or it keeps offering the same bytes to retype. Empty SSID
             * there can only be a transport artefact, still "too long" is wrong
             * for it, so it stays malformed. */
            reject = (ssid_len > 0 && (ssid_len >= NEST_WIFI_SSID_LEN || pass_len >= NEST_WIFI_PASS_LEN))
                         ? NEST_PROV_REJECT_TOO_LONG
                         : NEST_PROV_REJECT_MALFORMED;
        }
    } else {
        reject = NEST_PROV_REJECT_MALFORMED;
    }

    if (ok) {
        s_blob_received = true;
        s_apply_pending = true;
        s_last_reject = NEST_PROV_REJECT_NONE;
        s_notify_dirty = true;
    } else {
        s_last_reject = reject;
        /* Publish the reason on the next poll even though nothing was applied -
         * the write fails below, and the status packet is how the phone learns
         * which of the two it was. */
        s_notify_dirty = true;
    }
    NEST_PROV_UNLOCK();

    ESP_LOGI(TAG, "credential blob complete (%u byte(s), valid=%s)", (unsigned)s_cred_len, ok ? "yes" : "no");
    if (!ok) {
        ESP_LOGW(TAG, "credential rejected: code=%u (SSID < %d B and password < %d B, counted in bytes)",
                 (unsigned)reject, NEST_WIFI_SSID_LEN - 1, NEST_WIFI_PASS_LEN - 1);
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }
    return 0;
}

/* Runs on the app task (never on the BLE host task): NVS writes and
 * esp_wifi_connect() must not stall the NimBLE timing. */
static void apply_pending_credentials(void)
{
    char ssid[NEST_WIFI_SSID_LEN] = { 0 };
    char password[NEST_WIFI_PASS_LEN] = { 0 };

    NEST_PROV_LOCK();
    if (!s_apply_pending) {
        NEST_PROV_UNLOCK();
        return;
    }
    s_apply_pending = false;

    const char *sep = (const char *)memchr(s_cred_buf, '\0', s_cred_len);
    if (sep) {
        size_t ssid_len = (size_t)(sep - (const char *)s_cred_buf);
        size_t pass_len = s_cred_len - ssid_len - 1;
        /* Re-validate lengths here too. The blob was range-checked at completion
         * time inside handle_cred_write(), but between that and this app-task
         * consume the BLE host task can start and reassemble a new blob, rewriting
         * s_cred_len / s_cred_buf. A length that no longer fits would overflow the
         * 33 / 65-byte stacks below (TOCTOU). When out of range we discard the
         * credential instead of copying. */
        if (ssid_len >= NEST_WIFI_SSID_LEN || pass_len >= NEST_WIFI_PASS_LEN) {
            ESP_LOGW(TAG, "apply: credential length out of range (ssid=%u pass=%u), discarded",
                     (unsigned)ssid_len, (unsigned)pass_len);
            s_apply_pending = false;
            s_blob_received = false;
            s_cred_len = 0;
            NEST_PROV_UNLOCK();
            return;
        }
        /* memcpy, not strlcpy: the blob is length-delimited and has now been
         * range-checked above. */
        memcpy(ssid, s_cred_buf, ssid_len);
        memcpy(password, sep + 1, pass_len);
    }
    NEST_PROV_UNLOCK();

    if (ssid[0] == '\0') {
        ESP_LOGW(TAG, "apply: empty SSID, ignored");
        return;
    }

    /* One driver at a time: the phone now owns the flow, so step the overlay
     * back to the SSID list - but do NOT close it. Closing it used to drop
     * provisioning mode *before* the join had a verdict, which killed the BLE
     * advertisement the phone needs to retry with a corrected password, and with
     * NVS already holding the previous credential there was no way back in
     * (P1 §4 P0). The overlay takes over the reporting and closes itself once
     * the association actually comes up. */
    nest_wifi_ui_adopt_pending_connect(ssid);

    ESP_LOGI(TAG, "applying credentials for \"%s\"", ssid);
    esp_err_t ret = nest_wifi_connect(ssid, password);

    NEST_PROV_LOCK();
    if (ret == ESP_OK) {
        s_store_failed = false;
        s_forced_failed = false;
    } else if (nest_wifi_error_is_storage(ret)) {
        /* Credentials never reached NVS: nothing was dialled and the network
         * will not be remembered. Reported separately so the user does not
         * retype a perfectly good password. */
        s_store_failed = true;
        s_forced_failed = false;
    } else {
        s_store_failed = false;
        /* The state machine may already sit in CONNECTING with nothing driving
         * it; report FAILED to the phone instead of letting it time out. */
        s_forced_failed = true;
    }
    s_notify_dirty = true;
    NEST_PROV_UNLOCK();

    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "connect failed: %s (storage=%s)", esp_err_to_name(ret),
                 nest_wifi_error_is_storage(ret) ? "yes" : "no");
        return;
    }

    /* P4: this write never opened a coex PROVISIONING session - the phone talks
     * GATT straight to nest_wifi_connect() - so exit_provisioning(true), which
     * is what normally marks the association as the user's, is never reached.
     * Saying it here is what stops the next sync window from dropping the
     * network the user just typed, and what makes W3 restore it after MUSIC. */
    nest_radio_coex_note_credentials_written();
}

/* ------------------------------------------------------------- advertising */

static void start_advertising(void)
{
    struct ble_hs_adv_fields fields;
    struct ble_hs_adv_fields rsp_fields;
    struct ble_gap_adv_params adv_params;

    /* ADV is 31 bytes: flags (3) + one 128-bit service UUID (18) leaves no room
     * for a namable product string, so the name goes in the scan response.
     * The mini program filters on the service UUID (not the name) - the name is
     * for humans, the UUID is for routing. */
    memset(&fields, 0, sizeof(fields));
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.uuids128 = &s_service_uuid;
    fields.num_uuids128 = 1;
    fields.uuids128_is_complete = 1;

    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "set advertising data failed: rc=%d", rc);
        return;
    }

    memset(&rsp_fields, 0, sizeof(rsp_fields));
    rsp_fields.name = (const uint8_t *)s_ble_name;
    rsp_fields.name_len = (uint8_t)strlen(s_ble_name);
    rsp_fields.name_is_complete = 1;

    rc = ble_gap_adv_rsp_set_fields(&rsp_fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "set scan response data failed: rc=%d", rc);
        return;
    }

    memset(&adv_params, 0, sizeof(adv_params));
    adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;

    rc = ble_gap_adv_start(nest_ble_central_own_addr_type(), NULL, BLE_HS_FOREVER, &adv_params,
                           nest_prov_gap_event, NULL);
    if (rc == BLE_HS_EALREADY) {
        /* Already on air (e.g. a failed connect attempt left it running). */
        NEST_PROV_LOCK();
        s_adv_on = true;
        NEST_PROV_UNLOCK();
        return;
    }
    if (rc != 0) {
        ESP_LOGE(TAG, "start advertising failed: rc=%d", rc);
        return;
    }

    NEST_PROV_LOCK();
    s_adv_on = true;
    NEST_PROV_UNLOCK();
    ESP_LOGI(TAG, "advertising as %s (service 9f7d0010)", s_ble_name);
}

static void stop_advertising(void)
{
    int rc = ble_gap_adv_stop();

    NEST_PROV_LOCK();
    s_adv_on = false;
    NEST_PROV_UNLOCK();

    if (rc == 0 || rc == BLE_HS_EALREADY) {
        ESP_LOGI(TAG, "advertising stopped");
    } else {
        ESP_LOGW(TAG, "stop advertising failed: rc=%d", rc);
    }
}

/* Reconcile the radio with the requested mode. Advertising is deliberately NOT
 * always-on: an always-on advertisement means anyone in range can rewrite the
 * device's Wi-Fi, and the terminal is already scanning for butterflies - the
 * two GAP roles compete for the same radio. */
static void reconcile_advertising(void)
{
    bool mode;
    bool stop;
    bool on;
    bool client;

    NEST_PROV_LOCK();
    mode = s_mode;
    stop = s_adv_stop;
    on = s_adv_on;
    client = s_client_connected;
    NEST_PROV_UNLOCK();

    /* No duration check here on purpose. Expiry is nest_radio_coex's single
     * clock, whose one consumer calls nest_wifi_prov_ble_stop_window(); the
     * previous check lived here, latched s_adv_stop by itself and never told
     * the screen, so the panel kept claiming "connecting" over a radio that was
     * already off. Keeping an authoritative copy of these flags while dropping
     * the clock is what makes "who owns the window" answerable: one owner, one
     * edge, three teardown steps in one place. */
    bool want = mode && !stop && !client;
    if (want && !on) {
        start_advertising();
    } else if (!want && on) {
        stop_advertising();
    }
}

/* ------------------------------------------------------------------ GATT IO */

static int append_status(struct os_mbuf *om)
{
    uint8_t packet[NEST_PROV_STATUS_LEN];
    build_status_packet(packet);

    int rc = os_mbuf_append(om, packet, sizeof(packet));
    return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int append_ssid(struct os_mbuf *om)
{
    /* While connected the AP SSID; otherwise the last attempted one, which is
     * also what the on-screen overlay shows. Empty is legal - a fresh device
     * has never connected to anything. */
    const char *ssid = nest_wifi_get_ssid();
    if (!ssid || ssid[0] == '\0') {
        return 0;
    }

    /* A 32-byte SSID can end in the middle of a multi-byte UTF-8 character;
     * reading it out raw ships an incomplete sequence to the phone (the Wi-Fi
     * scan in nest_wifi.c trims for exactly this reason). Trim the copy, never
     * the driver-owned original. */
    char buf[NEST_WIFI_SSID_LEN];
    strlcpy(buf, ssid, sizeof(buf));
    nest_wifi_trim_partial_utf8(buf);

    size_t len = strlen(buf);
    if (len == 0) {
        /* Everything left was one truncated sequence: report nothing rather than
         * a lone replacement character. */
        return 0;
    }

    int rc = os_mbuf_append(om, buf, (uint16_t)len);
    return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int nest_prov_access_cb(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt,
                               void *arg)
{
    (void)conn_handle;
    (void)arg;

    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_CHR:
        if (attr_handle == s_status_handle) {
            return append_status(ctxt->om);
        }
        if (attr_handle == s_ssid_handle) {
            return append_ssid(ctxt->om);
        }
        return BLE_ATT_ERR_UNLIKELY;

    case BLE_GATT_ACCESS_OP_WRITE_CHR:
        if (attr_handle == s_cred_handle) {
            return handle_cred_write(ctxt->om);
        }
        return BLE_ATT_ERR_UNLIKELY;

    default:
        return BLE_ATT_ERR_UNLIKELY;
    }
}

static int nest_prov_gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;

    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            NEST_PROV_LOCK();
            s_conn_handle = event->connect.conn_handle;
            s_client_connected = true;
            s_notify_dirty = true;
            NEST_PROV_UNLOCK();
            ESP_LOGI(TAG, "mini program connected, handle=%u", event->connect.conn_handle);
        } else {
            /* Connectable advertising stops on a failed attempt; the poll
             * restarts it on the next pass. */
            NEST_PROV_LOCK();
            s_adv_on = false;
            NEST_PROV_UNLOCK();
            ESP_LOGW(TAG, "connection failed, status=%d", event->connect.status);
        }
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        NEST_PROV_LOCK();
        if (event->disconnect.conn.conn_handle != s_conn_handle) {
            NEST_PROV_UNLOCK();
            return 0; /* a butterfly link, not our provisioning client */
        }
        s_conn_handle = 0xFFFF;
        s_client_connected = false;
        s_notify_enabled = false;
        s_adv_on = false;
        /* Advertising comes back - want becomes true again on the next poll -
         * but nothing here touches the remaining time. It used to also reset
         * the module's own window start, which meant the radio kept
         * provisioning's trust while the screen had already stopped counting:
         * reconnect (or simply repeatedly approaching the terminal) extended a
         * window advertised as 180 s for as long as the attacker liked. */
        NEST_PROV_UNLOCK();
        ESP_LOGI(TAG, "mini program disconnected, reason=%d", event->disconnect.reason);
        return 0;

    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == s_status_handle) {
            NEST_PROV_LOCK();
            s_notify_enabled = event->subscribe.cur_notify;
            s_notify_dirty = true; /* send the current state immediately */
            NEST_PROV_UNLOCK();
            ESP_LOGI(TAG, "status notify %s", event->subscribe.cur_notify ? "enabled" : "disabled");
        }
        return 0;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        NEST_PROV_LOCK();
        s_adv_on = false;
        NEST_PROV_UNLOCK();
        ESP_LOGI(TAG, "advertising complete, reason=%d", event->adv_complete.reason);
        return 0;

    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "mtu updated: %u", event->mtu.value);
        return 0;

    default:
        return 0;
    }
}

/* --------------------------------------------------------------- public API */

esp_err_t nest_wifi_prov_ble_register(void)
{
    if (s_registered) {
        return ESP_OK;
    }

    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        ESP_RETURN_ON_FALSE(s_lock, ESP_ERR_NO_MEM, TAG, "create provisioning lock failed");
    }

    build_ble_name();

    /* Keeps the GAP name consistent with the scan-response name set later in
     * start_advertising(); without this the device answers to NimBLE's default
     * "nimble" name. */
    int rc = ble_svc_gap_device_name_set(s_ble_name);
    if (rc != 0) {
        ESP_LOGE(TAG, "set device name failed: rc=%d", rc);
        return ESP_FAIL;
    }

    rc = ble_gatts_count_cfg(s_gatt_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "count GATT services failed: rc=%d", rc);
        return ESP_FAIL;
    }

    rc = ble_gatts_add_svcs(s_gatt_svcs);
    if (rc != 0) {
        /* BLE_HS_EBUSY here means we were called too late: a GAP procedure
         * (the butterfly scan) is already running, so the service will never
         * appear. Fail loudly instead of shipping a dead provisioning path. */
        ESP_LOGE(TAG, "add GATT services failed: rc=%d%s", rc,
                 rc == BLE_HS_EBUSY ? " (called after a GAP procedure started?)" : "");
        return ESP_FAIL;
    }

    s_registered = true;
    ESP_LOGI(TAG, "provisioning service ready (9f7d0010, name %s)", s_ble_name);
    return ESP_OK;
}

void nest_wifi_prov_set_mode(bool enabled)
{
    NEST_PROV_LOCK();
    if (s_mode == enabled) {
        if (!enabled) {
            NEST_PROV_UNLOCK();
            return;
        }
        /* Repeated true is not a no-op: once the window is closed - by success,
         * by cancel or by the coex clock - s_adv_stop is latched, and with an
         * idempotent early return the only way to clear it was a false -> true
         * transition that nobody outside this file could trigger. Re-arming
         * here is what makes "来一次" mean anything.
         *
         * No timestamp to refresh: a re-armed window is a *new* window and it
         * is nest_radio_coex that starts counting it (see enter_provisioning),
         * because a second clock is how the two halves of the firmware stopped
         * agreeing about whether provisioning was running. */
        s_adv_stop = false;
        NEST_PROV_UNLOCK();
        ESP_LOGI(TAG, "provisioning window re-armed");
        return;
    }
    s_mode = enabled;
    /* Entering provisioning mode clears the previous window: a fresh request
     * must always be able to advertise, even right after a success or a
     * timeout. The duration itself belongs to nest_radio_coex. */
    s_adv_stop = false;
    NEST_PROV_UNLOCK();
    ESP_LOGI(TAG, "provisioning mode %s", enabled ? "on" : "off");
}

bool nest_wifi_prov_ble_available(void)
{
    return s_registered;
}

void nest_wifi_prov_ble_stop_window(void)
{
    NEST_PROV_LOCK();
    s_adv_stop = true;
    NEST_PROV_UNLOCK();
    ESP_LOGI(TAG, "advertising window closed (a new user gesture is needed to reopen it)");
}

const char *nest_wifi_prov_device_name(void)
{
    return s_ble_name;
}

void nest_wifi_prov_poll(void)
{
    if (!s_lock) {
        return;
    }

    apply_pending_credentials();

    nest_wifi_state_t state = nest_wifi_get_state();

    NEST_PROV_LOCK();
    if (state != s_last_state) {
        s_last_state = state;
        s_notify_dirty = true;
        if (state == NEST_WIFI_STATE_CONNECTED) {
            /* Provisioned: keep the advertisement off until the overlay is
             * reopened. Failing states keep it on so the phone can retry. */
            s_adv_stop = true;
            s_forced_failed = false;
            s_store_failed = false;
        } else if (state == NEST_WIFI_STATE_FAILED && s_mode) {
            /* Still in provisioning mode and the join failed: undo the latch
             * above so the advertisement comes back and the phone can write a
             * corrected password without the user having to leave and re-enter
             * the flow. That part is deliberate and stays.
             *
             * What no longer happens here is resetting any elapsed time - there
             * is none in this module any more. A wrong password used to also
             * hand back a full "180 s", i.e. one failed join per window with no
             * upper bound on the total (T08-C / P1 §2.8). */
            s_adv_stop = false;
        }
    }
    bool dirty = s_notify_dirty;
    s_notify_dirty = false;
    NEST_PROV_UNLOCK();

    if (dirty) {
        push_status();
    }

    reconcile_advertising();
}
