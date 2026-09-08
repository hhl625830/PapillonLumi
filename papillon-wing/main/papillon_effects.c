/* Papillon effect renderer — implementation.
 *
 * Extracted verbatim from app_main.c: every render_*_frame(), the env-alert
 * state machine, the colour-stop tables, and the per-effect phase counters
 * live here. The only API change is set_env_color_stop(), which used to take
 * a raw array pointer and now takes an enum selector — the two colour-stop
 * arrays are no longer reachable from outside, so the caller selects by
 * name. Behaviour is otherwise byte-for-byte identical. */

#include "papillon_effects.h"

#include <stdbool.h>
#include <stdint.h>

#include "esp_bit_defs.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "papillon_events.h"
#include "papillon_sensor.h"
#include "papillon_runtime.h"
#include "sdkconfig.h"

/* Sentinel for "no highlighted LED". Hoisted here because s_current_led_a/b
 * are initialised with it at the top of this file, above the render-only
 * constant block where it used to live. */
#define INVALID_LED_INDEX 0xff

static const char *TAG = "papillon_fx";

/* Highlighted LED per wing, or INVALID_LED_INDEX when none. These are written
 * by the renderers below, but the accessor has to sit above them, so the
 * definitions live here rather than in the state block further down. Read
 * externally through papillon_effects_current_leds(). */
static uint8_t s_current_led_a = INVALID_LED_INDEX;
static uint8_t s_current_led_b = INVALID_LED_INDEX;

void papillon_effects_current_leds(uint8_t *led_a, uint8_t *led_b)
{
    if (led_a) {
        *led_a = s_current_led_a;
    }
    if (led_b) {
        *led_b = s_current_led_b;
    }
}



/* ---------------------------------------------------------------------------
 * Timing / layout constants (render-only)
 * ------------------------------------------------------------------------ */
#define LOOP_TICK_MS 50
#define SCAN_FRAME_MS 180
#define RAINBOW_FRAME_MS 60
#define DEMO_FRAME_MS 120
#define PLANET_FRAME_MS 90
#define DEFAULT_FRAME_MS 80
#define SUN_DURATION_MS CONFIG_PAPILLON_SUN_DURATION_MS
#define DEFAULT_BREATH_FRAMES 96
#define DEFAULT_BREATH_HALF_FRAMES (DEFAULT_BREATH_FRAMES / 2)
#define DEFAULT_BREATH_MIN_VALUE 32
#define DEFAULT_BREATH_MAX_VALUE 255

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

#define ENV_ALERT_FAST_FLASH_DURATION_MS (60LL * 1000LL)
#define ENV_ALERT_BREATH_FRAMES 96
#define ENV_ALERT_FRAME_MS 80
#define ENV_ALERT_FAST_FLASH_MS 140
#define ENV_COLOR_STOP_COUNT 3

/* ---------------------------------------------------------------------------
 * Types
 * ------------------------------------------------------------------------ */
typedef struct {
    bool active;
    int64_t active_start_ms;
} env_alert_state_t;

typedef struct {
    int16_t upper_bound_x100;
    rgb_t color;
} env_color_stop_t;

/* ---------------------------------------------------------------------------
 * Colour tables
 * ------------------------------------------------------------------------ */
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

/* ---------------------------------------------------------------------------
 * State — owned by the renderer
 * ------------------------------------------------------------------------ */
static rgb_t s_group_a[BOARD_WS2812_LEDS_PER_GROUP];
static rgb_t s_group_b[BOARD_WS2812_LEDS_PER_GROUP];
/* Tracks whether the strips are already latched to all-black. WS2812 stores
 * its last frame, so in OFF mode we only need to push the black frame once;
 * re-rendering it every tick just keeps the RMT bus busy for nothing. */
static bool s_leds_dark = false;

static size_t s_scan_index;
static uint16_t s_rainbow_frame;
static uint16_t s_demo_frame;
static uint16_t s_planet_frame;
static uint32_t s_default_frame;
static uint32_t s_env_alert_frame;
int64_t s_sun_transition_start_us;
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

/* ---------------------------------------------------------------------------
 * Small RGB / time helpers
 * ------------------------------------------------------------------------ */
static int64_t app_time_ms(void)
{
    return esp_timer_get_time() / 1000;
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
    color.r = (uint16_t)color.r * papillon_runtime_get_brightness() / 255;
    color.g = (uint16_t)color.g * papillon_runtime_get_brightness() / 255;
    color.b = (uint16_t)color.b * papillon_runtime_get_brightness() / 255;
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

static uint8_t triangle_wave_u8(uint32_t frame, uint32_t frames)
{
    uint32_t phase = frame % frames;
    uint32_t half = frames / 2;

    if (phase > half) {
        phase = frames - phase;
    }

    return (uint8_t)(phase * 255 / half);
}

/* ---------------------------------------------------------------------------
 * Environment-alert state machine
 * ------------------------------------------------------------------------ */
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
        flags |= PAPILLON_ENV_ALERT_FLAG_TEMPERATURE_ACTIVE;
    }
    if (alert_output_active(&s_humidity_alert)) {
        flags |= PAPILLON_ENV_ALERT_FLAG_HUMIDITY_ACTIVE;
    }
    if (env_alert_fast_flash_active()) {
        flags |= PAPILLON_ENV_ALERT_FLAG_FAST_FLASH;
    }

    return flags;
}

void update_env_alert_state(void)
{
    int64_t now = app_time_ms();

    papillon_env_alert_changed_t before = {
        .temperature_active = s_temperature_alert.active,
        .humidity_active = s_humidity_alert.active,
        .fast_flash = env_alert_fast_flash_active(),
    };

    update_env_alert(&s_temperature_alert, papillon_sensor_temperature_warning_active(), "temperature", now);
    update_env_alert(&s_humidity_alert, papillon_sensor_humidity_warning_active(), "humidity", now);

    papillon_env_alert_changed_t after = {
        .temperature_active = s_temperature_alert.active,
        .humidity_active = s_humidity_alert.active,
        .fast_flash = env_alert_fast_flash_active(),
    };

    if (before.temperature_active != after.temperature_active ||
        before.humidity_active != after.humidity_active ||
        before.fast_flash != after.fast_flash) {
        esp_event_post(PAPILLON_EVENT_BASE, PAPILLON_EVENT_ENV_ALERT_CHANGED, &after, sizeof(after), 0);
    }
}

/* ---------------------------------------------------------------------------
 * Mode helpers
 * ------------------------------------------------------------------------ */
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

/* ---------------------------------------------------------------------------
 * Per-effect renderers
 * ------------------------------------------------------------------------ */
static void render_scan_frame(void)
{
    clear_groups();

    rgb_t color = apply_app_brightness(papillon_runtime_get_color());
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
    rgb_t color_a = apply_app_brightness(papillon_runtime_get_color());
    rgb_t color_b = apply_app_brightness(complementary_color(papillon_runtime_get_color()));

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

    /* 太阳位置：progress 0→1000 沿灯带方向移动。
     * 日出：太阳从地平线(i=0) 升到天顶(i=N-1)；
     * 日落：太阳从天顶(i=N-1) 落到地平线(i=0)。 */
    uint8_t sun_idx_a = sunrise
        ? (uint8_t)((uint32_t)progress * (BOARD_WS2812_LEDS_PER_GROUP - 1) / 1000)
        : (uint8_t)((uint32_t)(1000 - progress) * (BOARD_WS2812_LEDS_PER_GROUP - 1) / 1000);
    uint8_t sun_idx_b = sun_idx_a + 2;
    if (sun_idx_b >= BOARD_WS2812_LEDS_PER_GROUP) {
        sun_idx_b = BOARD_WS2812_LEDS_PER_GROUP - 1;
    }

    /* 沿灯带垂直渐变（地平线端=edge 暖亮 → 天顶端=body 冷暗）
     * + 太阳光柱（随 progress 沿灯带扫过，半径 5 颗三层亮度）。
     * 每颗灯独立颜色/亮度，修复原版"全灯同色=单一亮灯"的问题
     * （原版只分 edge/body 两色，没有空间维度）。 */
    for (size_t i = 0; i < BOARD_WS2812_LEDS_PER_GROUP; ++i) {
        uint16_t t = (uint16_t)((uint32_t)i * 1000 / (BOARD_WS2812_LEDS_PER_GROUP - 1));
        rgb_t base = mix_rgb(edge, body, t);

        /* 基础亮度：地平线端 edge_value 主导，天顶端 body_value 主导 */
        uint16_t local_value = (uint16_t)(
            (uint32_t)edge_value * (1000 - t) / 1000 +
            (uint32_t)body_value * t / 1000);
        if (local_value < 40) {
            local_value = 40;  /* 防止日出/日落早期整条灯带全黑 */
        }

        /* A 翼太阳光柱：中心 1 颗超亮(+140)、内圈 2 颗亮(+100)、外圈 3 颗较亮(+60) */
        uint8_t dist = (i > sun_idx_a) ? (uint8_t)(i - sun_idx_a) : (uint8_t)(sun_idx_a - i);
        uint16_t boost = 0;
        if (dist == 0) {
            boost = 140;
        } else if (dist <= 2) {
            boost = 100;
        } else if (dist <= 5) {
            boost = 60;
        }
        uint16_t bright = local_value + boost;
        if (bright > 255) {
            bright = 255;
        }
        s_group_a[i] = apply_app_brightness(scale_rgb_value(base, (uint8_t)bright));

        /* B 翼：太阳位置错开 2 颗，模拟两翼略微不同步 */
        uint8_t dist_b = (i > sun_idx_b) ? (uint8_t)(i - sun_idx_b) : (uint8_t)(sun_idx_b - i);
        uint16_t boost_b = 0;
        if (dist_b == 0) {
            boost_b = 140;
        } else if (dist_b <= 2) {
            boost_b = 100;
        } else if (dist_b <= 5) {
            boost_b = 60;
        }
        uint16_t bright_b = local_value + boost_b;
        if (bright_b > 255) {
            bright_b = 255;
        }
        s_group_b[i] = apply_app_brightness(scale_rgb_value(base, (uint8_t)bright_b));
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
        rgb_t color = apply_app_brightness(scale_rgb_value(papillon_runtime_get_color(), value));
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

/* Aurora 极光漫游：绿青蓝紫色幕沿灯带起伏漂移 + 高亮光柱对流扫过。
 *
 * 设计要点：
 *   1. 亮度：三波叠加（整数三角波，无浮点）做亮度包络 — 长波漂移 + 中频起伏 + 短波细节，
 *      加权后形成沿灯带方向移动的亮暗带。底色 45 + 亮带 0~195，峰值 240。
 *   2. 色相跨度 160°：亮带中心 env≈255 → hue≈130(绿)；暗处 env≈0 → hue≈290(紫红)。
 *      中间经青(170)→蓝(210)→紫(260)，符合真实极光色序（绿主体 + 紫红底边）。
 *   3. 光柱扫描：每 ~300ms 移动一格的高亮带（半径 3 颗，中心 +60），A 翼正向、
 *      B 翼延迟半周期(6 颗)，形成双翼"对流"动态，肉眼明显可见。 */
static void render_aurora_frame(void)
{
    const uint32_t f = s_aurora_frame;

    /* 沿灯带方向的高亮光柱扫描位置（A 翼正向，B 翼延迟半周期形成对流） */
    uint8_t scan_pos = (uint8_t)((f / 3) % BOARD_WS2812_LEDS_PER_GROUP);
    uint8_t scan_pos_b = (uint8_t)((scan_pos + BOARD_WS2812_LEDS_PER_GROUP / 2) %
                                    BOARD_WS2812_LEDS_PER_GROUP);

    for (size_t i = 0; i < BOARD_WS2812_LEDS_PER_GROUP; ++i) {
        /* 三波叠加亮度包络，加权平均到 0~255 */
        uint8_t wave1 = triangle_wave_u8(f + i * 17, 140);        /* 长波：整体漂移 */
        uint8_t wave2 = triangle_wave_u8(f * 2 + i * 29, 96);     /* 中频：起伏 */
        uint8_t wave3 = triangle_wave_u8(f * 3 + i * 41, 64);     /* 短波：细节 */
        uint16_t env = (wave1 * 6 + wave2 * 3 + wave3 * 2) / 11;   /* 0~255 加权 */
        uint8_t value = 45 + (uint16_t)env * 195 / 255;             /* 底色 45 + 亮带，峰值 240 */

        /* 色相：亮带中心 env≈255 → hue≈130(绿)；暗处 env≈0 → hue≈290(紫红) */
        uint16_t hue_base = 130 + (uint16_t)(255 - env) * 160 / 255;
        uint16_t hue_a = (uint16_t)(hue_base + (f / 4 + i * 7) % 25);
        uint16_t hue_b = (uint16_t)(hue_base +
                                    (f / 4 + (BOARD_WS2812_LEDS_PER_GROUP - i) * 7) % 25);

        /* A 翼：正向扫描光柱加成（半径 3 颗，中心 +60） */
        uint8_t d_a = (i > scan_pos) ? (uint8_t)(i - scan_pos) : (uint8_t)(scan_pos - i);
        if (d_a > 3) {
            d_a = 3;
        }
        uint16_t boost_a = (uint16_t)((3 - d_a) * 60 / 3);  /* 0~60 */
        uint8_t v_a = (value + boost_a > 255) ? 255 : (uint8_t)(value + boost_a);

        /* B 翼：延迟半周期扫描光柱 */
        uint8_t d_b = (i > scan_pos_b) ? (uint8_t)(i - scan_pos_b) : (uint8_t)(scan_pos_b - i);
        if (d_b > 3) {
            d_b = 3;
        }
        uint16_t boost_b = (uint16_t)((3 - d_b) * 60 / 3);
        uint8_t v_b = (value + boost_b > 255) ? 255 : (uint8_t)(value + boost_b);

        s_group_a[i] = apply_app_brightness(butterfly_leds_hsv(hue_a, 255, v_a));
        s_group_b[i] = apply_app_brightness(butterfly_leds_hsv(hue_b, 255, v_b));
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

    uint8_t planet = planet_index_for_mode(papillon_runtime_get_mode());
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

/* ---------------------------------------------------------------------------
 * Environment-alert renderer
 * ------------------------------------------------------------------------ */
static uint8_t alert_brightness(void)
{
    return papillon_runtime_get_brightness() < 96 ? 96 : papillon_runtime_get_brightness();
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

bool set_env_color_stop(env_color_stop_target_t which, uint8_t index, int16_t upper_bound_x100, rgb_t color)
{
    env_color_stop_t *stops = (which == ENV_COLOR_STOP_TEMPERATURE)
                                  ? s_temperature_color_stops
                                  : s_humidity_color_stops;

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
    return color_for_stops(s_temperature_color_stops, papillon_sensor_temperature_x100());
}

static rgb_t humidity_alert_color(void)
{
    return color_for_stops(s_humidity_color_stops, (int16_t)papillon_sensor_humidity_x100());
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

/* ---------------------------------------------------------------------------
 * Frame scheduling
 * ------------------------------------------------------------------------ */
static uint32_t base_frame_interval_ms(void)
{
    if (env_alert_output_active()) {
        return ENV_ALERT_FRAME_MS;
    }

    switch (papillon_runtime_get_mode()) {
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
uint32_t frame_interval_ms(void)
{
    return (uint32_t)((uint64_t)base_frame_interval_ms() * CONFIG_PAPILLON_LOW_POWER_FRAME_SCALE / 100);
}

void papillon_effects_set_music_energy(uint8_t energy)
{
    s_music_energy = energy;
    s_music_energy_rx_us = esp_timer_get_time();
}

/* ---------------------------------------------------------------------------
 * RMT push + self-heal
 * ------------------------------------------------------------------------ */
/* A stuck RMT peripheral is released and re-initialized, so a hardware glitch
 * never aborts the firmware (the old code used ESP_ERROR_CHECK, which would
 * panic the whole chip). The reset is rate-limited: if RMT keeps failing,
 * re-running init on every frame only spams the log and re-triggers a
 * peripheral that is not recovering. One reset attempt per cooldown window;
 * failures inside the window are logged but skipped so the render loop keeps
 * computing frames (the strips just stay dark) instead of churning. */
#define RMT_RESET_COOLDOWN_MS 1000
static int64_t s_last_rmt_reset_us;

static void render_show(void)
{
    esp_err_t ret = butterfly_leds_show(s_group_a, s_group_b);
    if (ret == ESP_OK) {
        return;
    }

    int64_t now = esp_timer_get_time();
    if (now - s_last_rmt_reset_us < (int64_t)RMT_RESET_COOLDOWN_MS * 1000) {
        ESP_LOGW(TAG, "LED show failed (%s), RMT reset on cooldown", esp_err_to_name(ret));
        return;
    }

    ESP_LOGW(TAG, "LED show failed (%s), resetting RMT", esp_err_to_name(ret));
    butterfly_leds_reset();
    s_last_rmt_reset_us = now;
}

void render_current_mode(void)
{
    if (env_alert_output_active()) {
        render_env_alert_frame();
        render_show();
        s_leds_dark = false;
        return;
    }

    switch (papillon_runtime_get_mode()) {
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
        fill_groups(papillon_runtime_get_color());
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

/* ---------------------------------------------------------------------------
 * Phase / wave init
 * ------------------------------------------------------------------------ */
void reset_effect_phase(void)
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
void init_wave_phase(void)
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
