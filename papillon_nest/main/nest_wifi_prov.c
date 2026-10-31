#include "nest_wifi_prov.h"

#include <stdlib.h>
#include <string.h>

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_app_desc.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "nest_ota.h"
#include "nest_ota_framing.h"
#include "nest_ota_http.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_hs_adv.h"
#include "host/ble_hs_mbuf.h"
#include "host/ble_uuid.h"
#include "nest_ble_central.h"
#include "nest_radio_coex.h"
#include "nest_wifi.h"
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

/* Bounded, not portMAX_DELAY (AGENTS.md §6.2, project default 500 ms).
 *
 * Every section this guards is a handful of flag writes plus a bounded memcpy,
 * so a wait longer than this does not mean "contended" - it means the lock is
 * leaked. Entering anyway is the deliberate choice: a radio layer that keeps
 * running and logs is diagnosable from the field, one that hangs forever is not,
 * and the log line below is what turns a leak into something visible. */
#define NEST_PROV_LOCK_TIMEOUT_MS 500

#define NEST_PROV_LOCK()                                                       \
    do {                                                                       \
        if (s_lock) {                                                          \
            if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(NEST_PROV_LOCK_TIMEOUT_MS)) != pdTRUE) { \
                ESP_LOGE(TAG, "prov lock not released within %d ms - entering anyway", \
                         NEST_PROV_LOCK_TIMEOUT_MS);                           \
            }                                                                  \
        }                                                                      \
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
static const ble_uuid128_t s_info_uuid = NEST_PROV_UUID_INIT(0x16); /* FIRMWARE_INFO (v1) */
static const ble_uuid128_t s_data_uuid = NEST_PROV_UUID_INIT(0x14); /* FIRMWARE_DATA (M2) */
static const ble_uuid128_t s_ctrl_uuid = NEST_PROV_UUID_INIT(0x15); /* FIRMWARE_CTRL (M2) */

static uint16_t s_cred_handle;
static uint16_t s_status_handle;
static uint16_t s_ssid_handle;
static uint16_t s_info_handle;
static uint16_t s_data_handle;
static uint16_t s_ctrl_handle;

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

/* OTA control-notify link + deferred restart (M2). The OTA status notify rides
 * a separate characteristic (s_ctrl_handle) so it does not disturb the existing
 * provisioning status channel. s_ota_restart_pending is set when a COMMIT
 * succeeds and the actual esp_restart() is deferred to nest_wifi_prov_poll()
 * (the app task) so the COMMITTED notify can flush first. */
static bool s_ctrl_notify_enabled;
static bool s_ota_notify_dirty;
static bool s_ota_restart_pending;
static int64_t s_ota_restart_at;
/* Last progress sample published on the 0x04 path (see nest_ota_progress_seq).
 * Touched only from the poll, i.e. the app task, so it needs no lock. */
static uint32_t s_last_published_seq;

/* Wi-Fi-URL OTA (M3). A 0x04 CTRL write only raises this flag: the download
 * takes tens of seconds and must not run on the NimBLE host task, so the poll
 * (app task) spawns a worker for it - the same deferred-effect shape as the
 * restart above. s_ota_http_running stops a second trigger from stacking a
 * second download while the first is still alive. */
static bool s_ota_http_pending;
static bool s_ota_http_running;

/* ---- OTA advertising session (2026-10-25) ----
 *
 * A second radio window, and deliberately NOT a second copy of the
 * provisioning one. The provisioning window belongs to nest_radio_coex: it
 * owns the 180 s clock, the radio token and the audio precedence, and entering
 * it *tears down any current association* (see session_start_radio()), because
 * a provisioning session exists in order to be handed a new network.
 *
 * An OTA session is the opposite on both counts, which is why it cannot reuse
 * that path:
 *
 *   - it must NOT drop the association: the image it is about to fetch is
 *     3 MB and needs the very network a provisioning session would disconnect;
 *   - it must NOT take a coex token: it is a GAP peripheral beacon, not a
 *     Wi-Fi session, and coex has no state to describe it.
 *
 * So it carries its own flag and its own clock. The clock is not the "second
 * 180 s clock" the header warns against: that one competed with coex over who
 * owned the *provisioning* window, and nothing here touches that window. This
 * one only decides how long a beacon stays on air, and it stops entirely while
 * a phone is connected (see nest_wifi_prov_poll()) - a download can outlast it
 * without the window expiring under it.
 *
 * Why have a clock at all: an always-on beacon is exactly what this file's
 * header argues against (anyone in range can reach the GATT server, and the
 * terminal is itself scanning for butterflies on the same radio). A gesture
 * opens it, time closes it.
 *
 * The clock is an absolute deadline and not a countdown, because the poll has
 * no dt and because it has to be *paused* while a phone is connected - see
 * nest_wifi_prov_poll(). A 3 MB image plus a slow TLS handshake can outlast the
 * window, and letting it expire under a live upgrade is what would strand the
 * user at "88%" with a terminal they can no longer see. */
#define NEST_PROV_OTA_WINDOW_MS (180U * 1000U)
static bool s_ota_window;
static int64_t s_ota_window_closes_at;

/* Deadline for the join that a 0x04 trigger may have to wait for.
 *
 * This product is on-demand networked (measured: STA takes an IP at ~6.6 s and
 * nest_radio_coex tears it down again at ~7.2 s once it goes IDLE), so at
 * trigger time the radio is usually asleep. The trigger calls
 * nest_wifi_connect_saved(), which is asynchronous - the poll must not spawn
 * the download until the STA is actually up, or the worker would open a socket
 * on a dead interface and burn a manifest fetch for nothing.
 *
 * 25 s: a join to a known AP on this board measured ~1.8 s (auth -> assoc ->
 * DHCP). The slack covers a retry or a slow DHCP server; past it we give up
 * with errcode 10 so the phone gets "go provision" instead of hanging.
 * 0 means "no join is being awaited". */
#define NEST_PROV_OTA_JOIN_TIMEOUT_MS 25000
/* int64_t, not uint32_t: the deadline is computed as now_ms() + timeout and
 * now_ms() is an int64 esp_timer reading, so a uint32 truncated it to the low
 * 32 bits. That is invisible for the first ~49.7 days of uptime, after which
 * the stored deadline is a small number and every comparison says the window
 * already expired - every later OTA attempt fails at the join with "did not
 * associate in time" and stays broken until a reboot. Matches the type of
 * s_ota_restart_at / s_ota_window_closes_at. */
static int64_t s_ota_http_join_deadline_ms;

/* Stack for that worker. 8,192: not the 6,144 this started at, and not the
 * butterfly's 10,240 either.
 *
 * 6,144 was measured on the bench (2026-10-17): watermark 1,816 B free, i.e. a
 * 4,328 B peak. But that run pulled over plain http://, so esp_tls never
 * started - the number covers only the download, the streaming SHA-256 and the
 * ECDSA verify. The production path is https:// and the handshake runs on this
 * same task (esp_tls_conn_new_sync is called from esp_http_client_open on the
 * caller's stack), so that measurement says nothing about it. Every same-IDF
 * reference is larger: IDF's own OTA examples use 8,192 (three of four) and
 * 10,240 (advanced_https_ota), and the butterfly - same IDF, HTTPS,
 * board-verified - uses 10,240.
 *
 * 8,192 is the smallest of those, and also the largest this board can pass the
 * preflight with: at 10,240 B MIN_FREE_INTERNAL becomes 16,384 B against
 * 15,751 B measured at trigger time, so the gate would refuse every upgrade.
 * The HTTPS watermark is logged after every download (nest_ota_http.c); if it
 * turns out thin, revisit the 4,096 B allowance in MIN_FREE_INTERNAL rather
 * than growing the stack past what the gate can let through. */
#define NEST_PROV_OTA_HTTP_STACK 8192

/* Pre-check thresholds. Read this before changing either number: they answer
 * two different questions and collapsing them into one gate gives a false
 * negative on a board that can actually do the download.
 *
 * (a) NEST_PROV_OTA_HTTP_MIN_LARGEST_BLOCK - can the block be CARVED?
 *
 *     The task stack is the only OTA allocation that must come from internal
 *     RAM: FreeRTOS's pvPortMalloc() hard-codes MALLOC_CAP_INTERNAL
 *     (components/freertos/heap_idf.c:43), so xTaskCreate() cannot fall back to
 *     PSRAM for it, whatever SPIRAM_ALLOW_STACK_EXTERNAL_MEMORY says (that
 *     option only affects xTaskCreateStatic). So max_blk must cover
 *     stack + a little slack for the TCB and the small fixed allocations that
 *     heap_caps_malloc() serves internally (<= CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL,
 *     i.e. 1,024 B).
 *
 * (b) NEST_PROV_OTA_HTTP_MIN_FREE_INTERNAL - is there ENOUGH, if PSRAM ever
 *     refuses?
 *
 *     Everything else on this path is >1,024 B and therefore PSRAM-first:
 *     esp_https_ota's 4,096 B read buffer. http.c:117-121 in the heap component
 *     sends every allocation above SPIRAM_MALLOC_ALWAYSINTERNAL to
 *     MALLOC_CAP_SPIRAM first and only falls back to internal when that fails.
 *     mbedTLS is pinned to PSRAM outright. This second number is that fallback
 *     budget, checked against free_size (a sum across blocks, not one block) so
 *     a genuinely starved board still bails out with a diagnosable code.
 *
 * Gating (a) on "stack + 4,096" would have required 10,240 B of contiguous
 * internal RAM against a measured steady-state max_blk of 11,776 B - it would
 * refuse a board that has room for the stack and lets the buffer go to PSRAM. */
#define NEST_PROV_OTA_HTTP_SLACK 1024
#define NEST_PROV_OTA_HTTP_MIN_LARGEST_BLOCK (NEST_PROV_OTA_HTTP_STACK + NEST_PROV_OTA_HTTP_SLACK)
#define NEST_PROV_OTA_HTTP_MIN_FREE_INTERNAL                                                \
    (NEST_PROV_OTA_HTTP_STACK + 4096 /* esp_https_ota read buffer */ + 2048 /* clients */)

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
            {
                /* 9f7d0016 - FIRMWARE_INFO, read-only: "version|build_date|sha256(16)".
                 * Lets the mini program read the running firmware version so it can
                 * decide whether to offer an OTA upgrade. See docs/PLAN/OTA_*.md. */
                .uuid = &s_info_uuid.u,
                .access_cb = nest_prov_access_cb,
                .val_handle = &s_info_handle,
                .flags = BLE_GATT_CHR_F_READ,
            },
            {
                /* 9f7d0014 - FIRMWARE_DATA, write / write-no-rsp. Chunked firmware
                 * image transport: [offset:u32 LE][len:u16 LE][payload]. Offsets are
                 * explicit so delivery may be out-of-order and resumable. WRITE is
                 * gated on s_mode (FR9). Reassembly target = OTA update partition,
                 * owned by nest_ota (L0). */
                .uuid = &s_data_uuid.u,
                .access_cb = nest_prov_access_cb,
                .val_handle = &s_data_handle,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
            {
                /* 9f7d0015 - FIRMWARE_CTRL, write + read + notify. WRITE carries the
                 * OTA command (START / COMMIT / ABORT, see handle_ota_ctrl); READ and
                 * notify carry the status packet
                 * [state:1][progress%:1][received:4 LE][total:4 LE][error:1].
                 * WRITE is gated on s_mode (FR9). */
                .uuid = &s_ctrl_uuid.u,
                .access_cb = nest_prov_access_cb,
                .val_handle = &s_ctrl_handle,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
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

/* The name of a join this module just started, published as a one-shot edge for
 * the UI instead of calling the panel: this file is L0 and nest_wifi_ui is L3,
 * so a direct call made the radio layer depend on the screen. Whoever drives the
 * poll (app_main, L4) picks the edge up - the same shape
 * nest_radio_coex_take_provision_timeout() uses. */
static char s_pending_connect_ssid[NEST_WIFI_SSID_LEN];
static bool s_pending_connect;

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
     * Published as an edge instead of calling the panel (see
     * s_pending_connect_ssid above for why L0 must not reach into L3). */
    NEST_PROV_LOCK();
    strlcpy(s_pending_connect_ssid, ssid, sizeof(s_pending_connect_ssid));
    s_pending_connect = true;
    NEST_PROV_UNLOCK();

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
 * two GAP roles compete for the same radio.
 *
 * Two things can ask for the beacon, and they are not variations of each
 * other. s_mode is the provisioning session - it carries a coex token and it
 * exists to be handed a new network. s_ota_window is a firmware-upgrade
 * session: it carries no coex state and it deliberately keeps whatever
 * association it already has, because the image it will fetch needs that
 * network. Both are gesture-opened and time-closed, and both stop the beacon
 * while a phone is connected. */
static void reconcile_advertising(void)
{
    bool mode;
    bool ota;
    bool stop;
    bool on;
    bool client;

    NEST_PROV_LOCK();
    mode = s_mode;
    ota = s_ota_window;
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
    /* The latch belongs to the provisioning window alone. s_adv_stop is set by
     * a provisioning timeout / success / cancel and means "that session is
     * spent, a new gesture is needed" - it must not also gate the OTA session,
     * or a device that has ever been provisioned could never open one. The OTA
     * session needs no latch of its own: it has a clock (s_ota_window_remaining_ms)
     * and it is opened by a gesture that only exists to open it. */
    bool want = ((mode && !stop) || ota) && !client;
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

static int append_info(struct os_mbuf *om)
{
    /* "version|build_date|sha256(32 hex = first 16 bytes)|target_version" -
     * compact, newline-free, so the mini program can split on '|'. build_date =
     * date + ' ' + time from the app descriptor. The digest is the first 16
     * BYTES of app_elf_sha256 rendered as 32 hex CHARACTERS (not 16): the full
     * 32 bytes is overkill for a liveness/identity check and would not fit a
     * single ATT MTU without Read Blob.
     *
     * The fourth field was APPENDED, on purpose: a phone built against three
     * fields splits on '|' and finds the same three values in the same places,
     * so an old build keeps working unchanged. It carries the version an upgrade
     * is heading for, or "" when no transfer is running - without it the phone
     * can name the version it is leaving but not the one it is going to, which
     * is the half a user actually asks about while watching a progress bar. */
    const esp_app_desc_t *desc = esp_app_get_description();
    if (!desc) {
        return BLE_ATT_ERR_UNLIKELY;
    }

    char sha_hex[33];
    for (int i = 0; i < 16; i++) {
        snprintf(&sha_hex[i * 2], sizeof(sha_hex) - (size_t)(i * 2), "%02x", desc->app_elf_sha256[i]);
    }

    const char *target = nest_ota_target_version();
    if (target == NULL) {
        target = "";
    }

    char buf[160];
    int n = snprintf(buf, sizeof(buf), "%s|%s %s|%s|%s", desc->version, desc->date, desc->time,
                     sha_hex, target);
    if (n < 0) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    size_t len = (size_t)n;
    if (len > sizeof(buf) - 1) {
        len = sizeof(buf) - 1;
    }

    ESP_LOGI(TAG, "firmware info -> ver=%s date=%s sha=%s", desc->version, desc->date, sha_hex);
    int rc = os_mbuf_append(om, buf, (uint16_t)len);
    return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

/* --------------------------------------------------------- OTA (M2) transfer */

/* FIRMWARE_DATA write (runs on the NimBLE host task). Only touches RAM + the
 * nest_ota L0 API; nest_ota owns all esp_ota_* side-effects. The mode gate is
 * checked before any byte is handed to nest_ota (FR9). */
static int handle_ota_data(struct os_mbuf *om)
{
    NEST_PROV_LOCK();
    bool mode = s_mode;
    NEST_PROV_UNLOCK();
    if (!mode) {
        return BLE_ATT_ERR_INSUFFICIENT_AUTHOR;
    }

    uint16_t om_len = OS_MBUF_PKTLEN(om);
    if (om_len < NEST_OTA_FRAME_HDR) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }

    uint8_t *data = malloc(om_len);
    if (!data) {
        return BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    uint16_t len = 0;
    int rc = ble_hs_mbuf_to_flat(om, data, om_len, &len);
    if (rc != 0 || len < NEST_OTA_FRAME_HDR) {
        free(data);
        return BLE_ATT_ERR_UNLIKELY;
    }

    uint32_t offset;
    uint16_t plen;
    const uint8_t *payload;
    if (nest_ota_parse_chunk(data, len, &offset, &plen, &payload) != 0) {
        free(data);
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }

    esp_err_t err = nest_ota_write(offset, payload, plen);
    free(data);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "ota data write rejected: %s", esp_err_to_name(err));
        return BLE_ATT_ERR_UNLIKELY;
    }

    /* Mark dirty on every chunk; the poll throttles the actual notify. */
    NEST_PROV_LOCK();
    s_ota_notify_dirty = true;
    NEST_PROV_UNLOCK();
    return 0;
}

/* Raise the Wi-Fi-OTA request that a 0x04 CTRL write raises.
 *
 * This exists so the bench autostart hook (CONFIG_PAPILLON_NEST_OTA_BENCH_
 * AUTOSTART) travels the shipped path - same pending flag, same poll-side task
 * creation, same memory preflight, same errcode semantics - instead of calling
 * nest_ota_http_start() directly, which would be a different flow from the one
 * the phone drives.
 *
 * Returns false when a download is already running. That is not an error: the
 * caller decides whether to mention it. */
bool nest_wifi_prov_request_wifi_ota(void)
{
    NEST_PROV_LOCK();
    bool already = s_ota_http_running;
    NEST_PROV_UNLOCK();
    if (already) {
        return false;
    }

    /* Clear the previous attempt's code and byte counters BEFORE anything can
     * reach the notify path. The status byte still holds e.g. 11 from the last
     * failure, and a retry whose first packet carried 11 would be read as
     * "failed on sight" by the phone while the download is just starting.
     *
     * Two lock sections on purpose: nest_ota_set_errcode() takes nest_ota's own
     * mutex, and nesting the two locks would add an ordering dependency for
     * what is two lines of setup. */
    nest_ota_set_errcode(NEST_OTA_ERRCODE_NONE);
    nest_ota_set_progress(0, 0);

    NEST_PROV_LOCK();
    s_ota_http_pending = true;
    s_ota_notify_dirty = true;
    NEST_PROV_UNLOCK();
    return true;
}

/* FIRMWARE_CTRL write (NimBLE host task). Command byte first:
 *   0x01 START  [total:u32][version:NUL-term, max31][sha256:32][sig_len:u16][sig]
 *                (BLE direct push - debug fallback since D1, not the product path)
 *   0x02 COMMIT
 *   0x03 ABORT
 *   0x04 START_WIFI_PULL [mode:u8, optional and ignored]
 *                (product path: the image is pulled over HTTPS by
 *                 nest_ota_http; this byte only requests it)
 * The mode gate is checked before acting (FR9). */
static int handle_ota_ctrl(struct os_mbuf *om)
{
    NEST_PROV_LOCK();
    bool mode = s_mode;
    NEST_PROV_UNLOCK();

    uint16_t om_len = OS_MBUF_PKTLEN(om);
    if (om_len == 0) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }
    uint8_t *data = malloc(om_len);
    if (!data) {
        return BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    uint16_t len = 0;
    int rc = ble_hs_mbuf_to_flat(om, data, om_len, &len);
    if (rc != 0 || len == 0) {
        free(data);
        return BLE_ATT_ERR_UNLIKELY;
    }

    /* ---- access gate: product path vs BLE direct-push debug port ----
     *
     * 0x04 (START_WIFI_PULL) is the product path and is accepted without a
     * provisioning session. Nest is a permanently-online device — unlike the
     * butterfly, which only associates to pull an image — so demanding that the
     * user first open the provisioning panel turns a routine upgrade into a
     * trip to the device. What actually protects the device is downstream and
     * unchanged: the image must pass ECDSA verification (blocks foreign
     * firmware) and the soft anti-rollback (blocks downgrades). The session was
     * only ever guarding against stray taps, which is not worth blocking online
     * upgrade for. Capability is still checked, in the same order BENCH
     * AUTOSTART uses (app_main.c): manifest configured, then STA associated.
     *
     * 0x01/0x02/0x03 are the BLE direct-push port, degraded to a debug aid
     * since D1. Their behaviour is unchanged: still session-gated.
     *
     * The error byte still states a fact about the most recent interaction —
     * here a refusal — so overwriting a stale 11/12 is intended, not a leak:
     * the phone cannot see ATT codes (WeChat surfaces only its own), so without
     * this byte it cannot tell "refused" from "the last run failed". */
    if (data[0] != 0x04 && !mode) {
        nest_ota_set_errcode(NEST_OTA_ERRCODE_WRITE_REJECTED);
        free(data);
        return BLE_ATT_ERR_INSUFFICIENT_AUTHOR;
    }

    int ret = BLE_ATT_ERR_UNLIKELY; /* default reject */

    if (data[0] == 0x01) { /* START */
        /* Minimum: cmd(1) + total(4) + version>=1 + NUL(1) + sha256(32) + sig_len(2) */
        if (len < (1 + 4 + 1 + 1 + 32 + 2)) {
            free(data);
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        uint32_t total = (uint32_t)data[1]
                       | ((uint32_t)data[2] << 8)
                       | ((uint32_t)data[3] << 16)
                       | ((uint32_t)data[4] << 24);
        size_t ver_off = 5;
        size_t ver_end = ver_off;
        /* version is NUL-terminated, <= 31 bytes. */
        while (ver_end < len && data[ver_end] != '\0' && (ver_end - ver_off) < 31) {
            ver_end++;
        }
        if (ver_end >= len || data[ver_end] != '\0') {
            free(data);
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        const char *ver = (const char *)&data[ver_off];
        size_t sha_off = ver_end + 1;
        if (sha_off + 32 + 2 > (size_t)len) {
            free(data);
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        const uint8_t *sha = &data[sha_off];
        uint16_t sig_len = (uint16_t)data[sha_off + 32]
                         | ((uint16_t)data[sha_off + 33] << 8);
        size_t sig_off = sha_off + 32 + 2;
        if (sig_off + sig_len > (size_t)len) {
            free(data);
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        const uint8_t *sig = &data[sig_off];

        esp_err_t err = nest_ota_begin(total, ver, sha, sig, sig_len);
        if (err == ESP_OK) {
            ret = 0;
        } else {
            ESP_LOGW(TAG, "ota START rejected: %s", esp_err_to_name(err));
            ret = BLE_ATT_ERR_INSUFFICIENT_AUTHOR;
        }
    } else if (data[0] == 0x02) { /* COMMIT */
        esp_err_t err = nest_ota_commit();
        if (err == ESP_OK) {
            /* Set now and not at the restart: for the 800 ms below the phone
             * still has a connection, and "the device is about to reboot on
             * purpose" is exactly the thing it must be able to tell apart from
             * "the device died". */
            nest_ota_set_phase(NEST_OTA_PHASE_REBOOT);
        }
        NEST_PROV_LOCK();
        s_ota_notify_dirty = true;
        if (err == ESP_OK) {
            /* The COMMITTED notify is pushed by the poll; defer the actual
             * restart to the app task so it can flush over BLE first. */
            s_ota_restart_pending = true;
            s_ota_restart_at = now_ms() + 800;
            ret = 0;
        } else {
            ESP_LOGW(TAG, "ota COMMIT failed: %s", esp_err_to_name(err));
            ret = BLE_ATT_ERR_UNLIKELY;
        }
        NEST_PROV_UNLOCK();
    } else if (data[0] == 0x03) { /* ABORT */
        nest_ota_abort();
        NEST_PROV_LOCK();
        s_ota_notify_dirty = true;
        NEST_PROV_UNLOCK();
        ret = 0;
    } else if (data[0] == 0x04) { /* START_WIFI_PULL */
        /* Product path (D1): control over BLE, image over HTTPS. The optional
         * trailing byte is reserved for a future mode selector; anything longer
         * is a malformed frame, not a payload - the image never travels here. */
        if (len > 2) {
            free(data);
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }

        if (!nest_ota_http_configured()) {
            /* Not configured is a build property, not a transient failure: say
             * so on the status channel (error byte 9) instead of letting the
             * phone wait for a download that was never going to start. */
            ESP_LOGW(TAG, "wifi OTA requested but no manifest URL is compiled in");
            nest_ota_set_errcode(NEST_OTA_ERRCODE_HTTP_DISABLED);
            NEST_PROV_LOCK();
            s_ota_notify_dirty = true;
            NEST_PROV_UNLOCK();
            ret = BLE_ATT_ERR_UNLIKELY;
        } else if (!nest_wifi_has_saved_credentials()) {
            /* 10, not 11: the phone needs an actionable remedy ("go provision"),
             * not the generic "fetch failed" it would get if the download task
             * were started and then hit a dead link. Same ordering as BENCH
             * AUTOSTART, which rejects on the same two facts before triggering.
             *
             * The fact tested here is "has credentials", NOT "is associated
             * right now". Measured on-device (2026-10-25, INFO log): the STA
             * associates on boot, takes an IP at ~6.6 s and is torn down again
             * at ~7.2 s when nest_radio_coex returns to IDLE - this product is
             * ON-DEMAND networked, not always-on. Gating on nest_wifi_is_connected()
             * therefore refuses every trigger that arrives outside that ~2 s
             * window, which is most of them. A unit with saved credentials can
             * always rejoin, so refuse only when it never provisioned; if the
             * join later fails the download reports it as an HTTP errcode,
             * which is the honest answer for that case. */
            ESP_LOGW(TAG, "wifi OTA requested but no credentials in NVS");
            nest_ota_set_errcode(NEST_OTA_ERRCODE_HTTP_UNAVAILABLE);
            NEST_PROV_LOCK();
            s_ota_notify_dirty = true;
            NEST_PROV_UNLOCK();
            ret = BLE_ATT_ERR_INSUFFICIENT_AUTHOR;
        } else {
            /* On-demand networking: the radio is usually asleep at trigger
             * time, so ask for the join here. nest_wifi_connect_saved() is
             * asynchronous - this only starts it; the download task that the
             * tick spawns runs later and may still catch the STA mid-join.
             * Inside a provisioning window the coex layer already holds the
             * radio up, so this is a no-op there. */
                if (!nest_wifi_is_connected()) {
                    ESP_LOGI(TAG, "wifi OTA: STA asleep, requesting rejoin to saved AP");
                    const esp_err_t join_err = nest_wifi_connect_saved();
                    if (join_err != ESP_OK) {
                        /* Not fatal on its own - the deadline below still
                         * bounds the wait and the poll reports code 10 when it
                         * expires - but without the reason in the log a
                         * suspended driver that refuses to resume looks
                         * exactly like an AP that will not answer. */
                        ESP_LOGW(TAG, "wifi OTA: rejoin request failed: %s",
                                 esp_err_to_name(join_err));
                    }
                NEST_PROV_LOCK();
                s_ota_http_join_deadline_ms = now_ms() + NEST_PROV_OTA_JOIN_TIMEOUT_MS;
                NEST_PROV_UNLOCK();
            }
            if (nest_wifi_prov_request_wifi_ota()) {
                ESP_LOGI(TAG, "wifi OTA requested; the app task starts the download");
            } else {
                ESP_LOGW(TAG, "wifi OTA already running - trigger ignored");
            }
            ret = 0;
        }
    } else {
        ret = BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }

    free(data);
    return ret;
}

/* FIRMWARE_CTRL status packet layout (byte index):
 *
 *   0      state       nest_ota_state_t
 *   1      progress    0..100, from the byte counters
 *   2..5   received    little-endian u32
 *   6..9   total       little-endian u32
 *   10     error       nest_ota_errcode_t
 *   11     phase       nest_ota_phase_t   <- added 2026-10-19
 *
 * Byte 11 is one byte APPENDED, which is why it is safe for a phone that was
 * built against the 11-byte layout: it reads the fields it knows and ignores the
 * trailing one. Inserting it anywhere else, or shrinking any field, would not
 * be.
 *
 * Why it exists: the byte counters stop at the end of the download, but the
 * device keeps working (digest, flash, reboot) for seconds afterwards. Without
 * a phase the phone can only watch a number that has stopped moving, which is
 * what the field reports as "stuck at 88%". */
#define NEST_PROV_OTA_STATUS_LEN 12u

/* What the packet says, before it is serialised. The notify path logs it, so it
 * has to be readable as fields rather than re-decoded out of the byte array. */
typedef struct {
    uint8_t state;
    uint8_t pct;
    uint8_t err;
    uint8_t phase;
    uint32_t received;
    uint32_t total;
} ota_snapshot_t;

/* One builder for BOTH the READ and the notify path. They used to carry two
 * copies of the same eleven bytes, which is exactly how a twelfth byte would
 * have ended up in one of them and not the other. `snap_out` may be NULL. */
static size_t build_ota_status(uint8_t *pkt, size_t cap, ota_snapshot_t *snap_out)
{
    if (cap < NEST_PROV_OTA_STATUS_LEN) {
        return 0;
    }

    ota_snapshot_t s;
    uint8_t state, pct;
    uint32_t received, total;
    nest_ota_get_progress(&state, &pct, &received, &total);
    s.state = state;
    s.pct = pct;
    s.received = received;
    s.total = total;
    s.err = nest_ota_last_errcode();
    s.phase = (uint8_t)nest_ota_phase();

    pkt[0] = s.state;
    pkt[1] = s.pct;
    pkt[2] = (uint8_t)(s.received & 0xFF);
    pkt[3] = (uint8_t)((s.received >> 8) & 0xFF);
    pkt[4] = (uint8_t)((s.received >> 16) & 0xFF);
    pkt[5] = (uint8_t)((s.received >> 24) & 0xFF);
    pkt[6] = (uint8_t)(s.total & 0xFF);
    pkt[7] = (uint8_t)((s.total >> 8) & 0xFF);
    pkt[8] = (uint8_t)((s.total >> 16) & 0xFF);
    pkt[9] = (uint8_t)((s.total >> 24) & 0xFF);
    pkt[10] = s.err;
    pkt[11] = s.phase;

    if (snap_out) {
        *snap_out = s;
    }
    return NEST_PROV_OTA_STATUS_LEN;
}

/* Build the FIRMWARE_CTRL status packet into `om` (READ path). */
static int append_ota_status(struct os_mbuf *om)
{
    uint8_t pkt[NEST_PROV_OTA_STATUS_LEN];
    size_t n = build_ota_status(pkt, sizeof(pkt), NULL);
    if (n == 0) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    int rc = os_mbuf_append(om, pkt, (uint16_t)n);
    return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

/* Push the OTA status packet as a notify on s_ctrl_handle (mirrors push_status).
 * Snapshots the link under the lock, then drops it before calling
 * ble_gatts_notify_custom() (same deadlock-avoidance reasoning as push_status). */
static void push_ota_status(void)
{
    uint16_t conn;
    bool enabled;
    NEST_PROV_LOCK();
    conn = s_conn_handle;
    enabled = s_client_connected && s_ctrl_notify_enabled;
    NEST_PROV_UNLOCK();
    if (!enabled) {
        return;
    }

    uint8_t pkt[NEST_PROV_OTA_STATUS_LEN];
    ota_snapshot_t snap;
    size_t n = build_ota_status(pkt, sizeof(pkt), &snap);
    if (n == 0) {
        return;
    }

    struct os_mbuf *om = ble_hs_mbuf_from_flat(pkt, (uint16_t)n);
    if (!om) {
        ESP_LOGW(TAG, "ota notify: out of mbufs");
        return;
    }
    int rc = ble_gatts_notify_custom(conn, s_ctrl_handle, om);
    if (rc != 0) {
        ESP_LOGW(TAG, "ota status notify failed: rc=%d", rc);
        return;
    }
    ESP_LOGI(TAG, "ota status -> state=%u pct=%u recv=%u total=%u err=%u phase=%u", snap.state,
             snap.pct, (unsigned)snap.received, (unsigned)snap.total, snap.err, snap.phase);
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
        if (attr_handle == s_info_handle) {
            return append_info(ctxt->om);
        }
        if (attr_handle == s_ctrl_handle) {
            return append_ota_status(ctxt->om);
        }
        return BLE_ATT_ERR_UNLIKELY;

    case BLE_GATT_ACCESS_OP_WRITE_CHR:
        if (attr_handle == s_cred_handle) {
            return handle_cred_write(ctxt->om);
        }
        if (attr_handle == s_data_handle) {
            return handle_ota_data(ctxt->om);
        }
        if (attr_handle == s_ctrl_handle) {
            return handle_ota_ctrl(ctxt->om);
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
        } else if (event->subscribe.attr_handle == s_ctrl_handle) {
            NEST_PROV_LOCK();
            s_ctrl_notify_enabled = event->subscribe.cur_notify;
            s_ota_notify_dirty = true; /* send the current OTA state immediately */
            NEST_PROV_UNLOCK();
            ESP_LOGI(TAG, "ota ctrl notify %s", event->subscribe.cur_notify ? "enabled" : "disabled");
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

    /* M2: bring up the OTA L0 module (owns its own lock + NVS session). */
    ESP_ERROR_CHECK(nest_ota_init());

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

/* ---- OTA advertising session (see the s_ota_window block above) ----
 *
 * Three calls, and none of them touches the Wi-Fi driver or asks coex for
 * anything. That absence is the point: a firmware upgrade has to be reachable
 * without first destroying the association it will download through. */

void nest_wifi_prov_ble_start_ota_window(void)
{
    if (!s_registered) {
        /* Nothing to advertise. The panel only offers this while the service
         * exists, so this is the "BLE was never registered" boot, not a user
         * error - and it is why the entry is not rendered then. */
        ESP_LOGW(TAG, "OTA window not opened: provisioning service unavailable");
        return;
    }
    /* A re-opened window is a fresh gesture: clear any error code / progress the
     * last attempt left behind, or the panel would open straight onto "升级失败"
     * before the phone has even connected. nest_ota's own mutex makes this safe
     * outside the module lock. */
    nest_ota_set_errcode(NEST_OTA_ERRCODE_NONE);
    nest_ota_set_progress(0, 0);
    NEST_PROV_LOCK();
    s_ota_window = true;
    /* Re-arming is intentional, same as set_mode(true): a closed OTA window
     * that could not be reopened without a reboot would make a second attempt
     * at an upgrade impossible after a timeout. */
    s_ota_window_closes_at = now_ms() + NEST_PROV_OTA_WINDOW_MS;
    NEST_PROV_UNLOCK();
    ESP_LOGI(TAG, "OTA advertising window opened (%lu s, association left alone)",
             (unsigned long)(NEST_PROV_OTA_WINDOW_MS / 1000U));
}

void nest_wifi_prov_ble_stop_ota_window(void)
{
    NEST_PROV_LOCK();
    s_ota_window = false;
    s_ota_window_closes_at = 0;
    NEST_PROV_UNLOCK();
    ESP_LOGI(TAG, "OTA advertising window closed");
}

bool nest_wifi_prov_ota_window_open(void)
{
    NEST_PROV_LOCK();
    bool open = s_ota_window;
    NEST_PROV_UNLOCK();
    return open;
}

bool nest_wifi_prov_ota_client_connected(void)
{
    NEST_PROV_LOCK();
    bool connected = s_client_connected;
    NEST_PROV_UNLOCK();
    return connected;
}

const char *nest_wifi_prov_device_name(void)
{
    return s_ble_name;
}

/* --------------------------------------------- Wi-Fi-URL OTA (M3) worker */

/* The blocking HTTPS download runs here, on its own task: nest_ota_http_start()
 * holds the CPU across a TLS handshake plus 2.84 MB of flash writes, which on
 * the NimBLE host task would stall the link the phone is waiting on. It returns
 * only on failure - a verified image ends in esp_restart().
 *
 * The association check lives here rather than in the GATT callback because
 * this is the moment that matters: 0x04 can arrive while the join is still in
 * flight, and fetching the manifest on a down link would report a TLS error for
 * what is really "not associated yet". */
static void ota_http_task(void *arg)
{
    (void)arg;

    if (nest_wifi_get_state() != NEST_WIFI_STATE_CONNECTED) {
        ESP_LOGE(TAG, "wifi OTA: not associated, refusing to start");
        nest_ota_set_errcode(NEST_OTA_ERRCODE_HTTP_UNAVAILABLE);
    } else {
        esp_err_t err = nest_ota_http_start();
        ESP_LOGE(TAG, "wifi OTA failed: %s (0x%x)", esp_err_to_name(err), err);
        /* Out of memory is the one failure the next attempt could survive
         * (nothing was written) - but it needs different advice from a missing
         * association, hence a separate code: "reboot and retry" vs "go
         * provision". Everything else - manifest, digest, signature, flash -
         * means the image never became trustworthy. */
        nest_ota_set_errcode(err == ESP_ERR_NO_MEM ? NEST_OTA_ERRCODE_HTTP_NO_MEM
                                                   : NEST_OTA_ERRCODE_HTTP_FAILED);
    }

    /* Every path that reaches here failed - a verified image ends in
     * esp_restart() and never returns - so the phase has to go back to IDLE.
     *
     * nest_ota_http_start() publishes VERIFY before it checks the digest, and
     * its failure returns leave the phase standing at VERIFY. The upgrade panel
     * stays up while the phase is anything but IDLE, so one failed download
     * pinned an "updating / download failed" card over the clock face
     * permanently, and every status push to the phone kept reporting
     * "verifying" with no terminal state. Only a reboot cleared it, which is
     * not a recovery a user can be expected to find. */
    nest_ota_set_phase(NEST_OTA_PHASE_IDLE);

    NEST_PROV_LOCK();
    s_ota_http_running = false;
    s_ota_notify_dirty = true;
    NEST_PROV_UNLOCK();
    vTaskDelete(NULL);
}

/* Called from nest_wifi_prov_poll() only (app task). Priority 3 sits above the
 * LVGL task (2) so a redraw cannot starve the download, and below the butterfly
 * burst task (4).
 *
 * The memory pre-check runs HERE and not inside the worker: the worker's own
 * 8,192 B stack is carved out by xTaskCreate() from the very block the check
 * measures, so a check inside the task would be asking "is there room for the
 * stack after the stack was taken?". Failing here means no task is created and
 * the phone gets error code 12 (retryable, but the advice is "reboot", not
 * "go provision" - that is code 10). */
static void start_ota_http_task(void)
{
    /* Claim the slot before measuring anything, so a second trigger cannot
     * report a memory error on top of a download that is already running. */
    NEST_PROV_LOCK();
    if (s_ota_http_running) {
        NEST_PROV_UNLOCK();
        return;
    }
    s_ota_http_running = true;
    NEST_PROV_UNLOCK();

    size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    size_t free_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const size_t need_largest = NEST_PROV_OTA_HTTP_MIN_LARGEST_BLOCK;
    const size_t need_free = NEST_PROV_OTA_HTTP_MIN_FREE_INTERNAL;
    bool room = largest >= need_largest && free_internal >= need_free;
    BaseType_t rc = pdFALSE;

    /* Four lines, four numbers, printed whether or not the gate passes. These
     * are what validates the threshold formulas on the bench; a baseline that
     * only exists on failures cannot be used to check a formula. */
    ESP_LOGI(TAG, "ota preflight largest        = %u B", (unsigned)largest);
    ESP_LOGI(TAG, "ota preflight largest_need   = %u B", (unsigned)need_largest);
    ESP_LOGI(TAG, "ota preflight free_internal  = %u B", (unsigned)free_internal);
    ESP_LOGI(TAG, "ota preflight free_need      = %u B", (unsigned)need_free);
    ESP_LOGI(TAG, "ota preflight verdict        = %s", room ? "ok" : "insufficient");

    if (room) {
        rc = xTaskCreate(ota_http_task, "ota_http", NEST_PROV_OTA_HTTP_STACK, NULL, 3, NULL);
    }

    if (rc != pdTRUE) {
        if (room) {
            ESP_LOGE(TAG, "failed to spawn the OTA task");
        } else {
            ESP_LOGE(TAG, "wifi OTA not started: not enough contiguous internal RAM (code 12)");
        }
        NEST_PROV_LOCK();
        s_ota_http_running = false;
        s_ota_notify_dirty = true;
        NEST_PROV_UNLOCK();
        /* Retryable, and distinct from "not associated": the remedy is a reboot
         * (code 12), not a provisioning round (code 10). */
        nest_ota_set_errcode(NEST_OTA_ERRCODE_HTTP_NO_MEM);
    }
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

    /* OTA status notify (M2). The poll is the single place hardware side-effects
     * and cross-task notifies happen, so the OTA progress packet is pushed here
     * too (throttled by s_ota_notify_dirty, set on every chunk / command). */
    NEST_PROV_LOCK();
    bool ota_dirty = s_ota_notify_dirty;
    s_ota_notify_dirty = false;
    NEST_PROV_UNLOCK();
    if (ota_dirty) {
        push_ota_status();
    }

    /* Wi-Fi OTA progress (M3, 0x04 path). nest_ota bumps a sequence number for
     * every sample it accepts; the poll turns that into at most one notify per
     * sample. Keeping the edge there - instead of a flag here - is what lets the
     * transport module publish progress without including this one and reaching
     * into the BLE layer. Samples are already throttled upstream (256 KB / 2%),
     * so this is not a per-chunk push. */
    NEST_PROV_LOCK();
    bool http_running = s_ota_http_running;
    NEST_PROV_UNLOCK();
    if (http_running) {
        uint32_t seq = nest_ota_progress_seq();
        if (seq != s_last_published_seq) {
            s_last_published_seq = seq;
            push_ota_status();
        }
    }

    /* Deferred restart after a successful COMMIT: let the COMMITTED notify flush
     * over BLE before rebooting. esp_restart() does not return. */
    NEST_PROV_LOCK();
    bool restart = s_ota_restart_pending && now_ms() >= s_ota_restart_at;
    NEST_PROV_UNLOCK();
    if (restart) {
        ESP_LOGI(TAG, "OTA committed, restarting to boot new firmware");
        esp_restart();
    }

    /* Wi-Fi-URL OTA (M3): the CTRL handler only raised a flag. The download is
     * spawned from here so it never runs on the NimBLE host task. */
    NEST_PROV_LOCK();
    bool start_http = s_ota_http_pending;
    s_ota_http_pending = false;
    NEST_PROV_UNLOCK();
    if (start_http) {
        /* Hold the download back until the STA is actually up.
         *
         * The trigger may have had to wake the radio (see s_ota_http_join_deadline_ms),
         * and nest_wifi_connect_saved() returns before the join completes. Spawning
         * the worker now would open a socket on an interface that is still
         * associating - it fails, and it fails with a transport error that points
         * at the manifest URL rather than at the real cause.
         *
         * Re-arming s_ota_http_pending is the same deferred-effect shape the rest
         * of this poll uses; the deadline is what stops it from spinning forever. */
        NEST_PROV_LOCK();
        int64_t join_deadline = s_ota_http_join_deadline_ms;
        NEST_PROV_UNLOCK();

        if (nest_wifi_is_connected()) {
            NEST_PROV_LOCK();
            s_ota_http_join_deadline_ms = 0;
            NEST_PROV_UNLOCK();
            start_ota_http_task();
        } else if (join_deadline != 0 && now_ms() < join_deadline) {
            NEST_PROV_LOCK();
            s_ota_http_pending = true;
            NEST_PROV_UNLOCK();
        } else {
            NEST_PROV_LOCK();
            s_ota_http_join_deadline_ms = 0;
            NEST_PROV_UNLOCK();
            ESP_LOGW(TAG, "wifi OTA: STA did not associate in time - aborting");
            nest_ota_set_errcode(NEST_OTA_ERRCODE_HTTP_UNAVAILABLE);
            NEST_PROV_LOCK();
            s_ota_notify_dirty = true;
            NEST_PROV_UNLOCK();
        }
    }

    /* OTA advertising window: the deadline is pushed out on every tick that
     * sees a client, which is what makes the 180 s mean "180 s of being
     * discoverable" rather than 180 s of wall clock.
     *
     * It matters because the download is minutes of work during which the
     * beacon is off anyway (reconcile_advertising() stops it while a client is
     * held). Without this the window would expire underneath a live upgrade,
     * and the user would come back from a disconnect - or from the terminal
     * rebooting - to a device that is no longer there to be found. That is the
     * exact shape of the "stuck at 88%" failure this session was opened for,
     * except self-inflicted. */
    NEST_PROV_LOCK();
    const bool ota_open = s_ota_window;
    const bool ota_client = s_client_connected;
    NEST_PROV_UNLOCK();
    if (ota_open) {
        if (ota_client) {
            NEST_PROV_LOCK();
            s_ota_window_closes_at = now_ms() + NEST_PROV_OTA_WINDOW_MS;
            NEST_PROV_UNLOCK();
        } else {
            NEST_PROV_LOCK();
            const int64_t closes_at = s_ota_window_closes_at;
            NEST_PROV_UNLOCK();
            if (now_ms() >= closes_at) {
                NEST_PROV_LOCK();
                s_ota_window = false;
                s_ota_window_closes_at = 0;
                NEST_PROV_UNLOCK();
                ESP_LOGI(TAG, "OTA advertising window expired after %lu s",
                         (unsigned long)(NEST_PROV_OTA_WINDOW_MS / 1000U));
            }
        }
    }

    reconcile_advertising();
}

/* ---- the "a join just started" edge: one owner, one consumer ----
 *
 * Same contract as nest_radio_coex_take_provision_timeout(): this module must
 * not know that a screen exists, so it announces the fact and leaves the acting
 * to the layer that owns the panel. Take-once, so a poll that runs late cannot
 * replay a stale network name into the panel. */
bool nest_wifi_prov_take_pending_connect(char *ssid_out, size_t out_size)
{
    if (ssid_out == NULL || out_size == 0U) {
        return false;
    }
    NEST_PROV_LOCK();
    if (!s_pending_connect) {
        NEST_PROV_UNLOCK();
        return false;
    }
    s_pending_connect = false;
    strlcpy(ssid_out, s_pending_connect_ssid, out_size);
    NEST_PROV_UNLOCK();
    return true;
}
