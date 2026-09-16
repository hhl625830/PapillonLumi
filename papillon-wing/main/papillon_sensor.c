#include "papillon_sensor.h"


#include "esp_event.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "papillon_events.h"
#include "papillon_battery.h"
#include "sdkconfig.h"

#define SENSOR_INTERVAL_MS 2000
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

static const char *TAG = "papillon_sensor";

typedef struct {
    bool initialized;
    float estimate;
    float covariance;
    float process_noise;
    float measurement_noise;
} kalman_filter_t;

static SemaphoreHandle_t s_mutex;
static bool s_available;
static bool s_read_ok;
static bool s_filter_ready;
static hdc1080_sample_t s_raw;
static hdc1080_sample_t s_filtered;
static hdc1080_sample_t s_calibrated;
static uint32_t s_failure_count;
static papillon_sensor_calibration_t s_calibration = {
    .temperature_warn_c = CONFIG_PAPILLON_TEMPERATURE_WARN_C,
    .humidity_warn_pct = CONFIG_PAPILLON_HUMIDITY_WARN_PERCENT,
};
static kalman_filter_t s_temp_filter = {
    .process_noise = SENSOR_TEMPERATURE_KALMAN_Q,
    .measurement_noise = SENSOR_TEMPERATURE_KALMAN_R,
};
static kalman_filter_t s_hum_filter = {
    .process_noise = SENSOR_HUMIDITY_KALMAN_Q,
    .measurement_noise = SENSOR_HUMIDITY_KALMAN_R,
};

static float clamp_float(float value, float min_value, float max_value)
{
    if (value < min_value) return min_value;
    if (value > max_value) return max_value;
    return value;
}

static float limit_step(float previous, float next, float max_step)
{
    float delta = next - previous;
    if (delta > max_step) return previous + max_step;
    if (delta < -max_step) return previous - max_step;
    return next;
}

static float median3(float a, float b, float c)
{
    if (a > b) { float t = a; a = b; b = t; }
    if (b > c) { float t = b; b = c; c = t; }
    if (a > b) { float t = a; a = b; b = t; }
    return b;
}

static bool sample_in_range(const hdc1080_sample_t *sample)
{
    return sample->temperature_c >= SENSOR_MIN_TEMPERATURE_C &&
           sample->temperature_c <= SENSOR_MAX_TEMPERATURE_C &&
           sample->humidity_percent >= SENSOR_MIN_HUMIDITY_PERCENT &&
           sample->humidity_percent <= SENSOR_MAX_HUMIDITY_PERCENT;
}

static float kalman_update(kalman_filter_t *filter, float measurement)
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

static esp_err_t read_raw(hdc1080_sample_t *out)
{
    hdc1080_sample_t samples[SENSOR_RAW_READ_COUNT] = {0};
    size_t count = 0;
    esp_err_t last = ESP_FAIL;

    for (size_t i = 0; i < SENSOR_RAW_READ_COUNT; ++i) {
        hdc1080_sample_t sample = {0};
        esp_err_t ret = hdc1080_read(&sample);
        if (ret != ESP_OK) {
            last = ret;
            continue;
        }
        if (!sample_in_range(&sample)) {
            ESP_LOGW(TAG, "ignore out-of-range sample: %.2f C %.2f %%RH",
                     sample.temperature_c, sample.humidity_percent);
            last = ESP_ERR_INVALID_RESPONSE;
            continue;
        }
        samples[count++] = sample;
    }

    if (count == 0) return last;
    if (count == 1) { *out = samples[0]; return ESP_OK; }
    if (count == 2) {
        out->temperature_c = (samples[0].temperature_c + samples[1].temperature_c) / 2.0f;
        out->humidity_percent = (samples[0].humidity_percent + samples[1].humidity_percent) / 2.0f;
        return ESP_OK;
    }
    out->temperature_c = median3(samples[0].temperature_c, samples[1].temperature_c, samples[2].temperature_c);
    out->humidity_percent = median3(samples[0].humidity_percent, samples[1].humidity_percent, samples[2].humidity_percent);
    return ESP_OK;
}

static void update_locked(const hdc1080_sample_t *raw)
{
    s_raw = *raw;
    float t = kalman_update(&s_temp_filter, raw->temperature_c);
    float h = kalman_update(&s_hum_filter, raw->humidity_percent);

    if (!s_filter_ready) {
        s_filtered.temperature_c = t;
        s_filtered.humidity_percent = h;
        s_filter_ready = true;
    } else {
        s_filtered.temperature_c = limit_step(s_filtered.temperature_c, t, SENSOR_TEMPERATURE_MAX_STEP_C);
        s_filtered.humidity_percent = limit_step(s_filtered.humidity_percent, h, SENSOR_HUMIDITY_MAX_STEP_PERCENT);
    }

    s_filtered.temperature_c = clamp_float(s_filtered.temperature_c, SENSOR_MIN_TEMPERATURE_C, SENSOR_MAX_TEMPERATURE_C);
    s_filtered.humidity_percent = clamp_float(s_filtered.humidity_percent, SENSOR_MIN_HUMIDITY_PERCENT, SENSOR_MAX_HUMIDITY_PERCENT);

    s_calibrated.temperature_c = clamp_float(
        s_filtered.temperature_c + (float)s_calibration.temperature_offset_x100 / 100.0f,
        SENSOR_MIN_TEMPERATURE_C, SENSOR_MAX_TEMPERATURE_C);
    s_calibrated.humidity_percent = clamp_float(
        s_filtered.humidity_percent + (float)s_calibration.humidity_offset_x100 / 100.0f,
        SENSOR_MIN_HUMIDITY_PERCENT, SENSOR_MAX_HUMIDITY_PERCENT);
}

void papillon_sensor_poll_once(void)
{
    if (!s_available) return;

    hdc1080_sample_t raw = {0};
    esp_err_t ret = read_raw(&raw);
    if (ret == ESP_OK) {
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        s_read_ok = true;
        update_locked(&raw);
        bool filter_ready = s_filter_ready;
        xSemaphoreGive(s_mutex);

        papillon_sensor_ready_t evt = {
            .temperature_c_x100 = papillon_sensor_temperature_x100(),
            .humidity_percent_x100 = papillon_sensor_humidity_x100(),
            .filter_ready = filter_ready,
        };
        esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_SENSOR_READY, &evt, sizeof(evt), 0);
    } else {
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        s_read_ok = false;
        s_failure_count++;
        xSemaphoreGive(s_mutex);
        ESP_LOGW(TAG, "HDC1080 read failed: %s; keep last filtered value", esp_err_to_name(ret));
    }
    papillon_battery_tick();
}

static void sensor_task(void *arg)
{
    (void)arg;
    /* Self-register: see app_main.c::register_with_task_wdt() for why a
     * centralised esp_task_wdt_add() loses the race against this task. */
    if (esp_task_wdt_add(NULL) != ESP_OK) {
        ESP_LOGW(TAG, "task watchdog registration failed");
    }
    while (true) {
        esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(SENSOR_INTERVAL_MS));
        papillon_sensor_poll_once();
    }
}

esp_err_t papillon_sensor_init(void)
{
    if (!s_mutex) {
        s_mutex = xSemaphoreCreateMutex();
        if (!s_mutex) return ESP_ERR_NO_MEM;
    }

    esp_err_t ret = hdc1080_init();
    if (ret == ESP_OK) {
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        s_available = true;
        xSemaphoreGive(s_mutex);
        ESP_LOGI(TAG, "HDC1080 ready");
        return ESP_OK;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_available = false;
    s_read_ok = false;
    xSemaphoreGive(s_mutex);
    ESP_LOGW(TAG, "HDC1080 unavailable: %s", esp_err_to_name(ret));
    /* Sensor hardware is optional; keep the firmware fully usable without it. */
    return ESP_OK;
}

esp_err_t papillon_sensor_start(TaskHandle_t *task_handle)
{
    if (!task_handle) return ESP_ERR_INVALID_ARG;
    BaseType_t rc = xTaskCreate(sensor_task, "sensor", 2048, NULL, 2, task_handle);
    return rc == pdTRUE ? ESP_OK : ESP_ERR_NO_MEM;
}

void papillon_sensor_snapshot(papillon_sensor_snapshot_t *out)
{
    if (!out) return;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    *out = (papillon_sensor_snapshot_t) {
        .available = s_available, .read_ok = s_read_ok, .filter_ready = s_filter_ready,
        .raw = s_raw, .filtered = s_filtered, .calibrated = s_calibrated,
        .calibration = s_calibration,
    };
    xSemaphoreGive(s_mutex);
}

void papillon_sensor_get_calibration(papillon_sensor_calibration_t *out)
{
    if (!out) return;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    *out = s_calibration;
    xSemaphoreGive(s_mutex);
}

static esp_err_t set_calibration(papillon_sensor_calibration_t next)
{
    if (next.temperature_warn_c > 100 || next.humidity_warn_pct > 100) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_calibration = next;
    if (s_filter_ready) {
        s_calibrated.temperature_c = clamp_float(
            s_filtered.temperature_c + (float)s_calibration.temperature_offset_x100 / 100.0f,
            SENSOR_MIN_TEMPERATURE_C, SENSOR_MAX_TEMPERATURE_C);
        s_calibrated.humidity_percent = clamp_float(
            s_filtered.humidity_percent + (float)s_calibration.humidity_offset_x100 / 100.0f,
            SENSOR_MIN_HUMIDITY_PERCENT, SENSOR_MAX_HUMIDITY_PERCENT);
    }
    xSemaphoreGive(s_mutex);
    return ESP_OK;
}

esp_err_t papillon_sensor_set_temperature_offset_x100(int16_t value)
{
    papillon_sensor_calibration_t c; papillon_sensor_get_calibration(&c);
    c.temperature_offset_x100 = value; return set_calibration(c);
}
esp_err_t papillon_sensor_set_humidity_offset_x100(int16_t value)
{
    papillon_sensor_calibration_t c; papillon_sensor_get_calibration(&c);
    c.humidity_offset_x100 = value; return set_calibration(c);
}
esp_err_t papillon_sensor_set_temperature_warn_c(uint8_t value)
{
    papillon_sensor_calibration_t c; papillon_sensor_get_calibration(&c);
    c.temperature_warn_c = value; return set_calibration(c);
}
esp_err_t papillon_sensor_set_humidity_warn_pct(uint8_t value)
{
    papillon_sensor_calibration_t c; papillon_sensor_get_calibration(&c);
    c.humidity_warn_pct = value; return set_calibration(c);
}

int16_t papillon_sensor_temperature_x100(void)
{
    papillon_sensor_snapshot_t s; papillon_sensor_snapshot(&s);
    if (!s.filter_ready) return 0;
    float value = s.calibrated.temperature_c * 100.0f;
    return (int16_t)(value >= 0 ? value + 0.5f : value - 0.5f);
}

uint16_t papillon_sensor_humidity_x100(void)
{
    papillon_sensor_snapshot_t s; papillon_sensor_snapshot(&s);
    if (!s.filter_ready) return 0;
    float value = s.calibrated.humidity_percent * 100.0f + 0.5f;
    if (value < 0) value = 0;
    if (value > 10000) value = 10000;
    return (uint16_t)value;
}

bool papillon_sensor_temperature_warning_active(void)
{
    papillon_sensor_snapshot_t s; papillon_sensor_snapshot(&s);
    return s.filter_ready && s.calibrated.temperature_c >= (float)s.calibration.temperature_warn_c;
}
bool papillon_sensor_humidity_warning_active(void)
{
    papillon_sensor_snapshot_t s; papillon_sensor_snapshot(&s);
    return s.filter_ready && s.calibrated.humidity_percent >= (float)s.calibration.humidity_warn_pct;
}
uint32_t papillon_sensor_failure_count(void) { return s_failure_count; }

bool papillon_sensor_is_available(void) { papillon_sensor_snapshot_t s; papillon_sensor_snapshot(&s); return s.available; }
bool papillon_sensor_is_healthy(void) { papillon_sensor_snapshot_t s; papillon_sensor_snapshot(&s); return s.available && hdc1080_is_healthy(); }
bool papillon_sensor_is_filter_ready(void) { papillon_sensor_snapshot_t s; papillon_sensor_snapshot(&s); return s.filter_ready; }

void papillon_sensor_publish_ready(void)
{
    if (!papillon_sensor_is_filter_ready()) return;
    papillon_sensor_ready_t evt = {
        .temperature_c_x100 = papillon_sensor_temperature_x100(),
        .humidity_percent_x100 = papillon_sensor_humidity_x100(),
        .filter_ready = true,
    };
    esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_SENSOR_READY, &evt, sizeof(evt), 0);
}
