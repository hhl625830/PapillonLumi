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
#include "papillon_espnow.h"
#include "papillon_events.h"
#include "papillon_ota.h"
#include "papillon_pm.h"
#include "papillon_state.h"
#include "papillon_wifi.h"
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
#define SUN_DURATION_MS CONFIG_PAPILLON_SUN_DURATION_MS
#define DEFAULT_BREATH_FRAMES 96
#define DEFAULT_BREATH_HALF_FRAMES (DEFAULT_BREATH_FRAMES / 2)
#define DEFAULT_BREATH_MIN_VALUE 32
#define DEFAULT_BREATH_MAX_VALUE 255
#define INVALID_LED_INDEX 0xff

/* Music 律动 (nest -> butterfly over ESP-NOW). */
#define MUSIC_FRAME_MS 40
#define MUSIC_ENERGY_STALE_US (300 * 1000)
#define MUSIC_ENERGY_FLOOR 24
#define MUSIC_ENERGY_HUE_MAX 280
#define JELLYFISH_FRAME_MS 90
#define AURORA_FRAME_MS 100
#define METEOR_FRAME_MS 70

/* Wave 联动 (MAC-hash phase, design doc scheme A). */
#define WAVE_FRAME_MS 90
#define WAVE_TAIL_LEN 3
#define WAVE_TAIL_MIN 40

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
/* Reported when the HDC1080 has failed past its retry + bus-rebuild budget,
 * so the phone can show "sensor fault" instead of a frozen last reading.
 * Newer bits are ignored by clients that do not know them. */
#define ENV_ALERT_FLAG_SENSOR_FAULT BIT3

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

#define ENV_ALERT_FAST_FLASH_DURATION_MS (60LL * 1000LL)
#define ENV_ALERT_BREATH_FRAMES 96
#define ENV_ALERT_FRAME_MS 80
#define ENV_ALERT_FAST_FLASH_MS 140
#define ENV_COLOR_STOP_COUNT 3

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

typedef struct {
    bool active;
    int64_t active_start_ms;
} env_alert_state_t;

typedef struct {
    int16_t upper_bound_x100;
    rgb_t color;
} env_color_stop_t;

static const char *TAG = "papillon_app";

static void cmd_task(void *arg);
static void render_task(void *arg);
static void sensor_task(void *arg);
static void notify_task(void *arg);
static void idle_task(void *arg);
static void ota_task(void *arg);

/* Task handles are kept for two reasons: the watchdog watches the periodic
 * tasks, and the idle task reports stack headroom so the estimated stack
 * sizes can be verified against a soak run instead of trusted blindly. */
static TaskHandle_t s_cmd_task_handle;
static TaskHandle_t s_render_task_handle;
static TaskHandle_t s_sensor_task_handle;
static TaskHandle_t s_notify_task_handle;
static TaskHandle_t s_persist_task_handle;
static TaskHandle_t s_idle_task_handle;

/* How often the idle task dumps stack/heap headroom. Long enough to keep the
 * log readable, short enough to surface a slow leak inside one test run. */
#define STACK_REPORT_INTERVAL_MS (60u * 1000u)

/* System-wide event group. OTA raises SYS_EVT_OTA_BUSY for the entire upgrade
 * so that tasks touching the SPI flash can stay out of its way. */
#define SYS_EVT_OTA_BUSY BIT0

static EventGroupHandle_t s_sys_events;

static void render_current_mode(void);
static uint8_t triangle_wave_u8(uint32_t frame, uint32_t frames);
static bool set_env_color_stop(env_color_stop_t stops[ENV_COLOR_STOP_COUNT], uint8_t index, int16_t upper_bound_x100,
                               rgb_t color);
static void check_sun_effect_timeout(void);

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

/* The following state variables and env_alert_flags() helper are declared
 * without `static` so that papillon_state.c can read them across the
 * protocol/domain boundary. Every external consumer must go through
 * papillon_state_snapshot() — do not access these from new code. */
papillon_ble_mode_t s_mode = PAPILLON_BLE_MODE_DEFAULT;
/* Tracks whether the strips are already latched to all-black. WS2812 stores
 * its last frame, so in OFF mode we only need to push the black frame once;
 * re-rendering it every tick just keeps the RMT bus busy for nothing. */
static bool s_leds_dark = false;
static rgb_t s_color = { .r = 255, .g = 255, .b = 255 };
uint8_t s_brightness = 255;
uint8_t s_current_led_a = INVALID_LED_INDEX;
uint8_t s_current_led_b = INVALID_LED_INDEX;
static size_t s_scan_index;
static uint16_t s_rainbow_frame;
static uint16_t s_demo_frame;
static uint16_t s_planet_frame;
static uint32_t s_default_frame;
static uint32_t s_idle_elapsed_ms;
static uint32_t s_env_alert_frame;
static int64_t s_last_command_received_us;
static volatile bool s_persistence_dirty;
static int64_t s_persistence_dirty_since_us;
static bool s_ota_in_progress;
/* Bitfield reported to the phone via the status packet (PAPILLON_BLE_WIFI_STATUS_*).
 * Non-static so papillon_state_snapshot() can read it. Tells the user whether the
 * butterfly's network was configured successfully without reading the serial log. */
uint8_t s_wifi_status = 0;
static int64_t s_sun_transition_start_us;
static uint8_t s_music_energy;
static int64_t s_music_energy_rx_us;
static uint32_t s_wave_frame;
static uint32_t s_jellyfish_frame;
static uint32_t s_aurora_frame;
static uint32_t s_meteor_frame;
static uint8_t s_wave_phase;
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

        if (s_persistence_dirty) {
            int64_t now_us = esp_timer_get_time();
            if (s_persistence_dirty_since_us == 0) {
                s_persistence_dirty_since_us = now_us;
            } else if ((now_us - s_persistence_dirty_since_us) >= PERSISTENCE_DEBOUNCE_US) {
                /* Single commit covers all 4 keys: temp/hum offsets +
                 * temp/hum warn thresholds. Hold the flash lock across the
                 * write: an NVS commit disables the cache, and it must not
                 * happen while the chip is asleep or mid frequency change. */
                papillon_pm_flash_acquire();
                esp_err_t save_ret = save_calibration_offsets();
                papillon_pm_flash_release();

                if (save_ret == ESP_OK) {
                    s_persistence_dirty = false;
                    s_persistence_dirty_since_us = 0;
                } else {
                    /* Failure: keep dirty, retry next cycle. */
                    s_persistence_dirty_since_us = now_us;
                }
            }
        } else {
            s_persistence_dirty_since_us = 0;
        }
        vTaskDelay(pdMS_TO_TICKS(PERSISTENCE_POLL_MS));
    }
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

static rgb_t mix_rgb(rgb_t a, rgb_t b, uint16_t progress)
{
    if (progress > 1000) {
        progress = 1000;
    }
    rgb_t out = {
        .r = (uint8_t)(a.r + ((int32_t)b.r - a.r) * progress / 1000),
        .g = (uint8_t)(a.g + ((int32_t)b.g - a.g) * progress / 1000),
        .b = (uint8_t)(a.b + ((int32_t)b.b - a.b) * progress / 1000),
    };
    return out;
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

/* Additive RGB complement: red<->cyan, green<->magenta, blue<->yellow. */
static rgb_t complementary_color(rgb_t color)
{
    rgb_t comp = {
        .r = (uint8_t)(255 - color.r),
        .g = (uint8_t)(255 - color.g),
        .b = (uint8_t)(255 - color.b),
    };
    return comp;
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

static bool temperature_warning_active(void)
{
    return s_sensor_filter_ready &&
           s_sensor_calibrated_sample.temperature_c >= (float)s_temperature_warn_c;
}

static bool humidity_warning_active(void)
{
    return s_sensor_filter_ready &&
           s_sensor_calibrated_sample.humidity_percent >= (float)s_humidity_warn_pct;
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

uint8_t env_alert_flags(void)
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

    papillon_env_alert_changed_t evt = {
        .temperature_active = s_temperature_alert.active,
        .humidity_active = s_humidity_alert.active,
        .fast_flash = env_alert_fast_flash_active(),
    };
    esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_ENV_ALERT_CHANGED, &evt, sizeof(evt), 0);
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
    if (s_sensor_filter_ready) {
        ESP_LOGD(TAG,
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
        ESP_LOGD(TAG,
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

static void reset_effect_phase(void)
{
    s_scan_index = 0;
    s_rainbow_frame = 0;
    s_demo_frame = 0;
    s_planet_frame = 0;
    s_default_frame = 0;
    s_wave_frame = 0;
    s_jellyfish_frame = 0;
    s_aurora_frame = 0;
    s_meteor_frame = 0;
    /* (Re)start any sunrise/sunset ramp from "now". Only read while in
     * SUNRISE/SUNSET mode, so resetting it on every mode switch is harmless. */
    s_sun_transition_start_us = esp_timer_get_time();
}

/* Hash the Wi-Fi STA MAC's last bytes into a stable 0..LEDs-per-group-1 wave
 * phase offset. Called once after ESP-NOW (and thus Wi-Fi) is up. */
static void init_wave_phase(void)
{
    uint8_t mac[6] = { 0 };
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
        s_wave_phase = 0;
        ESP_LOGW(TAG, "read MAC failed, wave phase defaulting to 0");
        return;
    }
    s_wave_phase = (uint8_t)((mac[4] + mac[5]) % BOARD_WS2812_LEDS_PER_GROUP);
    ESP_LOGI(TAG, "wave phase=%u (mac ...%02x%02x)", (unsigned)s_wave_phase, mac[4], mac[5]);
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
        s_music_energy = 0;
        s_music_energy_rx_us = esp_timer_get_time();
        ESP_LOGI(TAG, "command MUSIC MODE");
        break;

    case PAPILLON_BLE_CMD_MUSIC_ENERGY:
        /* Best-effort stream: just refresh the latest energy + timestamp.
         * Time decay in render_music_frame falls back to the floor when the
         * stream stops. Logged at debug level — this fires every ~80 ms. */
        s_music_energy = command->energy;
        s_music_energy_rx_us = esp_timer_get_time();
        ESP_LOGD(TAG, "music energy %u", (unsigned)s_music_energy);
        break;

    case PAPILLON_BLE_CMD_WAVE:
        set_mode(PAPILLON_BLE_MODE_WAVE);
        ESP_LOGI(TAG, "command WAVE (phase %u)", (unsigned)s_wave_phase);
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
        s_persistence_dirty = true;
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
        s_persistence_dirty = true;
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
        if (set_env_color_stop(s_temperature_color_stops, command->index, command->upper_bound_x100,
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
        if (set_env_color_stop(s_humidity_color_stops, command->index, command->upper_bound_x100,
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
        s_persistence_dirty = true;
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
        s_persistence_dirty = true;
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
    if (elapsed_us < (int64_t)SUN_DURATION_MS * 1000LL) {
        return;
    }

    ESP_LOGI(TAG, "sun effect finished after %u ms, enter default mode", (unsigned)SUN_DURATION_MS);
    set_mode(PAPILLON_BLE_MODE_DEFAULT);
    render_current_mode();
    notify_status();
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

static void render_complementary_frame(void)
{
    /* Wing A shows the chosen colour, wing B its RGB complement. Static, so
     * it shares the FULL mode's re-render cadence. */
    rgb_t color_a = apply_app_brightness(s_color);
    rgb_t color_b = apply_app_brightness(complementary_color(s_color));

    for (size_t i = 0; i < BOARD_WS2812_LEDS_PER_GROUP; ++i) {
        s_group_a[i] = color_a;
        s_group_b[i] = color_b;
    }

    s_current_led_a = INVALID_LED_INDEX;
    s_current_led_b = INVALID_LED_INDEX;
}

/* 45 min "butterfly day rhythm": sunrise wakes from deep blue to warm white;
 * sunset retreats from gold to violet and low ember. Progress is wall-clock
 * (esp_timer) so the ramp is smooth regardless of the LED frame cadence. */
static void render_sun_frame(bool sunrise)
{
    int64_t elapsed_us = esp_timer_get_time() - s_sun_transition_start_us;
    if (elapsed_us < 0) {
        elapsed_us = 0;
    }
    uint32_t elapsed_ms = (uint32_t)(elapsed_us / 1000);
    if (elapsed_ms > SUN_DURATION_MS) {
        elapsed_ms = SUN_DURATION_MS;
    }

    uint32_t progress = (uint32_t)((uint64_t)elapsed_ms * 1000 / SUN_DURATION_MS);
    uint8_t breath = triangle_wave_u8((uint32_t)(elapsed_ms / 600), 96);
    uint8_t sparkle = triangle_wave_u8((uint32_t)(elapsed_ms / 900), 32);
    rgb_t body;
    rgb_t edge;
    uint8_t body_value;
    uint8_t edge_value;

    if (sunrise) {
        if (progress < 111) {
            body = mix_rgb((rgb_t) { 8, 16, 42 }, (rgb_t) { 24, 34, 72 }, progress * 1000 / 111);
            edge = body;
            body_value = 8 + (uint8_t)((uint32_t)breath * 10 / 255);
            edge_value = body_value;
        } else if (progress < 333) {
            uint16_t p = (uint16_t)((progress - 111) * 1000 / 222);
            body = mix_rgb((rgb_t) { 24, 34, 72 }, (rgb_t) { 255, 122, 122 }, p);
            edge = mix_rgb((rgb_t) { 255, 112, 68 }, (rgb_t) { 255, 176, 118 }, p);
            body_value = 18 + (uint8_t)((uint32_t)p * 42 / 1000);
            edge_value = 30 + (uint8_t)((uint32_t)breath * 30 / 255);
        } else if (progress < 667) {
            uint16_t p = (uint16_t)((progress - 333) * 1000 / 334);
            body = mix_rgb((rgb_t) { 255, 122, 122 }, (rgb_t) { 255, 190, 70 }, p);
            edge = mix_rgb((rgb_t) { 255, 176, 118 }, (rgb_t) { 255, 214, 120 }, p);
            body_value = 60 + (uint8_t)((uint32_t)p * 90 / 1000);
            edge_value = 80 + (uint8_t)((uint32_t)sparkle * 36 / 255);
        } else if (progress < 889) {
            uint16_t p = (uint16_t)((progress - 667) * 1000 / 222);
            body = mix_rgb((rgb_t) { 255, 190, 70 }, (rgb_t) { 255, 236, 210 }, p);
            edge = mix_rgb((rgb_t) { 255, 214, 120 }, (rgb_t) { 255, 244, 224 }, p);
            body_value = 150 + (uint8_t)((uint32_t)p * 28 / 1000);
            edge_value = 156 + (uint8_t)((uint32_t)breath * 22 / 255);
        } else {
            uint16_t p = (uint16_t)((progress - 889) * 1000 / 111);
            body = mix_rgb((rgb_t) { 255, 236, 210 }, (rgb_t) { 255, 226, 160 }, p);
            edge = mix_rgb((rgb_t) { 255, 244, 224 }, (rgb_t) { 255, 204, 90 }, sparkle);
            body_value = 162;
            edge_value = 132 + (uint8_t)((uint32_t)sparkle * 38 / 255);
        }
    } else {
        if (progress < 222) {
            body = mix_rgb((rgb_t) { 255, 236, 210 }, (rgb_t) { 255, 190, 64 }, progress * 1000 / 222);
            edge = mix_rgb((rgb_t) { 255, 222, 128 }, (rgb_t) { 255, 156, 58 }, sparkle);
            body_value = 166 - (uint8_t)((uint32_t)progress * 24 / 222);
            edge_value = 132 + (uint8_t)((uint32_t)breath * 32 / 255);
        } else if (progress < 556) {
            uint16_t p = (uint16_t)((progress - 222) * 1000 / 334);
            body = mix_rgb((rgb_t) { 255, 190, 64 }, (rgb_t) { 116, 62, 180 }, p);
            edge = mix_rgb((rgb_t) { 255, 94, 82 }, (rgb_t) { 92, 70, 190 }, p);
            body_value = 142 - (uint8_t)((uint32_t)p * 52 / 1000);
            edge_value = 126 - (uint8_t)((uint32_t)p * 38 / 1000);
        } else if (progress < 778) {
            uint16_t p = (uint16_t)((progress - 556) * 1000 / 222);
            body = mix_rgb((rgb_t) { 116, 62, 180 }, (rgb_t) { 22, 28, 74 }, p);
            edge = mix_rgb((rgb_t) { 92, 70, 190 }, (rgb_t) { 45, 28, 88 }, p);
            body_value = 90 - (uint8_t)((uint32_t)p * 42 / 1000);
            edge_value = 80 - (uint8_t)((uint32_t)p * 36 / 1000);
        } else if (progress < 956) {
            uint16_t p = (uint16_t)((progress - 778) * 1000 / 178);
            body = mix_rgb((rgb_t) { 22, 28, 74 }, (rgb_t) { 48, 18, 20 }, p);
            edge = mix_rgb((rgb_t) { 96, 40, 26 }, (rgb_t) { 128, 54, 24 }, sparkle);
            body_value = 38 - (uint8_t)((uint32_t)p * 16 / 1000);
            edge_value = 30 + (uint8_t)((uint32_t)sparkle * 18 / 255);
        } else {
            uint16_t p = (uint16_t)((progress - 956) * 1000 / 44);
            body = mix_rgb((rgb_t) { 48, 18, 20 }, (rgb_t) { 7, 10, 24 }, p);
            edge = mix_rgb((rgb_t) { 128, 54, 24 }, (rgb_t) { 10, 8, 18 }, p);
            body_value = 20 - (uint8_t)((uint32_t)p * 12 / 1000);
            edge_value = 18 - (uint8_t)((uint32_t)p * 10 / 1000);
        }
    }

    rgb_t body_scaled = apply_app_brightness(scale_rgb_value(body, body_value));
    rgb_t edge_scaled = apply_app_brightness(scale_rgb_value(edge, edge_value));
    for (size_t i = 0; i < BOARD_WS2812_LEDS_PER_GROUP; ++i) {
        bool is_edge = (i == 0 || i == BOARD_WS2812_LEDS_PER_GROUP - 1 ||
                        ((elapsed_ms / 700) + i) % 11 == 0);
        s_group_a[i] = is_edge ? edge_scaled : body_scaled;
        s_group_b[i] = (((elapsed_ms / 700) + i + 1) % 11 == 0) ? edge_scaled : body_scaled;
    }

    s_current_led_a = INVALID_LED_INDEX;
    s_current_led_b = INVALID_LED_INDEX;
}

static void render_sunrise_frame(void)
{
    render_sun_frame(true);
}

static void render_sunset_frame(void)
{
    render_sun_frame(false);
}

/* Music 律动: energy (0-255) drives hue (0=red .. 280=purple) and a brightness
 * floor, with time decay so the wings fall back when the nest stops pushing. */
static void render_music_frame(void)
{
    uint8_t energy = s_music_energy;
    if (esp_timer_get_time() - s_music_energy_rx_us > MUSIC_ENERGY_STALE_US) {
        energy = 0;
    }

    uint16_t hue = (uint16_t)((uint32_t)energy * MUSIC_ENERGY_HUE_MAX / 255);
    uint8_t value = MUSIC_ENERGY_FLOOR +
                    (uint8_t)((uint32_t)(255 - MUSIC_ENERGY_FLOOR) * energy / 255);
    rgb_t color = apply_app_brightness(butterfly_leds_hsv(hue, 255, value));

    for (size_t i = 0; i < BOARD_WS2812_LEDS_PER_GROUP; ++i) {
        s_group_a[i] = color;
        s_group_b[i] = color;
    }
    s_current_led_a = INVALID_LED_INDEX;
    s_current_led_b = INVALID_LED_INDEX;
}

/* Wave 联动: a bright head sweeps each wing with a short fading tail. The
 * phase is a fixed per-device offset hashed from the MAC, so every butterfly
 * in the group sits at a different point of the same wave — no per-device
 * addressing required (design doc section 4.2, scheme A). */
static void render_wave_frame(void)
{
    clear_groups();

    uint8_t head = (uint8_t)((s_wave_frame + s_wave_phase) % BOARD_WS2812_LEDS_PER_GROUP);

    for (uint8_t i = 0; i <= WAVE_TAIL_LEN; ++i) {
        uint8_t value = 255 - (uint16_t)i * (255 - WAVE_TAIL_MIN) / WAVE_TAIL_LEN;
        rgb_t color = apply_app_brightness(scale_rgb_value(s_color, value));
        uint8_t idx = (uint8_t)((head + BOARD_WS2812_LEDS_PER_GROUP - i) % BOARD_WS2812_LEDS_PER_GROUP);
        s_group_a[idx] = color;
        s_group_b[idx] = color;
    }

    s_current_led_a = head;
    s_current_led_b = head;
    ++s_wave_frame;
}

/* Jellyfish: a dim deep-sea floor with four separated cyan/violet tentacles.
 * Keeping the floor dark makes the slow tentacle pulse visible on camera. */
static void render_jellyfish_frame(void)
{
    uint8_t breath = triangle_wave_u8(s_jellyfish_frame, 96);

    for (size_t i = 0; i < BOARD_WS2812_LEDS_PER_GROUP; ++i) {
        uint8_t tentacle_phase = (uint8_t)((i + s_jellyfish_frame / 8) % 4);
        bool tentacle = tentacle_phase == 0;
        uint8_t ripple = triangle_wave_u8(s_jellyfish_frame * 2 + i * 11, 64);
        uint8_t value = tentacle
                            ? (uint8_t)(24 + (uint16_t)breath * 48 / 255 + (uint16_t)ripple * 34 / 255)
                            : (uint8_t)(5 + (uint16_t)breath * 7 / 255);
        bool violet = (i % 4) >= 2;
        uint16_t hue_a = violet ? 272 : 184;
        uint16_t hue_b = violet ? 292 : 202;
        s_group_a[i] = apply_app_brightness(butterfly_leds_hsv(hue_a, 255, value));
        s_group_b[i] = apply_app_brightness(butterfly_leds_hsv(hue_b, 255, value));
    }

    s_current_led_a = INVALID_LED_INDEX;
    s_current_led_b = INVALID_LED_INDEX;
    ++s_jellyfish_frame;
}

/* Aurora: a broad green/blue curtain that drifts in opposite directions on
 * the two wings, with occasional rose-violet edges. */
static void render_aurora_frame(void)
{
    uint8_t breath = triangle_wave_u8(s_aurora_frame, 128);

    for (size_t i = 0; i < BOARD_WS2812_LEDS_PER_GROUP; ++i) {
        uint8_t wave_a = triangle_wave_u8(s_aurora_frame + i * 13, 72);
        uint8_t wave_b = triangle_wave_u8(s_aurora_frame + (BOARD_WS2812_LEDS_PER_GROUP - i) * 13, 72);
        uint8_t value_a = 8 + (uint16_t)breath * 14 / 255 + (uint16_t)wave_a * 48 / 255;
        uint8_t value_b = 8 + (uint16_t)breath * 14 / 255 + (uint16_t)wave_b * 48 / 255;
        uint16_t hue_a = (uint16_t)(142 + (s_aurora_frame / 4 + i * 7) % 70);
        uint16_t hue_b = (uint16_t)(158 + (s_aurora_frame / 5 + (BOARD_WS2812_LEDS_PER_GROUP - i) * 7) % 62);
        s_group_a[i] = apply_app_brightness(butterfly_leds_hsv(hue_a, 255, value_a));
        s_group_b[i] = apply_app_brightness(butterfly_leds_hsv(hue_b, 255, value_b));
    }

    s_current_led_a = INVALID_LED_INDEX;
    s_current_led_b = INVALID_LED_INDEX;
    ++s_aurora_frame;
}

/* Meteor: two comet heads cross the wings in opposite directions, leaving a
 * short warm/cool tail against a low blue night-sky floor. */
static void render_meteor_frame(void)
{
    rgb_t sky = apply_app_brightness(scale_rgb_value((rgb_t) { 18, 30, 76 }, 90));
    for (size_t i = 0; i < BOARD_WS2812_LEDS_PER_GROUP; ++i) {
        s_group_a[i] = sky;
        s_group_b[i] = sky;
    }

    uint8_t head_a = (uint8_t)(s_meteor_frame % BOARD_WS2812_LEDS_PER_GROUP);
    uint8_t head_b = (uint8_t)((BOARD_WS2812_LEDS_PER_GROUP - 1) -
                               (s_meteor_frame % BOARD_WS2812_LEDS_PER_GROUP));
    for (uint8_t i = 0; i <= 4; ++i) {
        uint8_t value = 255 - (uint16_t)i * 170 / 5;
        rgb_t warm = apply_app_brightness(scale_rgb_value((rgb_t) { 255, 154, 76 }, value));
        rgb_t cool = apply_app_brightness(scale_rgb_value((rgb_t) { 100, 210, 255 }, value));
        s_group_a[(head_a + BOARD_WS2812_LEDS_PER_GROUP - i) % BOARD_WS2812_LEDS_PER_GROUP] = warm;
        s_group_b[(head_b + i) % BOARD_WS2812_LEDS_PER_GROUP] = cool;
    }

    s_current_led_a = head_a;
    s_current_led_b = head_b;
    ++s_meteor_frame;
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

static uint32_t base_frame_interval_ms(void)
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
    case PAPILLON_BLE_MODE_MUSIC:
        return MUSIC_FRAME_MS;
    case PAPILLON_BLE_MODE_WAVE:
        return WAVE_FRAME_MS;
    case PAPILLON_BLE_MODE_JELLYFISH:
        return JELLYFISH_FRAME_MS;
    case PAPILLON_BLE_MODE_AURORA:
        return AURORA_FRAME_MS;
    case PAPILLON_BLE_MODE_METEOR:
        return METEOR_FRAME_MS;
    default:
        return LOOP_TICK_MS;
    }
}

/* Stretch every animation cadence by the configured factor. Refresh rate is
 * the easiest current saving to buy: the LED strips are by far the largest
 * load on the board, and most effects are indistinguishable at half rate. */
static uint32_t frame_interval_ms(void)
{
    return (uint32_t)((uint64_t)base_frame_interval_ms() * CONFIG_PAPILLON_LOW_POWER_FRAME_SCALE / 100);
}

/* Push the current frame to the WS2812 strips, self-healing on RMT faults.
 * A stuck RMT peripheral is released and re-initialized once per frame at
 * most, so a hardware glitch never aborts the firmware (the old code used
 * ESP_ERROR_CHECK, which would panic the whole chip). */
static void render_show(void)
{
    esp_err_t ret = butterfly_leds_show(s_group_a, s_group_b);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "LED show failed (%s), resetting RMT", esp_err_to_name(ret));
        butterfly_leds_reset();
    }
}

static void render_current_mode(void)
{
    if (env_alert_output_active()) {
        render_env_alert_frame();
        render_show();
        s_leds_dark = false;
        return;
    }

    switch (s_mode) {
    case PAPILLON_BLE_MODE_OFF:
        /* Strips latch the last frame, so a single black push is enough to
         * keep them dark. Skip the RMT transfer on every subsequent tick. */
        if (!s_leds_dark) {
            clear_groups();
            render_show();
            s_leds_dark = true;
        }
        return;

    case PAPILLON_BLE_MODE_FULL:
        fill_groups(s_color);
        break;

    case PAPILLON_BLE_MODE_SCAN:
        render_scan_frame();
        break;

    case PAPILLON_BLE_MODE_RAINBOW:
        render_rainbow_frame();
        break;

    case PAPILLON_BLE_MODE_COMPLEMENTARY:
        render_complementary_frame();
        break;

    case PAPILLON_BLE_MODE_SUNRISE:
        render_sunrise_frame();
        break;

    case PAPILLON_BLE_MODE_SUNSET:
        render_sunset_frame();
        break;

    case PAPILLON_BLE_MODE_DEMO:
        render_demo_frame();
        break;

    case PAPILLON_BLE_MODE_DEFAULT:
        render_default_frame();
        break;

    case PAPILLON_BLE_MODE_MUSIC:
        render_music_frame();
        break;

    case PAPILLON_BLE_MODE_WAVE:
        render_wave_frame();
        break;

    case PAPILLON_BLE_MODE_JELLYFISH:
        render_jellyfish_frame();
        break;

    case PAPILLON_BLE_MODE_AURORA:
        render_aurora_frame();
        break;

    case PAPILLON_BLE_MODE_METEOR:
        render_meteor_frame();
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

    render_show();
    s_leds_dark = false;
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
 * Runs on a 10 KB stack because TLS/HTTP need deep call stacks. ESP-NOW channel
 * hopping is suspended for the duration so it cannot rip the radio off the AP. */
static void ota_task(void *arg)
{
    (void)arg;

    char ssid[33] = { 0 };
    char password[65] = { 0 };

    /* Claim the SPI flash for the whole upgrade so persistence_task holds its
     * NVS commits. Cleared on every exit path in the done: block below. */
    if (s_sys_events != NULL) {
        xEventGroupSetBits(s_sys_events, SYS_EVT_OTA_BUSY);
    }

    /* The download runs for minutes and writes the app partition in 4 KB
     * chunks; sleeping or changing the flash clock mid-write corrupts the
     * image. Hold the chip awake for the entire sequence. */
    papillon_pm_ota_acquire();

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

#if CONFIG_PAPILLON_ESPNOW_ENABLE
    papillon_espnow_suspend();
#endif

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

#if CONFIG_PAPILLON_ESPNOW_ENABLE
    papillon_espnow_resume();
#endif

done:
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

    s_command_queue = xQueueCreate(8, sizeof(papillon_ble_command_t));
    ESP_ERROR_CHECK(s_command_queue ? ESP_OK : ESP_ERR_NO_MEM);

    s_sys_events = xEventGroupCreate();
    ESP_ERROR_CHECK(s_sys_events ? ESP_OK : ESP_ERR_NO_MEM);

    /* Enable dynamic frequency scaling before any peripheral is touched, so
     * every RMT / I2C / flash transfer from here on runs under its PM lock. */
    ESP_ERROR_CHECK_WITHOUT_ABORT(papillon_pm_init());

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

#if CONFIG_PAPILLON_ESPNOW_ENABLE
    /* Group control: share the BLE command queue so ESP-NOW commands are
     * handled by exactly the same code path. */
    esp_err_t espnow_ret = papillon_espnow_init(command_cb, NULL);
    if (espnow_ret != ESP_OK) {
        ESP_LOGW(TAG, "ESP-NOW group control unavailable: %s", esp_err_to_name(espnow_ret));
    } else {
        init_wave_phase();
    }
#endif

    esp_err_t sensor_ret = hdc1080_init();
    if (sensor_ret == ESP_OK) {
        s_sensor_available = true;
        ESP_LOGI(TAG, "HDC1080 ready on SDA GPIO%d, SCL GPIO%d", BOARD_HDC1080_I2C_SDA_GPIO,
                 BOARD_HDC1080_I2C_SCL_GPIO);
        read_sensor();
    } else {
        ESP_LOGW(TAG, "HDC1080 unavailable: %s", esp_err_to_name(sensor_ret));
    }

    ESP_ERROR_CHECK(papillon_events_init());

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
    /* This image booted far enough to initialise everything — mark it valid so
     * the bootloader won't roll back to factory. No-op for the factory slot. */
    esp_ota_mark_app_valid_cancel_rollback();
#endif

    /* app_main has no work left; deleting it leaves the FreeRTOS IDLE
     * task (prio 0) free to run, which keeps the task watchdog happy. */
    vTaskDelete(NULL);
}
