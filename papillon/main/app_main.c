#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "blue_leds.h"
#include "butterfly_leds.h"
#include "esp_bit_defs.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "hdc1080.h"
#include "nvs.h"
#include "papillon_ble.h"
#include "sdkconfig.h"

#define LOOP_TICK_MS 50
#define SENSOR_INTERVAL_MS 2000
#define STATUS_INTERVAL_MS 2000
#define SCAN_FRAME_MS 180
#define RAINBOW_FRAME_MS 60
#define DEMO_FRAME_MS 120
#define PLANET_FRAME_MS 90
#define DEFAULT_FRAME_MS 80
#define IDLE_DEFAULT_TIMEOUT_MS (5u * 60u * 1000u)
#define DEFAULT_BREATH_FRAMES 96
#define DEFAULT_BREATH_HALF_FRAMES (DEFAULT_BREATH_FRAMES / 2)
#define DEFAULT_BREATH_MIN_VALUE 10
#define DEFAULT_BREATH_MAX_VALUE 96
#define INVALID_LED_INDEX 0xff

#define STATUS_FLAG_SENSOR_AVAILABLE BIT0
#define STATUS_FLAG_SENSOR_READ_OK BIT1
#define STATUS_FLAG_BLE_CONNECTED BIT2
#define STATUS_FLAG_NOTIFY_ENABLED BIT3
#define STATUS_FLAG_SENSOR_FILTER_READY BIT4
#define STATUS_FLAG_TEMPERATURE_WARNING BIT5
#define STATUS_FLAG_HUMIDITY_WARNING BIT6

#define ENV_ALERT_FLAG_TEMPERATURE_ACTIVE BIT0
#define ENV_ALERT_FLAG_HUMIDITY_ACTIVE BIT1
#define ENV_ALERT_FLAG_FAST_FLASH BIT2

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

#define ENV_ALERT_FAST_FLASH_DURATION_MS (60LL * 1000LL)
#define ENV_ALERT_BREATH_FRAMES 96
#define ENV_ALERT_FRAME_MS 80
#define ENV_ALERT_FAST_FLASH_MS 140
#define ENV_COLOR_STOP_COUNT 3

#define CALIBRATION_NVS_NAMESPACE "papillon"
#define CALIBRATION_NVS_TEMP_KEY "temp_off"
#define CALIBRATION_NVS_HUM_KEY "hum_off"

typedef struct {
    bool initialized;
    float estimate;
    float covariance;
    float process_noise;
    float measurement_noise;
} kalman_filter_t;

typedef struct {
    bool active;
    int64_t active_start_ms;
} env_alert_state_t;

typedef struct {
    int16_t upper_bound_x100;
    rgb_t color;
} env_color_stop_t;

static const char *TAG = "papillon_app";

static void render_current_mode(void);
static uint8_t triangle_wave_u8(uint32_t frame, uint32_t frames);
static bool set_env_color_stop(env_color_stop_t stops[ENV_COLOR_STOP_COUNT], uint8_t index, int16_t upper_bound_x100,
                               rgb_t color);

static const rgb_t s_default_galaxy_colors[] = {
    { .r = 164, .g = 174, .b = 188 },  // Mercury
    { .r = 255, .g = 221, .b = 154 },  // Venus
    { .r = 82, .g = 156, .b = 255 },   // Earth
    { .r = 255, .g = 111, .b = 78 },   // Mars
    { .r = 255, .g = 184, .b = 111 },  // Jupiter
    { .r = 238, .g = 206, .b = 142 },  // Saturn
    { .r = 104, .g = 225, .b = 218 },  // Uranus
    { .r = 76, .g = 118, .b = 255 },   // Neptune
    { .r = 190, .g = 150, .b = 255 },  // Pluto
};

static const rgb_t s_planet_colors[] = {
    { .r = 164, .g = 174, .b = 188 },  // Mercury
    { .r = 255, .g = 221, .b = 154 },  // Venus
    { .r = 82, .g = 156, .b = 255 },   // Earth
    { .r = 255, .g = 111, .b = 78 },   // Mars
    { .r = 255, .g = 184, .b = 111 },  // Jupiter
    { .r = 238, .g = 206, .b = 142 },  // Saturn
    { .r = 104, .g = 225, .b = 218 },  // Uranus
    { .r = 76, .g = 118, .b = 255 },   // Neptune
    { .r = 190, .g = 150, .b = 255 },  // Pluto
};

static rgb_t s_group_a[BOARD_WS2812_LEDS_PER_GROUP];
static rgb_t s_group_b[BOARD_WS2812_LEDS_PER_GROUP];
static QueueHandle_t s_command_queue;

static papillon_ble_mode_t s_mode = PAPILLON_BLE_MODE_DEFAULT;
static rgb_t s_color = { .r = 255, .g = 255, .b = 255 };
static uint8_t s_brightness = 255;
static uint8_t s_current_led_a = INVALID_LED_INDEX;
static uint8_t s_current_led_b = INVALID_LED_INDEX;
static size_t s_scan_index;
static uint16_t s_rainbow_frame;
static uint16_t s_demo_frame;
static uint16_t s_planet_frame;
static uint32_t s_default_frame;
static uint32_t s_idle_elapsed_ms;
static uint32_t s_env_alert_frame;
static env_alert_state_t s_temperature_alert = {
    .active_start_ms = -1,
};
static env_alert_state_t s_humidity_alert = {
    .active_start_ms = -1,
};
static env_color_stop_t s_temperature_color_stops[ENV_COLOR_STOP_COUNT] = {
    { .upper_bound_x100 = 3300, .color = { .r = 255, .g = 150, .b = 190 } },
    { .upper_bound_x100 = 3500, .color = { .r = 255, .g = 76, .b = 119 } },
    { .upper_bound_x100 = INT16_MAX, .color = { .r = 255, .g = 24, .b = 44 } },
};
static env_color_stop_t s_humidity_color_stops[ENV_COLOR_STOP_COUNT] = {
    { .upper_bound_x100 = 7000, .color = { .r = 120, .g = 220, .b = 255 } },
    { .upper_bound_x100 = 8000, .color = { .r = 46, .g = 140, .b = 255 } },
    { .upper_bound_x100 = INT16_MAX, .color = { .r = 0, .g = 52, .b = 210 } },
};
static bool s_sensor_available;
static bool s_sensor_read_ok;
static bool s_sensor_filter_ready;
static hdc1080_sample_t s_sensor_raw_sample;
static hdc1080_sample_t s_sensor_sample;
static hdc1080_sample_t s_sensor_calibrated_sample;
static int16_t s_temperature_offset_x100;
static int16_t s_humidity_offset_x100;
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
    nvs_handle_t handle;
    esp_err_t ret = nvs_open(CALIBRATION_NVS_NAMESPACE, NVS_READONLY, &handle);
    if (ret == ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGI(TAG, "no saved calibration offsets, use defaults");
        return ESP_OK;
    }
    ESP_RETURN_ON_ERROR(ret, TAG, "open calibration NVS failed");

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

    nvs_close(handle);

    ESP_LOGI(TAG, "calibration offsets loaded: temperature=%+.2f C humidity=%+.2f %%RH",
             (float)s_temperature_offset_x100 / 100.0f, (float)s_humidity_offset_x100 / 100.0f);
    return ESP_OK;
}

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
        ret = nvs_commit(handle);
    }

    nvs_close(handle);

    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "calibration offsets saved: temperature=%+.2f C humidity=%+.2f %%RH",
                 (float)s_temperature_offset_x100 / 100.0f, (float)s_humidity_offset_x100 / 100.0f);
    } else {
        ESP_LOGE(TAG, "save calibration offsets failed: %s", esp_err_to_name(ret));
    }

    return ret;
}

static void clear_groups(void)
{
    memset(s_group_a, 0, sizeof(s_group_a));
    memset(s_group_b, 0, sizeof(s_group_b));
    s_current_led_a = INVALID_LED_INDEX;
    s_current_led_b = INVALID_LED_INDEX;
}

static rgb_t apply_app_brightness(rgb_t color)
{
    color.r = (uint16_t)color.r * s_brightness / 255;
    color.g = (uint16_t)color.g * s_brightness / 255;
    color.b = (uint16_t)color.b * s_brightness / 255;
    return color;
}

static rgb_t scale_rgb_value(rgb_t color, uint8_t value)
{
    color.r = (uint16_t)color.r * value / 255;
    color.g = (uint16_t)color.g * value / 255;
    color.b = (uint16_t)color.b * value / 255;
    return color;
}

static void fill_groups(rgb_t color)
{
    rgb_t scaled = apply_app_brightness(color);
    for (size_t i = 0; i < BOARD_WS2812_LEDS_PER_GROUP; ++i) {
        s_group_a[i] = scaled;
        s_group_b[i] = scaled;
    }
    s_current_led_a = INVALID_LED_INDEX;
    s_current_led_b = INVALID_LED_INDEX;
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

static int16_t sample_temperature_x100(void)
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

static uint16_t sample_humidity_x100(void)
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

static bool temperature_warning_active(void)
{
    return s_sensor_filter_ready &&
           s_sensor_calibrated_sample.temperature_c >= (float)CONFIG_PAPILLON_TEMPERATURE_WARN_C;
}

static bool humidity_warning_active(void)
{
    return s_sensor_filter_ready &&
           s_sensor_calibrated_sample.humidity_percent >= (float)CONFIG_PAPILLON_HUMIDITY_WARN_PERCENT;
}

static int64_t app_time_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static bool alert_output_active(const env_alert_state_t *alert)
{
    return alert->active;
}

static bool env_alert_output_active(void)
{
    return alert_output_active(&s_temperature_alert) || alert_output_active(&s_humidity_alert);
}

static void start_env_alert(env_alert_state_t *alert, const char *name, int64_t now)
{
    alert->active = true;
    alert->active_start_ms = now;
    s_env_alert_frame = 0;

    ESP_LOGI(TAG, "environment alert start: %s", name);
}

static void update_env_alert(env_alert_state_t *alert, bool warning_active, const char *name, int64_t now)
{
    if (!warning_active) {
        if (alert->active) {
            ESP_LOGI(TAG, "environment alert end: %s", name);
        }
        alert->active = false;
        alert->active_start_ms = -1;
        return;
    }

    if (!alert->active) {
        start_env_alert(alert, name, now);
    }
}

static bool alert_fast_flash_active(const env_alert_state_t *alert)
{
    return alert_output_active(alert) && (app_time_ms() - alert->active_start_ms) < ENV_ALERT_FAST_FLASH_DURATION_MS;
}

static bool env_alert_fast_flash_active(void)
{
    return alert_fast_flash_active(&s_temperature_alert) || alert_fast_flash_active(&s_humidity_alert);
}

static uint8_t env_alert_flags(void)
{
    uint8_t flags = 0;

    if (alert_output_active(&s_temperature_alert)) {
        flags |= ENV_ALERT_FLAG_TEMPERATURE_ACTIVE;
    }
    if (alert_output_active(&s_humidity_alert)) {
        flags |= ENV_ALERT_FLAG_HUMIDITY_ACTIVE;
    }
    if (env_alert_fast_flash_active()) {
        flags |= ENV_ALERT_FLAG_FAST_FLASH;
    }

    return flags;
}

static void update_env_alert_state(void)
{
    int64_t now = app_time_ms();

    update_env_alert(&s_temperature_alert, temperature_warning_active(), "temperature", now);
    update_env_alert(&s_humidity_alert, humidity_warning_active(), "humidity", now);
}

static uint8_t status_flags(void)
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

static papillon_ble_status_t current_status(void)
{
    return (papillon_ble_status_t) {
        .mode = s_mode,
        .brightness = s_brightness,
        .current_led_a = s_current_led_a,
        .current_led_b = s_current_led_b,
        .temperature_c_x100 = sample_temperature_x100(),
        .humidity_percent_x100 = sample_humidity_x100(),
        .flags = status_flags(),
        .temperature_offset_x100 = s_temperature_offset_x100,
        .humidity_offset_x100 = s_humidity_offset_x100,
        .env_alert_flags = env_alert_flags(),
    };
}

static void notify_status(void)
{
    papillon_ble_status_t status = current_status();
    esp_err_t ret = papillon_ble_notify_status(&status);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "BLE status notify failed: %s", esp_err_to_name(ret));
    }
}

static void print_status(void)
{
    if (s_sensor_filter_ready) {
        ESP_LOGI(TAG,
                 "status raw=%.2f C %.2f %%RH filtered=%.2f C %.2f %%RH calibrated=%.2f C %.2f %%RH offsets=%+.2f C %+.2f %%RH last_read=%s mode=%u brightness=%u ledA=%u ledB=%u env_warn=temp:%s hum:%s alert=temp:%s hum:%s fast:%s flags=0x%02x",
                 s_sensor_raw_sample.temperature_c, s_sensor_raw_sample.humidity_percent, s_sensor_sample.temperature_c,
                 s_sensor_sample.humidity_percent, s_sensor_calibrated_sample.temperature_c,
                 s_sensor_calibrated_sample.humidity_percent, (float)s_temperature_offset_x100 / 100.0f,
                 (float)s_humidity_offset_x100 / 100.0f, s_sensor_read_ok ? "ok" : "failed",
                 (unsigned)s_mode, (unsigned)s_brightness, (unsigned)s_current_led_a, (unsigned)s_current_led_b,
                 temperature_warning_active() ? "yes" : "no", humidity_warning_active() ? "yes" : "no",
                 alert_output_active(&s_temperature_alert) ? "yes" : "no",
                 alert_output_active(&s_humidity_alert) ? "yes" : "no", env_alert_fast_flash_active() ? "yes" : "no",
                 (unsigned)status_flags());
    } else {
        ESP_LOGI(TAG,
                 "status sensor=unavailable mode=%u brightness=%u ledA=%u ledB=%u env_warn=temp:%s hum:%s alert=temp:%s hum:%s fast:%s flags=0x%02x",
                 (unsigned)s_mode, (unsigned)s_brightness, (unsigned)s_current_led_a, (unsigned)s_current_led_b,
                 temperature_warning_active() ? "yes" : "no", humidity_warning_active() ? "yes" : "no",
                 alert_output_active(&s_temperature_alert) ? "yes" : "no",
                 alert_output_active(&s_humidity_alert) ? "yes" : "no", env_alert_fast_flash_active() ? "yes" : "no",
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
        ESP_LOGI(TAG,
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

static void reset_effect_phase(void)
{
    s_scan_index = 0;
    s_rainbow_frame = 0;
    s_demo_frame = 0;
    s_planet_frame = 0;
    s_default_frame = 0;
}

static bool mode_is_planet(papillon_ble_mode_t mode)
{
    return mode >= PAPILLON_BLE_MODE_PLANET_MERCURY && mode <= PAPILLON_BLE_MODE_PLANET_PLUTO;
}

static uint8_t planet_index_for_mode(papillon_ble_mode_t mode)
{
    if (!mode_is_planet(mode)) {
        return 0;
    }
    return (uint8_t)(mode - PAPILLON_BLE_MODE_PLANET_MERCURY);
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
    }
    s_mode = mode;
    reset_effect_phase();
}

static void handle_command(const papillon_ble_command_t *command)
{
    switch (command->id) {
    case PAPILLON_BLE_CMD_OFF:
        set_mode(PAPILLON_BLE_MODE_OFF);
        clear_groups();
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
        ESP_LOGI(TAG, "command SET COLOR r=%u g=%u b=%u", command->r, command->g, command->b);
        break;

    case PAPILLON_BLE_CMD_SET_BRIGHTNESS:
        s_brightness = command->brightness;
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

    case PAPILLON_BLE_CMD_SET_TEMPERATURE_OFFSET:
        s_temperature_offset_x100 = command->value_x100;
        update_sensor_calibrated_sample();
        save_calibration_offsets();
        ESP_LOGI(TAG, "command SET TEMPERATURE OFFSET %+.2f C", (float)s_temperature_offset_x100 / 100.0f);
        break;

    case PAPILLON_BLE_CMD_SET_HUMIDITY_OFFSET:
        s_humidity_offset_x100 = command->value_x100;
        update_sensor_calibrated_sample();
        save_calibration_offsets();
        ESP_LOGI(TAG, "command SET HUMIDITY OFFSET %+.2f %%RH", (float)s_humidity_offset_x100 / 100.0f);
        break;

    case PAPILLON_BLE_CMD_SET_TEMPERATURE_COLOR_STOP:
        if (set_env_color_stop(s_temperature_color_stops, command->index, command->upper_bound_x100,
                               (rgb_t) { .r = command->r, .g = command->g, .b = command->b })) {
            ESP_LOGI(TAG, "command SET TEMPERATURE COLOR STOP index=%u upper=%+.2f C rgb=%u,%u,%u",
                     command->index, (float)command->upper_bound_x100 / 100.0f, command->r, command->g, command->b);
            render_current_mode();
        } else {
            ESP_LOGW(TAG, "reject temperature color stop index=%u upper=%+.2f C", command->index,
                     (float)command->upper_bound_x100 / 100.0f);
        }
        break;

    case PAPILLON_BLE_CMD_SET_HUMIDITY_COLOR_STOP:
        if (set_env_color_stop(s_humidity_color_stops, command->index, command->upper_bound_x100,
                               (rgb_t) { .r = command->r, .g = command->g, .b = command->b })) {
            ESP_LOGI(TAG, "command SET HUMIDITY COLOR STOP index=%u upper=%+.2f %%RH rgb=%u,%u,%u",
                     command->index, (float)command->upper_bound_x100 / 100.0f, command->r, command->g, command->b);
            render_current_mode();
        } else {
            ESP_LOGW(TAG, "reject humidity color stop index=%u upper=%+.2f %%RH", command->index,
                     (float)command->upper_bound_x100 / 100.0f);
        }
        break;

    default:
        papillon_ble_mode_t planet_mode;
        if (planet_mode_for_command((papillon_ble_command_id_t)command->id, &planet_mode)) {
            set_mode(planet_mode);
            ESP_LOGI(TAG, "command PLANET mode=%u", (unsigned)planet_mode);
        } else {
            ESP_LOGW(TAG, "unknown command 0x%02x", command->id);
        }
        break;
    }

    notify_status();
}

static void command_cb(const papillon_ble_command_t *command, void *ctx)
{
    (void)ctx;

    if (!s_command_queue) {
        return;
    }

    if (xQueueSend(s_command_queue, command, 0) != pdTRUE) {
        ESP_LOGW(TAG, "command queue full, drop command 0x%02x", command->id);
    }
}

static void drain_commands(void)
{
    papillon_ble_command_t command = { 0 };

    while (xQueueReceive(s_command_queue, &command, 0) == pdTRUE) {
        s_idle_elapsed_ms = 0;
        handle_command(&command);
    }
}

static void update_idle_mode(void)
{
    if (s_mode == PAPILLON_BLE_MODE_DEFAULT) {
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

static void render_scan_frame(void)
{
    clear_groups();

    rgb_t color = apply_app_brightness(s_color);
    s_group_a[s_scan_index] = color;
    s_group_b[s_scan_index] = color;
    s_current_led_a = s_scan_index;
    s_current_led_b = s_scan_index;

    ESP_LOGI(TAG, "scan LED No.%02u: A%02u + B%02u", (unsigned)(s_scan_index + 1),
             (unsigned)(s_scan_index + 1), (unsigned)(s_scan_index + 1));

    s_scan_index = (s_scan_index + 1) % BOARD_WS2812_LEDS_PER_GROUP;
}

static void render_rainbow_frame(void)
{
    for (size_t i = 0; i < BOARD_WS2812_LEDS_PER_GROUP; ++i) {
        uint16_t hue = (s_rainbow_frame + i * 360 / BOARD_WS2812_LEDS_PER_GROUP) % 360;
        s_group_a[i] = apply_app_brightness(butterfly_leds_hsv(hue, 255, 255));
        s_group_b[i] = apply_app_brightness(butterfly_leds_hsv((hue + 180) % 360, 255, 255));
    }

    s_current_led_a = INVALID_LED_INDEX;
    s_current_led_b = INVALID_LED_INDEX;
    s_rainbow_frame = (s_rainbow_frame + 4) % 360;
}

static void render_demo_frame(void)
{
    clear_groups();

    size_t phase = s_demo_frame % 3;
    uint16_t hue = (s_demo_frame * 6) % 360;
    for (size_t i = phase; i < BOARD_WS2812_LEDS_PER_GROUP; i += 3) {
        s_group_a[i] = apply_app_brightness(butterfly_leds_hsv((hue + i * 12) % 360, 255, 255));
        s_group_b[i] = apply_app_brightness(butterfly_leds_hsv((hue + 180 + i * 12) % 360, 255, 255));
    }

    s_current_led_a = INVALID_LED_INDEX;
    s_current_led_b = INVALID_LED_INDEX;
    ++s_demo_frame;
}

static void render_planet_frame(void)
{
    static const uint8_t s_planet_breath_min[] = { 18, 24, 20, 22, 18, 16, 18, 16, 14 };
    static const uint8_t s_planet_breath_max[] = { 108, 142, 132, 148, 120, 112, 126, 118, 104 };
    static const uint8_t s_planet_speed[] = { 5, 4, 3, 4, 2, 2, 3, 2, 1 };
    static const uint8_t s_planet_tail[] = { 2, 3, 4, 3, 5, 5, 4, 5, 3 };

    uint8_t planet = planet_index_for_mode(s_mode);
    uint8_t wave = triangle_wave_u8(s_planet_frame + planet * 7, 64);
    uint8_t floor = s_planet_breath_min[planet];
    uint8_t ceiling = s_planet_breath_max[planet];
    uint8_t base_value = floor + (uint16_t)(ceiling - floor) * wave / 255;
    rgb_t base = apply_app_brightness(scale_rgb_value(s_planet_colors[planet], base_value));

    for (size_t i = 0; i < BOARD_WS2812_LEDS_PER_GROUP; ++i) {
        s_group_a[i] = base;
        s_group_b[i] = base;
    }

    uint8_t head_a = (uint8_t)((s_planet_frame * s_planet_speed[planet] + planet) % BOARD_WS2812_LEDS_PER_GROUP);
    uint8_t head_b =
        (uint8_t)((BOARD_WS2812_LEDS_PER_GROUP - 1) -
                  ((s_planet_frame * s_planet_speed[planet] + planet * 2) % BOARD_WS2812_LEDS_PER_GROUP));
    uint8_t tail = s_planet_tail[planet];

    for (uint8_t i = 0; i <= tail; ++i) {
        uint8_t value = (uint8_t)(255 - (uint16_t)i * 150 / (tail + 1));
        rgb_t spark = apply_app_brightness(scale_rgb_value(s_planet_colors[planet], value));
        uint8_t index_a = (head_a + BOARD_WS2812_LEDS_PER_GROUP - i) % BOARD_WS2812_LEDS_PER_GROUP;
        uint8_t index_b = (head_b + i) % BOARD_WS2812_LEDS_PER_GROUP;
        s_group_a[index_a] = spark;
        s_group_b[index_b] = spark;
    }

    s_current_led_a = head_a;
    s_current_led_b = head_b;
    ++s_planet_frame;
}

static void render_default_frame(void)
{
    const size_t color_count = sizeof(s_default_galaxy_colors) / sizeof(s_default_galaxy_colors[0]);
    uint32_t phase = s_default_frame % DEFAULT_BREATH_FRAMES;
    if (phase > DEFAULT_BREATH_HALF_FRAMES) {
        phase = DEFAULT_BREATH_FRAMES - phase;
    }

    uint8_t value = DEFAULT_BREATH_MIN_VALUE +
                    (DEFAULT_BREATH_MAX_VALUE - DEFAULT_BREATH_MIN_VALUE) * phase / DEFAULT_BREATH_HALF_FRAMES;
    rgb_t color = apply_app_brightness(
        scale_rgb_value(s_default_galaxy_colors[(s_default_frame / DEFAULT_BREATH_FRAMES) % color_count], value));

    for (size_t i = 0; i < BOARD_WS2812_LEDS_PER_GROUP; ++i) {
        s_group_a[i] = color;
        s_group_b[i] = color;
    }

    s_current_led_a = INVALID_LED_INDEX;
    s_current_led_b = INVALID_LED_INDEX;
    s_default_frame = (s_default_frame + 1) % (DEFAULT_BREATH_FRAMES * color_count);
}

static uint8_t triangle_wave_u8(uint32_t frame, uint32_t frames)
{
    uint32_t phase = frame % frames;
    uint32_t half = frames / 2;

    if (phase > half) {
        phase = frames - phase;
    }

    return (uint8_t)(phase * 255 / half);
}

static uint8_t alert_brightness(void)
{
    return s_brightness < 96 ? 96 : s_brightness;
}

static uint8_t alert_intensity_for(const env_alert_state_t *alert)
{
    if (!alert_output_active(alert)) {
        return 0;
    }

    if (alert_fast_flash_active(alert)) {
        int64_t elapsed_ms = app_time_ms() - alert->active_start_ms;
        bool on = ((elapsed_ms / ENV_ALERT_FAST_FLASH_MS) % 2) == 0;
        return on ? 255 : 18;
    }

    uint8_t breath = triangle_wave_u8(s_env_alert_frame, ENV_ALERT_BREATH_FRAMES);
    return 36 + (uint16_t)breath * 112 / 255;
}

static rgb_t color_for_stops(const env_color_stop_t stops[ENV_COLOR_STOP_COUNT], int16_t value_x100)
{
    for (size_t i = 0; i < ENV_COLOR_STOP_COUNT; ++i) {
        if (value_x100 <= stops[i].upper_bound_x100) {
            return stops[i].color;
        }
    }
    return stops[ENV_COLOR_STOP_COUNT - 1].color;
}

static bool set_env_color_stop(env_color_stop_t stops[ENV_COLOR_STOP_COUNT], uint8_t index, int16_t upper_bound_x100,
                               rgb_t color)
{
    if (index >= ENV_COLOR_STOP_COUNT) {
        return false;
    }
    if (index > 0 && upper_bound_x100 < stops[index - 1].upper_bound_x100) {
        return false;
    }
    if (index + 1 < ENV_COLOR_STOP_COUNT && upper_bound_x100 > stops[index + 1].upper_bound_x100) {
        return false;
    }

    stops[index].upper_bound_x100 = upper_bound_x100;
    stops[index].color = color;
    return true;
}

static rgb_t temperature_alert_color(void)
{
    return color_for_stops(s_temperature_color_stops, sample_temperature_x100());
}

static rgb_t humidity_alert_color(void)
{
    return color_for_stops(s_humidity_color_stops, (int16_t)sample_humidity_x100());
}

static void fill_alert_side(rgb_t group[BOARD_WS2812_LEDS_PER_GROUP], rgb_t color, uint8_t intensity)
{
    rgb_t scaled = scale_rgb_value(color, alert_brightness());
    uint8_t sparkle_value = intensity > 178 ? 255 : intensity + 77;

    for (size_t i = 0; i < BOARD_WS2812_LEDS_PER_GROUP; ++i) {
        group[i] = scaled;
        if (((i + s_env_alert_frame) % 6) == 0) {
            group[i] = scale_rgb_value(color, sparkle_value);
        }
    }
}

static void render_env_alert_frame(void)
{
    uint8_t temperature_intensity = alert_intensity_for(&s_temperature_alert);
    uint8_t humidity_intensity = alert_intensity_for(&s_humidity_alert);
    bool temperature_active = temperature_intensity > 0;
    bool humidity_active = humidity_intensity > 0;

    if (temperature_active && humidity_active) {
        fill_alert_side(s_group_a, temperature_alert_color(), temperature_intensity);
        fill_alert_side(s_group_b, humidity_alert_color(), humidity_intensity);
    } else if (temperature_active) {
        rgb_t color = temperature_alert_color();
        fill_alert_side(s_group_a, color, temperature_intensity);
        fill_alert_side(s_group_b, color, temperature_intensity);
    } else if (humidity_active) {
        rgb_t color = humidity_alert_color();
        fill_alert_side(s_group_a, color, humidity_intensity);
        fill_alert_side(s_group_b, color, humidity_intensity);
    }

    s_current_led_a = INVALID_LED_INDEX;
    s_current_led_b = INVALID_LED_INDEX;
    ++s_env_alert_frame;
}

static uint32_t frame_interval_ms(void)
{
    if (env_alert_output_active()) {
        return ENV_ALERT_FRAME_MS;
    }

    switch (s_mode) {
    case PAPILLON_BLE_MODE_SCAN:
        return SCAN_FRAME_MS;
    case PAPILLON_BLE_MODE_RAINBOW:
        return RAINBOW_FRAME_MS;
    case PAPILLON_BLE_MODE_DEMO:
        return DEMO_FRAME_MS;
    case PAPILLON_BLE_MODE_PLANET_MERCURY:
    case PAPILLON_BLE_MODE_PLANET_VENUS:
    case PAPILLON_BLE_MODE_PLANET_EARTH:
    case PAPILLON_BLE_MODE_PLANET_MARS:
    case PAPILLON_BLE_MODE_PLANET_JUPITER:
    case PAPILLON_BLE_MODE_PLANET_SATURN:
    case PAPILLON_BLE_MODE_PLANET_URANUS:
    case PAPILLON_BLE_MODE_PLANET_NEPTUNE:
    case PAPILLON_BLE_MODE_PLANET_PLUTO:
        return PLANET_FRAME_MS;
    case PAPILLON_BLE_MODE_DEFAULT:
        return DEFAULT_FRAME_MS;
    default:
        return LOOP_TICK_MS;
    }
}

static void render_current_mode(void)
{
    if (env_alert_output_active()) {
        render_env_alert_frame();
        ESP_ERROR_CHECK(butterfly_leds_show(s_group_a, s_group_b));
        return;
    }

    switch (s_mode) {
    case PAPILLON_BLE_MODE_OFF:
        clear_groups();
        break;

    case PAPILLON_BLE_MODE_FULL:
        fill_groups(s_color);
        break;

    case PAPILLON_BLE_MODE_SCAN:
        render_scan_frame();
        break;

    case PAPILLON_BLE_MODE_RAINBOW:
        render_rainbow_frame();
        break;

    case PAPILLON_BLE_MODE_DEMO:
        render_demo_frame();
        break;

    case PAPILLON_BLE_MODE_DEFAULT:
        render_default_frame();
        break;

    case PAPILLON_BLE_MODE_PLANET_MERCURY:
    case PAPILLON_BLE_MODE_PLANET_VENUS:
    case PAPILLON_BLE_MODE_PLANET_EARTH:
    case PAPILLON_BLE_MODE_PLANET_MARS:
    case PAPILLON_BLE_MODE_PLANET_JUPITER:
    case PAPILLON_BLE_MODE_PLANET_SATURN:
    case PAPILLON_BLE_MODE_PLANET_URANUS:
    case PAPILLON_BLE_MODE_PLANET_NEPTUNE:
    case PAPILLON_BLE_MODE_PLANET_PLUTO:
        render_planet_frame();
        break;

    default:
        clear_groups();
        break;
    }

    ESP_ERROR_CHECK(butterfly_leds_show(s_group_a, s_group_b));
}

void app_main(void)
{
    ESP_LOGI(TAG, "PAPILLON BLE phone debug firmware starting");
    ESP_LOGI(TAG, "GPIO A=%d, GPIO B=%d, LEDs per group=%d", BOARD_WS2812_GROUP_A_GPIO, BOARD_WS2812_GROUP_B_GPIO,
             BOARD_WS2812_LEDS_PER_GROUP);

    s_command_queue = xQueueCreate(8, sizeof(papillon_ble_command_t));
    ESP_ERROR_CHECK(s_command_queue ? ESP_OK : ESP_ERR_NO_MEM);

    ESP_ERROR_CHECK(blue_leds_init());
    ESP_ERROR_CHECK(butterfly_leds_init());
    ESP_ERROR_CHECK(papillon_ble_init(command_cb, NULL));
    ESP_ERROR_CHECK(load_calibration_offsets());

    esp_err_t sensor_ret = hdc1080_init();
    if (sensor_ret == ESP_OK) {
        s_sensor_available = true;
        ESP_LOGI(TAG, "HDC1080 ready on SDA GPIO%d, SCL GPIO%d", BOARD_HDC1080_I2C_SDA_GPIO,
                 BOARD_HDC1080_I2C_SCL_GPIO);
        read_sensor();
    } else {
        ESP_LOGW(TAG, "HDC1080 unavailable: %s", esp_err_to_name(sensor_ret));
    }

    render_current_mode();
    notify_status();

    uint32_t sensor_elapsed_ms = 0;
    uint32_t status_elapsed_ms = 0;
    uint32_t frame_elapsed_ms = 0;

    while (true) {
        update_env_alert_state();
        blue_leds_tick(false, NULL);
        drain_commands();
        update_idle_mode();

        sensor_elapsed_ms += LOOP_TICK_MS;
        status_elapsed_ms += LOOP_TICK_MS;
        frame_elapsed_ms += LOOP_TICK_MS;

        if (sensor_elapsed_ms >= SENSOR_INTERVAL_MS) {
            sensor_elapsed_ms = 0;
            read_sensor();
        }

        if (frame_elapsed_ms >= frame_interval_ms()) {
            frame_elapsed_ms = 0;
            render_current_mode();
        }

        if (status_elapsed_ms >= STATUS_INTERVAL_MS) {
            status_elapsed_ms = 0;
            print_status();
            notify_status();
        }

        vTaskDelay(pdMS_TO_TICKS(LOOP_TICK_MS));
    }
}
