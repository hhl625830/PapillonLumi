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
#include "firmware_stamp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "papillon_battery.h"
#include "papillon_ble.h"
#include "papillon_daynight.h"
#include "papillon_effects.h"
#include "papillon_events.h"
#include "papillon_flash_guard.h"
#include "papillon_persistence.h"
#include "papillon_runtime.h"
#include "papillon_sensor.h"
#include "papillon_ota.h"
#include "papillon_sun_schedule.h"
#include "papillon_pm.h"
#include "papillon_state.h"
#include "papillon_wifi.h"
#include "sdkconfig.h"

#define LOOP_TICK_MS 50
#define STATUS_INTERVAL_MS 2000
/* 空闲回退：累计未收到任何命令超过此时长（蓝牙连着也照算），电子蝴蝶回到
 * 待机态——星栖（DEFAULT）模式 + 暗亮度（IDLE_BRIGHTNESS）。默认 120s 给足
 * "只是看着不动手"的窗口，避免刚摆好就暗下去；可按需调小/调大。 */
#ifndef CONFIG_PAPILLON_IDLE_FALLBACK_TIMEOUT_MS
#define IDLE_FALLBACK_TIMEOUT_MS (120u * 1000u)
#else
#define IDLE_FALLBACK_TIMEOUT_MS CONFIG_PAPILLON_IDLE_FALLBACK_TIMEOUT_MS
#endif
/* 空闲回退时的待机亮度。默认 20：明显比 208 下限暗得多，作为"没人动它"的
 * 弱待机光，同时仍可见。 */
#ifndef CONFIG_PAPILLON_IDLE_BRIGHTNESS
#define IDLE_BRIGHTNESS 20
#else
#define IDLE_BRIGHTNESS CONFIG_PAPILLON_IDLE_BRIGHTNESS
#endif

#define STATUS_FLAG_SENSOR_AVAILABLE BIT0
#define STATUS_FLAG_SENSOR_READ_OK BIT1
#define STATUS_FLAG_BLE_CONNECTED BIT2
#define STATUS_FLAG_NOTIFY_ENABLED BIT3
#define STATUS_FLAG_SENSOR_FILTER_READY BIT4
#define STATUS_FLAG_TEMPERATURE_WARNING BIT5
#define STATUS_FLAG_HUMIDITY_WARNING BIT6
/* BIT7 was the last free bit in the status flags byte. Set while the day/night
 * scheduler has put the butterfly to sleep for the night: the mini program can
 * show "休眠中" instead of the plain OFF it would otherwise infer from mode 0,
 * and older phone builds simply ignore an unknown bit. */
#define STATUS_FLAG_NIGHT_ASLEEP BIT7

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



static const char *TAG = "papillon_app";

static void cmd_task(void *arg);
static void render_task(void *arg);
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
static int64_t s_last_command_received_us;
/* Bitfield reported to the phone via the status packet (PAPILLON_BLE_WIFI_STATUS_*).
 * Non-static so papillon_state_snapshot() can read it. Tells the user whether the
 * butterfly's network was configured successfully without reading the serial log. */
uint8_t status_flags(void)
{
    papillon_sensor_snapshot_t sensor = {0};
    papillon_sensor_snapshot(&sensor);
    uint8_t flags = 0;
    if (sensor.available) flags |= STATUS_FLAG_SENSOR_AVAILABLE;
    if (sensor.read_ok) flags |= STATUS_FLAG_SENSOR_READ_OK;
    if (papillon_ble_is_connected()) flags |= STATUS_FLAG_BLE_CONNECTED;
    if (papillon_ble_is_notify_enabled()) flags |= STATUS_FLAG_NOTIFY_ENABLED;
    if (sensor.filter_ready) flags |= STATUS_FLAG_SENSOR_FILTER_READY;
    if (papillon_sensor_temperature_warning_active()) flags |= STATUS_FLAG_TEMPERATURE_WARNING;
    if (papillon_sensor_humidity_warning_active()) flags |= STATUS_FLAG_HUMIDITY_WARNING;
    if (papillon_daynight_is_asleep()) flags |= STATUS_FLAG_NIGHT_ASLEEP;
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
        papillon_runtime_set_wifi_status_bits(PAPILLON_BLE_WIFI_STATUS_CRED_RECEIVED);
        ESP_LOGI(TAG, "Wi-Fi credentials received OK — flagging for phone");
    } else {
        papillon_runtime_set_wifi_status_bits(PAPILLON_BLE_WIFI_STATUS_ERROR);
        ESP_LOGW(TAG, "Wi-Fi credentials malformed — flagging error for phone");
    }
    notify_status();
}

static void print_status(void)
{
    uint8_t alert = env_alert_flags();
    bool temp_alert = (alert & PAPILLON_ENV_ALERT_FLAG_TEMPERATURE_ACTIVE) != 0;
    bool hum_alert = (alert & PAPILLON_ENV_ALERT_FLAG_HUMIDITY_ACTIVE) != 0;
    bool fast_flash = (alert & PAPILLON_ENV_ALERT_FLAG_FAST_FLASH) != 0;
    papillon_sensor_snapshot_t sensor = {0};
    papillon_sensor_snapshot(&sensor);

    /* Highlighted LEDs are renderer-owned state; read them through the effect
     * API instead of reaching into the globals. */
    uint8_t current_led_a = 0;
    uint8_t current_led_b = 0;
    papillon_effects_current_leds(&current_led_a, &current_led_b);

    if (sensor.filter_ready) {
        ESP_LOGD(TAG,
                 "status raw=%.2f C %.2f %%RH filtered=%.2f C %.2f %%RH calibrated=%.2f C %.2f %%RH offsets=%+.2f C %+.2f %%RH last_read=%s mode=%u brightness=%u ledA=%u ledB=%u env_warn=temp:%s hum:%s alert=temp:%s hum:%s fast:%s flags=0x%02x",
                 sensor.raw.temperature_c, sensor.raw.humidity_percent,
                 sensor.filtered.temperature_c, sensor.filtered.humidity_percent,
                 sensor.calibrated.temperature_c, sensor.calibrated.humidity_percent,
                 (float)sensor.calibration.temperature_offset_x100 / 100.0f,
                 (float)sensor.calibration.humidity_offset_x100 / 100.0f,
                 sensor.read_ok ? "ok" : "failed", (unsigned)papillon_runtime_get_mode(),
                 (unsigned)papillon_runtime_get_brightness(),
                 (unsigned)current_led_a, (unsigned)current_led_b,
                 papillon_sensor_temperature_warning_active() ? "yes" : "no",
                 papillon_sensor_humidity_warning_active() ? "yes" : "no",
                 temp_alert ? "yes" : "no", hum_alert ? "yes" : "no", fast_flash ? "yes" : "no",
                 (unsigned)status_flags());
    } else {
        ESP_LOGD(TAG,
                 "status sensor=unavailable mode=%u brightness=%u ledA=%u ledB=%u env_warn=temp:%s hum:%s alert=temp:%s hum:%s fast:%s flags=0x%02x",
                 (unsigned)papillon_runtime_get_mode(), (unsigned)papillon_runtime_get_brightness(),
                 (unsigned)current_led_a, (unsigned)current_led_b,
                 papillon_sensor_temperature_warning_active() ? "yes" : "no",
                 papillon_sensor_humidity_warning_active() ? "yes" : "no",
                 temp_alert ? "yes" : "no", hum_alert ? "yes" : "no", fast_flash ? "yes" : "no",
                 (unsigned)status_flags());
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
    papillon_ble_mode_t old_mode = papillon_runtime_get_mode();
    if (old_mode != mode) {
        ESP_LOGI(TAG, "mode changed: %u -> %u", (unsigned)old_mode, (unsigned)mode);
        papillon_mode_changed_t evt = { .mode = (uint8_t)mode };
        esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_MODE_CHANGED, &evt, sizeof(evt), 0);
    }
    papillon_runtime_set_mode(mode);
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
        papillon_runtime_set_color((rgb_t) { .r = 255, .g = 255, .b = 255 });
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
        papillon_runtime_set_color((rgb_t) { .r = command->r, .g = command->g, .b = command->b });
        set_mode(PAPILLON_BLE_MODE_FULL);
        {
            rgb_t color = papillon_runtime_get_color();
            papillon_color_changed_t evt = { .r = color.r, .g = color.g, .b = color.b };
            esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_COLOR_CHANGED, &evt, sizeof(evt), 0);
        }
        ESP_LOGI(TAG, "command SET COLOR r=%u g=%u b=%u", command->r, command->g, command->b);
        break;

    case PAPILLON_BLE_CMD_SET_BRIGHTNESS:
        papillon_runtime_set_brightness(command->brightness);
        {
            papillon_brightness_changed_t evt = { .brightness = papillon_runtime_get_brightness() };
            esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_BRIGHTNESS_CHANGED, &evt, sizeof(evt), 0);
        }
        ESP_LOGI(TAG, "command SET BRIGHTNESS %u", (unsigned)papillon_runtime_get_brightness());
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
    case PAPILLON_BLE_CMD_SUNSET: {
        /* 防重复触发。设备现在会按本地时钟自主进入日出/日落，而小程序 V1 的
         * 逻辑是"进入窗口且已连接就下发 0x1b/0x1c"（见
         * docs/phase4_completion.md）——两套逻辑同时生效时，手机在特效播到
         * 第 20 分钟时补发一帧，set_mode() 会把相位重置回 0，45 分钟的日出
         * 就从头再放一遍。这里把"已经在播同一段"的请求吞掉。
         * 用户主动点按钮想**重放**时，先切到别的模式再点即可。 */
        const papillon_ble_mode_t target = (command->id == PAPILLON_BLE_CMD_SUNRISE)
                                         ? PAPILLON_BLE_MODE_SUNRISE
                                         : PAPILLON_BLE_MODE_SUNSET;
        if (papillon_runtime_get_mode() == target &&
            (esp_timer_get_time() - s_sun_transition_start_us) <
                (int64_t)papillon_sun_effect_duration_ms(target) * 1000LL) {
            ESP_LOGI(TAG, "ignore duplicate %s trigger: effect already running",
                     target == PAPILLON_BLE_MODE_SUNRISE ? "sunrise" : "sunset");
            break;
        }
        set_mode(target);
        ESP_LOGI(TAG, "command %s", target == PAPILLON_BLE_MODE_SUNRISE ? "SUNRISE" : "SUNSET");
        break;
    }

    case PAPILLON_BLE_CMD_SET_SUN_TIMES: {
        /* Reassemble the 9-byte frame the mini program pushed:
         *   r,g,b,brightness = sr_h, sr_m, ss_h, ss_m
         *   upper_bound_x100 = epoch low 16-bit, value_x100 = epoch high 16-bit */
        uint8_t sr_h = command->r;
        uint8_t sr_m = command->g;
        uint8_t ss_h = command->b;
        uint8_t ss_m = command->brightness;
        uint32_t epoch = (uint32_t)(uint16_t)command->upper_bound_x100
                       | ((uint32_t)(uint16_t)command->value_x100 << 16);
        /* 这一帧同时承担两件事：配置当天日出/日落时刻，以及**校准软时钟**。
         * 小程序应当在每次连接建立后都发一次（不只是首次连接）——设备没有
         * 电池后备 RTC，断电期间时间不前进，而 esp_timer 驱动的软时钟在
         * 正常运行时一天只漂一两秒，所以"每次连接校准一次"就足够让
         * 日出前苏醒窗口保持在分钟级精度。详见
         * docs/DAYNIGHT_V45_MINIPROGRAM_ALIGN.md。 */
        papillon_sun_schedule_set(sr_h, sr_m, ss_h, ss_m, epoch);
        ESP_LOGI(TAG, "command SET_SUN_TIMES sr=%02u:%02u ss=%02u:%02u epoch=%u local_min=%d clock_fresh=%d",
                  sr_h, sr_m, ss_h, ss_m, (unsigned)epoch,
                  papillon_sun_schedule_local_minute(),
                  (int)papillon_sun_schedule_clock_fresh());
        break;
    }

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
        if (papillon_sensor_set_temperature_offset_x100(command->value_x100) != ESP_OK) {
            ack_status = PAPILLON_BLE_ACK_RANGE_ERR;
            break;
        }
        papillon_persistence_mark_dirty();
        {
            papillon_sensor_calibration_t c;
            papillon_sensor_get_calibration(&c);
            papillon_calibration_changed_t evt = {
                .temperature_offset_x100 = c.temperature_offset_x100,
                .humidity_offset_x100 = c.humidity_offset_x100,
                .temperature_warn_c = c.temperature_warn_c,
                .humidity_warn_pct = c.humidity_warn_pct,
            };
            esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_CALIBRATION_CHANGED, &evt, sizeof(evt), 0);
            ESP_LOGI(TAG, "command SET TEMPERATURE OFFSET %+.2f C",
                     (float)c.temperature_offset_x100 / 100.0f);
        }
        break;
    case PAPILLON_BLE_CMD_SET_HUMIDITY_OFFSET:
        if (papillon_sensor_set_humidity_offset_x100(command->value_x100) != ESP_OK) {
            ack_status = PAPILLON_BLE_ACK_RANGE_ERR;
            break;
        }
        papillon_persistence_mark_dirty();
        {
            papillon_sensor_calibration_t c;
            papillon_sensor_get_calibration(&c);
            papillon_calibration_changed_t evt = {
                .temperature_offset_x100 = c.temperature_offset_x100,
                .humidity_offset_x100 = c.humidity_offset_x100,
                .temperature_warn_c = c.temperature_warn_c,
                .humidity_warn_pct = c.humidity_warn_pct,
            };
            esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_CALIBRATION_CHANGED, &evt, sizeof(evt), 0);
            ESP_LOGI(TAG, "command SET HUMIDITY OFFSET %+.2f %%RH",
                     (float)c.humidity_offset_x100 / 100.0f);
        }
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
    {
        if (command->brightness > 100) {
            ack_status = PAPILLON_BLE_ACK_RANGE_ERR;
            ESP_LOGW(TAG, "reject temp warn C=%u (> 100)", (unsigned)command->brightness);
            break;
        }
        if (papillon_sensor_set_temperature_warn_c(command->brightness) != ESP_OK) {
            ack_status = PAPILLON_BLE_ACK_RANGE_ERR;
            break;
        }
        papillon_persistence_mark_dirty();
        papillon_sensor_calibration_t c;
        papillon_sensor_get_calibration(&c);
        papillon_calibration_changed_t evt = {
            .temperature_offset_x100 = c.temperature_offset_x100,
            .humidity_offset_x100 = c.humidity_offset_x100,
            .temperature_warn_c = c.temperature_warn_c,
            .humidity_warn_pct = c.humidity_warn_pct,
        };
        esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_CALIBRATION_CHANGED, &evt, sizeof(evt), 0);
        ESP_LOGI(TAG, "command SET TEMP WARN %u C", (unsigned)command->brightness);
        break;
    }

    case PAPILLON_BLE_CMD_SET_HUM_WARN_PERCENT:
    {
        if (command->brightness > 100) {
            ack_status = PAPILLON_BLE_ACK_RANGE_ERR;
            ESP_LOGW(TAG, "reject hum warn %u %%RH (> 100)", (unsigned)command->brightness);
            break;
        }
        if (papillon_sensor_set_humidity_warn_pct(command->brightness) != ESP_OK) {
            ack_status = PAPILLON_BLE_ACK_RANGE_ERR;
            break;
        }
        papillon_persistence_mark_dirty();
        papillon_sensor_calibration_t c;
        papillon_sensor_get_calibration(&c);
        papillon_calibration_changed_t evt = {
            .temperature_offset_x100 = c.temperature_offset_x100,
            .humidity_offset_x100 = c.humidity_offset_x100,
            .temperature_warn_c = c.temperature_warn_c,
            .humidity_warn_pct = c.humidity_warn_pct,
        };
        esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_CALIBRATION_CHANGED, &evt, sizeof(evt), 0);
        ESP_LOGI(TAG, "command SET HUM WARN %u %%RH", (unsigned)command->brightness);
        break;
    }

    case PAPILLON_BLE_CMD_START_OTA:
        ESP_LOGI(TAG, "command START OTA");
        if (papillon_runtime_is_ota_in_progress()) {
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
            if (!papillon_runtime_try_begin_ota()) {
                ack_status = PAPILLON_BLE_ACK_NOT_READY;
                break;
            }
            /* OTA runs on its own large-stack task so the blocking download
             * never stalls the command / render paths. */
            BaseType_t ota_rc = xTaskCreate(ota_task, "ota", 10240, NULL, 3, NULL);
            if (ota_rc != pdTRUE) {
                papillon_runtime_end_ota();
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
    /* 夜间休眠期间必须跳过 idle 回退。runtime_idle_tick() 已对 SUNRISE/SUNSET
     * 豁免，而休眠就是 mode=OFF —— 不拦住这里的话，设备睡着后会被自己的 idle
     * 超时重新拉回 DEFAULT 呼吸，"夜间休眠"就变"夜间亮 2 分钟、暗 118 分钟"。 */
    if (papillon_daynight_is_asleep()) {
        papillon_runtime_reset_idle();
        return;
    }

    /* 空闲回退：蓝牙连着也算"有人"，但只要一段时间没收到任何命令，就回到
     * 待机态（星栖 + 暗亮度）。回退时保存当前亮度并 notify_status，让小程序
     * UI 同步；用户一碰设备（任意命令）即 reset_idle 还原亮度——对用户非破坏性。
     * 已处于暗态时跳过重复渲染/notify，避免空闲期每轮都刷状态包。 */
    if (papillon_runtime_idle_tick(LOOP_TICK_MS, IDLE_FALLBACK_TIMEOUT_MS)) {
        if (!papillon_runtime_is_idle_dim()) {
            ESP_LOGI(TAG, "idle timeout reached, enter standby (星栖 + dim %u)", (unsigned)IDLE_BRIGHTNESS);
            papillon_runtime_set_idle_dim(true, IDLE_BRIGHTNESS);
            if (papillon_runtime_get_mode() != PAPILLON_BLE_MODE_DEFAULT) {
                set_mode(PAPILLON_BLE_MODE_DEFAULT);
            }
            render_current_mode();
            notify_status();
        }
    }
}

/* ---------------------------------------------------------------------------
 * Day / night schedule
 *
 * 1 Hz: the phase boundaries are minutes wide, so there is nothing to gain from
 * running this at the 50 ms loop rate, and the periodic NVS clock snapshot it
 * drives can block for up to a second under the flash guard — which is
 * acceptable here and would not be in the render task.
 * ------------------------------------------------------------------------ */
#define DAYNIGHT_TICK_MS 1000u
static uint32_t s_daynight_acc_ms;

/* "有人在用这台设备吗". BLE 连着就算。nest 终端（ESP-NOW 群控）目前还没启用，
 * 见 app_main 里 init_wave_phase() 上方的注释；等它上线后这里要并上
 * papillon_espnow 的 peer 在线状态，否则蝴蝶会因为"终端没连"而在
 * 用户正通过 nest 控制它的时候睡过去。 */
static bool peer_attached(void)
{
    return papillon_ble_is_connected();
}

static void run_daynight_tick(void)
{
    /* 时钟快照回写：把断电时的时钟倒退窗口压到 Kconfig 的间隔内。 */
    papillon_sun_schedule_tick(s_daynight_acc_ms);

    const papillon_daynight_action_t action = papillon_daynight_tick(s_daynight_acc_ms, peer_attached());

    if (action == PAPILLON_DN_ACT_SLEEP) {
        set_mode(PAPILLON_BLE_MODE_OFF);
        render_current_mode();
        /* 先 notify 再 arm：notify 让小程序收到"我熄灯了"的状态包，
         * arm_sleep() 在开了 deep sleep 的构建里不再返回。 */
        notify_status();
        (void)papillon_daynight_arm_sleep();
    } else if (action == PAPILLON_DN_ACT_WAKE) {
        set_mode(papillon_daynight_resume_mode());
        render_current_mode();
        notify_status();
    }
}

static void check_sun_effect_timeout(void)
{
    papillon_ble_mode_t mode = papillon_runtime_get_mode();
    if (mode != PAPILLON_BLE_MODE_SUNRISE && mode != PAPILLON_BLE_MODE_SUNSET) {
        return;
    }

    int64_t elapsed_us = esp_timer_get_time() - s_sun_transition_start_us;
    uint32_t duration_ms = papillon_sun_effect_duration_ms(mode);
    if (elapsed_us < (int64_t)duration_ms * 1000LL) {
        return;
    }

    ESP_LOGI(TAG, "sun effect finished after %u ms, enter default mode", (unsigned)duration_ms);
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

/* Register the calling task with the task watchdog.
 *
 * Self-registration rather than a centralised esp_task_wdt_add() in app_main():
 * xTaskCreate() returns with the new task already runnable, and every periodic
 * task here outranks main_task, so each one reaches its first
 * esp_task_wdt_reset() long before a centralised call could execute. That race
 * is the boot-log burst of "task_wdt: esp_task_wdt_reset: task not found", and
 * until the central call eventually landed those tasks were unwatched. */
static void register_with_task_wdt(void)
{
    esp_err_t rc = esp_task_wdt_add(NULL);
    if (rc != ESP_OK) {
        ESP_LOGW(TAG, "task watchdog registration failed: %s", esp_err_to_name(rc));
    }
}

static void cmd_task(void *arg)
{
    (void)arg;
    papillon_ble_command_t command = { 0 };

    register_with_task_wdt();

    while (true) {
        if (xQueueReceive(s_command_queue, &command, pdMS_TO_TICKS(COMMAND_QUEUE_RECV_TIMEOUT_MS)) == pdTRUE) {
            esp_task_wdt_reset();
            /* Any incoming command from BLE/ESP-NOW resets the idle timer
             * so the device stays on the user-selected mode while in use.
             * It also counts as day/night activity: a user driving the device
             * at 03:00 must not have it go dark under them. */
            papillon_runtime_reset_idle();
            papillon_daynight_notify_activity();
            handle_command(&command);
            /* 2026-10-07：命令落地后的一行快照。
             * 排查"九宫格点了灯不变"时，最贵的不是改代码，是分不清四件事：
             *   ① 命令根本没到（papillon_ble 那侧会打 "command received"）
             *   ② 到了、mode 也切了，但亮度被压到看不见
             *   ③ 被环境告警帧抢占（render_current_mode 会在 switch 之前 return）
             *   ④ 被夜间休眠 / pre-dawn 亮度上限压住
             * 一次性把这五个量打在同一行，看一眼就能排除三项，不用逐层加日志。 */
            ESP_LOGI(TAG, "cmd 0x%02x applied: mode=%u brightness=%u cap=%u alert=0x%02x asleep=%d",
                     (unsigned)command.id,
                     (unsigned)papillon_runtime_get_mode(),
                     (unsigned)papillon_runtime_get_brightness(),
                     (unsigned)papillon_effects_get_brightness_cap(),
                     (unsigned)env_alert_flags(),
                     (int)papillon_daynight_is_asleep());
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

    register_with_task_wdt();

    while (true) {
        esp_task_wdt_reset();
        check_sun_effect_timeout();

        /* Autonomous sunrise/sunset: once the local clock crosses a configured
         * event and it has not played today, switch into the matching effect.
         * The effect renderer reverts to default mode on its own when done. */
        papillon_ble_mode_t sun_mode = papillon_sun_schedule_check();
        if (sun_mode != 0) {
            ESP_LOGI(TAG, "scheduled sun event, enter mode %d", (int)sun_mode);
            set_mode(sun_mode);
            render_current_mode();
            notify_status();
        }
        if (elapsed_ms >= frame_interval_ms()) {
            elapsed_ms = 0;
            render_current_mode();
        }
        elapsed_ms += LOOP_TICK_MS;
        vTaskDelay(pdMS_TO_TICKS(LOOP_TICK_MS));
    }
}

static void notify_task(void *arg)
{
    (void)arg;
    uint32_t elapsed_ms = 0;

    register_with_task_wdt();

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

    if (papillon_sensor_is_available()) {
        ESP_LOGI(TAG, "sensor healthy=%s failures=%lu", papillon_sensor_is_healthy() ? "yes" : "no",
                 (unsigned long)papillon_sensor_failure_count());
    }

    /* 昼夜作息一行快照。排查"日出没播"时这是第一手证据：相位、距日出还有
     * 多久、时钟是否可信、是否已休眠，四个量一起看就能分清是"还没到点"、
     * "时钟没校准"还是"时刻没配"。时钟不可信时 phase() 一律返回 UNKNOWN，
     * 这一行会原样显示出来，不会伪装成一个具体相位。 */
    ESP_LOGI(TAG, "daynight phase=%s asleep=%s local_min=%d until_sunrise=%d min clock=%s/%s",
             papillon_daynight_phase_name(),
             papillon_daynight_is_asleep() ? "yes" : "no",
             papillon_sun_schedule_local_minute(),
             papillon_sun_schedule_minutes_until_sunrise(),
             papillon_sun_schedule_has_times() ? "times" : "no-times",
             papillon_sun_schedule_clock_fresh() ? "fresh" : "stale");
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
    if (papillon_sensor_is_available() && !papillon_sensor_is_healthy()) {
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

    register_with_task_wdt();

    while (true) {
        esp_task_wdt_reset();
        update_env_alert_state();
        blue_leds_tick(false, NULL);
        update_idle_mode();

        s_daynight_acc_ms += LOOP_TICK_MS;
        if (s_daynight_acc_ms >= DAYNIGHT_TICK_MS) {
            run_daynight_tick();
            s_daynight_acc_ms = 0;
        }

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
        papillon_runtime_set_wifi_status_bits(PAPILLON_BLE_WIFI_STATUS_CRED_SAVED);
    } else {
        ESP_LOGW(TAG, "Wi-Fi credentials save failed: %s", esp_err_to_name(save_rc));
    }

    esp_err_t ret = papillon_wifi_connect(ssid, password, CONFIG_PAPILLON_OTA_WIFI_CONNECT_TIMEOUT_MS);
    if (ret == ESP_OK) {
        papillon_runtime_set_wifi_status_bits(PAPILLON_BLE_WIFI_STATUS_CONNECTED);
        notify_status();
        /* Success reboots; failure returns for cleanup. */
        ret = papillon_ota_start(CONFIG_PAPILLON_OTA_URL);
        (void)papillon_wifi_disconnect();
    } else {
        papillon_runtime_set_wifi_status_bits(PAPILLON_BLE_WIFI_STATUS_ERROR);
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
    papillon_runtime_end_ota();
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
    /* Print the stamp on the first line after boot: it is the only way to tell
     * from a serial console which image is actually running. version_code and
     * build differ by design (see firmware_stamp.h) — version_code advances
     * only on `--release`, and `release=no` means this is a verification build
     * that merely reports the previous release's number. During release
     * verification this line answers "did the flashed bytes come from the
     * build I just published?" without needing the mini program. */
    ESP_LOGI(TAG, "firmware %s version_code=%u build=%u release=%s git %s built %s",
             PAPILLON_FW_VERSION_NAME, (unsigned)PAPILLON_FW_VERSION_CODE,
             (unsigned)PAPILLON_FW_BUILD,
             PAPILLON_FW_IS_RELEASE ? "yes" : "no",
             PAPILLON_FW_GIT_SHA, PAPILLON_FW_BUILD_DATE);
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
    papillon_runtime_init();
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

    ESP_ERROR_CHECK(papillon_sensor_init());
    ESP_ERROR_CHECK(papillon_persistence_init());
    ESP_ERROR_CHECK(papillon_persistence_start(&s_persist_task_handle));

    /* Restore any sunrise/sunset schedule + soft clock the mini program pushed
     * on a previous connect, so the butterfly can still fire at the right local
     * time after a reboot even before the phone reconnects. */
    papillon_sun_schedule_init();
    papillon_daynight_init();

    /* ESP-NOW group control is disabled for now — it will be wired up
     * together with the papillon_nest control terminal. The wave effect's
     * per-device phase offset still hashes the chip MAC, so a BLE-initiated
     * WAVE command still produces a non-trivial sweep. */
    init_wave_phase();

    if (papillon_sensor_is_available()) {
        ESP_LOGI(TAG, "HDC1080 ready on SDA GPIO%d, SCL GPIO%d", BOARD_HDC1080_I2C_SDA_GPIO,
                 BOARD_HDC1080_I2C_SCL_GPIO);
        papillon_sensor_poll_once();
    }
    papillon_sensor_publish_ready();

    render_current_mode();
    notify_status();

    /* Spawn the runtime tasks. Each runs in its own priority band so a
     * long sensor read or BLE notify cannot stall the LED loop, and the
     * LED loop cannot starve command dispatch. */
    BaseType_t cmd_rc = xTaskCreate(cmd_task, "cmd", 4096, NULL, 5, &s_cmd_task_handle);
    ESP_ERROR_CHECK(cmd_rc == pdTRUE ? ESP_OK : ESP_FAIL);
    BaseType_t render_rc = xTaskCreate(render_task, "render", 4096, NULL, 4, &s_render_task_handle);
    ESP_ERROR_CHECK(render_rc == pdTRUE ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(papillon_sensor_start(&s_sensor_task_handle));
    BaseType_t notify_rc = xTaskCreate(notify_task, "notify", 2048, NULL, 2, &s_notify_task_handle);
    ESP_ERROR_CHECK(notify_rc == pdTRUE ? ESP_OK : ESP_FAIL);
    /* 2048 B（原 1024 B）：idle 任务除了 env_alert 状态机、idle 超时和蓝灯 tick，
     * 现在每 1 s 还要跑昼夜作息 tick，而后者每 15 min 会走一次
     * papillon_sun_schedule_tick() -> persist() -> nvs_open/commit，
     * NVS 那条调用链本身就要几百字节。1024 B 在这里是明确不够的，
     * 溢出会表现为"每 15 分钟复位一次"这种极难定位的故障。
     * 真实余量仍以 report_task_health() 打出的高水位为准。 */
    BaseType_t idle_rc = xTaskCreate(idle_task, "idle", 2048, NULL, 1, &s_idle_task_handle);
    ESP_ERROR_CHECK(idle_rc == pdTRUE ? ESP_OK : ESP_FAIL);

    /* Each periodic task registers itself with the task watchdog on entry —
     * see register_with_task_wdt(). Registering them from here raced with the
     * tasks themselves: they outrank main_task, so they are already spinning
     * in their loops by the time this point is reached. ota_task and
     * boot_validation_task are deliberately left unregistered: both block for
     * far longer than the TWDT timeout (an HTTPS download, and a soak delay),
     * which would be a false-positive trip. */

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
