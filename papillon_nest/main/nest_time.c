#include "nest_time.h"

#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "freertos/FreeRTOS.h"
#include "nest_rtc.h"
#include "wifi_config.h"

#define NEST_TIME_VALID_YEAR 2024

static const char *TAG = "nest_time";

static bool s_sntp_started;
static bool s_time_synced;
static bool s_has_rtc;
/* Bumped by every successful sync - see nest_time_sync_generation() in the
 * header for why "ever synced" is not enough for a sync window. */
static uint32_t s_sync_generation;

static bool time_is_valid(time_t now)
{
    struct tm timeinfo = { 0 };
    localtime_r(&now, &timeinfo);
    return timeinfo.tm_year >= (NEST_TIME_VALID_YEAR - 1900);
}

static void sync_rtc_from_system(void)
{
    time_t now = 0;
    time(&now);
    if (!time_is_valid(now)) {
        return;
    }

    esp_err_t ret = nest_rtc_set_time(now);
    if (ret == ESP_OK) {
        s_has_rtc = true;
        ESP_LOGI(TAG, "RTC updated from network time");
    } else {
        ESP_LOGW(TAG, "RTC update failed: %s", esp_err_to_name(ret));
    }
}

static void sntp_sync_cb(struct timeval *tv)
{
    (void)tv;
    s_time_synced = true;
    s_sync_generation++;
    ESP_LOGI(TAG, "system time synchronized by SNTP (generation %u)", (unsigned)s_sync_generation);
    sync_rtc_from_system();
}

static esp_err_t start_sntp_once(void)
{
    if (s_sntp_started) {
        return ESP_OK;
    }

    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG(PAPILLON_WIFI_NTP_SERVER);
    config.sync_cb = sntp_sync_cb;
    ESP_RETURN_ON_ERROR(esp_netif_sntp_init(&config), TAG, "SNTP init failed");
    s_sntp_started = true;
    return ESP_OK;
}

static void ip_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    (void)arg;
    (void)event_data;
    if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        (void)start_sntp_once();
    }
}

esp_err_t nest_time_init(void)
{
    setenv("TZ", PAPILLON_WIFI_TIMEZONE, 1);
    tzset();

    esp_err_t rtc_ret = nest_rtc_init();
    if (rtc_ret == ESP_OK) {
        time_t rtc_now = 0;
        rtc_ret = nest_rtc_get_time(&rtc_now);
        if (rtc_ret == ESP_OK && time_is_valid(rtc_now)) {
            struct timeval tv = {
                .tv_sec = rtc_now,
                .tv_usec = 0,
            };
            if (settimeofday(&tv, NULL) != 0) {
                return ESP_FAIL;
            }
            s_has_rtc = true;
            ESP_LOGI(TAG, "system time restored from PCF85063 RTC");
        } else {
            ESP_LOGW(TAG, "RTC time is not valid yet: %s", esp_err_to_name(rtc_ret));
        }
    }

#if PAPILLON_WIFI_ENABLE_TIME_SYNC
    /* Wi-Fi bring-up lives in nest_wifi; subscribe to IP events for SNTP.
     * The default event loop must already exist (nest_wifi_init creates it). */
    esp_err_t ret = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_event_handler, NULL);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "register IP handler failed: %s (SNTP will not start)", esp_err_to_name(ret));
    }
#endif
    /* The RTC is optional: a board without one - or one that has simply never
     * been set - still gets network time, so a failure here is not a failure
     * of nest_time_init(). Written as a plain ESP_OK because this line used to
     * read `rtc_ret == ESP_OK ? ESP_OK : ESP_OK`, which returns ESP_OK either
     * way and so hid the RTC result from every caller. Callers that need to
     * know whether there is a usable RTC ask nest_time_has_rtc(). */
    return ESP_OK;
}

bool nest_time_is_synced(void)
{
    return s_time_synced;
}

bool nest_time_has_rtc(void)
{
    return s_has_rtc || nest_rtc_available();
}

uint32_t nest_time_sync_generation(void)
{
    return s_sync_generation;
}

void nest_time_get_local(struct tm *timeinfo)
{
    if (!timeinfo) {
        return;
    }

    time_t now = 0;
    time(&now);
    localtime_r(&now, timeinfo);
}
