#include "time_service.h"

#include <stdlib.h>
#include <sys/time.h>

#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "freertos/FreeRTOS.h"
#include "sdkconfig.h"

static const char *TAG = "time_service";
static bool s_started;

static void time_sync_notification_cb(struct timeval *tv)
{
    ESP_LOGI(TAG, "SNTP time synchronized");
}

esp_err_t time_service_start(void)
{
    if (s_started) {
        return ESP_OK;
    }

    setenv("TZ", CONFIG_PAPILLON_TIMEZONE, 1);
    tzset();

    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_PAPILLON_NTP_SERVER);
    config.sync_cb = time_sync_notification_cb;

    esp_err_t ret = esp_netif_sntp_init(&config);
    if (ret == ESP_OK) {
        s_started = true;
        ESP_LOGI(TAG, "SNTP started with server: %s", CONFIG_PAPILLON_NTP_SERVER);
    }
    return ret;
}

bool time_service_wait_for_sync(void)
{
    if (!s_started) {
        return false;
    }

    for (int retry = 0; retry < 15; ++retry) {
        if (esp_netif_sntp_sync_wait(pdMS_TO_TICKS(2000)) == ESP_OK) {
            return true;
        }
        ESP_LOGI(TAG, "waiting for SNTP sync (%d/15)", retry + 1);
    }
    return false;
}

bool time_service_get_local_time(struct tm *timeinfo)
{
    if (!timeinfo) {
        return false;
    }

    time_t now = 0;
    time(&now);
    localtime_r(&now, timeinfo);
    return timeinfo->tm_year >= (2024 - 1900);
}
