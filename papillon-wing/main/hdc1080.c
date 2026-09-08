#include "hdc1080.h"

#include "board_config.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "papillon_pm.h"
#include "sdkconfig.h"

#define HDC1080_I2C_ADDRESS 0x40
#define HDC1080_REG_TEMPERATURE 0x00
#define HDC1080_REG_CONFIGURATION 0x02
#define HDC1080_CONFIG_MODE_BOTH BIT12
#define HDC1080_TIMEOUT_MS 1000
#define HDC1080_POWER_UP_MS 15
#define HDC1080_CONVERSION_MS 20

/* A single dropped transaction is usually noise on the bus (or an ESP-NOW
 * burst stealing the CPU at the wrong moment); three in a row is a real
 * problem, and five means the bus is wedged and has to be rebuilt. */
#define HDC1080_RETRY_COUNT 3
#define HDC1080_RETRY_DELAY_MS 10
#define HDC1080_MAX_CONSECUTIVE_FAILURES 5

static const char *TAG = "hdc1080";

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_dev;
static bool s_ready;
static uint32_t s_consecutive_failures;
static bool s_healthy = true;

static esp_err_t write_register16(uint8_t reg, uint16_t value)
{
    uint8_t data[] = {
        reg,
        (uint8_t)(value >> 8),
        (uint8_t)(value & 0xff),
    };
    return i2c_master_transmit(s_dev, data, sizeof(data), HDC1080_TIMEOUT_MS);
}

esp_err_t hdc1080_init(void)
{
    if (s_ready) {
        return ESP_OK;
    }

    i2c_master_bus_config_t bus_config = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = BOARD_HDC1080_I2C_SDA_GPIO,
        .scl_io_num = BOARD_HDC1080_I2C_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_config, &s_bus), TAG, "create I2C bus failed");

    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = HDC1080_I2C_ADDRESS,
        .scl_speed_hz = CONFIG_PAPILLON_HDC1080_I2C_FREQ_HZ,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(s_bus, &dev_config, &s_dev), TAG, "add HDC1080 failed");

    papillon_pm_i2c_acquire();
    vTaskDelay(pdMS_TO_TICKS(HDC1080_POWER_UP_MS));

    // MODE=1 triggers temperature followed by humidity for each measurement.
    esp_err_t config_ret = write_register16(HDC1080_REG_CONFIGURATION, HDC1080_CONFIG_MODE_BOTH);
    papillon_pm_i2c_release();
    ESP_RETURN_ON_ERROR(config_ret, TAG, "configure HDC1080 failed");

    s_ready = true;
    return ESP_OK;
}

/* Tear the bus down and build it again. Recovers from a wedged SDA line
 * (a slave holding the bus low) without rebooting the device. */
static esp_err_t hdc1080_rebuild_bus(void)
{
    ESP_LOGW(TAG, "rebuilding I2C bus after %lu consecutive failures", (unsigned long)s_consecutive_failures);

    if (s_dev) {
        i2c_master_bus_rm_device(s_dev);
        s_dev = NULL;
    }
    if (s_bus) {
        i2c_del_master_bus(s_bus);
        s_bus = NULL;
    }
    s_ready = false;

    esp_err_t ret = hdc1080_init();
    if (ret == ESP_OK) {
        hdc1080_sample_t probe = { 0 };
        ret = hdc1080_read(&probe);
        if (ret == ESP_OK) {
            ESP_LOGI(TAG, "I2C bus rebuilt, sensor responding again");
        }
    }

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "I2C bus rebuild failed: %s", esp_err_to_name(ret));
    }
    return ret;
}

static esp_err_t hdc1080_transfer(hdc1080_sample_t *sample)
{
    uint8_t pointer = HDC1080_REG_TEMPERATURE;
    uint8_t data[4] = { 0 };

    /* The conversion takes ~20 ms; the whole sequence must run with the APB
     * clock pinned and sleep disabled, otherwise the I2C timing drifts and
     * the transaction can be frozen halfway. */
    papillon_pm_i2c_acquire();

    esp_err_t ret = i2c_master_transmit(s_dev, &pointer, 1, HDC1080_TIMEOUT_MS);
    if (ret != ESP_OK) {
        papillon_pm_i2c_release();
        return ret;
    }

    vTaskDelay(pdMS_TO_TICKS(HDC1080_CONVERSION_MS));

    ret = i2c_master_receive(s_dev, data, sizeof(data), HDC1080_TIMEOUT_MS);
    papillon_pm_i2c_release();

    if (ret != ESP_OK) {
        return ret;
    }

    uint16_t raw_temperature = ((uint16_t)data[0] << 8) | data[1];
    uint16_t raw_humidity = ((uint16_t)data[2] << 8) | data[3];

    sample->temperature_c = ((float)raw_temperature / 65536.0f) * 165.0f - 40.0f;
    sample->humidity_percent = ((float)raw_humidity / 65536.0f) * 100.0f;
    return ESP_OK;
}

esp_err_t hdc1080_read(hdc1080_sample_t *sample)
{
    ESP_RETURN_ON_FALSE(s_ready, ESP_ERR_INVALID_STATE, TAG, "HDC1080 not initialized");
    ESP_RETURN_ON_FALSE(sample, ESP_ERR_INVALID_ARG, TAG, "sample is NULL");

    esp_err_t last_error = ESP_FAIL;

    for (size_t attempt = 0; attempt < HDC1080_RETRY_COUNT; ++attempt) {
        if (attempt > 0) {
            vTaskDelay(pdMS_TO_TICKS(HDC1080_RETRY_DELAY_MS));
        }

        last_error = hdc1080_transfer(sample);
        if (last_error == ESP_OK) {
            if (s_consecutive_failures != 0 || !s_healthy) {
                ESP_LOGI(TAG, "HDC1080 recovered after %lu failed cycle(s)", (unsigned long)s_consecutive_failures);
            }
            s_consecutive_failures = 0;
            s_healthy = true;
            return ESP_OK;
        }
    }

    ++s_consecutive_failures;
    ESP_LOGW(TAG, "HDC1080 read failed %lu time(s) in a row: %s", (unsigned long)s_consecutive_failures,
             esp_err_to_name(last_error));

    if (s_consecutive_failures >= HDC1080_MAX_CONSECUTIVE_FAILURES) {
        s_healthy = false;
        /* One rebuild attempt per threshold crossing; the counter is left set
         * so a permanently missing sensor does not rebuild the bus forever. */
        if (s_consecutive_failures == HDC1080_MAX_CONSECUTIVE_FAILURES) {
            if (hdc1080_rebuild_bus() == ESP_OK) {
                s_consecutive_failures = 0;
                s_healthy = true;
                return hdc1080_transfer(sample);
            }
        }
    }

    return last_error;
}

bool hdc1080_is_ready(void)
{
    return s_ready;
}

bool hdc1080_is_healthy(void)
{
    return s_healthy;
}

uint32_t hdc1080_failure_count(void)
{
    return s_consecutive_failures;
}
