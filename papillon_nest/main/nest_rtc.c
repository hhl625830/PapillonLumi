#include "nest_rtc.h"

#include <stdint.h>
#include <string.h>

#include "esp_check.h"
#include "esp_bit_defs.h"
#include "esp_log.h"
#include "nest_i2c.h"

#define NEST_RTC_PCF85063_ADDR 0x51
#define NEST_RTC_CTRL_1_ADDR 0x00
#define NEST_RTC_SECOND_ADDR 0x04
#define NEST_RTC_CTRL_1_CAP_SEL BIT(0)
#define NEST_RTC_BASE_YEAR 2000

static const char *TAG = "nest_rtc";
static bool s_available;

static uint8_t dec_to_bcd(int value)
{
    return (uint8_t)(((value / 10) << 4) | (value % 10));
}

static int bcd_to_dec(uint8_t value)
{
    return ((value >> 4) * 10) + (value & 0x0F);
}

static bool valid_tm(const struct tm *timeinfo)
{
    return timeinfo && timeinfo->tm_year >= 0 && timeinfo->tm_mon >= 0 && timeinfo->tm_mon <= 11 &&
           timeinfo->tm_mday >= 1 && timeinfo->tm_mday <= 31 && timeinfo->tm_hour >= 0 &&
           timeinfo->tm_hour <= 23 && timeinfo->tm_min >= 0 && timeinfo->tm_min <= 59 &&
           timeinfo->tm_sec >= 0 && timeinfo->tm_sec <= 59;
}

esp_err_t nest_rtc_init(void)
{
    uint8_t value = NEST_RTC_CTRL_1_CAP_SEL;
    esp_err_t ret = nest_i2c_write_reg(NEST_I2C_BUS_MAIN, NEST_RTC_PCF85063_ADDR, NEST_RTC_CTRL_1_ADDR, &value, 1);
    s_available = ret == ESP_OK;
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "PCF85063 RTC ready");
    } else {
        ESP_LOGW(TAG, "PCF85063 RTC init failed: %s", esp_err_to_name(ret));
    }
    return ret;
}

bool nest_rtc_available(void)
{
    return s_available;
}

esp_err_t nest_rtc_get_time(time_t *now)
{
    if (!now) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t data[7] = { 0 };
    ESP_RETURN_ON_ERROR(nest_i2c_read_reg(NEST_I2C_BUS_MAIN, NEST_RTC_PCF85063_ADDR, NEST_RTC_SECOND_ADDR, data, sizeof(data)), TAG,
                        "read PCF85063 time failed");

    struct tm timeinfo = {
        .tm_sec = bcd_to_dec(data[0] & 0x7F),
        .tm_min = bcd_to_dec(data[1] & 0x7F),
        .tm_hour = bcd_to_dec(data[2] & 0x3F),
        .tm_mday = bcd_to_dec(data[3] & 0x3F),
        .tm_wday = bcd_to_dec(data[4] & 0x07),
        .tm_mon = bcd_to_dec(data[5] & 0x1F) - 1,
        .tm_year = bcd_to_dec(data[6]) + NEST_RTC_BASE_YEAR - 1900,
        .tm_isdst = -1,
    };

    if (!valid_tm(&timeinfo)) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    *now = mktime(&timeinfo);
    if (*now < 0) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    return ESP_OK;
}

esp_err_t nest_rtc_set_time(time_t now)
{
    struct tm timeinfo = { 0 };
    localtime_r(&now, &timeinfo);
    if (!valid_tm(&timeinfo)) {
        return ESP_ERR_INVALID_ARG;
    }

    int year = timeinfo.tm_year + 1900;
    if (year < NEST_RTC_BASE_YEAR || year > NEST_RTC_BASE_YEAR + 99) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t data[7] = {
        dec_to_bcd(timeinfo.tm_sec),
        dec_to_bcd(timeinfo.tm_min),
        dec_to_bcd(timeinfo.tm_hour),
        dec_to_bcd(timeinfo.tm_mday),
        dec_to_bcd(timeinfo.tm_wday),
        dec_to_bcd(timeinfo.tm_mon + 1),
        dec_to_bcd(year - NEST_RTC_BASE_YEAR),
    };

    ESP_RETURN_ON_ERROR(nest_i2c_write_reg(NEST_I2C_BUS_MAIN, NEST_RTC_PCF85063_ADDR, NEST_RTC_SECOND_ADDR, data, sizeof(data)), TAG,
                        "write PCF85063 time failed");
    s_available = true;
    return ESP_OK;
}
