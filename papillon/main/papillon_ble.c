#include "papillon_ble.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_hs_adv.h"
#include "host/ble_hs_mbuf.h"
#include "host/ble_store.h"
#include "host/ble_uuid.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs_flash.h"
#include "os/os_mbuf.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

// UUIDs as displayed by BLE tools:
// service       9f7d0001-3d5a-4f6b-9f8d-8b6f3a2c0001
// status notify 9f7d0002-3d5a-4f6b-9f8d-8b6f3a2c0001
// command write 9f7d0003-3d5a-4f6b-9f8d-8b6f3a2c0001
#define PAPILLON_BLE_UUID_TAIL 0x01, 0x00, 0x2c, 0x3a, 0x6f, 0x8b, 0x8d, 0x9f, 0x6b, 0x4f, 0x5a, 0x3d

static const char *TAG = "papillon_ble";

static ble_uuid128_t s_service_uuid =
    BLE_UUID128_INIT(PAPILLON_BLE_UUID_TAIL, 0x01, 0x00, 0x7d, 0x9f);
static ble_uuid128_t s_status_uuid =
    BLE_UUID128_INIT(PAPILLON_BLE_UUID_TAIL, 0x02, 0x00, 0x7d, 0x9f);
static ble_uuid128_t s_command_uuid =
    BLE_UUID128_INIT(PAPILLON_BLE_UUID_TAIL, 0x03, 0x00, 0x7d, 0x9f);

static uint8_t s_own_addr_type;
static uint16_t s_conn_handle;
static uint16_t s_status_handle;
static bool s_connected;
static bool s_notify_enabled;
static papillon_ble_command_cb_t s_command_cb;
static void *s_command_ctx;
static char s_device_name[sizeof(PAPILLON_BLE_DEVICE_NAME) + 7] = PAPILLON_BLE_DEVICE_NAME;
static uint8_t s_status_packet[PAPILLON_BLE_STATUS_PACKET_LEN] = {
    PAPILLON_BLE_STATUS_VERSION,
    PAPILLON_BLE_MODE_OFF,
    255,
    0xff,
    0xff,
};

void ble_store_config_init(void);

static int papillon_ble_access_cb(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt,
                                  void *arg);
static int papillon_ble_gap_event(struct ble_gap_event *event, void *arg);

static void build_device_name(void)
{
    uint8_t mac[6] = { 0 };
    esp_err_t ret = esp_read_mac(mac, ESP_MAC_BT);
    if (ret != ESP_OK) {
        ret = esp_read_mac(mac, ESP_MAC_WIFI_STA);
    }

    if (ret == ESP_OK) {
        snprintf(s_device_name, sizeof(s_device_name), "%s-%02X%02X%02X", PAPILLON_BLE_DEVICE_NAME, mac[3], mac[4],
                 mac[5]);
    } else {
        snprintf(s_device_name, sizeof(s_device_name), "%s", PAPILLON_BLE_DEVICE_NAME);
        ESP_LOGW(TAG, "read MAC failed, use default BLE name");
    }
}

static const struct ble_gatt_svc_def s_gatt_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &s_service_uuid.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = &s_status_uuid.u,
                .access_cb = papillon_ble_access_cb,
                .val_handle = &s_status_handle,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
            },
            {
                .uuid = &s_command_uuid.u,
                .access_cb = papillon_ble_access_cb,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
            { 0 },
        },
    },
    { 0 },
};

static esp_err_t init_nvs_once(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    return ret;
}

static void encode_status(const papillon_ble_status_t *status)
{
    s_status_packet[0] = PAPILLON_BLE_STATUS_VERSION;
    s_status_packet[1] = status->mode;
    s_status_packet[2] = status->brightness;
    s_status_packet[3] = status->current_led_a;
    s_status_packet[4] = status->current_led_b;
    s_status_packet[5] = (uint8_t)(status->temperature_c_x100 & 0xff);
    s_status_packet[6] = (uint8_t)((uint16_t)status->temperature_c_x100 >> 8);
    s_status_packet[7] = (uint8_t)(status->humidity_percent_x100 & 0xff);
    s_status_packet[8] = (uint8_t)(status->humidity_percent_x100 >> 8);
    s_status_packet[9] = status->flags;
    s_status_packet[10] = (uint8_t)(status->temperature_offset_x100 & 0xff);
    s_status_packet[11] = (uint8_t)((uint16_t)status->temperature_offset_x100 >> 8);
    s_status_packet[12] = (uint8_t)(status->humidity_offset_x100 & 0xff);
    s_status_packet[13] = (uint8_t)((uint16_t)status->humidity_offset_x100 >> 8);
    s_status_packet[14] = status->env_alert_flags;
}

static int append_status_packet(struct os_mbuf *om)
{
    int rc = os_mbuf_append(om, s_status_packet, sizeof(s_status_packet));
    return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int parse_command(struct os_mbuf *om, papillon_ble_command_t *command)
{
    uint8_t data[8] = { 0 };
    uint16_t len = 0;
    uint16_t om_len = OS_MBUF_PKTLEN(om);

    if (om_len < 1 || om_len > sizeof(data)) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }

    int rc = ble_hs_mbuf_to_flat(om, data, sizeof(data), &len);
    if (rc != 0 || len < 1) {
        return BLE_ATT_ERR_UNLIKELY;
    }

    memset(command, 0, sizeof(*command));
    command->id = data[0];

    switch (command->id) {
    case PAPILLON_BLE_CMD_OFF:
    case PAPILLON_BLE_CMD_FULL_WHITE:
    case PAPILLON_BLE_CMD_SCAN:
    case PAPILLON_BLE_CMD_RAINBOW:
    case PAPILLON_BLE_CMD_REQUEST_STATUS:
    case PAPILLON_BLE_CMD_DEMO:
    case PAPILLON_BLE_CMD_DEFAULT:
    case PAPILLON_BLE_CMD_PLANET_MERCURY:
    case PAPILLON_BLE_CMD_PLANET_VENUS:
    case PAPILLON_BLE_CMD_PLANET_EARTH:
    case PAPILLON_BLE_CMD_PLANET_MARS:
    case PAPILLON_BLE_CMD_PLANET_JUPITER:
    case PAPILLON_BLE_CMD_PLANET_SATURN:
    case PAPILLON_BLE_CMD_PLANET_URANUS:
    case PAPILLON_BLE_CMD_PLANET_NEPTUNE:
    case PAPILLON_BLE_CMD_PLANET_PLUTO:
        return len == 1 ? 0 : BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;

    case PAPILLON_BLE_CMD_SET_COLOR:
        if (len != 4) {
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        command->r = data[1];
        command->g = data[2];
        command->b = data[3];
        return 0;

    case PAPILLON_BLE_CMD_SET_BRIGHTNESS:
        if (len != 2) {
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        command->brightness = data[1];
        return 0;

    case PAPILLON_BLE_CMD_SET_TEMPERATURE_OFFSET:
    case PAPILLON_BLE_CMD_SET_HUMIDITY_OFFSET:
        if (len != 3) {
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        command->value_x100 = (int16_t)((uint16_t)data[1] | ((uint16_t)data[2] << 8));
        return 0;

    case PAPILLON_BLE_CMD_SET_TEMPERATURE_COLOR_STOP:
    case PAPILLON_BLE_CMD_SET_HUMIDITY_COLOR_STOP:
        if (len != 7) {
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        command->index = data[1];
        command->upper_bound_x100 = (int16_t)((uint16_t)data[2] | ((uint16_t)data[3] << 8));
        command->r = data[4];
        command->g = data[5];
        command->b = data[6];
        return 0;

    default:
        return BLE_ATT_ERR_UNLIKELY;
    }
}

static int papillon_ble_access_cb(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt,
                                  void *arg)
{
    (void)conn_handle;
    (void)arg;

    switch (ctxt->op) {
    case BLE_GATT_ACCESS_OP_READ_CHR:
        if (attr_handle == s_status_handle) {
            return append_status_packet(ctxt->om);
        }
        return BLE_ATT_ERR_UNLIKELY;

    case BLE_GATT_ACCESS_OP_WRITE_CHR: {
        papillon_ble_command_t command = { 0 };
        int rc = parse_command(ctxt->om, &command);
        if (rc != 0) {
            ESP_LOGW(TAG, "reject command write, att_err=%d", rc);
            return rc;
        }

        ESP_LOGI(TAG, "command received: 0x%02x", command.id);
        if (s_command_cb) {
            s_command_cb(&command, s_command_ctx);
        }
        return 0;
    }

    default:
        return BLE_ATT_ERR_UNLIKELY;
    }
}

static void papillon_ble_advertise(void)
{
    struct ble_hs_adv_fields fields;
    struct ble_hs_adv_fields rsp_fields;
    struct ble_gap_adv_params adv_params;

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
    rsp_fields.name = (uint8_t *)s_device_name;
    rsp_fields.name_len = strlen(s_device_name);
    rsp_fields.name_is_complete = 1;

    rc = ble_gap_adv_rsp_set_fields(&rsp_fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "set scan response data failed: rc=%d", rc);
        return;
    }

    memset(&adv_params, 0, sizeof(adv_params));
    adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;

    rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &adv_params, papillon_ble_gap_event, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "start advertising failed: rc=%d", rc);
        return;
    }

    ESP_LOGI(TAG, "advertising as %s", s_device_name);
}

static int papillon_ble_gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;

    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            s_connected = true;
            s_conn_handle = event->connect.conn_handle;
            ESP_LOGI(TAG, "phone connected, handle=%u", s_conn_handle);
        } else {
            ESP_LOGW(TAG, "connection failed, status=%d", event->connect.status);
            papillon_ble_advertise();
        }
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "phone disconnected, reason=%d", event->disconnect.reason);
        s_connected = false;
        s_notify_enabled = false;
        papillon_ble_advertise();
        return 0;

    case BLE_GAP_EVENT_SUBSCRIBE:
        s_notify_enabled = event->subscribe.cur_notify;
        ESP_LOGI(TAG, "status notify %s, attr_handle=%u", s_notify_enabled ? "enabled" : "disabled",
                 event->subscribe.attr_handle);
        return 0;

    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "mtu updated: %u", event->mtu.value);
        return 0;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        ESP_LOGI(TAG, "advertising completed, reason=%d", event->adv_complete.reason);
        papillon_ble_advertise();
        return 0;

    default:
        return 0;
    }
}

static void papillon_ble_on_reset(int reason)
{
    ESP_LOGE(TAG, "BLE host reset, reason=%d", reason);
}

static void papillon_ble_on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    assert(rc == 0);

    rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "infer address type failed: rc=%d", rc);
        return;
    }

    uint8_t addr[6] = { 0 };
    rc = ble_hs_id_copy_addr(s_own_addr_type, addr, NULL);
    if (rc == 0) {
        ESP_LOGI(TAG, "device address: %02x:%02x:%02x:%02x:%02x:%02x", addr[5], addr[4], addr[3], addr[2],
                 addr[1], addr[0]);
    }

    papillon_ble_advertise();
}

static void papillon_ble_host_task(void *param)
{
    (void)param;
    ESP_LOGI(TAG, "BLE host task started");
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static void papillon_ble_register_cb(struct ble_gatt_register_ctxt *ctxt, void *arg)
{
    (void)arg;
    char uuid_str[BLE_UUID_STR_LEN] = { 0 };

    switch (ctxt->op) {
    case BLE_GATT_REGISTER_OP_SVC:
        ESP_LOGI(TAG, "registered service %s handle=%u",
                 ble_uuid_to_str(ctxt->svc.svc_def->uuid, uuid_str), ctxt->svc.handle);
        break;

    case BLE_GATT_REGISTER_OP_CHR:
        ESP_LOGI(TAG, "registered characteristic %s value_handle=%u",
                 ble_uuid_to_str(ctxt->chr.chr_def->uuid, uuid_str), ctxt->chr.val_handle);
        break;

    default:
        break;
    }
}

esp_err_t papillon_ble_init(papillon_ble_command_cb_t command_cb, void *command_ctx)
{
    s_command_cb = command_cb;
    s_command_ctx = command_ctx;
    build_device_name();

    ESP_RETURN_ON_ERROR(init_nvs_once(), TAG, "init NVS failed");
    ESP_RETURN_ON_ERROR(nimble_port_init(), TAG, "init NimBLE failed");

    ble_svc_gap_init();
    ble_svc_gatt_init();

    ble_hs_cfg.reset_cb = papillon_ble_on_reset;
    ble_hs_cfg.sync_cb = papillon_ble_on_sync;
    ble_hs_cfg.gatts_register_cb = papillon_ble_register_cb;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
    ble_hs_cfg.sm_sc = 0;

    int rc = ble_gatts_count_cfg(s_gatt_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "count GATT services failed: rc=%d", rc);
        return ESP_FAIL;
    }

    rc = ble_gatts_add_svcs(s_gatt_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "add GATT services failed: rc=%d", rc);
        return ESP_FAIL;
    }

    rc = ble_svc_gap_device_name_set(s_device_name);
    if (rc != 0) {
        ESP_LOGE(TAG, "set device name failed: rc=%d", rc);
        return ESP_FAIL;
    }

    ble_store_config_init();
    nimble_port_freertos_init(papillon_ble_host_task);

    ESP_LOGI(TAG, "PAPILLON BLE service ready");
    return ESP_OK;
}

esp_err_t papillon_ble_notify_status(const papillon_ble_status_t *status)
{
    if (!status) {
        return ESP_ERR_INVALID_ARG;
    }

    encode_status(status);

    if (!s_connected || !s_notify_enabled) {
        return ESP_OK;
    }

    struct os_mbuf *om = ble_hs_mbuf_from_flat(s_status_packet, sizeof(s_status_packet));
    if (!om) {
        return ESP_ERR_NO_MEM;
    }

    int rc = ble_gatts_notify_custom(s_conn_handle, s_status_handle, om);
    if (rc != 0) {
        ESP_LOGW(TAG, "notify status failed: rc=%d", rc);
        return ESP_FAIL;
    }

    return ESP_OK;
}

bool papillon_ble_is_connected(void)
{
    return s_connected;
}

bool papillon_ble_is_notify_enabled(void)
{
    return s_notify_enabled;
}
