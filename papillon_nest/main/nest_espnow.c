#include "nest_espnow.h"

#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_now.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "nest_espnow";

static const uint8_t s_broadcast_addr[ESP_NOW_ETH_ALEN] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

/* The butterfly receiver never associates with an AP, so it hops across all
 * 13 channels (~150 ms per channel, ~2 s per sweep) until it catches a frame.
 * A single broadcast almost always lands while the butterfly is on the wrong
 * channel, so the nest repeats each command long enough to cover a full sweep.
 * Once the butterfly locks onto the channel it heard, later commands arrive
 * within the first frame. */
#define NEST_ESPNOW_BURST_COUNT 18
#define NEST_ESPNOW_BURST_INTERVAL_MS 110

typedef struct {
    uint8_t len;
    uint8_t data[NEST_ESPNOW_MAX_PAYLOAD + 3];
} burst_frame_t;

static bool s_ready;
static QueueHandle_t s_burst_queue; /* length 1, latest command wins */
static TaskHandle_t s_burst_task;

/* IDF v6 uses the esp_now_send_info_t form of the send callback. */
static void espnow_send_cb(const esp_now_send_info_t *tx_info, esp_now_send_status_t status)
{
    if (status != ESP_NOW_SEND_SUCCESS) {
        const uint8_t *mac_addr = tx_info ? tx_info->des_addr : NULL;
        ESP_LOGD(TAG, "broadcast to %02x%02x%02x status=%d", mac_addr ? mac_addr[3] : 0,
                 mac_addr ? mac_addr[4] : 0, mac_addr ? mac_addr[5] : 0, (int)status);
    }
}

static void burst_task(void *arg)
{
    (void)arg;
    burst_frame_t current = { 0 };
    bool have_frame = false;

    while (true) {
        if (!have_frame) {
            if (xQueueReceive(s_burst_queue, &current, portMAX_DELAY) != pdTRUE) {
                continue;
            }
            have_frame = true;
            ESP_LOGI(TAG, "burst cmd 0x%02x len=%u", current.data[3], (unsigned)current.len);
        }

        for (int i = 0; i < NEST_ESPNOW_BURST_COUNT; ++i) {
            /* A newer command preempts the in-flight burst. */
            burst_frame_t newer;
            if (xQueueReceive(s_burst_queue, &newer, 0) == pdTRUE) {
                current = newer;
                i = 0;
                ESP_LOGI(TAG, "preempted by cmd 0x%02x, restarting burst", newer.data[3]);
            }

            esp_err_t ret = esp_now_send(s_broadcast_addr, current.data, current.len);
            if (ret != ESP_OK) {
                ESP_LOGW(TAG, "broadcast failed: %s", esp_err_to_name(ret));
            }
            vTaskDelay(pdMS_TO_TICKS(NEST_ESPNOW_BURST_INTERVAL_MS));
        }

        have_frame = false;
    }
}

esp_err_t nest_espnow_init(void)
{
    if (s_ready) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(esp_now_init(), TAG, "esp_now_init failed");
    ESP_RETURN_ON_ERROR(esp_now_register_send_cb(espnow_send_cb), TAG, "register send cb failed");

    esp_now_peer_info_t peer = { 0 };
    memcpy(peer.peer_addr, s_broadcast_addr, ESP_NOW_ETH_ALEN);
    peer.channel = 0; /* follow the current Wi-Fi channel */
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false;
    ESP_RETURN_ON_ERROR(esp_now_add_peer(&peer), TAG, "add broadcast peer failed");

    s_burst_queue = xQueueCreate(1, sizeof(burst_frame_t));
    ESP_RETURN_ON_FALSE(s_burst_queue, ESP_ERR_NO_MEM, TAG, "create burst queue failed");

    BaseType_t ok = xTaskCreate(burst_task, "nest_espnow", 4096, NULL, 4, &s_burst_task);
    ESP_RETURN_ON_FALSE(ok == pdTRUE, ESP_FAIL, TAG, "create burst task failed");

    s_ready = true;
    ESP_LOGI(TAG, "ESP-NOW group control ready (broadcast, burst %ux%ums)", NEST_ESPNOW_BURST_COUNT,
             NEST_ESPNOW_BURST_INTERVAL_MS);
    return ESP_OK;
}

bool nest_espnow_is_ready(void)
{
    return s_ready;
}

/* Wire header, shared by both send paths below - it used to be spelled out
 * twice, byte for byte.
 *
 * TODO(ESP-NOW 全量): 'P' 'N' 是线格式，按 AGENTS.md §3.2「命令 id 与线格式的组装
 * 属于 L1 的纯函数职责」，它应该住在 nest_papillon_protocol.h；蝴蝶侧
 * papillon_espnow.c 也各存一份同样的魔数。全量改造时应下沉到 L1 并补 parity
 * 断言，这里先只做去重，不动线格式本身。 */
#define NEST_ESPNOW_MAGIC0 0x50 /* 'P' */
#define NEST_ESPNOW_MAGIC1 0x4E /* 'N' */

static void build_frame(uint8_t *dst, const uint8_t *payload, size_t payload_len)
{
    dst[0] = NEST_ESPNOW_MAGIC0;
    dst[1] = NEST_ESPNOW_MAGIC1;
    dst[2] = NEST_ESPNOW_FRAME_VERSION;
    memcpy(&dst[3], payload, payload_len);
}

static esp_err_t enqueue_frame(const uint8_t *payload, size_t payload_len)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!payload || payload_len == 0 || payload_len > NEST_ESPNOW_MAX_PAYLOAD) {
        return ESP_ERR_INVALID_ARG;
    }

    burst_frame_t frame = { 0 };
    build_frame(frame.data, payload, payload_len);
    frame.len = (uint8_t)(payload_len + 3);

    /* Overwrite so a fresh gesture always wins over the stale in-flight one. */
    xQueueOverwrite(s_burst_queue, &frame);
    return ESP_OK;
}

static esp_err_t send_frame_once(const uint8_t *payload, size_t payload_len)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (payload == NULL || payload_len == 0U ||
        payload_len > NEST_ESPNOW_MAX_PAYLOAD) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t frame[NEST_ESPNOW_MAX_PAYLOAD + 3] = {0};
    build_frame(frame, payload, payload_len);

    esp_err_t ret = esp_now_send(s_broadcast_addr, frame, payload_len + 3U);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "continuous command 0x%02x failed: %s", payload[0],
                 esp_err_to_name(ret));
    }
    return ret;
}

esp_err_t nest_espnow_send_command(const uint8_t *command, size_t command_len,
                                   bool continuous)
{
    return continuous ? send_frame_once(command, command_len)
                      : enqueue_frame(command, command_len);
}

esp_err_t nest_espnow_send_simple(nest_papillon_command_id_t id)
{
    uint8_t payload[NEST_ESPNOW_MAX_PAYLOAD];
    size_t len = nest_papillon_encode_simple_command(id, payload, sizeof(payload));
    if (len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    return enqueue_frame(payload, len);
}

esp_err_t nest_espnow_send_brightness(uint8_t brightness)
{
    uint8_t payload[NEST_ESPNOW_MAX_PAYLOAD];
    size_t len = nest_papillon_encode_brightness_command(brightness, payload, sizeof(payload));
    if (len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    return enqueue_frame(payload, len);
}

esp_err_t nest_espnow_send_color(uint8_t r, uint8_t g, uint8_t b)
{
    uint8_t payload[NEST_ESPNOW_MAX_PAYLOAD];
    size_t len = nest_papillon_encode_color_command(r, g, b, payload, sizeof(payload));
    if (len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    return enqueue_frame(payload, len);
}

esp_err_t nest_espnow_send_music_energy(uint8_t energy)
{
    uint8_t payload[NEST_ESPNOW_MAX_PAYLOAD];
    size_t len = nest_papillon_encode_music_energy(energy, payload, sizeof(payload));
    if (len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    /* Energy is a continuous, best-effort stream. It deliberately bypasses
     * the burst queue (18 frames x 110 ms), which is sized for discrete
     * commands and would delay the beat by about two seconds. */
    return nest_espnow_send_command(payload, len, true);
}

esp_err_t nest_espnow_send_wave(void)
{
    uint8_t payload[NEST_ESPNOW_MAX_PAYLOAD];
    size_t len = nest_papillon_encode_simple_command(NEST_PAPILLON_CMD_WAVE, payload, sizeof(payload));
    if (len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    return enqueue_frame(payload, len);
}
