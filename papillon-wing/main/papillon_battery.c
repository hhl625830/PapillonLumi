#include "papillon_battery.h"

#include <stdbool.h>
#include <stdint.h>

#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"

/* Battery voltage changes over minutes; sampling every 5 s is far more than
 * enough and keeps the ADC out of the power budget. */
#define BATTERY_SAMPLE_INTERVAL_US (5LL * 1000LL * 1000LL)
#define BATTERY_SAMPLE_COUNT 16
#define BATTERY_VREF_FALLBACK_MV 1100

/* The OTA floor is only defined when PAPILLON_BATTERY_ENABLE is set; supply a
 * value that can never block an update otherwise. */
#ifndef CONFIG_PAPILLON_BATTERY_OTA_MIN_PERCENT
#define CONFIG_PAPILLON_BATTERY_OTA_MIN_PERCENT 0
#endif

#if CONFIG_PAPILLON_BATTERY_ENABLE
static const char *TAG = "papillon_battery";
#endif

#if CONFIG_PAPILLON_BATTERY_ENABLE
static adc_oneshot_unit_handle_t s_adc_handle;
static adc_cali_handle_t s_cali_handle;
static bool s_ready;
static int64_t s_last_sample_us = -BATTERY_SAMPLE_INTERVAL_US;
#endif

static int s_percent = -1;
static int s_voltage_mv = -1;

#if CONFIG_PAPILLON_BATTERY_ENABLE
static void release_adc(void)
{
    if (s_cali_handle) {
        adc_cali_delete_scheme_curve_fitting(s_cali_handle);
        s_cali_handle = NULL;
    }
    if (s_adc_handle) {
        adc_oneshot_del_unit(s_adc_handle);
        s_adc_handle = NULL;
    }
    s_ready = false;
}
#endif

esp_err_t papillon_battery_init(void)
{
#if CONFIG_PAPILLON_BATTERY_ENABLE
    adc_oneshot_unit_init_cfg_t unit_config = {
        .unit_id = ADC_UNIT_1,
    };
    esp_err_t ret = adc_oneshot_new_unit(&unit_config, &s_adc_handle);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "ADC unit unavailable: %s", esp_err_to_name(ret));
        s_adc_handle = NULL;
        return ret;
    }

    adc_oneshot_chan_cfg_t chan_config = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    adc_channel_t channel = (adc_channel_t)CONFIG_PAPILLON_BATTERY_ADC_CHANNEL;
    ret = adc_oneshot_config_channel(s_adc_handle, channel, &chan_config);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "ADC channel %d unavailable: %s", (int)channel, esp_err_to_name(ret));
        release_adc();
        return ret;
    }

    adc_cali_curve_fitting_config_t cali_config = {
        .unit_id = ADC_UNIT_1,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    if (adc_cali_create_scheme_curve_fitting(&cali_config, &s_cali_handle) != ESP_OK) {
        /* No eFuse calibration values on this chip: fall back to the nominal
         * reference and say so, the reading stays usable for a low-battery
         * cutoff even if it is a few percent off. */
        ESP_LOGW(TAG, "no ADC calibration data, using nominal %d mV reference", BATTERY_VREF_FALLBACK_MV);
        s_cali_handle = NULL;
    }

    s_ready = true;
    ESP_LOGI(TAG, "battery monitor on ADC1 channel %d, divider %d/1000, %d..%d mV", (int)channel,
             CONFIG_PAPILLON_BATTERY_DIVIDER_MILLI, CONFIG_PAPILLON_BATTERY_EMPTY_MV,
             CONFIG_PAPILLON_BATTERY_FULL_MV);
#endif
    return ESP_OK;
}

#if CONFIG_PAPILLON_BATTERY_ENABLE
static int percent_from_mv(int mv)
{
    int full = CONFIG_PAPILLON_BATTERY_FULL_MV;
    int empty = CONFIG_PAPILLON_BATTERY_EMPTY_MV;

    if (full <= empty) {
        return -1;
    }

    int percent = (mv - empty) * 100 / (full - empty);
    if (percent < 0) {
        percent = 0;
    }
    if (percent > 100) {
        percent = 100;
    }
    return percent;
}

/* Averages a burst of conversions, converts to millivolts, undoes the
 * resistor divider and smooths the result into s_voltage_mv / s_percent. */
static esp_err_t sample_battery(void)
{
    adc_channel_t channel = (adc_channel_t)CONFIG_PAPILLON_BATTERY_ADC_CHANNEL;
    int raw_sum = 0;
    int samples = 0;

    for (int i = 0; i < BATTERY_SAMPLE_COUNT; ++i) {
        int raw = 0;
        if (adc_oneshot_read(s_adc_handle, channel, &raw) == ESP_OK) {
            raw_sum += raw;
            ++samples;
        }
    }

    if (samples == 0) {
        return ESP_ERR_INVALID_STATE;
    }

    int millivolts = 0;
    int raw_avg = raw_sum / samples;
    if (s_cali_handle) {
        if (adc_cali_raw_to_voltage(s_cali_handle, raw_avg, &millivolts) != ESP_OK) {
            return ESP_ERR_INVALID_STATE;
        }
    } else {
        millivolts = raw_avg * BATTERY_VREF_FALLBACK_MV / 4095;
    }

    int battery_mv = millivolts * CONFIG_PAPILLON_BATTERY_DIVIDER_MILLI / 1000;

    /* Exponential smoothing so one noisy burst cannot trip the OTA cutoff. */
    if (s_voltage_mv < 0) {
        s_voltage_mv = battery_mv;
    } else {
        s_voltage_mv = (s_voltage_mv * 3 + battery_mv) / 4;
    }

    int percent = percent_from_mv(s_voltage_mv);
    if (percent >= 0) {
        s_percent = percent;
    }
    return ESP_OK;
}
#endif

void papillon_battery_tick(void)
{
#if CONFIG_PAPILLON_BATTERY_ENABLE
    if (!s_ready) {
        return;
    }

    int64_t now_us = esp_timer_get_time();
    if (now_us - s_last_sample_us < BATTERY_SAMPLE_INTERVAL_US) {
        return;
    }
    s_last_sample_us = now_us;

    if (sample_battery() != ESP_OK) {
        ESP_LOGW(TAG, "battery sample failed, keep last value");
    }
#endif
}

int papillon_battery_percent(void)
{
    return s_percent;
}

int papillon_battery_voltage_mv(void)
{
    return s_voltage_mv;
}

bool papillon_battery_allows_ota(void)
{
    if (s_percent < 0) {
        return true; /* unknown battery: never block an update */
    }
    return s_percent >= CONFIG_PAPILLON_BATTERY_OTA_MIN_PERCENT;
}
