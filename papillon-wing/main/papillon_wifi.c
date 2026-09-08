#include "papillon_wifi.h"

#include "papillon_flash_guard.h"

#include <string.h>

#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "lwip/ip4_addr.h"
#include "nvs.h"

static const char *TAG = "papillon_wifi";

#define WIFI_NVS_NAMESPACE "papillon"
#define WIFI_NVS_SSID_KEY "wifi_ssid"
#define WIFI_NVS_PASS_KEY "wifi_pass"

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAILED_BIT BIT1

static EventGroupHandle_t s_event_group;
static esp_netif_t *s_sta_netif;
static bool s_initialized;
static bool s_connected;

static void wifi_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    (void)arg;

    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        s_connected = false;
        if (s_event_group) {
            xEventGroupSetBits(s_event_group, WIFI_FAILED_BIT);
        }
        ESP_LOGW(TAG, "STA disconnected");
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        s_connected = true;
        if (s_event_group) {
            xEventGroupSetBits(s_event_group, WIFI_CONNECTED_BIT);
        }
        ESP_LOGI(TAG, "got IP: " IPSTR, IP2STR(&event->ip_info.ip));
    }
}

esp_err_t papillon_wifi_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    s_event_group = xEventGroupCreate();
    if (!s_event_group) {
        return ESP_ERR_NO_MEM;
    }

    /* The application initializes esp_netif and the default event loop once
     * in app_main. Reuse the shared default STA netif here. */
    s_sta_netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!s_sta_netif) {
        s_sta_netif = esp_netif_create_default_wifi_sta();
    }
    if (!s_sta_netif) {
        ESP_LOGE(TAG, "create STA netif failed");
        return ESP_FAIL;
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ret = esp_wifi_init(&cfg);
    if (ret == ESP_ERR_INVALID_STATE) {
        /* papillon_espnow_init() already brought the driver up; reuse it. */
        ESP_LOGI(TAG, "Wi-Fi driver already initialised (ESP-NOW), reusing");
    } else if (ret != ESP_OK) {
        ESP_LOGE(TAG, "wifi init failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL), TAG,
                        "register WIFI_EVENT failed");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL), TAG,
                        "register IP_EVENT failed");

    s_initialized = true;
    return ESP_OK;
}

esp_err_t papillon_wifi_connect(const char *ssid, const char *password, uint32_t timeout_ms)
{
    if (!ssid || !password || ssid[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t ret = papillon_wifi_init();
    if (ret != ESP_OK) {
        return ret;
    }

    xEventGroupClearBits(s_event_group, WIFI_CONNECTED_BIT | WIFI_FAILED_BIT);

    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "set STA mode failed");

    wifi_config_t wifi_config = { 0 };
    strlcpy((char *)wifi_config.sta.ssid, ssid, sizeof(wifi_config.sta.ssid));
    strlcpy((char *)wifi_config.sta.password, password, sizeof(wifi_config.sta.password));
    wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;

    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &wifi_config), TAG, "set STA config failed");

    ret = esp_wifi_start();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "wifi start failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ESP_RETURN_ON_ERROR(esp_wifi_connect(), TAG, "wifi connect failed");

    EventBits_t bits = xEventGroupWaitBits(s_event_group, WIFI_CONNECTED_BIT | WIFI_FAILED_BIT, pdFALSE, pdFALSE,
                                           pdMS_TO_TICKS(timeout_ms));
    if (bits & WIFI_CONNECTED_BIT) {
        ESP_LOGI(TAG, "connected to \"%s\"", ssid);
        return ESP_OK;
    }

    ESP_LOGW(TAG, "connect to \"%s\" failed / timed out", ssid);
    return ESP_ERR_TIMEOUT;
}

bool papillon_wifi_is_connected(void)
{
    return s_connected;
}

esp_err_t papillon_wifi_disconnect(void)
{
    if (!s_initialized) {
        return ESP_OK;
    }
    esp_err_t ret = esp_wifi_disconnect();
    s_connected = false;
    return ret;
}

bool papillon_wifi_load_credentials(char *ssid, size_t ssid_cap, char *password, size_t pass_cap)
{
    if (!ssid || !password || ssid_cap == 0 || pass_cap == 0) {
        return false;
    }

    ssid[0] = '\0';
    password[0] = '\0';

    nvs_handle_t handle;
    if (nvs_open(WIFI_NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        return false;
    }

    size_t ssid_len = ssid_cap;
    size_t pass_len = pass_cap;
    esp_err_t ret_ssid = nvs_get_str(handle, WIFI_NVS_SSID_KEY, ssid, &ssid_len);
    esp_err_t ret_pass = nvs_get_str(handle, WIFI_NVS_PASS_KEY, password, &pass_len);
    nvs_close(handle);

    return ret_ssid == ESP_OK && ret_pass == ESP_OK;
}

esp_err_t papillon_wifi_save_credentials(const char *ssid, const char *password)
{
    if (!ssid || !password) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t guard_ret = papillon_flash_guard_acquire(portMAX_DELAY);
    if (guard_ret != ESP_OK) {
        return guard_ret;
    }

    nvs_handle_t handle;
    esp_err_t open_ret = nvs_open(WIFI_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (open_ret != ESP_OK) {
        papillon_flash_guard_release();
        ESP_LOGE(TAG, "open NVS failed: %s", esp_err_to_name(open_ret));
        return open_ret;
    }

    esp_err_t ret = nvs_set_str(handle, WIFI_NVS_SSID_KEY, ssid);
    if (ret == ESP_OK) {
        ret = nvs_set_str(handle, WIFI_NVS_PASS_KEY, password);
    }
    if (ret == ESP_OK) {
        ret = nvs_commit(handle);
    }
    nvs_close(handle);
    papillon_flash_guard_release();

    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "Wi-Fi credentials saved for SSID \"%s\"", ssid);
    } else {
        ESP_LOGE(TAG, "save Wi-Fi credentials failed: %s", esp_err_to_name(ret));
    }
    return ret;
}
