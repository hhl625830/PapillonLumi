#include "nest_imu_qmi8658.h"

#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nest_i2c.h"

static const char *TAG = "nest_imu";

/* 持有 handle，不每次事务都 add/remove —— nest_i2c.h 明确说过：
 * 触摸控制器 8 ms 轮询那样反复注册设备是老 nest_lcd_i2c_*_reg() 的毛病。
 * IMU 是会被周期性轮询的，所以走 add_device 的持有一条路。 */
static i2c_master_dev_handle_t s_dev = NULL;
static bool s_available = false;
static bool s_init_done = false;

static esp_err_t imu_read_reg(uint8_t reg, uint8_t *buf, size_t len)
{
    return nest_i2c_read_reg(NEST_I2C_BUS_MAIN, NEST_IMU_I2C_ADDR_7BIT, reg, buf, len);
}

static esp_err_t imu_write_reg(uint8_t reg, uint8_t value)
{
    return nest_i2c_write_reg(NEST_I2C_BUS_MAIN, NEST_IMU_I2C_ADDR_7BIT, reg, &value, 1);
}

esp_err_t nest_imu_init(void)
{
    if (s_init_done) {
        return s_available ? ESP_OK : ESP_ERR_NOT_FOUND;
    }
    s_init_done = true;

    uint8_t id = 0;
    esp_err_t err = imu_read_reg(NEST_IMU_REG_WHO_AM_I, &id, 1);
    if (err != ESP_OK) {
        /* 可降级外设：不重启、不阻塞，登记后走人。 */
        ESP_LOGW(TAG, "no answer at 0x%02X (err 0x%x) - IMU degraded",
                 NEST_IMU_I2C_ADDR_7BIT, err);
        return err;
    }
    if (id != NEST_IMU_WHO_AM_I_EXPECTED) {
        ESP_LOGW(TAG, "WHO_AM_I=0x%02X, expected 0x%02X - not a QMI8658, degraded",
                 id, NEST_IMU_WHO_AM_I_EXPECTED);
        return ESP_ERR_NOT_FOUND;
    }

    /* 厂商序列：软复位 -> 等 100 ms -> CTRL1 -> CTRL7（使能）-> CTRL2/CTRL3（量程+ODR） */
    err = imu_write_reg(NEST_IMU_REG_RESET, NEST_IMU_RESET_MAGIC);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "soft reset write failed (err 0x%x)", err);
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(100));

    if (imu_write_reg(NEST_IMU_REG_CTRL1, NEST_IMU_CTRL1_VALUE) != ESP_OK ||
        imu_write_reg(NEST_IMU_REG_CTRL7, NEST_IMU_CTRL7_VALUE) != ESP_OK ||
        imu_write_reg(NEST_IMU_REG_CTRL2, NEST_IMU_CTRL2_VALUE) != ESP_OK ||
        imu_write_reg(NEST_IMU_REG_CTRL3, NEST_IMU_CTRL3_VALUE) != ESP_OK) {
        ESP_LOGW(TAG, "configuration write failed - IMU degraded");
        return ESP_FAIL;
    }

    /* 持有 handle 供后续轮询（失败不致命：nest_imu_read 会退回一次性访问）。 */
    (void)nest_i2c_add_device(NEST_I2C_BUS_MAIN, NEST_IMU_I2C_ADDR_7BIT,
                              nest_i2c_bus_speed_hz(NEST_I2C_BUS_MAIN), &s_dev);

    s_available = true;
    ESP_LOGI(TAG, "QMI8658 ready @0x%02X (WHO_AM_I=0x%02X)", NEST_IMU_I2C_ADDR_7BIT, id);
    return ESP_OK;
}

bool nest_imu_available(void)
{
    return s_available;
}

esp_err_t nest_imu_read(nest_imu_sample_t *out)
{
    if (!s_available || !out) {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t status = 0;
    esp_err_t err = imu_read_reg(NEST_IMU_REG_STATUS0, &status, 1);
    if (err != ESP_OK) {
        return err;
    }
    if ((status & NEST_IMU_STATUS0_ACCEL_READY) == 0) {
        return ESP_ERR_NOT_FOUND; /* 还没转换好，不是故障 */
    }

    uint8_t raw[12] = { 0 };
    err = imu_read_reg(NEST_IMU_REG_AX_L, raw, sizeof(raw));
    if (err != ESP_OK) {
        return err;
    }

    /* 小端 int16：ax ay az gx gy gz */
    out->acc_x = (int16_t)((uint16_t)raw[0] | ((uint16_t)raw[1] << 8));
    out->acc_y = (int16_t)((uint16_t)raw[2] | ((uint16_t)raw[3] << 8));
    out->acc_z = (int16_t)((uint16_t)raw[4] | ((uint16_t)raw[5] << 8));
    out->gyr_x = (int16_t)((uint16_t)raw[6] | ((uint16_t)raw[7] << 8));
    out->gyr_y = (int16_t)((uint16_t)raw[8] | ((uint16_t)raw[9] << 8));
    out->gyr_z = (int16_t)((uint16_t)raw[10] | ((uint16_t)raw[11] << 8));
    return ESP_OK;
}
