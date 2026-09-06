#include "papillon_espnow.h"

#include <string.h>

#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "sdkconfig.h"

static const char *TAG = "papillon_espnow";

/* The nest broadcasts on whatever channel its AP happens to use, and this
 * device never associates, so the receiver hops across the 2.4 GHz channels
 * until it catches a frame. Once a frame lands, it parks on that channel and
 * stops hopping. The park expires after a quiet period so the butterfly still
 * follows the nest if the AP channel changes.
 *
 * Because the nest repeats each command in a short burst, the receiver also
 * drops payloads it has already seen inside the burst window. */
#define CHANNEL_MIN 1
#define CHANNEL_MAX 13

#if CONFIG_PAPILLON_ESPNOW_CHANNEL > 0
#define CHANNEL_HOPPING 0
#else
#define CHANNEL_HOPPING 1
#endif

#define HOP_PERIOD_US (150 * 1000)
#define PARK_TIMEOUT_US (60 * 1000 * 1000)
#define DEDUP_WINDOW_US (500 * 1000)

static papillon_ble_command_cb_t s_command_cb;
static void *s_command_ctx;
static esp_timer_handle_t s_hop_timer;
static uint8_t s_channel = CHANNEL_MIN;
static uint8_t s_parked_channel; /* 0 while hopping */
static int64_t s_last_rx_us;
static int64_t s_last_payload_us;
static uint8_t s_last_payload[PAPILLON_ESPNOW_MAX_PAYLOAD];
static size_t s_last_payload_len;
static bool s_ready;

static void set_channel(uint8_t channel)
{
    if (esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE) != ESP_OK) {
        ESP_LOGW(TAG, "set channel %u failed", (unsigned)channel);
        return;
    }
    s_channel = channel;
}

static void hop_timer_cb(void *arg)
{
    (void)arg;

    if (!s_ready) {
        return;
    }

    if (s_parked_channel != 0) {
        if (esp_timer_get_time() - s_last_rx_us < PARK_TIMEOUT_US) {
            return;
        }
        ESP_LOGI(TAG, "no frame for 60 s, resume channel hopping");
        s_parked_channel = 0;
    }

    uint8_t next = s_channel + 1;
    if (next > CHANNEL_MAX) {
        next = CHANNEL_MIN;
    }
    set_channel(next);
}

static bool is_duplicate(const uint8_t *payload, size_t payload_len)
{
    int64_t now_us = esp_timer_get_time();

    if (payload_len == s_last_payload_len && now_us - s_last_payload_us < DEDUP_WINDOW_US &&
        memcmp(payload, s_last_payload, payload_len) == 0) {
        return true;
    }

    memcpy(s_last_payload, payload, payload_len);
    s_last_payload_len = payload_len;
    s_last_payload_us = now_us;
    return false;
}

static void espnow_recv_cb(const esp_now_recv_info_t *esp_now_info, const uint8_t *data, int data_len)
{
    if (!esp_now_info || !data || data_len <= PAPILLON_ESPNOW_HEADER_LEN) {
        return;
    }

    if (data[0] != PAPILLON_ESPNOW_MAGIC0 || data[1] != PAPILLON_ESPNOW_MAGIC1) {
        return;
    }
    if (data[2] != PAPILLON_ESPNOW_FRAME_VERSION) {
        ESP_LOGW(TAG, "ignore frame version %u", (unsigned)data[2]);
        return;
    }

    const uint8_t *payload = &data[PAPILLON_ESPNOW_HEADER_LEN];
    size_t payload_len = (size_t)data_len - PAPILLON_ESPNOW_HEADER_LEN;

    papillon_ble_command_t command;
    if (!papillon_ble_parse_command(payload, payload_len, &command)) {
        ESP_LOGW(TAG, "ignore undecodable payload len=%u", (unsigned)payload_len);
        return;
    }

    /* Park on the channel the nest is actually using. */
    uint8_t rx_channel = (esp_now_info->rx_ctrl && esp_now_info->rx_ctrl->channel) ? esp_now_info->rx_ctrl->channel
                                                                                   : s_channel;
    s_last_rx_us = esp_timer_get_time();
    if (s_parked_channel != rx_channel) {
        if (s_parked_channel == 0) {
            ESP_LOGI(TAG, "caught broadcast on channel %u, parking here", (unsigned)rx_channel);
        }
        s_parked_channel = rx_channel;
        s_channel = rx_channel;
    }

    /* The energy stream is continuous and best-effort, not a burst-repeated
     * discrete command. Skipping the dedup keeps a steady value refreshing the
     * butterfly's decay timer (which is 300 ms, shorter than the 500 ms dedup
     * window) — otherwise a sustained loud note or a silent section would drop
     * ~4 of 5 frames and flicker the wings back to the floor. Log at debug to
     * avoid a dozen INFO lines per second. Parking above still refreshes the
     * 60 s park timeout on every frame. */
    if (command.id == PAPILLON_BLE_CMD_MUSIC_ENERGY) {
        ESP_LOGD(TAG, "music energy %u ch=%u", (unsigned)command.energy, (unsigned)rx_channel);
        if (s_command_cb) {
            /* Result ignored on purpose: group control frames are not phone
             * commands, so they must never produce a BLE ACK. */
            (void)s_command_cb(&command, s_command_ctx);
        }
        return;
    }

    if (is_duplicate(payload, payload_len)) {
        return;
    }

    ESP_LOGI(TAG, "command 0x%02x over ESP-NOW ch=%u rssi=%d", command.id, (unsigned)rx_channel,
             esp_now_info->rx_ctrl ? esp_now_info->rx_ctrl->rssi : 0);

    if (s_command_cb) {
        /* Result ignored on purpose: group control frames are not phone
         * commands, so they must never produce a BLE ACK. */
        (void)s_command_cb(&command, s_command_ctx);
    }
}

esp_err_t papillon_espnow_init(papillon_ble_command_cb_t command_cb, void *command_ctx)
{
    if (s_ready) {
        return ESP_OK;
    }

    s_command_cb = command_cb;
    s_command_ctx = command_ctx;

    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif init failed");

    esp_err_t ret = esp_event_loop_create_default();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "event loop failed: %s", esp_err_to_name(ret));
        return ret;
    }

    /* Create the STA netif before starting the shared Wi-Fi driver. OTA later
     * reuses this handle; creating it after ESP-NOW has started the driver can
     * leave lwIP's wlan input callback unset during DHCP startup. */
    if (!esp_netif_create_default_wifi_sta()) {
        ESP_LOGE(TAG, "create STA netif failed");
        return ESP_FAIL;
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&cfg), TAG, "wifi init failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "wifi storage failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "wifi mode failed");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "wifi start failed");

    /* No modem sleep: the receiver has to stay awake to catch broadcasts. */
    ESP_RETURN_ON_ERROR(esp_wifi_set_ps(WIFI_PS_NONE), TAG, "wifi ps failed");

    ESP_RETURN_ON_ERROR(esp_now_init(), TAG, "esp_now_init failed");
    ESP_RETURN_ON_ERROR(esp_now_register_recv_cb(espnow_recv_cb), TAG, "register recv cb failed");

    uint8_t start_channel = CHANNEL_MIN;
#if CHANNEL_HOPPING
    esp_timer_create_args_t timer_args = {
        .callback = hop_timer_cb,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "espnow_hop",
    };
    ESP_RETURN_ON_ERROR(esp_timer_create(&timer_args, &s_hop_timer), TAG, "create hop timer failed");
    ESP_RETURN_ON_ERROR(esp_timer_start_periodic(s_hop_timer, HOP_PERIOD_US), TAG, "start hop timer failed");
    ESP_LOGI(TAG, "ESP-NOW receiver ready, hopping channels %u-%u every %u ms", CHANNEL_MIN, CHANNEL_MAX,
             (unsigned)(HOP_PERIOD_US / 1000));
#else
    start_channel = CONFIG_PAPILLON_ESPNOW_CHANNEL;
    s_parked_channel = start_channel;
    ESP_LOGI(TAG, "ESP-NOW receiver ready, fixed channel %u", (unsigned)start_channel);
#endif

    set_channel(start_channel);
    s_ready = true;
    return ESP_OK;
}

bool papillon_espnow_is_ready(void)
{
    return s_ready;
}

uint8_t papillon_espnow_get_channel(void)
{
    return s_parked_channel == 0 ? 0 : s_channel;
}

void papillon_espnow_suspend(void)
{
    if (s_hop_timer) {
        esp_timer_stop(s_hop_timer);
        ESP_LOGI(TAG, "channel hopping suspended");
    }
}

void papillon_espnow_resume(void)
{
    if (s_hop_timer) {
        esp_timer_start_periodic(s_hop_timer, HOP_PERIOD_US);
        ESP_LOGI(TAG, "channel hopping resumed");
    }
}
