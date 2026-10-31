#include "nest_ble_central.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_hs_mbuf.h"
#include "host/ble_uuid.h"
#include "host/util/util.h"
#include "nest_device_store.h"
#include "nest_papillon_protocol.h"
#include "nest_wifi_prov.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs_flash.h"
#include "os/os_mbuf.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#ifndef CONFIG_PAPILLON_NEST_DEVICE_PREFIX
#define CONFIG_PAPILLON_NEST_DEVICE_PREFIX "PAPILLON-"
#endif

static const char *TAG = "nest_ble";

static const ble_uuid128_t s_service_uuid =
    BLE_UUID128_INIT(0x01, 0x00, 0x2c, 0x3a, 0x6f, 0x8b, 0x8d, 0x9f, 0x6b, 0x4f, 0x5a, 0x3d, 0x01, 0x00, 0x7d,
                     0x9f);
static const ble_uuid128_t s_status_uuid =
    BLE_UUID128_INIT(0x01, 0x00, 0x2c, 0x3a, 0x6f, 0x8b, 0x8d, 0x9f, 0x6b, 0x4f, 0x5a, 0x3d, 0x02, 0x00, 0x7d,
                     0x9f);
static const ble_uuid128_t s_command_uuid =
    BLE_UUID128_INIT(0x01, 0x00, 0x2c, 0x3a, 0x6f, 0x8b, 0x8d, 0x9f, 0x6b, 0x4f, 0x5a, 0x3d, 0x03, 0x00, 0x7d,
                     0x9f);

static uint8_t s_own_addr_type;
static bool s_scanning;
static bool s_connecting;

/* Serializes the tiny {scanning, connecting} handshake between the NimBLE host
 * task (GAP event callbacks) and the app_main task (5s scan poll). The flags
 * are only ever flipped a couple of instructions at a time, so a short
 * critical section (no blocking lock) is enough and keeps the NimBLE host task
 * from stalling — a mutex wait here would let protocol-stack timeouts pile up. */
static portMUX_TYPE s_flags_lock = portMUX_INITIALIZER_UNLOCKED;

static int nest_ble_gap_event(struct ble_gap_event *event, void *arg);

static esp_err_t init_nvs_once(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    return ret;
}

static bool adv_name_matches(const struct ble_hs_adv_fields *fields, char *name, size_t name_len)
{
    const uint8_t *raw_name = fields->name;
    uint8_t raw_name_len = fields->name_len;

    if (!raw_name || raw_name_len == 0 || raw_name_len >= name_len) {
        return false;
    }

    memcpy(name, raw_name, raw_name_len);
    name[raw_name_len] = '\0';
    return strncmp(name, CONFIG_PAPILLON_NEST_DEVICE_PREFIX, strlen(CONFIG_PAPILLON_NEST_DEVICE_PREFIX)) == 0;
}

static bool adv_has_papillon_service(const struct ble_hs_adv_fields *fields)
{
    for (uint8_t i = 0; i < fields->num_uuids128; ++i) {
        if (ble_uuid_cmp(&fields->uuids128[i].u, &s_service_uuid.u) == 0) {
            return true;
        }
    }

    return false;
}

static int request_status(uint16_t conn_handle)
{
    nest_device_t *device = nest_device_store_find_by_conn(conn_handle);
    if (!device || device->command_val_handle == 0) {
        return BLE_HS_ENOTCONN;
    }

    uint8_t command[1] = { 0 };
    size_t command_len = nest_papillon_encode_simple_command(NEST_PAPILLON_CMD_REQUEST_STATUS, command, sizeof(command));
    if (command_len == 0) {
        return BLE_HS_EINVAL;
    }

    return ble_gattc_write_no_rsp_flat(conn_handle, device->command_val_handle, command, command_len);
}

esp_err_t nest_ble_central_send_current_command(const uint8_t *command, size_t command_len)
{
    nest_device_t *device = nest_device_store_current();
    if (!device || device->state != NEST_DEVICE_STATE_READY || device->command_val_handle == 0) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!command || command_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    int rc = ble_gattc_write_no_rsp_flat(device->conn_handle, device->command_val_handle, command, command_len);
    return rc == 0 ? ESP_OK : ESP_FAIL;
}

static int subscribe_complete_cb(uint16_t conn_handle, const struct ble_gatt_error *error, struct ble_gatt_attr *attr,
                                 void *arg)
{
    (void)attr;
    (void)arg;

    if (error->status != 0) {
        ESP_LOGW(TAG, "subscribe status failed: conn=%u status=%d", conn_handle, error->status);
        return 0;
    }

    ESP_LOGI(TAG, "status subscribed: conn=%u", conn_handle);
    nest_device_t *device = nest_device_store_find_by_conn(conn_handle);
    if (device && device->status_val_handle && device->command_val_handle && device->status_ccc_handle) {
        nest_device_store_mark_ready(conn_handle, device->status_val_handle, device->command_val_handle,
                                    device->status_ccc_handle);
    }

    int rc = request_status(conn_handle);
    if (rc != 0) {
        ESP_LOGW(TAG, "request status failed: rc=%d", rc);
    }
    return 0;
}

static int descriptor_disc_cb(uint16_t conn_handle, const struct ble_gatt_error *error, uint16_t chr_val_handle,
                              const struct ble_gatt_dsc *dsc, void *arg)
{
    (void)chr_val_handle;
    (void)arg;

    if (error->status == BLE_HS_EDONE) {
        return 0;
    }

    if (error->status != 0) {
        ESP_LOGW(TAG, "descriptor discovery failed: status=%d", error->status);
        return 0;
    }

    if (ble_uuid_cmp(&dsc->uuid.u, BLE_UUID16_DECLARE(BLE_GATT_DSC_CLT_CFG_UUID16)) != 0) {
        return 0;
    }

    nest_device_t *device = nest_device_store_find_by_conn(conn_handle);
    if (!device) {
        return BLE_HS_ENOTCONN;
    }

    device->status_ccc_handle = dsc->handle;
    uint8_t value[2] = { 0x01, 0x00 };
    int rc = ble_gattc_write_flat(conn_handle, device->status_ccc_handle, value, sizeof(value), subscribe_complete_cb,
                                  NULL);
    if (rc != 0) {
        ESP_LOGW(TAG, "start subscribe write failed: rc=%d", rc);
    }

    return 0;
}

static void discover_status_descriptor(uint16_t conn_handle)
{
    nest_device_t *device = nest_device_store_find_by_conn(conn_handle);
    if (!device || device->status_val_handle == 0 || device->service_end_handle == 0) {
        ESP_LOGW(TAG, "cannot discover status descriptor, missing handles");
        return;
    }

    uint16_t end_handle = device->service_end_handle;
    if (device->command_def_handle > device->status_val_handle) {
        end_handle = device->command_def_handle - 1;
    }

    int rc = ble_gattc_disc_all_dscs(conn_handle, device->status_val_handle, end_handle, descriptor_disc_cb, NULL);
    if (rc != 0) {
        ESP_LOGW(TAG, "start descriptor discovery failed: rc=%d", rc);
    }
}

static int characteristic_disc_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                                  const struct ble_gatt_chr *chr, void *arg)
{
    (void)arg;
    nest_device_t *device = nest_device_store_find_by_conn(conn_handle);
    if (!device) {
        return BLE_HS_ENOTCONN;
    }

    if (error->status == BLE_HS_EDONE) {
        if (device->status_val_handle && device->command_val_handle) {
            ESP_LOGI(TAG, "characteristics ready: %s", device->name);
            discover_status_descriptor(conn_handle);
        } else {
            ESP_LOGW(TAG, "missing characteristic handles for %s", device->name);
        }
        return 0;
    }

    if (error->status != 0) {
        ESP_LOGW(TAG, "characteristic discovery failed: status=%d", error->status);
        return 0;
    }

    if (ble_uuid_cmp(&chr->uuid.u, &s_status_uuid.u) == 0) {
        device->status_def_handle = chr->def_handle;
        device->status_val_handle = chr->val_handle;
        ESP_LOGI(TAG, "status char handle=%u", device->status_val_handle);
    } else if (ble_uuid_cmp(&chr->uuid.u, &s_command_uuid.u) == 0) {
        device->command_def_handle = chr->def_handle;
        device->command_val_handle = chr->val_handle;
        ESP_LOGI(TAG, "command char handle=%u", device->command_val_handle);
    }

    return 0;
}

static int service_disc_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                           const struct ble_gatt_svc *service, void *arg)
{
    (void)arg;

    if (error->status == BLE_HS_EDONE) {
        return 0;
    }

    if (error->status != 0) {
        ESP_LOGW(TAG, "service discovery failed: status=%d", error->status);
        return 0;
    }

    ESP_LOGI(TAG, "found Papillon service start=%u end=%u", service->start_handle, service->end_handle);
    nest_device_t *device = nest_device_store_find_by_conn(conn_handle);
    if (device) {
        device->service_end_handle = service->end_handle;
    }
    int rc = ble_gattc_disc_all_chrs(conn_handle, service->start_handle, service->end_handle, characteristic_disc_cb,
                                     NULL);
    if (rc != 0) {
        ESP_LOGW(TAG, "start characteristic discovery failed: rc=%d", rc);
    }

    return 0;
}

/* ---- Address conversion boundary (G-B) -----------------------------------
 * nest_device_store.h is transport-agnostic and speaks nest_device_addr_t only.
 * This is the one module that talks to NimBLE, so the conversion lives here
 * instead of in the L1 header, and ble_addr_t appears nowhere else. */

/* The store's "no connection" sentinel must mean the same thing to NimBLE.
 * Assert it rather than trusting a copied literal: a drift fails the build
 * instead of silently making the store treat a real handle as none. */
_Static_assert(NEST_DEVICE_CONN_HANDLE_NONE == BLE_HS_CONN_HANDLE_NONE,
               "NEST_DEVICE_CONN_HANDLE_NONE does not match BLE_HS_CONN_HANDLE_NONE");

static nest_device_addr_t from_ble_addr(const ble_addr_t *addr)
{
    nest_device_addr_t out;

    out.type = addr->type;
    memcpy(out.bytes, addr->val, sizeof(out.bytes));
    return out;
}

/* ble_gap_connect() is asynchronous, so it gets storage that outlives this call
 * rather than a stack temporary. Only one connect can be in flight at a time
 * (guarded by s_connecting), so a single slot is enough. */
static ble_addr_t s_connect_peer;

static void connect_device(const nest_device_addr_t *addr)
{
    if (!addr) {
        return;
    }

    /* Atomic test-and-set: claim the connect slot under the lock so a
     * concurrent start_scan (running on the other core) cannot slip in
     * between the check and the assignment and end up with both flags set.
     * The actual ble_gap_connect() stays outside the critical section. */
    bool claimed = false;
    portENTER_CRITICAL(&s_flags_lock);
    if (!s_connecting) {
        s_connecting = true;
        claimed = true;
    }
    portEXIT_CRITICAL(&s_flags_lock);
    if (!claimed) {
        return;
    }

    /* Cancel any in-flight scan now that we own the connect slot. The cancel
     * is a long host call, so it stays outside the critical section; only the
     * flag snapshot/reset are under the lock. */
    bool was_scanning = false;
    portENTER_CRITICAL(&s_flags_lock);
    was_scanning = s_scanning;
    portEXIT_CRITICAL(&s_flags_lock);
    if (was_scanning) {
        ble_gap_disc_cancel();
        portENTER_CRITICAL(&s_flags_lock);
        s_scanning = false;
        portEXIT_CRITICAL(&s_flags_lock);
    }

    struct ble_gap_conn_params conn_params = {
        .scan_itvl = 0x0010,
        .scan_window = 0x0010,
        .itvl_min = 24,
        .itvl_max = 40,
        .latency = 0,
        .supervision_timeout = 256,
        .min_ce_len = 0,
        .max_ce_len = 0,
    };

    nest_device_store_mark_connecting(addr);
    /* s_connecting is already true (claimed above). */

    s_connect_peer.type = addr->type;
    memcpy(s_connect_peer.val, addr->bytes, sizeof(s_connect_peer.val));
    int rc = ble_gap_connect(s_own_addr_type, &s_connect_peer, 30000, &conn_params, nest_ble_gap_event, NULL);
    if (rc != 0) {
        portENTER_CRITICAL(&s_flags_lock);
        s_connecting = false;
        portEXIT_CRITICAL(&s_flags_lock);
        ESP_LOGW(TAG, "connect failed to start: rc=%d", rc);
    }
}

static void maybe_connect_first(nest_device_t *device)
{
#if CONFIG_PAPILLON_NEST_AUTO_CONNECT_FIRST
    bool connecting = false;
    portENTER_CRITICAL(&s_flags_lock);
    connecting = s_connecting;
    portEXIT_CRITICAL(&s_flags_lock);
    if (device && !connecting && device->state == NEST_DEVICE_STATE_DISCOVERED &&
        nest_device_store_connection_count() < CONFIG_PAPILLON_NEST_MAX_DEVICES) {
        ESP_LOGI(TAG, "auto-connect %s", device->name);
        connect_device(&device->addr);
    }
#else
    (void)device;
#endif
}

/*
 * A notification this build cannot decode.
 *
 * This is not a transport error and it is not actionable here: the peer is
 * simply speaking a revision of the protocol this firmware does not read. The
 * v7 butterflies notify such a packet every 100 ms, so logging each one buried
 * every other line on the console - the peer effectively owned the UART. The
 * fact is still worth knowing, so it is counted and reported once per window
 * instead of once per packet.
 *
 * NimBLE host task only, so the statics need no lock.
 */
#define NEST_BLE_NOTIFY_NOISE_WINDOW_MS 30000u

/* `data` may be NULL when the mbuf could not be flattened at all; `len` is then
 * 0. The version byte and the first few bytes are logged because they are what
 * identifies the revision the peer is actually speaking - "len=20" alone cost a
 * full debugging round to map back to v4, and the next revision will be just as
 * opaque without them. */
static void note_unparsable_notify(int rc, const uint8_t *data, uint16_t len)
{
    static uint32_t s_dropped = 0;
    static uint32_t s_window_start_ms = 0;
    static uint16_t s_last_len = 0;
    static uint8_t s_last_head[16] = { 0 };
    static size_t s_last_head_len = 0;

    s_dropped++;
    s_last_len = len;
    s_last_head_len = 0;
    if (data) {
        s_last_head_len = (len < sizeof(s_last_head)) ? len : sizeof(s_last_head);
        memcpy(s_last_head, data, s_last_head_len);
    }

    const uint32_t now_ms = esp_log_timestamp();
    if (s_window_start_ms != 0 && (now_ms - s_window_start_ms) < NEST_BLE_NOTIFY_NOISE_WINDOW_MS) {
        return;
    }

    if (s_window_start_ms != 0) {
        ESP_LOGW(TAG, "unparsable notify x%u in %us (len=%u rc=%d) - peer protocol mismatch; "
                      "last packet:",
                 (unsigned)s_dropped, (unsigned)((now_ms - s_window_start_ms) / 1000u),
                 (unsigned)s_last_len, rc);
    } else {
        ESP_LOGW(TAG, "unparsable notify (len=%u rc=%d) - peer protocol mismatch; packet:",
                 (unsigned)s_last_len, rc);
    }
    if (s_last_head_len > 0) {
        ESP_LOG_BUFFER_HEX(TAG, s_last_head, s_last_head_len);
    }
    s_dropped = 0;
    s_window_start_ms = now_ms;
}

static int nest_ble_gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;

    switch (event->type) {
    case BLE_GAP_EVENT_DISC: {
        struct ble_hs_adv_fields fields;
        char name[NEST_DEVICE_NAME_LEN] = { 0 };
        int rc = ble_hs_adv_parse_fields(&fields, event->disc.data, event->disc.length_data);
        if (rc != 0) {
            return 0;
        }

        bool name_match = adv_name_matches(&fields, name, sizeof(name));
        bool service_match = adv_has_papillon_service(&fields);
        if (!name_match && !service_match) {
            return 0;
        }

        const nest_device_addr_t disc_addr = from_ble_addr(&event->disc.addr);
        nest_device_t *device = nest_device_store_upsert(&disc_addr, name_match ? name : NULL, event->disc.rssi);
        if (device) {
            ESP_LOGI(TAG, "found %s rssi=%d", device->name, device->rssi);
            maybe_connect_first(device);
        }
        return 0;
    }

    case BLE_GAP_EVENT_DISC_COMPLETE:
        portENTER_CRITICAL(&s_flags_lock);
        s_scanning = false;
        portEXIT_CRITICAL(&s_flags_lock);
        ESP_LOGI(TAG, "scan complete, reason=%d", event->disc_complete.reason);
        nest_ble_central_start_scan();
        return 0;

    case BLE_GAP_EVENT_CONNECT:
        portENTER_CRITICAL(&s_flags_lock);
        s_connecting = false;
        portEXIT_CRITICAL(&s_flags_lock);
        if (event->connect.status != 0) {
            ESP_LOGW(TAG, "connection failed: status=%d", event->connect.status);
            nest_ble_central_start_scan();
            return 0;
        }

        struct ble_gap_conn_desc desc;
        int rc = ble_gap_conn_find(event->connect.conn_handle, &desc);
        if (rc != 0) {
            ESP_LOGW(TAG, "connection descriptor lookup failed: rc=%d", rc);
            ble_gap_terminate(event->connect.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
            nest_ble_central_start_scan();
            return 0;
        }

        ESP_LOGI(TAG, "connected, handle=%u", event->connect.conn_handle);
        const nest_device_addr_t peer_addr = from_ble_addr(&desc.peer_ota_addr);
        nest_device_store_mark_connected(event->connect.conn_handle, &peer_addr);
        rc = ble_gattc_disc_svc_by_uuid(event->connect.conn_handle, &s_service_uuid.u, service_disc_cb, NULL);
        if (rc != 0) {
            ESP_LOGW(TAG, "start service discovery failed: rc=%d", rc);
        }
        nest_ble_central_start_scan();
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "disconnected, handle=%u reason=%d", event->disconnect.conn.conn_handle,
                 event->disconnect.reason);
        nest_device_store_mark_disconnected(event->disconnect.conn.conn_handle);
        nest_ble_central_start_scan();
        return 0;

    case BLE_GAP_EVENT_NOTIFY_RX: {
        /* Read into a buffer that is generously larger than any revision of
         * the status packet rather than one sized to this firmware's idea of
         * it: a peer running another protocol revision (the v7 butterflies
         * notify a 14-byte ACK where this build expects a 15-byte status)
         * used to fail the flatten outright, which reported the length as 0
         * and hid what the peer actually sent. */
        uint8_t data[64] = { 0 };
        uint16_t len = 0;
        int rc = ble_hs_mbuf_to_flat(event->notify_rx.om, data, sizeof(data), &len);
        if (rc != 0) {
            note_unparsable_notify(rc, NULL, 0);
            return 0;
        }

        nest_papillon_status_t status;
        if (!nest_papillon_decode_status(data, len, &status)) {
            note_unparsable_notify(0, data, len);
            return 0;
        }

        /* NimBLE host task: write the store only. The UI layer pulls this
         * snapshot on its own lv_timer, so the host task never blocks on the
         * LVGL lock. */
        nest_device_store_update_status(event->notify_rx.conn_handle, &status);
        return 0;
    }

    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "mtu updated handle=%u value=%u", event->mtu.conn_handle, event->mtu.value);
        return 0;

    default:
        return 0;
    }
}

static void nest_ble_on_reset(int reason)
{
    ESP_LOGE(TAG, "BLE reset, reason=%d", reason);
}

static void nest_ble_on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    assert(rc == 0);

    rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "infer own address type failed: rc=%d", rc);
        return;
    }

    uint8_t addr[6] = { 0 };
    rc = ble_hs_id_copy_addr(s_own_addr_type, addr, NULL);
    if (rc == 0) {
        ESP_LOGI(TAG, "nest address: %02x:%02x:%02x:%02x:%02x:%02x", addr[5], addr[4], addr[3], addr[2], addr[1],
                 addr[0]);
    }

    nest_ble_central_start_scan();
}

static void nest_ble_host_task(void *param)
{
    (void)param;
    ESP_LOGI(TAG, "NimBLE host task started");
    nimble_port_run();
    nimble_port_freertos_deinit();
}

esp_err_t nest_ble_central_init(void)
{
    ESP_RETURN_ON_ERROR(init_nvs_once(), TAG, "init NVS failed");
    ESP_RETURN_ON_ERROR(nimble_port_init(), TAG, "init NimBLE failed");

    ble_svc_gap_init();
    ble_svc_gatt_init();

    /* The terminal is a GATT *server* only for Wi-Fi provisioning, and that
     * table has to be registered right here - after ble_svc_gatt_init() but
     * before the host task runs. ble_gatts_add_svcs() returns BLE_HS_EBUSY as
     * soon as any GAP procedure is active, and the on-sync hook below starts
     * scanning immediately, so there is no later opportunity.
     *
     * Failure is not fatal: the butterfly control path (central role) is
     * independent of the provisioning service, so keep the stack up and only
     * lose the phone setup path. */
    esp_err_t prov_ret = nest_wifi_prov_ble_register();
    if (prov_ret != ESP_OK) {
        ESP_LOGE(TAG, "BLE provisioning unavailable: %s", esp_err_to_name(prov_ret));
    }

    ble_hs_cfg.reset_cb = nest_ble_on_reset;
    ble_hs_cfg.sync_cb = nest_ble_on_sync;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
    ble_hs_cfg.sm_sc = 0;

    nimble_port_freertos_init(nest_ble_host_task);
    return ESP_OK;
}

/* Scan duty (W2, 2026-10-31).
 *
 * The scan existed as itvl == window == 0x0010, i.e. the receiver is on 100 %
 * of the time, forever (ble_gap_disc is started with BLE_HS_FOREVER). That is
 * the most expensive legal setting: on ESP32-S3 the BLE RX is one of the
 * largest single current draws on the board, and it was being paid even with no
 * butterfly within range.
 *
 * With nothing connected the scan is only hunting for a butterfly that may not
 * exist, so full duty buys discovery latency nobody asked for. Drop to ~20 %
 * duty until something is actually online, then restore full duty so
 * re-discovery after a dropout stays fast.
 *
 * Units are 0.625 ms slots: itvl 0x0050 = 50 ms period, window 0x0010 = 10 ms
 * on-time -> 10/50 = 20 % duty (a 5x cut in receiver on-time). */
#define NEST_BLE_SCAN_ITVL_IDLE    0x0050
#define NEST_BLE_SCAN_WINDOW_IDLE  0x0010
#define NEST_BLE_SCAN_ITVL_ACTIVE  0x0010
#define NEST_BLE_SCAN_WINDOW_ACTIVE 0x0010

esp_err_t nest_ble_central_start_scan(void)
{
    /* Atomic test-and-set: claim the scanning slot under the lock so a
     * concurrent connect (other core) cannot pass its own !s_connecting check
     * and start a scan that the connect already cancelled, leaving both flags
     * stuck. The capacity check and ble_gap_disc() are long, so they stay
     * outside the critical section; if we bail after claiming, we release it. */
    bool claimed = false;
    portENTER_CRITICAL(&s_flags_lock);
    if (!s_scanning && !s_connecting) {
        s_scanning = true;
        claimed = true;
    }
    portEXIT_CRITICAL(&s_flags_lock);
    if (!claimed) {
        return ESP_OK;
    }

    if (nest_device_store_connection_count() >= CONFIG_PAPILLON_NEST_MAX_DEVICES) {
        portENTER_CRITICAL(&s_flags_lock);
        s_scanning = false;
        portEXIT_CRITICAL(&s_flags_lock);
        return ESP_OK;
    }

    /* W2: full duty only while a butterfly is actually online; idle duty
     * otherwise (see the NEST_BLE_SCAN_* macros above). Window must stay
     * <= itvl or the controller rejects the parameters. */
    const bool any_online = nest_device_store_connection_count() > 0;

    struct ble_gap_disc_params disc_params = {
        .filter_duplicates = 1,
        .passive = 0,
        .itvl = any_online ? NEST_BLE_SCAN_ITVL_ACTIVE : NEST_BLE_SCAN_ITVL_IDLE,
        .window = any_online ? NEST_BLE_SCAN_WINDOW_ACTIVE : NEST_BLE_SCAN_WINDOW_IDLE,
        .limited = 0,
        .filter_policy = 0,
    };

    int rc = ble_gap_disc(s_own_addr_type, BLE_HS_FOREVER, &disc_params, nest_ble_gap_event, NULL);
    if (rc != 0) {
        portENTER_CRITICAL(&s_flags_lock);
        s_scanning = false;
        portEXIT_CRITICAL(&s_flags_lock);
        ESP_LOGW(TAG, "start scan failed: rc=%d", rc);
        return ESP_FAIL;
    }

    /* W2 observable criterion: the duty actually requested is logged, so the
     * idle/active switch can be confirmed from the serial log without a
     * current probe (duty % = window / itvl). */
    ESP_LOGI(TAG, "scanning for %s (%s duty: itvl=0x%04x window=0x%04x, %u%%), %u online",
             CONFIG_PAPILLON_NEST_DEVICE_PREFIX,
             any_online ? "active" : "idle",
             (unsigned)disc_params.itvl, (unsigned)disc_params.window,
             (unsigned)((disc_params.window * 100u) / disc_params.itvl),
             (unsigned)nest_device_store_connection_count());
    return ESP_OK;
}

/* Own address type inferred on sync. Exposed for the provisioning advertiser:
 * it runs its own GAP callback (ble_gap_adv_start takes a per-instance cb, so
 * phone events never reach nest_ble_gap_event) but must advertise on the same
 * identity the central role uses. */
uint8_t nest_ble_central_own_addr_type(void)
{
    return s_own_addr_type;
}

esp_err_t nest_ble_central_request_current_status(void)
{
    nest_device_t *device = nest_device_store_current();
    if (!device || device->state != NEST_DEVICE_STATE_READY) {
        return ESP_ERR_INVALID_STATE;
    }

    int rc = request_status(device->conn_handle);
    return rc == 0 ? ESP_OK : ESP_FAIL;
}

/*
 * One command to every butterfly that is listening.
 *
 * send_current_command() addresses nest_device_store_current() - one slot -
 * which is correct for a setting the user aimed at one device and wrong for
 * RHYTHM, where the room's pulse is a fact about the room and every butterfly
 * in it has to hear the same thing at the same time.
 *
 * The butterflies are BLE-only: the wing firmware ships papillon_espnow.c but
 * never calls papillon_espnow_init(), so there is no ESP-NOW peer listening.
 * Until a wing build enables it, group traffic has to go out over BLE.
 *
 * Write-no-response per device rather than a broadcast: BLE has no group
 * address, so "all" is N unicast writes. A partial failure is not an error -
 * one butterfly out of range must not stop the other two.
 */
typedef struct {
    const uint8_t *command;
    size_t command_len;
    size_t sent;
    size_t failed;
} send_all_ctx_t;

static void send_all_visitor(const nest_device_t *device, void *ctx)
{
    send_all_ctx_t *c = (send_all_ctx_t *)ctx;
    if (device->state != NEST_DEVICE_STATE_READY || device->command_val_handle == 0) {
        return;
    }
    const int rc = ble_gattc_write_no_rsp_flat(device->conn_handle, device->command_val_handle,
                                               c->command, c->command_len);
    if (rc == 0) {
        c->sent++;
    } else {
        c->failed++;
    }
}

esp_err_t nest_ble_central_send_all_command(const uint8_t *command, size_t command_len)
{
    if (!command || command_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    send_all_ctx_t ctx = { .command = command, .command_len = command_len };
    nest_device_store_for_each(send_all_visitor, &ctx);

    if (ctx.sent == 0U) {
        return ctx.failed == 0U ? ESP_ERR_INVALID_STATE : ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t nest_ble_central_send_current_simple(nest_papillon_command_id_t id)
{
    uint8_t command[1] = { 0 };
    size_t command_len = nest_papillon_encode_simple_command(id, command, sizeof(command));
    return command_len > 0 ? nest_ble_central_send_current_command(command, command_len) : ESP_ERR_INVALID_ARG;
}

esp_err_t nest_ble_central_set_current_brightness(uint8_t brightness)
{
    uint8_t command[2] = { 0 };
    size_t command_len = nest_papillon_encode_brightness_command(brightness, command, sizeof(command));
    return command_len > 0 ? nest_ble_central_send_current_command(command, command_len) : ESP_ERR_INVALID_ARG;
}

esp_err_t nest_ble_central_set_current_color(uint8_t r, uint8_t g, uint8_t b)
{
    uint8_t command[4] = { 0 };
    size_t command_len = nest_papillon_encode_color_command(r, g, b, command, sizeof(command));
    return command_len > 0 ? nest_ble_central_send_current_command(command, command_len) : ESP_ERR_INVALID_ARG;
}
