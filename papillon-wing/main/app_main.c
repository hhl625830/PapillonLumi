#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "blue_leds.h"
#include "butterfly_leds.h"
#include "esp_bit_defs.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "hdc1080.h"
#include "nvs.h"
#include "papillon_battery.h"
#include "papillon_ble.h"
#include "papillon_effects.h"
#include "papillon_flash_guard.h"
#include "papillon_events.h"
#include "papillon_ota.h"
#include "papillon_pm.h"
#include "papillon_state.h"
#include "papillon_wifi.h"
#include "sdkconfig.h"

#define LOOP_TICK_MS 50
#define SENSOR_INTERVAL_MS 2000
#define STATUS_INTERVAL_MS 2000
#define IDLE_DEFAULT_TIMEOUT_MS (5u * 60u * 1000u)

#define STATUS_FLAG_SENSOR_AVAILABLE BIT0
#define STATUS_FLAG_SENSOR_READ_OK BIT1
#define STATUS_FLAG_BLE_CONNECTED BIT2
#define STATUS_FLAG_NOTIFY_ENABLED BIT3
#define STATUS_FLAG_SENSOR_FILTER_READY BIT4
#define STATUS_FLAG_TEMPERATURE_WARNING BIT5
#define STATUS_FLAG_HUMIDITY_WARNING BIT6

/* How long a command may wait for a slot in the command queue before it is
 * refused. Long enough to ride out a burst of ESP-NOW group frames, short
 * enough to stay inside one BLE connection event so the NimBLE host task is
 * never blocked for long. */
#define COMMAND_QUEUE_SEND_TIMEOUT_MS 20
#define COMMAND_QUEUE_RECV_TIMEOUT_MS 1000

/* The battery Kconfig options are hidden behind PAPILLON_BATTERY_ENABLE, so no
 * macro exists on boards without a divider. Fall back to a floor that can
 * never block an update. */
#ifndef CONFIG_PAPILLON_BATTERY_OTA_MIN_PERCENT
#define CONFIG_PAPILLON_BATTERY_OTA_MIN_PERCENT 0
#endif

#define SENSOR_RAW_READ_COUNT 3
#define SENSOR_TEMPERATURE_MAX_STEP_C 0.80f
#define SENSOR_HUMIDITY_MAX_STEP_PERCENT 3.00f
#define SENSOR_MIN_TEMPERATURE_C -40.0f
#define SENSOR_MAX_TEMPERATURE_C 125.0f
#define SENSOR_MIN_HUMIDITY_PERCENT 0.0f
#define SENSOR_MAX_HUMIDITY_PERCENT 100.0f
#define SENSOR_TEMPERATURE_KALMAN_Q 0.02f
#define SENSOR_TEMPERATURE_KALMAN_R 0.64f
#define SENSOR_HUMIDITY_KALMAN_Q 0.20f
#define SENSOR_HUMIDITY_KALMAN_R 16.0f

#define CALIBRATION_NVS_NAMESPACE "papillon"
#define CALIBRATION_NVS_TEMP_KEY "temp_off"
#define CALIBRATION_NVS_HUM_KEY "hum_off"
#define CALIBRATION_NVS_TEMP_WARN_KEY "temp_warn_c"
#define CALIBRATION_NVS_HUM_WARN_KEY "hum_warn_pct"

typedef struct {
    bool initialized;
    float estimate;
    float covariance;
    float process_noise;
    float measurement_noise;
} kalman_filter_t;

static const char *TAG = "papillon_app";

static void cmd_task(void *arg);
static void render_task(void *arg);
static void sensor_task(void *arg);
static void notify_task(void *arg);
static void idle_task(void *arg);
static void ota_task(void *arg);
static void boot_validation_task(void *arg);

/* Task handles are kept for two reasons: the watchdog watches the periodic
 * tasks, and the idle task reports stack headroom so the estimated stack
 * sizes can be verified against a soak run instead of trusted blindly. */
static TaskHandle_t s_cmd_task_handle;
static TaskHandle_t s_render_task_handle;
static TaskHandle_t s_sensor_task_handle;
static TaskHandle_t s_notify_task_handle;
static TaskHandle_t s_persist_task_handle;
static TaskHandle_t s_idle_task_handle;
static TaskHandle_t s_boot_validation_task_handle;

/* How often the idle task dumps stack/heap headroom. Long enough to keep the
 * log readable, short enough to surface a slow leak inside one test run. */
#define STACK_REPORT_INTERVAL_MS (60u * 1000u)
#define BOOT_VALIDATION_DELAY_MS (20u * 1000u)

/* System-wide event group. OTA raises SYS_EVT_OTA_BUSY for the entire upgrade
 * so that tasks touching the SPI flash can stay out of its way. */
#define SYS_EVT_OTA_BUSY BIT0

static EventGroupHandle_t s_sys_events;
static QueueHandle_t s_command_queue;

static void check_sun_effect_timeout(void);

/* The following state variables are declared without `static` so that
 * papillon_state.c and papillon_effects.c can read them across the
 * protocol/domain boundary. Every external consumer must go through
 * papillon_state_snapshot() or the renderer API — do not access these
 * from new code. */
papillon_ble_mode_t s_mode = PAPILLON_BLE_MODE_DEFAULT;
rgb_t s_color = { .r = 255, .g = 255, .b = 255 };
uint8_t s_brightness = 255;
static uint32_t s_idle_elapsed_ms;
static int64_t s_last_command_received_us;
/* Persistence dirty flag: written by cmd_task (calibration changes), read +
 * cleared by persistence_task. Protected by a spinlock so a save that succeeds
 * cannot clobber a dirty mark raised by the command task *during* the save —
 * without the lock, the clear-after-save would silently lose that update. */
static bool s_persistence_dirty;
static int64_t s_persistence_dirty_since_us;
static portMUX_TYPE s_persistence_mux = portMUX_INITIALIZER_UNLOCKED;
static bool s_ota_in_progress;
/* Bitfield reported to the phone via the status packet (PAPILLON_BLE_WIFI_STATUS_*).
 * Non-static so papillon_state_snapshot() can read it. Tells the user whether the
 * butterfly's network was configured successfully without reading the serial log. */
uint8_t s_wifi_status = 0;
static bool s_sensor_available;
static bool s_sensor_read_ok;
static bool s_sensor_filter_ready;
static hdc1080_sample_t s_sensor_raw_sample;
static hdc1080_sample_t s_sensor_sample;
static hdc1080_sample_t s_sensor_calibrated_sample;
int16_t s_temperature_offset_x100;
int16_t s_humidity_offset_x100;
static uint8_t s_temperature_warn_c = CONFIG_PAPILLON_TEMPERATURE_WARN_C;
static uint8_t s_humidity_warn_pct = CONFIG_PAPILLON_HUMIDITY_WARN_PERCENT;
static kalman_filter_t s_temperature_filter = {
    .process_noise = SENSOR_TEMPERATURE_KALMAN_Q,
    .measurement_noise = SENSOR_TEMPERATURE_KALMAN_R,
};
static kalman_filter_t s_humidity_filter = {
    .process_noise = SENSOR_HUMIDITY_KALMAN_Q,
    .measurement_noise = SENSOR_HUMIDITY_KALMAN_R,
};

static esp_err_t load_calibration_offsets(void)
{
    esp_err_t guard_ret = papillon_flash_guard_acquire(portMAX_DELAY);
    if (guard_ret != ESP_OK) {
        ESP_LOGE(TAG, "acquire flash guard failed: %s", esp_err_to_name(guard_ret));
        return guard_ret;
    }

    nvs_handle_t handle;
    esp_err_t ret = nvs_open(CALIBRATION_NVS_NAMESPACE, NVS_READONLY, &handle);
    if (ret == ESP_ERR_NVS_NOT_FOUND) {
        papillon_flash_guard_release();
        ESP_LOGI(TAG, "no saved calibration offsets, use defaults");
        return ESP_OK;
    }
    if (ret != ESP_OK) {
        papillon_flash_guard_release();
        ESP_LOGE(TAG, "open calibration NVS failed: %s", esp_err_to_name(ret));
        return ret;
    }

    int16_t temperature_offset = 0;
    int16_t humidity_offset = 0;

    ret = nvs_get_i16(handle, CALIBRATION_NVS_TEMP_KEY, &temperature_offset);
    if (ret == ESP_OK) {
        s_temperature_offset_x100 = temperature_offset;
    } else if (ret != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "read temperature offset failed: %s", esp_err_to_name(ret));
    }

    ret = nvs_get_i16(handle, CALIBRATION_NVS_HUM_KEY, &humidity_offset);
    if (ret == ESP_OK) {
        s_humidity_offset_x100 = humidity_offset;
    } else if (ret != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "read humidity offset failed: %s", esp_err_to_name(ret));
    }

    uint8_t temperature_warn = 0;
    ret = nvs_get_u8(handle, CALIBRATION_NVS_TEMP_WARN_KEY, &temperature_warn);
    if (ret == ESP_OK && temperature_warn <= 100) {
        s_temperature_warn_c = temperature_warn;
    } else if (ret != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "read temperature warn failed: %s", esp_err_to_name(ret));
    }

    uint8_t humidity_warn = 0;
    ret = nvs_get_u8(handle, CALIBRATION_NVS_HUM_WARN_KEY, &humidity_warn);
    if (ret == ESP_OK && humidity_warn <= 100) {
        s_humidity_warn_pct = humidity_warn;
    } else if (ret != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "read humidity warn failed: %s", esp_err_to_name(ret));
    }

    nvs_close(handle);
    papillon_flash_guard_release();

    ESP_LOGI(TAG,
             "calibration loaded: temperature_offset=%+.2f C humidity_offset=%+.2f %%RH temp_warn=%u C hum_warn=%u %%RH",
             (float)s_temperature_offset_x100 / 100.0f, (float)s_humidity_offset_x100 / 100.0f,
             (unsigned)s_temperature_warn_c, (unsigned)s_humidity_warn_pct);
    return ESP_OK;
}

/* save_calibration_offsets writes all 4 keys (temp/hum offsets and warn
 * thresholds) in one commit, so it is reused for both calibration and
 * threshold paths from the persistence task. */

static esp_err_t save_calibration_offsets(void)
{
    nvs_handle_t handle;
    ESP_RETURN_ON_ERROR(nvs_open(CALIBRATION_NVS_NAMESPACE, NVS_READWRITE, &handle), TAG,
                        "open calibration NVS failed");

    esp_err_t ret = nvs_set_i16(handle, CALIBRATION_NVS_TEMP_KEY, s_temperature_offset_x100);
    if (ret == ESP_OK) {
        ret = nvs_set_i16(handle, CALIBRATION_NVS_HUM_KEY, s_humidity_offset_x100);
    }
    if (ret == ESP_OK) {
        ret = nvs_set_u8(handle, CALIBRATION_NVS_TEMP_WARN_KEY, s_temperature_warn_c);
    }
    if (ret == ESP_OK) {
        ret = nvs_set_u8(handle, CALIBRATION_NVS_HUM_WARN_KEY, s_humidity_warn_pct);
    }
    if (ret == ESP_OK) {
        ret = nvs_commit(handle);
    }

    nvs_close(handle);

    if (ret == ESP_OK) {
        ESP_LOGI(TAG,
                 "calibration saved: temperature_offset=%+.2f C humidity_offset=%+.2f %%RH temp_warn=%u C hum_warn=%u %%RH",
                 (float)s_temperature_offset_x100 / 100.0f, (float)s_humidity_offset_x100 / 100.0f,
                 (unsigned)s_temperature_warn_c, (unsigned)s_humidity_warn_pct);
    } else {
        ESP_LOGE(TAG, "save calibration failed: %s", esp_err_to_name(ret));
    }

    return ret;
}

/* Persistence task: coalesces NVS writes through a dirty flag + debounce.
 * Runs at low priority so it never stalls BLE or LED paths. */
#define PERSISTENCE_DEBOUNCE_US (2LL * 1000LL * 1000LL)
#define PERSISTENCE_POLL_MS 500

/* Mark calibration state as changed so the persistence task will flush it to
 * NVS after the debounce window. Called from the command task; the spinlock
 * makes the mark visible to the persistence task atomically. */
static void mark_persistence_dirty(void)
{
    taskENTER_CRITICAL(&s_persistence_mux);
    s_persistence_dirty = true;
    s_persistence_dirty_since_us = esp_timer_get_time();
    taskEXIT_CRITICAL(&s_persistence_mux);
}

static void persistence_task(void *arg)
{
    (void)arg;
    while (true) {
        esp_task_wdt_reset();

        /* An OTA in progress owns the SPI flash while it streams the image into
         * the app slot. Committing NVS underneath it would contend for the same
         * bus — and an NVS commit disables the cache and non-IRAM interrupts
         * for the duration of the write. Hold the dirty flag and retry once the
         * upgrade is finished; nothing is lost because the flag stays set. */
        if (s_sys_events != NULL && (xEventGroupGetBits(s_sys_events) & SYS_EVT_OTA_BUSY) != 0) {
            vTaskDelay(pdMS_TO_TICKS(PERSISTENCE_POLL_MS));
            continue;
        }

        /* Snapshot the dirty state under the lock so a save that succeeds
         * cannot clobber a mark raised by the command task during the save. */
        taskENTER_CRITICAL(&s_persistence_mux);
        bool dirty = s_persistence_dirty;
        int64_t dirty_since = s_persistence_dirty_since_us;
        taskEXIT_CRITICAL(&s_persistence_mux);

        if (dirty) {
            int64_t now_us = esp_timer_get_time();
            if (dirty_since == 0) {
                taskENTER_CRITICAL(&s_persistence_mux);
                if (s_persistence_dirty) {
                    s_persistence_dirty_since_us = now_us;
                }
                taskEXIT_CRITICAL(&s_persistence_mux);
            } else if ((now_us - dirty_since) >= PERSISTENCE_DEBOUNCE_US) {
                /* Single commit covers all 4 keys: temp/hum offsets +
                 * temp/hum warn thresholds. Hold the flash lock across the
                 * write: an NVS commit disables the cache, and it must not
                 * happen while the chip is asleep or mid frequency change. */
                esp_err_t guard_ret = papillon_flash_guard_acquire(pdMS_TO_TICKS(1000));
                esp_err_t save_ret = guard_ret;
                if (guard_ret == ESP_OK) {
                    papillon_pm_flash_acquire();
                    save_ret = save_calibration_offsets();
                    papillon_pm_flash_release();
                    papillon_flash_guard_release();
                }

                taskENTER_CRITICAL(&s_persistence_mux);
                if (save_ret == ESP_OK) {
                    /* Only clear if no new mark landed during the save
                     * (dirty_since unchanged). A new mark means the command
                     * task wrote calibration while we were flushing — keep
                     * dirty so the next cycle picks it up. */
                    if (s_persistence_dirty_since_us == dirty_since) {
                        s_persistence_dirty = false;
                        s_persistence_dirty_since_us = 0;
                    }
                } else {
                    /* Failure: keep dirty, retry next cycle. */
                    s_persistence_dirty_since_us = now_us;
                }
                taskEXIT_CRITICAL(&s_persistence_mux);
            }
        } else {
            taskENTER_CRITICAL(&s_persistence_mux);
            s_persistence_dirty_since_us = 0;
            taskEXIT_CRITICAL(&s_persistence_mux);
        }
        vTaskDelay(pdMS_TO_TICKS(PERSISTENCE_POLL_MS));
    }
}

static float abs_float(float value)
{
    return value < 0.0f ? -value : value;
}

static float clamp_float(float value, float min_value, float max_value)
{
    if (value < min_value) {
        return min_value;
    }
    if (value > max_value) {
        return max_value;
    }
    return value;
}

static float limit_step(float previous, float next, float max_step)
{
    float delta = next - previous;

    if (delta > max_step) {
        return previous + max_step;
    }
    if (delta < -max_step) {
        return previous - max_step;
    }
    return next;
}

static float median3(float a, float b, float c)
{
    float tmp;

    if (a > b) {
        tmp = a;
        a = b;
        b = tmp;
    }
    if (b > c) {
        tmp = b;
        b = c;
        c = tmp;
    }
    if (a > b) {
        tmp = a;
        a = b;
        b = tmp;
    }

    return b;
}

static bool sensor_sample_in_range(const hdc1080_sample_t *sample)
{
    return sample->temperature_c >= SENSOR_MIN_TEMPERATURE_C &&
           sample->temperature_c <= SENSOR_MAX_TEMPERATURE_C &&
           sample->humidity_percent >= SENSOR_MIN_HUMIDITY_PERCENT &&
           sample->humidity_percent <= SENSOR_MAX_HUMIDITY_PERCENT;
}

static float kalman_filter_update(kalman_filter_t *filter, float measurement)
{
    if (!filter->initialized) {
        filter->estimate = measurement;
        filter->covariance = 1.0f;
        filter->initialized = true;
        return filter->estimate;
    }

    filter->covariance += filter->process_noise;
    float gain = filter->covariance / (filter->covariance + filter->measurement_noise);
    filter->estimate += gain * (measurement - filter->estimate);
    filter->covariance = (1.0f - gain) * filter->covariance;

    return filter->estimate;
}

static esp_err_t read_sensor_raw_sample(hdc1080_sample_t *raw_sample)
{
    hdc1080_sample_t samples[SENSOR_RAW_READ_COUNT] = { 0 };
    size_t sample_count = 0;
    esp_err_t last_error = ESP_FAIL;

    for (size_t i = 0; i < SENSOR_RAW_READ_COUNT; ++i) {
        hdc1080_sample_t sample = { 0 };
        esp_err_t ret = hdc1080_read(&sample);
        if (ret != ESP_OK) {
            last_error = ret;
            continue;
        }

        if (!sensor_sample_in_range(&sample)) {
            ESP_LOGW(TAG, "ignore out-of-range HDC1080 sample: temperature=%.2f C humidity=%.2f %%RH",
                     sample.temperature_c, sample.humidity_percent);
            last_error = ESP_ERR_INVALID_RESPONSE;
            continue;
        }

        samples[sample_count++] = sample;
    }

    if (sample_count == 0) {
        return last_error;
    }

    if (sample_count == 1) {
        *raw_sample = samples[0];
        return ESP_OK;
    }

    if (sample_count == 2) {
        raw_sample->temperature_c = (samples[0].temperature_c + samples[1].temperature_c) / 2.0f;
        raw_sample->humidity_percent = (samples[0].humidity_percent + samples[1].humidity_percent) / 2.0f;
        return ESP_OK;
    }

    raw_sample->temperature_c = median3(samples[0].temperature_c, samples[1].temperature_c, samples[2].temperature_c);
    raw_sample->humidity_percent =
        median3(samples[0].humidity_percent, samples[1].humidity_percent, samples[2].humidity_percent);
    return ESP_OK;
}

static void update_sensor_filter(const hdc1080_sample_t *raw_sample)
{
    s_sensor_raw_sample = *raw_sample;

    if (!s_sensor_filter_ready) {
        s_sensor_sample.temperature_c = kalman_filter_update(&s_temperature_filter, raw_sample->temperature_c);
        s_sensor_sample.humidity_percent = kalman_filter_update(&s_humidity_filter, raw_sample->humidity_percent);
        s_sensor_filter_ready = true;
        return;
    }

    float filtered_temperature = kalman_filter_update(&s_temperature_filter, raw_sample->temperature_c);
    float filtered_humidity = kalman_filter_update(&s_humidity_filter, raw_sample->humidity_percent);

    s_sensor_sample.temperature_c =
        limit_step(s_sensor_sample.temperature_c, filtered_temperature, SENSOR_TEMPERATURE_MAX_STEP_C);
    s_sensor_sample.humidity_percent =
        limit_step(s_sensor_sample.humidity_percent, filtered_humidity, SENSOR_HUMIDITY_MAX_STEP_PERCENT);

    s_sensor_sample.temperature_c =
        clamp_float(s_sensor_sample.temperature_c, SENSOR_MIN_TEMPERATURE_C, SENSOR_MAX_TEMPERATURE_C);
    s_sensor_sample.humidity_percent =
        clamp_float(s_sensor_sample.humidity_percent, SENSOR_MIN_HUMIDITY_PERCENT, SENSOR_MAX_HUMIDITY_PERCENT);
}

static void update_sensor_calibrated_sample(void)
{
    if (!s_sensor_filter_ready) {
        return;
    }

    s_sensor_calibrated_sample.temperature_c =
        s_sensor_sample.temperature_c + (float)s_temperature_offset_x100 / 100.0f;
    s_sensor_calibrated_sample.humidity_percent =
        s_sensor_sample.humidity_percent + (float)s_humidity_offset_x100 / 100.0f;

    s_sensor_calibrated_sample.temperature_c =
        clamp_float(s_sensor_calibrated_sample.temperature_c, SENSOR_MIN_TEMPERATURE_C, SENSOR_MAX_TEMPERATURE_C);
    s_sensor_calibrated_sample.humidity_percent =
        clamp_float(s_sensor_calibrated_sample.humidity_percent, SENSOR_MIN_HUMIDITY_PERCENT, SENSOR_MAX_HUMIDITY_PERCENT);
}

int16_t sample_temperature_x100(void)
{
    if (!s_sensor_filter_ready) {
        return 0;
    }

    float value = s_sensor_calibrated_sample.temperature_c * 100.0f;
    if (value >= 0.0f) {
        value += 0.5f;
    } else {
        value -= 0.5f;
    }
    return (int16_t)value;
}

uint16_t sample_humidity_x100(void)
{
    if (!s_sensor_filter_ready) {
        return 0;
    }

    float value = s_sensor_calibrated_sample.humidity_percent * 100.0f + 0.5f;
    if (value < 0.0f) {
        value = 0.0f;
    }
    if (value > 10000.0f) {
        value = 10000.0f;
    }
    return (uint16_t)value;
}

bool temperature_warning_active(void)
{
    return s_sensor_filter_ready &&
           s_sensor_calibrated_sample.temperature_c >= (float)s_temperature_warn_c;
}

bool humidity_warning_active(void)
{
    return s_sensor_filter_ready &&
           s_sensor_calibrated_sample.humidity_percent >= (float)s_humidity_warn_pct;
}

uint8_t status_flags(void)
{
    uint8_t flags = 0;

    if (s_sensor_available) {
        flags |= STATUS_FLAG_SENSOR_AVAILABLE;
    }
    if (s_sensor_read_ok) {
        flags |= STATUS_FLAG_SENSOR_READ_OK;
    }
    if (papillon_ble_is_connected()) {
        flags |= STATUS_FLAG_BLE_CONNECTED;
    }
    if (papillon_ble_is_notify_enabled()) {
        flags |= STATUS_FLAG_NOTIFY_ENABLED;
    }
    if (s_sensor_filter_ready) {
        flags |= STATUS_FLAG_SENSOR_FILTER_READY;
    }
    if (temperature_warning_active()) {
        flags |= STATUS_FLAG_TEMPERATURE_WARNING;
    }
    if (humidity_warning_active()) {
        flags |= STATUS_FLAG_HUMIDITY_WARNING;
    }

    return flags;
}

static void notify_status(void)
{
    papillon_ble_status_t status = papillon_state_snapshot();
    esp_err_t ret = papillon_ble_notify_status(&status);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "BLE status notify failed: %s", esp_err_to_name(ret));
    }
    esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_STATUS_NOTIFY_DUE, NULL, 0, 0);
}

/* Invoked by the BLE layer the moment a complete Wi-Fi credential blob has been
 * received over BLE. Flags the result so the phone can show "网络已配置" (or an
 * error) immediately, without waiting for the OTA to actually start. */
static void wifi_cred_received_cb(bool received_ok, void *ctx)
{
    (void)ctx;

    if (received_ok) {
        s_wifi_status |= PAPILLON_BLE_WIFI_STATUS_CRED_RECEIVED;
        ESP_LOGI(TAG, "Wi-Fi credentials received OK — flagging for phone");
    } else {
        s_wifi_status |= PAPILLON_BLE_WIFI_STATUS_ERROR;
        ESP_LOGW(TAG, "Wi-Fi credentials malformed — flagging error for phone");
    }
    notify_status();
}

static void print_status(void)
{
    /* Decode the env-alert bitfield from the renderer instead of reaching into
     * its private alert state (which now lives in papillon_effects.c). */
    uint8_t alert = env_alert_flags();
    bool temp_alert = (alert & PAPILLON_ENV_ALERT_FLAG_TEMPERATURE_ACTIVE) != 0;
    bool hum_alert = (alert & PAPILLON_ENV_ALERT_FLAG_HUMIDITY_ACTIVE) != 0;
    bool fast_flash = (alert & PAPILLON_ENV_ALERT_FLAG_FAST_FLASH) != 0;

    if (s_sensor_filter_ready) {
        ESP_LOGD(TAG,
                 "status raw=%.2f C %.2f %%RH filtered=%.2f C %.2f %%RH calibrated=%.2f C %.2f %%RH offsets=%+.2f C %+.2f %%RH last_read=%s mode=%u brightness=%u ledA=%u ledB=%u env_warn=temp:%s hum:%s alert=temp:%s hum:%s fast:%s flags=0x%02x",
                 s_sensor_raw_sample.temperature_c, s_sensor_raw_sample.humidity_percent, s_sensor_sample.temperature_c,
                 s_sensor_sample.humidity_percent, s_sensor_calibrated_sample.temperature_c,
                 s_sensor_calibrated_sample.humidity_percent, (float)s_temperature_offset_x100 / 100.0f,
                 (float)s_humidity_offset_x100 / 100.0f, s_sensor_read_ok ? "ok" : "failed",
                 (unsigned)s_mode, (unsigned)s_brightness, (unsigned)s_current_led_a, (unsigned)s_current_led_b,
                 temperature_warning_active() ? "yes" : "no", humidity_warning_active() ? "yes" : "no",
                 temp_alert ? "yes" : "no", hum_alert ? "yes" : "no", fast_flash ? "yes" : "no",
                 (unsigned)status_flags());
    } else {
        ESP_LOGD(TAG,
                 "status sensor=unavailable mode=%u brightness=%u ledA=%u ledB=%u env_warn=temp:%s hum:%s alert=temp:%s hum:%s fast:%s flags=0x%02x",
                 (unsigned)s_mode, (unsigned)s_brightness, (unsigned)s_current_led_a, (unsigned)s_current_led_b,
                 temperature_warning_active() ? "yes" : "no", humidity_warning_active() ? "yes" : "no",
                 temp_alert ? "yes" : "no", hum_alert ? "yes" : "no", fast_flash ? "yes" : "no",
                 (unsigned)status_flags());
    }
}

static void read_sensor(void)
{
    if (!s_sensor_available) {
        s_sensor_read_ok = false;
        return;
    }

    hdc1080_sample_t raw_sample = { 0 };
    esp_err_t ret = read_sensor_raw_sample(&raw_sample);
    if (ret == ESP_OK) {
        s_sensor_read_ok = true;
        update_sensor_filter(&raw_sample);
        update_sensor_calibrated_sample();
        papillon_sensor_ready_t evt = {
            .temperature_c_x100 = sample_temperature_x100(),
            .humidity_percent_x100 = sample_humidity_x100(),
            .filter_ready = s_sensor_filter_ready,
        };
        esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_SENSOR_READY, &evt, sizeof(evt), 0);
        ESP_LOGD(TAG,
                 "HDC1080 raw=%.2f C %.2f %%RH, filtered=%.2f C %.2f %%RH, calibrated=%.2f C %.2f %%RH, delta=%.2f C %.2f %%RH",
                 s_sensor_raw_sample.temperature_c, s_sensor_raw_sample.humidity_percent, s_sensor_sample.temperature_c,
                 s_sensor_sample.humidity_percent, s_sensor_calibrated_sample.temperature_c,
                 s_sensor_calibrated_sample.humidity_percent,
                 abs_float(s_sensor_raw_sample.temperature_c - s_sensor_sample.temperature_c),
                 abs_float(s_sensor_raw_sample.humidity_percent - s_sensor_sample.humidity_percent));
    } else {
        s_sensor_read_ok = false;
        ESP_LOGW(TAG, "HDC1080 read failed: %s, keep last filtered value", esp_err_to_name(ret));
    }
}

static bool planet_mode_for_command(papillon_ble_command_id_t command_id, papillon_ble_mode_t *mode)
{
    if (command_id < PAPILLON_BLE_CMD_PLANET_MERCURY || command_id > PAPILLON_BLE_CMD_PLANET_PLUTO) {
        return false;
    }
    if (mode) {
        *mode = (papillon_ble_mode_t)(PAPILLON_BLE_MODE_PLANET_MERCURY +
                                      (command_id - PAPILLON_BLE_CMD_PLANET_MERCURY));
    }
    return true;
}

static void set_mode(papillon_ble_mode_t mode)
{
    if (s_mode != mode) {
        ESP_LOGI(TAG, "mode changed: %u -> %u", (unsigned)s_mode, (unsigned)mode);
        papillon_mode_changed_t evt = { .mode = (uint8_t)mode };
        esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_MODE_CHANGED, &evt, sizeof(evt), 0);
    }
    s_mode = mode;
    reset_effect_phase();
}

static void handle_command(const papillon_ble_command_t *command)
{
    papillon_ble_ack_status_t ack_status = PAPILLON_BLE_ACK_OK;

    switch (command->id) {
    case PAPILLON_BLE_CMD_OFF:
        set_mode(PAPILLON_BLE_MODE_OFF);
        render_current_mode();
        ESP_LOGI(TAG, "command OFF");
        break;

    case PAPILLON_BLE_CMD_FULL_WHITE:
        s_color = (rgb_t) { .r = 255, .g = 255, .b = 255 };
        set_mode(PAPILLON_BLE_MODE_FULL);
        ESP_LOGI(TAG, "command FULL WHITE");
        break;

    case PAPILLON_BLE_CMD_SCAN:
        set_mode(PAPILLON_BLE_MODE_SCAN);
        ESP_LOGI(TAG, "command SCAN");
        break;

    case PAPILLON_BLE_CMD_RAINBOW:
        set_mode(PAPILLON_BLE_MODE_RAINBOW);
        ESP_LOGI(TAG, "command RAINBOW");
        break;

    case PAPILLON_BLE_CMD_SET_COLOR:
        s_color = (rgb_t) { .r = command->r, .g = command->g, .b = command->b };
        set_mode(PAPILLON_BLE_MODE_FULL);
        {
            papillon_color_changed_t evt = { .r = s_color.r, .g = s_color.g, .b = s_color.b };
            esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_COLOR_CHANGED, &evt, sizeof(evt), 0);
        }
        ESP_LOGI(TAG, "command SET COLOR r=%u g=%u b=%u", command->r, command->g, command->b);
        break;

    case PAPILLON_BLE_CMD_SET_BRIGHTNESS:
        s_brightness = command->brightness;
        {
            papillon_brightness_changed_t evt = { .brightness = s_brightness };
            esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_BRIGHTNESS_CHANGED, &evt, sizeof(evt), 0);
        }
        ESP_LOGI(TAG, "command SET BRIGHTNESS %u", s_brightness);
        break;

    case PAPILLON_BLE_CMD_REQUEST_STATUS:
        ESP_LOGI(TAG, "command REQUEST STATUS");
        break;

    case PAPILLON_BLE_CMD_DEMO:
        set_mode(PAPILLON_BLE_MODE_DEMO);
        ESP_LOGI(TAG, "command DEMO");
        break;

    case PAPILLON_BLE_CMD_DEFAULT:
        set_mode(PAPILLON_BLE_MODE_DEFAULT);
        ESP_LOGI(TAG, "command DEFAULT");
        break;

    case PAPILLON_BLE_CMD_COMPLEMENTARY:
        set_mode(PAPILLON_BLE_MODE_COMPLEMENTARY);
        ESP_LOGI(TAG, "command COMPLEMENTARY");
        break;

    case PAPILLON_BLE_CMD_SUNRISE:
        set_mode(PAPILLON_BLE_MODE_SUNRISE);
        ESP_LOGI(TAG, "command SUNRISE");
        break;

    case PAPILLON_BLE_CMD_SUNSET:
        set_mode(PAPILLON_BLE_MODE_SUNSET);
        ESP_LOGI(TAG, "command SUNSET");
        break;

    case PAPILLON_BLE_CMD_MUSIC_MODE:
        set_mode(PAPILLON_BLE_MODE_MUSIC);
        papillon_effects_set_music_energy(0);
        ESP_LOGI(TAG, "command MUSIC MODE");
        break;

    case PAPILLON_BLE_CMD_MUSIC_ENERGY:
        /* Best-effort stream: refresh the latest energy + timestamp. Time
         * decay in render_music_frame falls back to the floor when the
         * stream stops. Logged at debug level — this fires every ~80 ms. */
        papillon_effects_set_music_energy(command->energy);
        ESP_LOGD(TAG, "music energy %u", (unsigned)command->energy);
        break;

    case PAPILLON_BLE_CMD_WAVE:
        set_mode(PAPILLON_BLE_MODE_WAVE);
        ESP_LOGI(TAG, "command WAVE");
        break;

    case PAPILLON_BLE_CMD_JELLYFISH:
        set_mode(PAPILLON_BLE_MODE_JELLYFISH);
        ESP_LOGI(TAG, "command JELLYFISH");
        break;

    case PAPILLON_BLE_CMD_AURORA:
        set_mode(PAPILLON_BLE_MODE_AURORA);
        ESP_LOGI(TAG, "command AURORA");
        break;

    case PAPILLON_BLE_CMD_METEOR:
        set_mode(PAPILLON_BLE_MODE_METEOR);
        ESP_LOGI(TAG, "command METEOR");
        break;

    case PAPILLON_BLE_CMD_SET_TEMPERATURE_OFFSET:
        s_temperature_offset_x100 = command->value_x100;
        update_sensor_calibrated_sample();
        mark_persistence_dirty();
        {
                papillon_calibration_changed_t evt = {
                    .temperature_offset_x100 = s_temperature_offset_x100,
                    .humidity_offset_x100 = s_humidity_offset_x100,
                    .temperature_warn_c = s_temperature_warn_c,
                    .humidity_warn_pct = s_humidity_warn_pct,
                };
                esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_CALIBRATION_CHANGED, &evt, sizeof(evt), 0);
            }
        ESP_LOGI(TAG, "command SET TEMPERATURE OFFSET %+.2f C", (float)s_temperature_offset_x100 / 100.0f);
        break;

    case PAPILLON_BLE_CMD_SET_HUMIDITY_OFFSET:
        s_humidity_offset_x100 = command->value_x100;
        update_sensor_calibrated_sample();
        mark_persistence_dirty();
        {
                papillon_calibration_changed_t evt = {
                    .temperature_offset_x100 = s_temperature_offset_x100,
                    .humidity_offset_x100 = s_humidity_offset_x100,
                    .temperature_warn_c = s_temperature_warn_c,
                    .humidity_warn_pct = s_humidity_warn_pct,
                };
                esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_CALIBRATION_CHANGED, &evt, sizeof(evt), 0);
            }
        ESP_LOGI(TAG, "command SET HUMIDITY OFFSET %+.2f %%RH", (float)s_humidity_offset_x100 / 100.0f);
        break;

    case PAPILLON_BLE_CMD_SET_TEMPERATURE_COLOR_STOP:
        if (set_env_color_stop(ENV_COLOR_STOP_TEMPERATURE, command->index, command->upper_bound_x100,
                               (rgb_t) { .r = command->r, .g = command->g, .b = command->b })) {
            ESP_LOGI(TAG, "command SET TEMPERATURE COLOR STOP index=%u upper=%+.2f C rgb=%u,%u,%u",
                     command->index, (float)command->upper_bound_x100 / 100.0f, command->r, command->g, command->b);
            render_current_mode();
        } else {
            ack_status = PAPILLON_BLE_ACK_RANGE_ERR;
            ESP_LOGW(TAG, "reject temperature color stop index=%u upper=%+.2f C", command->index,
                     (float)command->upper_bound_x100 / 100.0f);
        }
        break;

    case PAPILLON_BLE_CMD_SET_HUMIDITY_COLOR_STOP:
        if (set_env_color_stop(ENV_COLOR_STOP_HUMIDITY, command->index, command->upper_bound_x100,
                               (rgb_t) { .r = command->r, .g = command->g, .b = command->b })) {
            ESP_LOGI(TAG, "command SET HUMIDITY COLOR STOP index=%u upper=%+.2f %%RH rgb=%u,%u,%u",
                     command->index, (float)command->upper_bound_x100 / 100.0f, command->r, command->g, command->b);
            render_current_mode();
        } else {
            ack_status = PAPILLON_BLE_ACK_RANGE_ERR;
            ESP_LOGW(TAG, "reject humidity color stop index=%u upper=%+.2f %%RH", command->index,
                     (float)command->upper_bound_x100 / 100.0f);
        }
        break;

    case PAPILLON_BLE_CMD_SET_TEMP_WARN_C:
        if (command->brightness > 100) {
            ack_status = PAPILLON_BLE_ACK_RANGE_ERR;
            ESP_LOGW(TAG, "reject temp warn C=%u (> 100)", (unsigned)command->brightness);
            break;
        }
        s_temperature_warn_c = command->brightness;
        mark_persistence_dirty();
        {
            papillon_calibration_changed_t evt = {
                .temperature_offset_x100 = s_temperature_offset_x100,
                .humidity_offset_x100 = s_humidity_offset_x100,
                .temperature_warn_c = s_temperature_warn_c,
                .humidity_warn_pct = s_humidity_warn_pct,
            };
            esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_CALIBRATION_CHANGED, &evt, sizeof(evt), 0);
        }
        ESP_LOGI(TAG, "command SET TEMP WARN %u C", (unsigned)s_temperature_warn_c);
        break;

    case PAPILLON_BLE_CMD_SET_HUM_WARN_PERCENT:
        if (command->brightness > 100) {
            ack_status = PAPILLON_BLE_ACK_RANGE_ERR;
            ESP_LOGW(TAG, "reject hum warn %u %%RH (> 100)", (unsigned)command->brightness);
            break;
        }
        s_humidity_warn_pct = command->brightness;
        mark_persistence_dirty();
        {
            papillon_calibration_changed_t evt = {
                .temperature_offset_x100 = s_temperature_offset_x100,
                .humidity_offset_x100 = s_humidity_offset_x100,
                .temperature_warn_c = s_temperature_warn_c,
                .humidity_warn_pct = s_humidity_warn_pct,
            };
            esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_CALIBRATION_CHANGED, &evt, sizeof(evt), 0);
        }
        ESP_LOGI(TAG, "command SET HUM WARN %u %%RH", (unsigned)s_humidity_warn_pct);
        break;

    case PAPILLON_BLE_CMD_START_OTA:
        ESP_LOGI(TAG, "command START OTA");
        if (s_ota_in_progress) {
            ack_status = PAPILLON_BLE_ACK_NOT_READY;
        } else if (!papillon_ota_configured()) {
            ack_status = PAPILLON_BLE_ACK_NOT_READY;
            ESP_LOGW(TAG, "OTA rejected: PAPILLON_OTA_URL is not configured");
        } else if (!papillon_battery_allows_ota()) {
            /* Power loss while the image is being written bricks the device
             * until it is reflashed over serial, so refuse while the battery
             * is low instead of starting a download we may not finish. An
             * unknown battery (no divider fitted) never blocks an update. */
            ack_status = PAPILLON_BLE_ACK_LOW_BATTERY;
            ESP_LOGW(TAG, "OTA rejected: battery %d%% is below the %d%% floor", papillon_battery_percent(),
                     CONFIG_PAPILLON_BATTERY_OTA_MIN_PERCENT);
        } else {
            s_ota_in_progress = true;
            /* OTA runs on its own large-stack task so the blocking download
             * never stalls the command / render paths. */
            BaseType_t ota_rc = xTaskCreate(ota_task, "ota", 10240, NULL, 3, NULL);
            if (ota_rc != pdTRUE) {
                s_ota_in_progress = false;
                ack_status = PAPILLON_BLE_ACK_NOT_READY;
                ESP_LOGE(TAG, "failed to spawn OTA task");
            }
        }
        break;

    default:
        papillon_ble_mode_t planet_mode;
        if (planet_mode_for_command((papillon_ble_command_id_t)command->id, &planet_mode)) {
            set_mode(planet_mode);
            ESP_LOGI(TAG, "command PLANET mode=%u", (unsigned)planet_mode);
        } else {
            ack_status = PAPILLON_BLE_ACK_INVALID_CMD;
            ESP_LOGW(TAG, "unknown command 0x%02x", command->id);
        }
        break;
    }

    notify_status();

    uint16_t latency_ms = (uint16_t)((esp_timer_get_time() - s_last_command_received_us) / 1000);
    papillon_ble_notify_ack(command->id, ack_status, latency_ms);
}

static bool command_cb(const papillon_ble_command_t *command, void *ctx)
{
    (void)ctx;

    if (!s_command_queue) {
        return false;
    }

    s_last_command_received_us = esp_timer_get_time();
    /* Short bounded wait instead of a blocking send: a burst of ESP-NOW group
     * frames can fill the queue momentarily, and waiting one tick or two lets
     * those commands through instead of refusing them. If it is still full we
     * return false and the BLE layer immediately answers ACK_REJECTED, so the
     * phone is never left waiting for a reply that would never come. */
    if (xQueueSend(s_command_queue, command, pdMS_TO_TICKS(COMMAND_QUEUE_SEND_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGW(TAG, "command queue full, reject command 0x%02x", command->id);
        return false;
    }
    return true;
}

static void update_idle_mode(void)
{
    /* BLE 连接意味着小程序正在使用设备,禁用 idle timeout,避免固件自动切回
     * 呼吸灯与小程序 UI 不同步。仅当手机完全断开后才允许 idle 回退。 */
    if (papillon_ble_is_connected()) {
        s_idle_elapsed_ms = 0;
        return;
    }

    if (s_mode == PAPILLON_BLE_MODE_DEFAULT ||
        s_mode == PAPILLON_BLE_MODE_SUNRISE ||
        s_mode == PAPILLON_BLE_MODE_SUNSET) {
        s_idle_elapsed_ms = 0;
        return;
    }

    if (s_idle_elapsed_ms < IDLE_DEFAULT_TIMEOUT_MS) {
        s_idle_elapsed_ms += LOOP_TICK_MS;
    }

    if (s_idle_elapsed_ms >= IDLE_DEFAULT_TIMEOUT_MS) {
        ESP_LOGI(TAG, "idle timeout reached, enter default breathing mode");
        set_mode(PAPILLON_BLE_MODE_DEFAULT);
        render_current_mode();
        notify_status();
    }
}

static void check_sun_effect_timeout(void)
{
    if (s_mode != PAPILLON_BLE_MODE_SUNRISE && s_mode != PAPILLON_BLE_MODE_SUNSET) {
        return;
    }

    int64_t elapsed_us = esp_timer_get_time() - s_sun_transition_start_us;
    if (elapsed_us < (int64_t)CONFIG_PAPILLON_SUN_DURATION_MS * 1000LL) {
        return;
    }

    ESP_LOGI(TAG, "sun effect finished after %u ms, enter default mode", (unsigned)CONFIG_PAPILLON_SUN_DURATION_MS);
    set_mode(PAPILLON_BLE_MODE_DEFAULT);
    render_current_mode();
    notify_status();
}

/* Phase 2.4 task layout.
 *
 * cmd_task (prio 5)        — owns the command queue; only writer of mode/color/brightness
 * render_task (prio 4)     — drives WS2812 frames; reads state set by cmd_task
 * sensor_task (prio 2)     — HDC1080 reads + filter; posts SENSOR_READY
 * notify_task (prio 2)     — periodic BLE status notify + log print
 * idle_task (prio 1)       — env_alert state machine, idle timeout, blue LED tick
 *
 * Single-core ESP32-C3: cmd_task runs to completion before yielding, so
 * render_task never sees a torn multi-byte write from cmd_task. Worst
 * case is one LOOP_TICK_MS (50ms) of stale read in render, which is
 * imperceptible for the LED frame loop.
 *
 * Inter-task signaling goes through esp_event. The persistence_task
 * remains a separate prio-2 task because NVS writes are bursty. */

static void cmd_task(void *arg)
{
    (void)arg;
    papillon_ble_command_t command = { 0 };

    while (true) {
        if (xQueueReceive(s_command_queue, &command, pdMS_TO_TICKS(COMMAND_QUEUE_RECV_TIMEOUT_MS)) == pdTRUE) {
            esp_task_wdt_reset();
            /* Any incoming command from BLE/ESP-NOW resets the idle timer
             * so the device stays on the user-selected mode while in use. */
            s_idle_elapsed_ms = 0;
            handle_command(&command);
        }
        /* Feed the watchdog while idle in the queue so a peer that stops
         * talking does not trip the 5 s TWDT (and the periodic reset keeps
         * "task not found" out of the log if a stray reset fires here from
         * a hooked callback). */
        esp_task_wdt_reset();
    }
}

static void render_task(void *arg)
{
    (void)arg;
    uint32_t elapsed_ms = 0;

    while (true) {
        esp_task_wdt_reset();
        check_sun_effect_timeout();
        if (elapsed_ms >= frame_interval_ms()) {
            elapsed_ms = 0;
            render_current_mode();
        }
        elapsed_ms += LOOP_TICK_MS;
        vTaskDelay(pdMS_TO_TICKS(LOOP_TICK_MS));
    }
}

static void sensor_task(void *arg)
{
    (void)arg;

    while (true) {
        esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(SENSOR_INTERVAL_MS));
        read_sensor();
        /* Battery sampling is throttled inside the module; this only gives it
         * a cheap place to run on a task that already wakes periodically. */
        papillon_battery_tick();
    }
}

static void notify_task(void *arg)
{
    (void)arg;
    uint32_t elapsed_ms = 0;

    while (true) {
        esp_task_wdt_reset();
        if (elapsed_ms >= STATUS_INTERVAL_MS) {
            elapsed_ms = 0;
            print_status();
            notify_status();
        }
        elapsed_ms += LOOP_TICK_MS;
        vTaskDelay(pdMS_TO_TICKS(LOOP_TICK_MS));
    }
}

/* Dump stack headroom for every task we own plus the all-time minimum free
 * heap. Stack sizes in this file were sized by estimate; this turns them into
 * measured numbers during a soak run. */
/* Statically allocated: this runs periodically from the idle task, and a
 * failed malloc here would be worse than no report at all. 16 slots cover
 * every task the firmware and the IDF create on this target. */
#define TASK_HEALTH_MAX_TASKS 16
static TaskStatus_t s_task_status[TASK_HEALTH_MAX_TASKS];

static void report_task_health(void)
{
    UBaseType_t task_count = uxTaskGetSystemState(s_task_status, TASK_HEALTH_MAX_TASKS, NULL);

    for (UBaseType_t i = 0; i < task_count; i++) {
        const TaskStatus_t *task = &s_task_status[i];
        /* Watermark is in bytes on IDF v5+; report it as a percentage of the
         * stack that was handed to the task so a reader can compare tasks of
         * different sizes at a glance. */
        uint32_t stack_bytes = (uint32_t)task->usStackHighWaterMark;
        ESP_LOGI(TAG, "stack %-12s prio=%2lu left=%5lu B", task->pcTaskName, (unsigned long)task->uxCurrentPriority,
                 (unsigned long)stack_bytes);
    }

    ESP_LOGI(TAG, "heap min free=%lu B, now free=%lu B", (unsigned long)esp_get_minimum_free_heap_size(),
             (unsigned long)esp_get_free_heap_size());

    int battery_percent = papillon_battery_percent();
    int battery_mv = papillon_battery_voltage_mv();
    if (battery_percent >= 0) {
        ESP_LOGI(TAG, "battery=%d%% (%d mV)", battery_percent, battery_mv);
    } else {
        ESP_LOGI(TAG, "battery=unknown (monitor disabled or not wired)");
    }

    if (s_sensor_available) {
        ESP_LOGI(TAG, "sensor healthy=%s failures=%lu", hdc1080_is_healthy() ? "yes" : "no",
                 (unsigned long)hdc1080_failure_count());
    }
}

static bool boot_self_test_passed(void)
{
    /* These are application-level invariants that should still hold after an
     * OTA reboot. The sensor is optional, so an absent/faulty HDC1080 does not
     * invalidate an otherwise usable firmware image. */
    if (s_command_queue == NULL || s_sys_events == NULL) {
        ESP_LOGE(TAG, "boot self-test failed: core queues/events missing");
        return false;
    }
    if (s_cmd_task_handle == NULL || s_render_task_handle == NULL ||
        s_sensor_task_handle == NULL || s_notify_task_handle == NULL ||
        s_idle_task_handle == NULL || s_persist_task_handle == NULL) {
        ESP_LOGE(TAG, "boot self-test failed: required task missing");
        return false;
    }
    if (s_sensor_available && !hdc1080_is_healthy()) {
        ESP_LOGW(TAG, "boot self-test: HDC1080 unhealthy; sensor is optional");
    }
    if (esp_get_free_heap_size() < 20 * 1024) {
        ESP_LOGE(TAG, "boot self-test failed: free heap too low (%lu B)",
                 (unsigned long)esp_get_free_heap_size());
        return false;
    }
    return true;
}

static void boot_validation_task(void *arg)
{
    (void)arg;

#if CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    esp_err_t state_ret = running ? esp_ota_get_state_partition(running, &state) : ESP_ERR_NOT_FOUND;

    if (state_ret == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_LOGI(TAG, "OTA image pending verification; waiting %u s before confirmation",
                 BOOT_VALIDATION_DELAY_MS / 1000u);
        vTaskDelay(pdMS_TO_TICKS(BOOT_VALIDATION_DELAY_MS));

        if (boot_self_test_passed()) {
            esp_err_t ret = esp_ota_mark_app_valid_cancel_rollback();
            if (ret == ESP_OK) {
                ESP_LOGI(TAG, "OTA image self-test passed; image marked valid");
            } else {
                ESP_LOGE(TAG, "failed to mark OTA image valid: %s", esp_err_to_name(ret));
            }
        } else {
            ESP_LOGE(TAG, "OTA image self-test failed; rebooting for bootloader rollback");
            /* Force a reboot while the image is still pending verification so
             * the bootloader can select the previous known-good slot. */
            esp_restart();
        }
    } else if (state_ret == ESP_ERR_NOT_FOUND) {
        ESP_LOGD(TAG, "no OTA state available for running partition");
    }
#endif

    s_boot_validation_task_handle = NULL;
    vTaskDelete(NULL);
}

static void idle_task(void *arg)
{
    (void)arg;
    uint32_t elapsed_ms = 0;

    while (true) {
        esp_task_wdt_reset();
        update_env_alert_state();
        blue_leds_tick(false, NULL);
        update_idle_mode();

        if (elapsed_ms >= STACK_REPORT_INTERVAL_MS) {
            elapsed_ms = 0;
            report_task_health();
        }
        elapsed_ms += LOOP_TICK_MS;
        vTaskDelay(pdMS_TO_TICKS(LOOP_TICK_MS));
    }
}

/* OTA orchestration: credentials -> Wi-Fi connect -> HTTPS download -> reboot.
 * Runs on a 10 KB stack because TLS/HTTP need deep call stacks. */
static void ota_task(void *arg)
{
    (void)arg;

    char ssid[33] = { 0 };
    char password[65] = { 0 };

    /* Mark OTA busy for scheduling/telemetry. The actual SPI-flash exclusion is
     * enforced by papillon_flash_guard around each flash-using operation. */
    if (s_sys_events != NULL) {
        xEventGroupSetBits(s_sys_events, SYS_EVT_OTA_BUSY);
    }

    /* The download runs for minutes and writes the app partition in 4 KB
     * chunks; sleeping or changing the flash clock mid-write corrupts the
     * image. Hold the chip awake for the entire sequence. */
    papillon_pm_ota_acquire();

    /* The OTA task runs on a 10 KB stack because TLS/HTTP need deep call
     * stacks. Log the high-water mark at entry and exit so the 10 KB
     * estimate can be checked against a real download instead of trusted
     * blindly — this task is not covered by report_task_health() because it
     * is created and deleted per-upgrade. */
    ESP_LOGI(TAG, "ota task stack high-water mark at entry: %lu B", (unsigned long)uxTaskGetStackHighWaterMark(NULL));

    /* Throughput matters more than current for the next few seconds: get the
     * credential-dependent part of the flow over with quickly. */
    papillon_ble_request_fast_conn_params();

    if (!papillon_ble_take_wifi_credentials(ssid, sizeof(ssid), password, sizeof(password)) &&
        !papillon_wifi_load_credentials(ssid, sizeof(ssid), password, sizeof(password))) {
        ESP_LOGE(TAG, "OTA aborted: no Wi-Fi credentials (write WIFI_CRED first)");
        goto done;
    }

    ESP_LOGI(TAG, "OTA: using Wi-Fi \"%s\"", ssid);
    esp_err_t save_rc = papillon_wifi_save_credentials(ssid, password);
    if (save_rc == ESP_OK) {
        s_wifi_status |= PAPILLON_BLE_WIFI_STATUS_CRED_SAVED;
    } else {
        ESP_LOGW(TAG, "Wi-Fi credentials save failed: %s", esp_err_to_name(save_rc));
    }

    esp_err_t ret = papillon_wifi_connect(ssid, password, CONFIG_PAPILLON_OTA_WIFI_CONNECT_TIMEOUT_MS);
    if (ret == ESP_OK) {
        s_wifi_status |= PAPILLON_BLE_WIFI_STATUS_CONNECTED;
        notify_status();
        /* Success reboots; failure returns for cleanup. */
        ret = papillon_ota_start(CONFIG_PAPILLON_OTA_URL);
        (void)papillon_wifi_disconnect();
    } else {
        s_wifi_status |= PAPILLON_BLE_WIFI_STATUS_ERROR;
        notify_status();
        ESP_LOGE(TAG, "OTA aborted: Wi-Fi connect failed: %s", esp_err_to_name(ret));
    }

done:
    /* Download finished (or never started); this watermark reflects peak
     * stack use across whatever stage was reached. Compare against the 10 KB
     * allocation — if it ever drops below ~1 KB the TLS stack is too deep and
     * the allocation must grow. */
    ESP_LOGI(TAG, "ota task stack high-water mark at exit: %lu B", (unsigned long)uxTaskGetStackHighWaterMark(NULL));

    /* Restore the power friendly cadence before releasing the locks, whether
     * the upgrade succeeded, failed, or never got credentials. */
    papillon_ble_request_low_power_conn_params();
    papillon_pm_ota_release();

    if (s_sys_events != NULL) {
        xEventGroupClearBits(s_sys_events, SYS_EVT_OTA_BUSY);
    }
    s_ota_in_progress = false;
    vTaskDelete(NULL);
}

/* The two-slot partition table has no factory image, so a board flashed over
 * serial runs from ota_0 while otadata may still name another slot (or
 * nothing at all). Make the running image the boot image so the bootloader,
 * esp_ota_get_next_update_partition() and the rollback logic all agree with
 * what is actually executing. */
static void ensure_boot_partition_selected(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *boot = esp_ota_get_boot_partition();

    if (!running) {
        return;
    }

    if (boot != running) {
        ESP_LOGW(TAG, "otadata names %s but this image runs from %s — correcting boot partition",
                 boot ? boot->label : "(none)", running->label);
        esp_err_t ret = esp_ota_set_boot_partition(running);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "esp_ota_set_boot_partition failed: %s", esp_err_to_name(ret));
        }
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "PAPILLON BLE phone debug firmware starting");
    ESP_LOGI(TAG, "GPIO A=%d, GPIO B=%d, LEDs per group=%d", BOARD_WS2812_GROUP_A_GPIO, BOARD_WS2812_GROUP_B_GPIO,
             BOARD_WS2812_LEDS_PER_GROUP);

    /* Depth 16: ESP-NOW group bursts are deduped to one frame by
     * papillon_espnow.c, but a fast phone-side burst plus the 20 ms send
     * timeout can still pile up. 16 * sizeof(papillon_ble_command_t) is ~192 B on the current ABI — cheap
     * insurance against ACK_REJECTED under load. */
    s_command_queue = xQueueCreate(16, sizeof(papillon_ble_command_t));
    ESP_ERROR_CHECK(s_command_queue ? ESP_OK : ESP_ERR_NO_MEM);

    s_sys_events = xEventGroupCreate();
    ESP_ERROR_CHECK(s_sys_events ? ESP_OK : ESP_ERR_NO_MEM);

    /* Enable dynamic frequency scaling before any peripheral is touched, so
     * every RMT / I2C / flash transfer from here on runs under its PM lock. */
    ESP_ERROR_CHECK_WITHOUT_ABORT(papillon_pm_init());
    ESP_ERROR_CHECK(papillon_flash_guard_init());
    ESP_ERROR_CHECK(papillon_events_init());

    /* Optional: no-op when PAPILLON_BATTERY_ENABLE is not set. */
    ESP_ERROR_CHECK_WITHOUT_ABORT(papillon_battery_init());

    const esp_partition_t *running_partition = esp_ota_get_running_partition();
    if (running_partition) {
        ESP_LOGI(TAG, "running from partition %s (0x%lx, %lu B)", running_partition->label,
                 (unsigned long)running_partition->address, (unsigned long)running_partition->size);
    }
    ensure_boot_partition_selected();

    ESP_ERROR_CHECK(blue_leds_init());
    ESP_ERROR_CHECK(butterfly_leds_init());
    ESP_ERROR_CHECK(papillon_ble_init(command_cb, NULL));
    papillon_ble_init_wifi_cred_cb(wifi_cred_received_cb, NULL);
    ESP_ERROR_CHECK(load_calibration_offsets());

    /* Persistence task: async NVS writes behind a dirty flag so BLE
     * commands and status notifies never wait for flash commits. */
    BaseType_t persistence_rc = xTaskCreate(persistence_task, "persist", 2048, NULL, 2, &s_persist_task_handle);
    ESP_ERROR_CHECK(persistence_rc == pdTRUE ? ESP_OK : ESP_FAIL);

    /* ESP-NOW group control is disabled for now — it will be wired up
     * together with the papillon_nest control terminal. The wave effect's
     * per-device phase offset still hashes the chip MAC, so a BLE-initiated
     * WAVE command still produces a non-trivial sweep. */
    init_wave_phase();

    esp_err_t sensor_ret = hdc1080_init();
    if (sensor_ret == ESP_OK) {
        s_sensor_available = true;
        ESP_LOGI(TAG, "HDC1080 ready on SDA GPIO%d, SCL GPIO%d", BOARD_HDC1080_I2C_SDA_GPIO,
                 BOARD_HDC1080_I2C_SCL_GPIO);
        read_sensor();
    } else {
        ESP_LOGW(TAG, "HDC1080 unavailable: %s", esp_err_to_name(sensor_ret));
    }

    /* After the first sensor read the filter has a real estimate; publish
     * SENSOR_READY so any listener can refresh derived state. */
    if (s_sensor_filter_ready) {
        papillon_sensor_ready_t evt = {
            .temperature_c_x100 = sample_temperature_x100(),
            .humidity_percent_x100 = sample_humidity_x100(),
            .filter_ready = true,
        };
        esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_SENSOR_READY, &evt, sizeof(evt), 0);
    }

    render_current_mode();
    notify_status();

    /* Spawn the runtime tasks. Each runs in its own priority band so a
     * long sensor read or BLE notify cannot stall the LED loop, and the
     * LED loop cannot starve command dispatch. */
    BaseType_t cmd_rc = xTaskCreate(cmd_task, "cmd", 4096, NULL, 5, &s_cmd_task_handle);
    ESP_ERROR_CHECK(cmd_rc == pdTRUE ? ESP_OK : ESP_FAIL);
    BaseType_t render_rc = xTaskCreate(render_task, "render", 4096, NULL, 4, &s_render_task_handle);
    ESP_ERROR_CHECK(render_rc == pdTRUE ? ESP_OK : ESP_FAIL);
    BaseType_t sensor_rc = xTaskCreate(sensor_task, "sensor", 2048, NULL, 2, &s_sensor_task_handle);
    ESP_ERROR_CHECK(sensor_rc == pdTRUE ? ESP_OK : ESP_FAIL);
    BaseType_t notify_rc = xTaskCreate(notify_task, "notify", 2048, NULL, 2, &s_notify_task_handle);
    ESP_ERROR_CHECK(notify_rc == pdTRUE ? ESP_OK : ESP_FAIL);
    BaseType_t idle_rc = xTaskCreate(idle_task, "idle", 1024, NULL, 1, &s_idle_task_handle);
    ESP_ERROR_CHECK(idle_rc == pdTRUE ? ESP_OK : ESP_FAIL);

    /* Watch every periodic task we own. cmd_task used to block on its queue
     * with portMAX_DELAY but its recv now uses a 1 s timeout so it can also
     * keep the WDT fed. ota_task is deliberately excluded: it blocks on a
     * HTTPS download for minutes, which would be a false-positive TWDT trip. */
    esp_task_wdt_add(s_render_task_handle);
    esp_task_wdt_add(s_sensor_task_handle);
    esp_task_wdt_add(s_notify_task_handle);
    esp_task_wdt_add(s_cmd_task_handle);
    esp_task_wdt_add(s_idle_task_handle);
    if (s_persist_task_handle != NULL) {
        esp_task_wdt_add(s_persist_task_handle);
    }

#if CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
    /* Do not confirm an OTA image immediately. Give the new firmware a short
     * live-soak window so early boot faults can still trigger bootloader
     * rollback to the previous slot. */
    BaseType_t boot_validation_rc = xTaskCreate(boot_validation_task, "boot_validate", 2048, NULL, 1,
                                                 &s_boot_validation_task_handle);
    ESP_ERROR_CHECK(boot_validation_rc == pdTRUE ? ESP_OK : ESP_FAIL);
#endif

    /* app_main has no work left; deleting it leaves the FreeRTOS IDLE
     * task (prio 0) free to run, which keeps the task watchdog happy. */
    vTaskDelete(NULL);
}
