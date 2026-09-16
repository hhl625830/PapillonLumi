#include "papillon_persistence.h"

#include <stdbool.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "nvs.h"
#include "papillon_flash_guard.h"
#include "papillon_pm.h"
#include "papillon_sensor.h"

#define CALIBRATION_NVS_NAMESPACE "papillon"
#define CALIBRATION_NVS_TEMP_KEY "temp_off"
#define CALIBRATION_NVS_HUM_KEY "hum_off"
#define CALIBRATION_NVS_TEMP_WARN_KEY "temp_warn_c"
#define CALIBRATION_NVS_HUM_WARN_KEY "hum_warn_pct"
#define PERSISTENCE_DEBOUNCE_US (2LL * 1000LL * 1000LL)
#define PERSISTENCE_POLL_MS 500

static const char *TAG = "papillon_persist";
static bool s_dirty;
static int64_t s_dirty_since_us;
static portMUX_TYPE s_mux;

static void persistence_task(void *arg);

static esp_err_t save_calibration(void)
{
    papillon_sensor_calibration_t c;
    papillon_sensor_get_calibration(&c);

    nvs_handle_t handle;
    esp_err_t ret = nvs_open(CALIBRATION_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (ret != ESP_OK) return ret;

    ret = nvs_set_i16(handle, CALIBRATION_NVS_TEMP_KEY, c.temperature_offset_x100);
    if (ret == ESP_OK) ret = nvs_set_i16(handle, CALIBRATION_NVS_HUM_KEY, c.humidity_offset_x100);
    if (ret == ESP_OK) ret = nvs_set_u8(handle, CALIBRATION_NVS_TEMP_WARN_KEY, c.temperature_warn_c);
    if (ret == ESP_OK) ret = nvs_set_u8(handle, CALIBRATION_NVS_HUM_WARN_KEY, c.humidity_warn_pct);
    if (ret == ESP_OK) ret = nvs_commit(handle);
    nvs_close(handle);

    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "calibration saved: temp=%+.2f C hum=%+.2f %%RH warn=%u/%u",
                 (float)c.temperature_offset_x100 / 100.0f,
                 (float)c.humidity_offset_x100 / 100.0f,
                 (unsigned)c.temperature_warn_c, (unsigned)c.humidity_warn_pct);
    } else {
        ESP_LOGE(TAG, "save calibration failed: %s", esp_err_to_name(ret));
    }
    return ret;
}

esp_err_t papillon_persistence_init(void)
{
    portMUX_INITIALIZE(&s_mux);
    return ESP_OK;
}

static esp_err_t load_calibration(void)
{
    esp_err_t guard_ret = papillon_flash_guard_acquire(portMAX_DELAY);
    if (guard_ret != ESP_OK) return guard_ret;

    nvs_handle_t handle;
    esp_err_t ret = nvs_open(CALIBRATION_NVS_NAMESPACE, NVS_READONLY, &handle);
    if (ret == ESP_ERR_NVS_NOT_FOUND) {
        papillon_flash_guard_release();
        ESP_LOGI(TAG, "no saved calibration, use defaults");
        return ESP_OK;
    }
    if (ret != ESP_OK) {
        papillon_flash_guard_release();
        return ret;
    }

    papillon_sensor_calibration_t c;
    papillon_sensor_get_calibration(&c);
    int16_t i16;
    uint8_t u8;

    ret = nvs_get_i16(handle, CALIBRATION_NVS_TEMP_KEY, &i16);
    if (ret == ESP_OK) c.temperature_offset_x100 = i16;
    ret = nvs_get_i16(handle, CALIBRATION_NVS_HUM_KEY, &i16);
    if (ret == ESP_OK) c.humidity_offset_x100 = i16;
    ret = nvs_get_u8(handle, CALIBRATION_NVS_TEMP_WARN_KEY, &u8);
    if (ret == ESP_OK && u8 <= 100) c.temperature_warn_c = u8;
    ret = nvs_get_u8(handle, CALIBRATION_NVS_HUM_WARN_KEY, &u8);
    if (ret == ESP_OK && u8 <= 100) c.humidity_warn_pct = u8;
    nvs_close(handle);
    papillon_flash_guard_release();

    /* Set through the public sensor API so all future calibration changes
     * preserve the sensor module's synchronization and derived values. */
    papillon_sensor_set_temperature_offset_x100(c.temperature_offset_x100);
    papillon_sensor_set_humidity_offset_x100(c.humidity_offset_x100);
    papillon_sensor_set_temperature_warn_c(c.temperature_warn_c);
    papillon_sensor_set_humidity_warn_pct(c.humidity_warn_pct);

    ESP_LOGI(TAG, "calibration loaded: temp=%+.2f C hum=%+.2f %%RH warn=%u/%u",
             (float)c.temperature_offset_x100 / 100.0f,
             (float)c.humidity_offset_x100 / 100.0f,
             (unsigned)c.temperature_warn_c, (unsigned)c.humidity_warn_pct);
    return ESP_OK;
}

esp_err_t papillon_persistence_start(TaskHandle_t *task_handle)
{
    if (!task_handle) return ESP_ERR_INVALID_ARG;
    esp_err_t ret = load_calibration();
    if (ret != ESP_OK) return ret;

    BaseType_t rc = xTaskCreate(persistence_task, "persist", 2048, NULL, 2, task_handle);
    return rc == pdTRUE ? ESP_OK : ESP_ERR_NO_MEM;
}

void papillon_persistence_mark_dirty(void)
{
    taskENTER_CRITICAL(&s_mux);
    s_dirty = true;
    s_dirty_since_us = esp_timer_get_time();
    taskEXIT_CRITICAL(&s_mux);
}

static void persistence_task(void *arg)
{
    (void)arg;
    /* Self-register: see app_main.c::register_with_task_wdt() for why a
     * centralised esp_task_wdt_add() loses the race against this task. */
    if (esp_task_wdt_add(NULL) != ESP_OK) {
        ESP_LOGW(TAG, "task watchdog registration failed");
    }
    while (true) {
        esp_task_wdt_reset();

        taskENTER_CRITICAL(&s_mux);
        bool dirty = s_dirty;
        int64_t dirty_since = s_dirty_since_us;
        taskEXIT_CRITICAL(&s_mux);

        if (dirty && dirty_since != 0 &&
            (esp_timer_get_time() - dirty_since) >= PERSISTENCE_DEBOUNCE_US) {
            esp_err_t guard_ret = papillon_flash_guard_acquire(pdMS_TO_TICKS(1000));
            esp_err_t save_ret = guard_ret;
            if (guard_ret == ESP_OK) {
                papillon_pm_flash_acquire();
                save_ret = save_calibration();
                papillon_pm_flash_release();
                papillon_flash_guard_release();
            }

            taskENTER_CRITICAL(&s_mux);
            if (save_ret == ESP_OK) {
                if (s_dirty_since_us == dirty_since) {
                    s_dirty = false;
                    s_dirty_since_us = 0;
                }
            } else {
                s_dirty_since_us = esp_timer_get_time();
            }
            taskEXIT_CRITICAL(&s_mux);
        }

        vTaskDelay(pdMS_TO_TICKS(PERSISTENCE_POLL_MS));
    }
}
