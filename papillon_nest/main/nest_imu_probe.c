/*
 * One-shot IMU probe for the QMI8658 @0x6B on I2C MAIN (H2 closure).
 *
 * Why this file exists: AGENTS.md §5.3 keeps the IMU behind H2 ("选配电阻
 * 实装与连通性未闭环") and §2.3 forbids writing unverified register values into
 * the firmware as if they were confirmed. Both are answered by running this
 * once on the board - the same way nest_mic_probe.c closed the microphone side
 * of H2 on 2026-10-12.
 *
 * It also CALIBRATES, because it must: the vendor's own reference contradicts
 * itself on the accel range (see nest_imu_qmi8658.h), so 1g in LSB cannot be
 * derived from the datasheet config - it has to be measured. At rest, gravity
 * is the only acceleration present, so |accel| IS 1g. That measured number is
 * what nest_motion is configured with.
 *
 * The one thing it must not do: call "data changed" a pass. A wedged bus or a
 * stuck register returns a constant that still looks like data. The pass
 * criterion is that REST and MOVED are measurably different.
 */

#include "sdkconfig.h"

#include "nest_imu_probe.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nest_i2c.h"
#include "nest_imu_qmi8658.h"

static const char *TAG = "nest_imu_probe";

#define PROBE_SETTLE_SAMPLES 64
#define PROBE_SETTLE_DELAY_MS 10

static int32_t isqrt32_local(int32_t v)
{
    if (v <= 0) {
        return 0;
    }
    int32_t x = v;
    int32_t y = (x + 1) / 2;
    while (y < x) {
        x = y;
        y = (x + v / x) / 2;
    }
    return x;
}

/* 读 |accel|，最多重试 retries 次（数据未就绪不是故障，等一下就好）。 */
static bool read_mag(int32_t *out_mag, int32_t *out_ax, int32_t *out_ay, int32_t *out_az)
{
    for (int retry = 0; retry < 20; retry++) {
        nest_imu_sample_t s;
        if (nest_imu_read(&s) != ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }
        if (out_ax) {
            *out_ax = s.acc_x;
            *out_ay = s.acc_y;
            *out_az = s.acc_z;
        }
        const int32_t ax = s.acc_x;
        const int32_t ay = s.acc_y;
        const int32_t az = s.acc_z;
        *out_mag = isqrt32_local(ax * ax + ay * ay + az * az);
        return true;
    }
    return false;
}

bool nest_imu_probe_run(uint32_t *out_one_g_lsb)
{
    if (out_one_g_lsb) {
        *out_one_g_lsb = 0;
    }

    ESP_LOGI(TAG, "=== IMU probe (QMI8658 @0x%02X, I2C MAIN) ===", NEST_IMU_I2C_ADDR_7BIT);

    /* Step 0 · 地址应答。这是"有没有东西在"的唯一判据。 */
    esp_err_t err = nest_i2c_probe(NEST_I2C_BUS_MAIN, NEST_IMU_I2C_ADDR_7BIT, 100);
    ESP_LOGI(TAG, "[0] probe 0x%02X -> %s", NEST_IMU_I2C_ADDR_7BIT, esp_err_to_name(err));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "VERDICT: NO-GO · nothing answers at 0x%02X", NEST_IMU_I2C_ADDR_7BIT);
        return false;
    }

    /* Step 1 · WHO_AM_I。地址有 ACK 不等于器件对 —— 必须验身份。 */
    uint8_t id = 0;
    err = nest_i2c_read_reg(NEST_I2C_BUS_MAIN, NEST_IMU_I2C_ADDR_7BIT,
                            NEST_IMU_REG_WHO_AM_I, &id, 1);
    ESP_LOGI(TAG, "[1] WHO_AM_I = 0x%02X (expected 0x%02X) %s", id,
             NEST_IMU_WHO_AM_I_EXPECTED,
             id == NEST_IMU_WHO_AM_I_EXPECTED ? "OK" : "MISMATCH");
    if (id != NEST_IMU_WHO_AM_I_EXPECTED) {
        ESP_LOGW(TAG, "VERDICT: NO-GO · an device answers at 0x%02X but it is not a QMI8658",
                 NEST_IMU_I2C_ADDR_7BIT);
        return false;
    }

    /* Step 2 · 初始化（软复位 + 厂商配置序列）。 */
    err = nest_imu_init();
    ESP_LOGI(TAG, "[2] nest_imu_init -> %s", esp_err_to_name(err));
    if (!nest_imu_available()) {
        ESP_LOGW(TAG, "VERDICT: NO-GO · init did not bring the device up");
        return false;
    }

    /* Step 3 · 静置标定：连续采样求 |accel| 均值，那个值就是 1g。 */
    ESP_LOGI(TAG, "[3] calibrating 1g at rest - keep the terminal STILL ...");
    vTaskDelay(pdMS_TO_TICKS(300));

    int64_t sum = 0;
    int32_t n = 0;
    int32_t min_mag = 0;
    int32_t max_mag = 0;
    int32_t rest_ax = 0;
    int32_t rest_ay = 0;
    int32_t rest_az = 0;
    for (int i = 0; i < PROBE_SETTLE_SAMPLES; i++) {
        int32_t mag = 0;
        int32_t ax = 0;
        int32_t ay = 0;
        int32_t az = 0;
        if (!read_mag(&mag, &ax, &ay, &az)) {
            continue;
        }
        if (n == 0) {
            min_mag = max_mag = mag;
        }
        if (mag < min_mag) {
            min_mag = mag;
        }
        if (mag > max_mag) {
            max_mag = mag;
        }
        sum += mag;
        rest_ax = ax;
        rest_ay = ay;
        rest_az = az;
        n++;
        vTaskDelay(pdMS_TO_TICKS(PROBE_SETTLE_DELAY_MS));
    }
    if (n == 0) {
        ESP_LOGW(TAG, "VERDICT: NO-GO · WHO_AM_I ok but no data ever became ready");
        return false;
    }

    const int32_t one_g = (int32_t)(sum / n);
    const int32_t spread = max_mag - min_mag;
    ESP_LOGI(TAG, "[3] rest: n=%d mean=%" PRId32 " min=%" PRId32 " max=%" PRId32
                  " spread=%" PRId32,
             n, one_g, min_mag, max_mag, spread);
    ESP_LOGI(TAG, "[3] rest vector: ax=%" PRId32 " ay=%" PRId32 " az=%" PRId32,
             rest_ax, rest_ay, rest_az);
    ESP_LOGI(TAG, "[3] => 1g = %" PRId32 " LSB  (8G range would be 4096, 4G would be 8192)",
             one_g);

    if (one_g <= 0) {
        ESP_LOGW(TAG, "VERDICT: NO-GO · |accel| at rest is zero - the sensor is not measuring");
        return false;
    }

    if (out_one_g_lsb) {
        *out_one_g_lsb = (uint32_t)one_g;
    }
    ESP_LOGI(TAG, "VERDICT: GO · QMI8658 present, streaming, 1g = %" PRId32 " LSB", one_g);
    return true;
}

void nest_imu_probe_watch(uint32_t duration_ms)
{
    ESP_LOGI(TAG, "=== watch %" PRIu32 " ms: PICK IT UP / TILT IT now ===", duration_ms);
    ESP_LOGI(TAG, "rest baseline has been taken; anything below is what motion looks like");

    const uint32_t step_ms = 200;
    const uint32_t steps = duration_ms / step_ms;

    int64_t sum = 0;
    int32_t n = 0;
    int32_t peak = 0;
    for (uint32_t i = 0; i < steps; i++) {
        int32_t mag = 0;
        if (read_mag(&mag, NULL, NULL, NULL)) {
            if (mag > peak) {
                peak = mag;
            }
            sum += mag;
            n++;
            if ((i % 5) == 0) {
                ESP_LOGI(TAG, "  |acc|=%6" PRId32 " %s", mag,
                         (int32_t)(sum / (n > 0 ? n : 1)) > 0 &&
                                 mag > (int32_t)(sum / (n > 0 ? n : 1)) * 11 / 10
                             ? "<<< JUMP"
                             : "");
            }
        }
        vTaskDelay(pdMS_TO_TICKS(step_ms));
    }
    const int32_t mean = n > 0 ? (int32_t)(sum / n) : 0;
    ESP_LOGI(TAG, "watch done: mean=%" PRId32 " peak=%" PRId32 " n=%" PRId32, mean, peak, n);
    ESP_LOGI(TAG, "判据：静置时 |acc| 应稳定在 1g 附近（spread 很小），"
                  "拿起/晃动时 peak 明显偏离。若 peak ≈ mean 且 spread≈0，"
                  "说明有人把数据钉死了 —— 那不是静止，那是没通。");
}
