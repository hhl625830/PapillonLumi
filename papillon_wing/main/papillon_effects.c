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
#ifndef CONFIG_PAPILLON_SUNRISE_DURATION_MS
#define CONFIG_PAPILLON_SUNRISE_DURATION_MS 900000
#endif
#ifndef CONFIG_PAPILLON_SUNSET_DURATION_MS
#define CONFIG_PAPILLON_SUNSET_DURATION_MS 1200000
#endif
#define SUNRISE_DURATION_MS CONFIG_PAPILLON_SUNRISE_DURATION_MS
#define SUNSET_DURATION_MS CONFIG_PAPILLON_SUNSET_DURATION_MS
#define SUN_WING_PHASE_MS 180
/* Sun effects use a local perceptual brightness range. With the existing
 * Gamma + user-brightness + WS2812 power-cap chain, this keeps the visible
 * peak comfortable while leaving the center ember visible at the tail.
 *
 * 这两个值的选取必须对着**最终 PWM** 算，不能对着 v 本身（同一类错误我们在
 * DEFAULT 呼吸里已经犯过一次）。链路是四连乘：
 *   final_max = color_max × γ[v] / 255 × user / 255 × BOARD_WS2812_MAX_BRIGHTNESS / 255
 * user=255、cap=180 时后两项合起来是 0.706，而 γ 是 2.2 次幂编码，
 * γ[64]=12（≈5% 输出）。旧值 MIN=64 意味着日出刚开始时 scene_value 的
 * 整段落在 gamma 的死区里：
 *
 *   progress  wallclock  最亮 LED（现状 64/190）      最亮 LED（150/235）
 *        0       0s        7/255 =  2.7% PWM          33/255 = 12.9% PWM
 *      200      3min      20/255 =  7.8% PWM          44/255 = 17.3% PWM
 *      500    7.5min      60/255 = 23.5% PWM          88/255 = 34.5% PWM
 *     1000     15min      96/255 = 37.6% PWM         153/255 = 60.0% PWM
 *
 * 也就是日出前 3 分钟在实际观感上与"没亮"无法区分——这就是"日出灯效不显示"
 * 的直接原因。抬到 150/235 后：起步即可见，峰值 60% PWM 仍低于 DEFAULT 呼吸
 * 峰（70.6%），不会因为叫醒用户而刺眼；日落共用同一区间，收尾仍会落到
 * 3.5% PWM 的近黑（因为日落的下缘是 scene 走到 MIN，且它不套下面的 FLOOR）。 */
#define SUN_EFFECT_MIN_VALUE 150
#define SUN_EFFECT_MAX_VALUE 235
/* 日出期间每颗 LED 的**输出下限**（作用在 gamma 之后），以及"未波及区"的
 * 最低覆盖率。
 *
 * 下限必须低于有效 γ[v]，否则它会**抹平整条空间梯度**：旧的 64→128 全程高于
 * γ[v]，导致 12 颗 LED 被抬到同一个亮度，"从翼根向外扩散"完全不存在——实测
 * progress 0..700 期间最亮与最暗 LED 数值完全相同。降到 26→72 之后，
 * 前缘与未波及区的对比恢复到 11x~32x，扩散感回来了，下限只负责"不全黑"。
 *
 * 覆盖率下限同理：旧值 40 让未被扫到的 LED 直接进黑名单，配合上面的强下限
 * 反而是全翼同亮；90 给出一层极淡的底噪，读起来是"暗夜里有微光"而不是
 * "一半灯没工作"。 */
#define SUNRISE_MIN_OUTPUT_START 26
#define SUNRISE_MIN_OUTPUT_END 72
#define SUN_COVERAGE_FLOOR 90
#define SUN_FRAME_MS 100
#define DEFAULT_BREATH_FRAMES 96
#define DEFAULT_BREATH_HALF_FRAMES (DEFAULT_BREATH_FRAMES / 2)
/* 呼吸谷底：旧值 32 在 cap=180 下仅 2/255 ≈ 0.8% PWM，肉眼完全看不见；
 * 抬到 160（γ[160]=91 → final 64/255 = 25% PWM）让呼吸全程不黑。
 * 峰 255 保持 → 70% PWM，呼吸振幅 25%~70% ≈ 2.8×。 */
#define DEFAULT_BREATH_MIN_VALUE 160
#define DEFAULT_BREATH_MAX_VALUE 255

/* Music 律动 (nest -> butterfly over ESP-NOW). */
#define MUSIC_FRAME_MS 40
#define MUSIC_ENERGY_STALE_US (300 * 1000)
#define MUSIC_ENERGY_FLOOR 160   /* idle 时 LED v=160，cap=180 下 final=64/255=25% PWM */
#define MUSIC_ENERGY_HUE_MAX 280

/* 律动的灯珠级节奏。
 * 整只翅膀不能是一个同步脉动的色块：那样三只蝴蝶看起来像一盏灯。
 * 每颗灯珠落在同一条行波的不同相位上——index 把相位沿翼根->翼尖铺开，
 * 帧计数让波推进，per-device 偏移（MAC 派生）让每只蝴蝶处在波的不同位置。
 * 12 颗 × step 2 = 24 帧 = 一个完整周期，正好一条波铺满整只翅膀。 */
#define MUSIC_WAVE_PERIOD 24        /* 帧；周期 = PERIOD / advance（见下） */
#define MUSIC_LED_PHASE_STEP 2
#define MUSIC_HUE_SPREAD 40         /* 翼根->翼尖的色相铺开量，制造同色系层次 */
/* 波每帧推进多少格——**由音乐决定**。
 * 固定速度（曾为每帧 +1）会让蝴蝶按自己的节拍闪：周期恒为 0.96s，与音乐无关，
 * 观感就是"明暗闪"而不是"跟着音乐"。改成由 energy 驱动后，静音时波几乎凝住
 * （只剩一层静态渐变），音乐越强走得越快（0.19~0.32s 一圈），
 * 于是"每颗灯珠相位不同"与"跟随音乐"两者同时成立。 */
#define MUSIC_WAVE_ADVANCE_MAX 8
#define JELLYFISH_FRAME_MS 90
#define METEOR_FRAME_MS 70
/* 极光漫游（mode 21 / command 0x21）按 40fps 渲染：60s 循环 2400 帧，
 * 相位由 esp_timer 墙上时钟推进，帧率只影响渲染粒度不影响时长。 */
#define AURORA_WANDER_FRAME_MS 25

/* Wave 联动 (MAC-hash phase, design doc scheme A). */
#define WAVE_FRAME_MS 90
#define WAVE_TAIL_LEN 3
#define WAVE_TAIL_MIN 160   /* 拖尾尾段 v=160 → cap180 final=64/255=25% PWM */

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
static uint32_t s_music_frame;   /* 行波推进计数；见 MUSIC_WAVE_PERIOD */
static uint8_t s_music_phase;    /* per-device 相位偏移，MAC 派生 */
static uint32_t s_wave_frame;
static uint32_t s_jellyfish_frame;
static uint32_t s_meteor_frame;
/* 极光漫游（mode 21）的墙上时钟起点（us）。0 = 尚未开始；切模式时由
 * reset_effect_phase() 清零，进入渲染时取当前时间。用墙上时钟而不是帧计数，
 * 这样 60s 循环不受 CONFIG_PAPILLON_LOW_POWER_FRAME_SCALE 拉伸帧间隔影响。 */
static int64_t s_aurora_wander_t0_us;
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

/* ---------------------------------------------------------------------------
 * 分模式「最小有效亮度」
 * ---------------------------------------------------------------------------
 * 亮度链自上而下单向：
 *   effect 包络 v ─gamma 2.2─▶ 用户亮度 ─▶ 全局电流上限 ─▶ PWM
 *   final_pwm = s_gamma_table[v] * brightness * BOARD_WS2812_MAX_BRIGHTNESS
 *               / 255 / 255
 *
 * 用户亮度是这条链上的**硬衰减器**：它排在 cap 之前，所以用户把亮度拉低之后，
 * 任何局部常量（呼吸下限、BAND_MIN、WASH_NUM）都会被它乘没。实测算例
 * （cap=180，DEFAULT 呼吸谷 v=160 → γ=91，峰 v=255 → γ=255）：
 *
 *   brightness  γ[v]×b×180/255/255      谷 PWM    峰 PWM   呼吸振幅
 *   ─────────────────────────────────────────────────────────────────
 *        20      谷 91×20×180/65025=5      2.0%      5.5%    2.8×
 *        60      谷 15                     5.9%     16.6%    2.8×
 *       128      谷 32                    12.6%     35.4%    2.8×
 *       255      谷 64                    25.2%     70.6%    2.8×
 *
 * 也就是 user=20 时默认呼吸整段落在 2%~5.5% PWM——用户看到的是"坏了"，
 * 不是"调暗了"。注意振幅恒为 2.8×：用户亮度是**线性**乘子，它只缩放绝对
 * 电平，不改变呼吸对比度，所以抬它不会把呼吸抬成"常亮"。
 *
 * 下限的选取依据（不是拍脑袋）：呼吸谷不低于约 1/5 满量程 PWM（51/255），
 * 峰不高于约 60%，这样"肉眼可见"成立、又不至于让夜间待机灯变得刺眼：
 *   谷 ≥ 51  →  91 × B × 180 / 255 / 255 ≥ 51  →  B ≥ 203
 *   峰 ≤ 153 → 255 × B × 180 / 255 / 255 ≤ 153  →  B ≤ 213
 * 取区间中值 208：谷 = 52/255 = 20.4% PWM，峰 = 146/255 = 57.3% PWM，
 * 振幅仍是 2.8×，与 user=255 时的观感一致，只是整体电平更低更收敛。
 *
 * DEFAULT 是本机的休眠/回退灯效，进入路径有三条，且用户都不在滑杆前：
 *   1. BLE DEFAULT 命令 (0x09)
 *   2. 手机断开后 5 分钟 idle 超时 (app_main.c::update_idle_mode)
 *   3. 日出/日落时长走完后的收尾 (app_main.c::check_sun_effect_timeout)
 * 三条路径都不该把设备带进"看起来是坏的"黑暗状态，所以 DEFAULT 需要一个
 * **有效亮度下限**。
 *
 * 为什么是渲染期下限而不是写回 runtime：
 *   - runtime 的 brightness 是用户意图，也是状态包 [2] 上报给小程序的滑杆值。
 *     写回去会让滑杆自己跳动，并在用户切回手控模式时留下一个假值。
 *   - V43.2 划定的边界是 "cmd_task 是 mode/color/brightness 的唯一写入者"；
 *     呈现策略留在渲染器里，不反向污染状态域。
 *   - 同文件的 env_alert 用 alert_brightness()（下限 96）早就是这个模式，
 *     这里只是把它从特例提升为按模式查表的通用规则。
 *
 * 代价（必须知道）：DEFAULT 是设备**停留时间最长**的状态，所以抬下限等于抬
 * 待机功耗。cap=180 下最亮的 DEFAULT 配色（Saturn 238/206/142）在 B=208 时
 * 单颗仍是 44% 满量程，24 颗约 210 mA——USB 供电无压力；电池供电请用 Kconfig
 * 把它降到 128~160，或设 0 关闭本策略。
 *
 * 边界：brightness == 0 是用户显式关灯，绝不下限——那才是 bug。
 * ------------------------------------------------------------------------ */
#ifndef CONFIG_PAPILLON_DEFAULT_MIN_BRIGHTNESS
#define CONFIG_PAPILLON_DEFAULT_MIN_BRIGHTNESS 208
#endif

/* 每帧缓存一次的有效亮度。apply_app_brightness() 在渲染路径里是逐颗 LED 调用的
 * （rainbow / demo / jellyfish / meteor 各 12 次，aurora 24 次），每次都进
 * papillon_runtime 的互斥锁既没必要，也在实时路径上白白增加抖动与优先级反转
 * 窗口。改为 render_current_mode() 入口快照一次，帧内不再取锁。
 * 初值 255：render 之前若有人误用也只是"全亮"，不会出现意外的黑帧。 */
static uint8_t s_frame_brightness = 255;

/* 渲染期的**上限**（0 = 不限制）。由昼夜作息调度器在日出前窗口打开时设置，
 * 目的是让设备"醒着但很暗"，而不是全黑也不是正常的 DEFAULT 呼吸。
 *
 * 为什么是渲染器持有这个状态而不是写回 runtime：它和 DEFAULT 下限一样是
 * **呈现策略**，不是用户意图。runtime.brightness 要原样上报给小程序的滑杆
 * （状态包 [2]），被策略改写会让滑杆自己跳动。
 *
 * uint8_t 的写入在 RISC-V 上是单条 store，且只有一个低优先级写入者
 * （idle_task 里的 daynight tick）和一个读取者（render_task），不需要加锁。
 * 最坏情况是渲染器晚一帧看到新的上限，40 fps 下不可感知。 */
static uint8_t s_brightness_cap;

void papillon_effects_set_brightness_cap(uint8_t cap)
{
    s_brightness_cap = cap;
}

uint8_t papillon_effects_get_brightness_cap(void)
{
    return s_brightness_cap;
}

static uint8_t brightness_floor_for_mode(papillon_ble_mode_t mode)
{
    /* 空闲暗态：待机回退时亮度已由 set_idle_dim 显式压到 IDLE_BRIGHTNESS，
     * 此处直接返回 0 不下限，否则会被 208 强制抬回刺眼值。仅影响"待机星栖"；
     * 日出/主动选择的星栖仍走下方下限，保证该亮时亮。 */
    if (papillon_runtime_is_idle_dim()) {
        return 0;
    }
    /* 日出同样适用：它是"用户不在滑杆前"的第三条路径（另外两条是显式 DEFAULT
     * 命令和手机断开后的 idle 回退）。用户睡前把亮度拉到 20、指望闹钟式的日出
     * 叫醒自己，结果日出在 20 上跑 = 什么都看不见——这比 DEFAULT 看不见更糟，
     * 因为它是一次性的、当天不会再重播。下限抬到与 DEFAULT 同一个值。
     * 日落不受此约束：它是"按下天黑"的方向，用户调暗它才是意图一致。 */
    switch (mode) {
    case PAPILLON_BLE_MODE_DEFAULT:
    case PAPILLON_BLE_MODE_SUNRISE:
        return CONFIG_PAPILLON_DEFAULT_MIN_BRIGHTNESS;
    default:
        return 0;
    }
}

/* 计算本帧有效亮度。mode 由调用方传入而不是内部再读一次 runtime，保证
 * 「下限用的模式」与「实际渲染的模式」是同一个快照，不会在两次取锁之间
 * 被 cmd_task 改模式而错配一帧。
 *
 * 上限与下限**互斥**：上限生效时不再套用按模式的下限。二者语义相反——
 * 下限是"用户要亮但会看不见，我替他抬起来"，上限是"该暗的时候别亮"——
 * 同时套用必然是下限赢（DEFAULT 下限 208 > 日出前上限 96），日出前窗口
 * 就会亮成正常的 DEFAULT 呼吸，这个功能也就白做了。 */
static void refresh_frame_brightness(papillon_ble_mode_t mode)
{
    uint8_t user = papillon_runtime_get_brightness();

    if (user != 0) {
        if (s_brightness_cap != 0) {
            if (user > s_brightness_cap) {
                user = s_brightness_cap;
            }
        } else {
            uint8_t floor = brightness_floor_for_mode(mode);
            if (user < floor) {
                user = floor;
            }
        }
    }
    s_frame_brightness = user;
}

static rgb_t apply_app_brightness(rgb_t color)
{
    const uint8_t b = s_frame_brightness;
    color.r = (uint16_t)color.r * b / 255;
    color.g = (uint16_t)color.g * b / 255;
    color.b = (uint16_t)color.b * b / 255;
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

/* sin(2π·i/256) in Q15. cos(θ) = s_sine_table[(θ + 64) & 0xff] — one table
 * serves every sinusoidal term in the aurora renderer. */
static const int16_t s_sine_table[256] = {
    0, 804, 1608, 2410, 3212, 4011, 4808, 5602, 6393, 7179, 7962, 8739, 9512, 10278, 11039, 11793,
    12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530, 18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
    23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790, 27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
    30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971, 32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
    32767, 32757, 32728, 32678, 32609, 32521, 32412, 32285, 32137, 31971, 31785, 31580, 31356, 31113, 30852, 30571,
    30273, 29956, 29621, 29268, 28898, 28510, 28105, 27683, 27245, 26790, 26319, 25832, 25329, 24811, 24279, 23731,
    23170, 22594, 22005, 21403, 20787, 20159, 19519, 18868, 18204, 17530, 16846, 16151, 15446, 14732, 14010, 13279,
    12539, 11793, 11039, 10278, 9512, 8739, 7962, 7179, 6393, 5602, 4808, 4011, 3212, 2410, 1608, 804,
    0, -804, -1608, -2410, -3212, -4011, -4808, -5602, -6393, -7179, -7962, -8739, -9512, -10278, -11039, -11793,
    -12539, -13279, -14010, -14732, -15446, -16151, -16846, -17530, -18204, -18868, -19519, -20159, -20787, -21403, -22005, -22594,
    -23170, -23731, -24279, -24811, -25329, -25832, -26319, -26790, -27245, -27683, -28105, -28510, -28898, -29268, -29621, -29956,
    -30273, -30571, -30852, -31113, -31356, -31580, -31785, -31971, -32137, -32285, -32412, -32521, -32609, -32678, -32728, -32757,
    -32767, -32757, -32728, -32678, -32609, -32521, -32412, -32285, -32137, -31971, -31785, -31580, -31356, -31113, -30852, -30571,
    -30273, -29956, -29621, -29268, -28898, -28510, -28105, -27683, -27245, -26790, -26319, -25832, -25329, -24811, -24279, -23731,
    -23170, -22594, -22005, -21403, -20787, -20159, -19519, -18868, -18204, -17530, -16846, -16151, -15446, -14732, -14010, -13279,
    -12539, -11793, -11039, -10278, -9512, -8739, -7962, -7179, -6393, -5602, -4808, -4011, -3212, -2410, -1608, -804,
};

/* Gamma 2.2 encode: perceptual brightness (0..255) → WS2812 PWM. The LED's
 * light output is ~linear in PWM but the eye is not, so without this the low
 * end of the 20% floor collapses into a couple of barely-visible PWM steps. */
static const uint8_t s_gamma_table[256] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2,
    3, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 6, 6, 6,
    6, 7, 7, 7, 8, 8, 8, 9, 9, 9, 10, 10, 11, 11, 11, 12,
    12, 13, 13, 13, 14, 14, 15, 15, 16, 16, 17, 17, 18, 18, 19, 19,
    20, 20, 21, 22, 22, 23, 23, 24, 25, 25, 26, 26, 27, 28, 28, 29,
    30, 30, 31, 32, 33, 33, 34, 35, 35, 36, 37, 38, 39, 39, 40, 41,
    42, 43, 43, 44, 45, 46, 47, 48, 49, 49, 50, 51, 52, 53, 54, 55,
    56, 57, 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71,
    73, 74, 75, 76, 77, 78, 79, 81, 82, 83, 84, 85, 87, 88, 89, 90,
    91, 93, 94, 95, 97, 98, 99, 100, 102, 103, 105, 106, 107, 109, 110, 111,
    113, 114, 116, 117, 119, 120, 121, 123, 124, 126, 127, 129, 130, 132, 133, 135,
    137, 138, 140, 141, 143, 145, 146, 148, 149, 151, 153, 154, 156, 158, 159, 161,
    163, 165, 166, 168, 170, 172, 173, 175, 177, 179, 181, 182, 184, 186, 188, 190,
    192, 194, 196, 197, 199, 201, 203, 205, 207, 209, 211, 213, 215, 217, 219, 221,
    223, 225, 227, 229, 231, 234, 236, 238, 240, 242, 244, 246, 248, 251, 253, 255,
};

/* ---------------------------------------------------------------------------
 * AURORA_WANDER — 极光漫游（mode 21 / command 0x21，V2 已取代 V1）
 * ---------------------------------------------------------------------------
 * 按蝴蝶 FPC 上 L1~L12 / R1~R12 的**实际空间位置**驱动，与物理串联顺序
 * 无关（旧版直接拿 buffer 下标等距铺色带，已删除）：
 *
 *   1. s_aurora_wing_pos[] —— 每颗 LED 的空间坐标（x 外展 / y 高度 /
 *      r 离身体的径向距离）与空间层级位掩码。光带在 r 轴上流动，与物理
 *      串联顺序无关。左右翼镜像共用同一张表。
 *   2. s_aurora_phys_index[] —— Spatial ID(L1..L12) → WS2812 buffer 下标。
 *      换 PCB / 改丝印编号只改这一张表，算法与底层驱动都不动。
 *   3. 光带：前缘锐、尾缘长（3:1）的亮带，沿 r 轴在 60s 内完成
 *      中心 → 外翼 → 中心 的漫游；宽度随阶段开合（苏醒窄、高潮覆盖整翼）。
 *   4. 颜色：12 个关键帧（对齐 7 个阶段）在**展开色相轴**上线性插值；
 *      60s 首尾关键帧同色同亮度 → 无缝循环。
 *   5. 左右翼：右翼整体滞后 0.7s；暖色段(38~48s) 额外 ±18° 色相互错，
 *      形成 Yellow→Orange→Pink / Yellow→Pink→Orange 的交织感。
 *   6. 亮度链：effect(包络×光带) → gamma 2.2 → user brightness → power cap。
 *      全部整数运算，共用 s_sine_table / s_gamma_table。
 * ------------------------------------------------------------------------ */

/* --- 可调参数（改这里就能调效果，不要散落在算法里） --- */
#define AURORA_WANDER_DURATION_MS    60000  /* 完整循环周期 */
#define AURORA_WANDER_WING_PHASE_MS  700    /* 右翼滞后（左翼领先）*/
#define AURORA_WANDER_MAX_BRIGHT_PCT 90     /* 高潮亮度 */
#define AURORA_WANDER_MIN_BRIGHT_PCT 10     /* 起始/收尾亮度 */
#define AURORA_WANDER_BREATH_PCT     3      /* 整体呼吸幅度 ±% */
#define AURORA_WANDER_BREATH_MS      10000  /* 呼吸周期（能被 60000 整除）*/
#define AURORA_WANDER_JITTER_PCT     2      /* 随机亮度扰动 ±% */
#define AURORA_WANDER_JITTER_HUE_DEG 2      /* 随机色相扰动 ±° */
#define AURORA_WANDER_JITTER_MS_A    2400   /* 扰动周期 A（2~5s，整除 60000）*/
#define AURORA_WANDER_JITTER_MS_B    3750   /* 扰动周期 B（与 A 非公度）*/
#define AURORA_WANDER_SWAY_PCT       6      /* 沿翼竖向行波幅度 ±% */
#define AURORA_WANDER_SWAY_MS        12000  /* 竖向行波周期（整除 60000）*/
#define AURORA_WANDER_SWAY_HUE_DEG   3
#define AURORA_WANDER_WARM_SPLIT_DEG 18     /* 暖色段左右翼色相互错 */
#define AURORA_WANDER_WARM_WIN0_MS   38000
#define AURORA_WANDER_WARM_WIN1_MS   48000
#define AURORA_WANDER_FRONT_NUM      2      /* 前缘半宽 = width * 2/5 */
#define AURORA_WANDER_TAIL_NUM       6      /* 尾缘半宽 = width * 6/5（拖尾 3×）*/
#define AURORA_WANDER_WASH_NUM       90     /* 底光 = 光带峰值 * 90/256 (≈35%) */
#define AURORA_WANDER_WASH_MIN_Q8    120    /* 前段底光下限：约 17% PWM，确保可见但不刺眼 */
#define AURORA_WANDER_WASH_FLOOR_START_MS 8000
#define AURORA_WANDER_WASH_FLOOR_END_MS   14000
/* 光带峰值下限。gamma 2.2 + BOARD_WS2812_MAX_BRIGHTNESS(=180) 链路：
 *   final_pwm = s_gamma_table[v] * user_brightness * cap / 255 / 255
 * 在 cap=180、user_brightness=255 下：
 *   v=170 → γ=105 → final=74/255 = 29% PWM   (勉强可辨)
 *   v=175 → γ=111 → final=78/255 = 31% PWM   (肉眼清晰可见，符合用户要求)
 *   v=200 → γ=154 → final=108/255 = 42% PWM  (中亮)
 *   v=255 → γ=255 → final=180/255 = 70% PWM  (高潮，受 cap 限制不会满白)
 * 历史：早期 cap=48 时 v=140 → γ=68 → 12/48 ≈ 4.7% PWM，整段 aurora 几乎暗场；
 * 先抬 BAND_MIN=140 → 18.8% 还是不够；本次连同 cap→180 一并抬至此值，确保
 * 起点（t=0s, L1=r=8）pwm ≥ 30% → 用户视角下从第一帧就"亮"。
 * wash（光带外圈底光）保持 90/256 不变 → 中心亮、外圈淡，保留光带形状感。
 * 节奏：
 *   t=0   L1=主带 其余=wash    中心苏醒（pwm≥30%）
 *   t=4s  L1/L2/L12 带 ↓       扩散到 inner
 *   t=24s 全翼 24  ←            高潮（70%）
 *   t=56s L3=主带  → 回收       紫漫游
 *   t=59.5s L1=主带 其余=wash    L1/R1 蓝光（收尾，循环接缝不黑）*/
#define AURORA_WANDER_BAND_MIN_Q8    175    /* gamma[175]=111 → cap180 final ≈ 31% PWM */
#define AURORA_WANDER_KEYS           12

/* 空间层级位掩码（同一颗 LED 可同时属于多层，见任务书第三节）。 */
#define AURORA_ZONE_CENTER 0x01
#define AURORA_ZONE_INNER  0x02
#define AURORA_ZONE_MIDDLE 0x04
#define AURORA_ZONE_OUTER  0x08

/* LED 空间坐标。x: 0=身体中线 255=最外；y: 0=最下 255=最上；
 * r: 0=身体 255=翼最远端（光带在这条轴上流动）。
 * zone 顺序 CENTER < INNER < MIDDLE < OUTER，取所属的最内层决定到达延迟。 */
typedef struct {
    uint8_t x_q8;
    uint8_t y_q8;
    uint8_t radius_q8;
    uint8_t zone_mask;
} aurora_led_pos_t;

/* Spatial ID 1..12（= L1..L12 / R1..R12），下标 = ID-1。左右翼镜像共用。 */
static const aurora_led_pos_t s_aurora_wing_pos[BOARD_WS2812_LEDS_PER_GROUP] = {
    /*  1 中下部最靠近身体 */ { .x_q8 = 30,  .y_q8 = 110, .radius_q8 = 8,   .zone_mask = AURORA_ZONE_CENTER },
    /*  2 下部内侧       */ { .x_q8 = 55,  .y_q8 = 60,  .radius_q8 = 62,  .zone_mask = AURORA_ZONE_INNER | AURORA_ZONE_MIDDLE },
    /*  3 下方中部       */ { .x_q8 = 120, .y_q8 = 25,  .radius_q8 = 118, .zone_mask = AURORA_ZONE_MIDDLE | AURORA_ZONE_OUTER },
    /*  4 最下方         */ { .x_q8 = 150, .y_q8 = 0,   .radius_q8 = 175, .zone_mask = AURORA_ZONE_OUTER },
    /*  5 下部外侧       */ { .x_q8 = 190, .y_q8 = 50,  .radius_q8 = 145, .zone_mask = AURORA_ZONE_INNER | AURORA_ZONE_MIDDLE | AURORA_ZONE_OUTER },
    /*  6 中下部外侧     */ { .x_q8 = 215, .y_q8 = 95,  .radius_q8 = 100, .zone_mask = AURORA_ZONE_INNER | AURORA_ZONE_MIDDLE },
    /*  7 中上部外侧     */ { .x_q8 = 235, .y_q8 = 160, .radius_q8 = 165, .zone_mask = AURORA_ZONE_MIDDLE | AURORA_ZONE_OUTER },
    /*  8 上部外侧       */ { .x_q8 = 225, .y_q8 = 215, .radius_q8 = 205, .zone_mask = AURORA_ZONE_OUTER },
    /*  9 最外侧最上方   */ { .x_q8 = 255, .y_q8 = 255, .radius_q8 = 255, .zone_mask = AURORA_ZONE_OUTER },
    /* 10 上部靠近内部   */ { .x_q8 = 95,  .y_q8 = 230, .radius_q8 = 130, .zone_mask = AURORA_ZONE_INNER },
    /* 11 中上部靠近身体 */ { .x_q8 = 70,  .y_q8 = 175, .radius_q8 = 80,  .zone_mask = AURORA_ZONE_INNER },
    /* 12 中部偏内       */ { .x_q8 = 105, .y_q8 = 120, .radius_q8 = 58,  .zone_mask = AURORA_ZONE_INNER },
};

/* Spatial ID → WS2812 物理 buffer 下标。
 * 已确认（docs/papillon_wing_led_no.png）：每个翼组内 WS2812 串联顺序 =
 * 编号顺序，即 buffer 下标 0..11 依次对应 L1..L12 / R1..R12，恒等映射。
 * 若日后换版改了串联顺序，只改这张表，算法、坐标表、GPIO 都不动。 */
static const uint8_t s_aurora_phys_index[BOARD_WS2812_LEDS_PER_GROUP] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11,
};

/* 空间层级到达延迟(ms)：让光带读起来是 CENTER→INNER→MIDDLE→OUTER 依次
 * 漫过去，而不是整翼同时亮。取 LED 所属的最内层。 */
static const uint16_t s_aurora_zone_delay_ms[4] = { 0, 120, 260, 420 };

/* 60s 关键帧。hue 为展开值（单调递减，跨 0° 存负），sat/val 由任务书给
 * 的 10 个 HEX 色标换算并归一化（V 抬到 [170,255] 保证暗色也饱和不发灰）。
 * 第 12 帧与第 1 帧同色同光带参数（-502 ≡ -142 mod 360）→ 无缝循环。 */
typedef struct {
    int32_t t_ms;
    int16_t hue;
    uint8_t sat;
    uint8_t val;
    uint8_t peak;  /* 光带中心在 r 轴上的位置 */
    uint8_t width; /* 光带半宽基准 */
    uint8_t gain;  /* 光带峰值增益 0..255 → 1.0..2.0 倍 */
    int8_t dir;    /* +1 向翼外流，-1 向身体回收（决定拖尾朝哪一侧）*/
} aurora_wander_key_t;

static const aurora_wander_key_t s_aurora_wander_keys[AURORA_WANDER_KEYS] = {
    /*   0ms  Deep Blue  极光苏醒：光带贴在身体，窄、暗 */
    {     0, -142, 219, 170,  10,  50,  90,  1 },
    /*  8s    Blue       扩散到 INNER */
    {  8000, -138, 174, 199,  75,  85, 140,  1 },
    /* 18s    Cyan       推到 MIDDLE/OUTER */
    { 18000, -170, 255, 239, 205, 120, 185,  1 },
    /* 28s    Green      第一高潮：外翼 */
    { 28000, -215, 179, 236, 245, 150, 225,  1 },
    /* 33s    YellowGreen 主高潮：整翼大面积极光，光带开到最大并开始回收 */
    { 33000, -282, 153, 243, 200, 255, 255, -1 },
    /* 38s    Yellow */
    { 38000, -318, 153, 255, 165, 255, 250, -1 },
    /* 43s    Orange     暖色交织，光带缓慢摆动 */
    { 43000, -339, 179, 255, 185, 225, 235,  1 },
    /* 48s    Pink */
    { 48000, -379, 148, 255, 225, 185, 200,  1 },
    /* 52s    Purple     开始向中心回收 */
    { 52000, -428, 180, 249, 150, 150, 170, -1 },
    /* 56s    BluePurple */
    { 56000, -491, 144, 247,  90, 115, 130, -1 },
    /* 58s    Blue */
    { 58000, -498, 174, 199,  40,  80,  95, -1 },
    /* 60s    Deep Blue  = 0ms，闭合 */
    { 60000, -502, 219, 170,  10,  50,  90,  1 },
};

/* 整体亮度包络：10%→30%→55%→75%→90%→80%→45%→10%（任务书第十一节）。 */
#define AURORA_WANDER_ENV_KEYS 8
static const int32_t s_aurora_env_t_ms[AURORA_WANDER_ENV_KEYS] = {
    0, 8000, 18000, 28000, 38000, 48000, 56000, 60000,
};
static const uint8_t s_aurora_env_q8[AURORA_WANDER_ENV_KEYS] = {
    26, 77, 140, 191, 230, 204, 115, 26,
};

typedef struct {
    int32_t hue;
    uint8_t sat;
    uint8_t val;
    uint8_t peak;
    uint8_t width;
    uint8_t gain;
    int8_t dir;
} aurora_wander_state_t;

/* 关键帧插值（frac 用 0..255 定点）。t_ms ∈ [0, 60000)。 */
static void aurora_wander_sample(uint32_t t_ms, aurora_wander_state_t *out)
{
    uint8_t k = 0;
    while (k < (AURORA_WANDER_KEYS - 1) &&
           t_ms >= (uint32_t)s_aurora_wander_keys[k + 1].t_ms) {
        ++k;
    }

    const aurora_wander_key_t *a = &s_aurora_wander_keys[k];
    const aurora_wander_key_t *b = &s_aurora_wander_keys[k + 1];
    const uint32_t span = (uint32_t)(b->t_ms - a->t_ms);
    const uint32_t frac = (span == 0U) ? 0U
                                       : (uint32_t)((t_ms - (uint32_t)a->t_ms) * 256U / span);

    out->hue = (int32_t)a->hue + (int32_t)(b->hue - a->hue) * (int32_t)frac / 256;
    out->sat = (uint8_t)((uint32_t)a->sat + ((int32_t)b->sat - (int32_t)a->sat) * (int32_t)frac / 256);
    out->val = (uint8_t)((uint32_t)a->val + ((int32_t)b->val - (int32_t)a->val) * (int32_t)frac / 256);
    out->peak = (uint8_t)((uint32_t)a->peak + ((int32_t)b->peak - (int32_t)a->peak) * (int32_t)frac / 256);
    out->width = (uint8_t)((uint32_t)a->width + ((int32_t)b->width - (int32_t)a->width) * (int32_t)frac / 256);
    out->gain = (uint8_t)((uint32_t)a->gain + ((int32_t)b->gain - (int32_t)a->gain) * (int32_t)frac / 256);
    out->dir = a->dir;
}

static uint8_t aurora_wander_env_q8(uint32_t t_ms)
{
    uint8_t k = 0;
    while (k < (AURORA_WANDER_ENV_KEYS - 1) &&
           t_ms >= (uint32_t)s_aurora_env_t_ms[k + 1]) {
        ++k;
    }
    const uint32_t span = (uint32_t)(s_aurora_env_t_ms[k + 1] - s_aurora_env_t_ms[k]);
    const uint32_t frac = (span == 0U) ? 0U
                                       : (uint32_t)((t_ms - (uint32_t)s_aurora_env_t_ms[k]) * 256U / span);
    const uint32_t a = s_aurora_env_q8[k];
    const uint32_t b = s_aurora_env_q8[k + 1];
    return (uint8_t)(a + ((int32_t)b - (int32_t)a) * (int32_t)frac / 256);
}

static uint8_t aurora_wander_wash_floor_q8(uint32_t t_ms)
{
    if (t_ms <= AURORA_WANDER_WASH_FLOOR_START_MS) {
        return AURORA_WANDER_WASH_MIN_Q8;
    }
    if (t_ms >= AURORA_WANDER_WASH_FLOOR_END_MS) {
        return 0;
    }

    const uint32_t elapsed = t_ms - AURORA_WANDER_WASH_FLOOR_START_MS;
    const uint32_t span = AURORA_WANDER_WASH_FLOOR_END_MS -
                          AURORA_WANDER_WASH_FLOOR_START_MS;
    return (uint8_t)(AURORA_WANDER_WASH_MIN_Q8 -
                     (uint32_t)AURORA_WANDER_WASH_MIN_Q8 * elapsed / span);
}

/* 光带形状 0..255：|r - peak| 在前缘侧按 width*2/5 衰减、尾缘侧按 width*6/5
 * 衰减，用 cos(π/2 · d/half) 得到"中心满、边缘软"的连续包络。
 * 拖尾是前缘的 3 倍长，所以光带扫过时是柔和接力而不是灯珠追逐。 */
static uint8_t aurora_wander_shape(uint8_t radius, uint8_t peak, uint8_t width, int8_t dir)
{
    int16_t d = (int16_t)radius - (int16_t)peak;
    if (dir < 0) {
        d = (int16_t)-d; /* 归一化：d > 0 恒为"流动前方" */
    }

    const uint16_t ad = (uint16_t)((d >= 0) ? d : -d);
    const uint16_t half = (uint16_t)((uint32_t)width *
                                     ((d >= 0) ? AURORA_WANDER_FRONT_NUM : AURORA_WANDER_TAIL_NUM) / 5U);

    if (half == 0U || ad >= half) {
        return 0;
    }

    const uint16_t idx = 64U + (uint16_t)((uint32_t)ad * 64U / half);
    const int16_t c = s_sine_table[idx & 0xffU];
    return (uint8_t)((uint32_t)c * 255U / 32767U);
}

/* 渲染一侧翅膀。right=true 表示右翼（滞后 0.7s，暖色段色相向暖侧偏）。 */
static void aurora_wander_render_wing(rgb_t *dst, uint32_t t_ms, bool right)
{
    /* 暖色交织窗：38~48s 的升余弦，两端为 0，不影响循环接缝。 */
    int32_t warm_split = 0;
    if (t_ms >= AURORA_WANDER_WARM_WIN0_MS && t_ms <= AURORA_WANDER_WARM_WIN1_MS) {
        const uint32_t wp = (uint32_t)((t_ms - AURORA_WANDER_WARM_WIN0_MS) * 256U /
                                       (AURORA_WANDER_WARM_WIN1_MS - AURORA_WANDER_WARM_WIN0_MS));
        const int16_t cosv = s_sine_table[(wp + 64U) & 0xffU];
        const uint32_t window = (uint32_t)(32768 - cosv) / 2U; /* 0..32768 */
        warm_split = (int32_t)(window * AURORA_WANDER_WARM_SPLIT_DEG / 32768U);
    }

    /* 整体呼吸：±3%，周期 10s（整除 60s，故循环连续）。 */
    const uint32_t bp = (uint32_t)((t_ms % AURORA_WANDER_BREATH_MS) * 256U / AURORA_WANDER_BREATH_MS);
    const int16_t bs = s_sine_table[bp & 0xffU];
    const uint8_t breath_q8 = (uint8_t)(255U + (int32_t)bs *
                                                  (AURORA_WANDER_BREATH_PCT * 255 / 100) / 32767);

    const uint8_t env_q8 = aurora_wander_env_q8(t_ms);

    for (uint8_t sid = 0; sid < BOARD_WS2812_LEDS_PER_GROUP; ++sid) {
        const aurora_led_pos_t *pos = &s_aurora_wing_pos[sid];

        /* 空间层级到达延迟：越靠外的 LED 越晚看到同一时刻的极光。 */
        uint8_t zone_rank = 0;
        if (!(pos->zone_mask & AURORA_ZONE_CENTER)) {
            if (pos->zone_mask & AURORA_ZONE_INNER) {
                zone_rank = 1;
            } else if (pos->zone_mask & AURORA_ZONE_MIDDLE) {
                zone_rank = 2;
            } else {
                zone_rank = 3;
            }
        }
        const uint32_t t_led = (t_ms + AURORA_WANDER_DURATION_MS -
                                s_aurora_zone_delay_ms[zone_rank]) % AURORA_WANDER_DURATION_MS;

        aurora_wander_state_t st;
        aurora_wander_sample(t_led, &st);

        const uint8_t shape = aurora_wander_shape(pos->radius_q8, st.peak, st.width, st.dir);

        /* 光带峰值亮度：色标明度 × 时间包络 × 光带增益(1.0..2.0)。
         * 乘上形状之前先取峰值，再在 peak↔wash 之间按 shape 插值 —— 这样
         * 暗场（包络 10%）时光带仍有一个可见下限，不会被 gamma 压成全黑。 */
        uint32_t peak_v = (uint32_t)st.val * env_q8 / 255U;
        peak_v = peak_v * (256U + (uint32_t)st.gain) / 256U;
        if (peak_v > 255U) {
            peak_v = 255U;
        }
        if (peak_v < AURORA_WANDER_BAND_MIN_Q8) {
            peak_v = AURORA_WANDER_BAND_MIN_Q8;
        }
        uint32_t wash_v = peak_v * AURORA_WANDER_WASH_NUM / 256U;
        const uint8_t wash_floor = aurora_wander_wash_floor_q8(t_ms);
        if (wash_v < wash_floor) {
            wash_v = wash_floor;
        }
        uint32_t v = wash_v + (peak_v - wash_v) * (uint32_t)shape / 255U;

        /* 平滑扰动：两个非公度慢周期叠加，周期都整除 60s → 循环连续。
         * 逐 LED 相位偏移，所以是"整片极光在抖"而不是灯珠各自闪烁。 */
        const uint32_t j1 = ((uint32_t)((t_ms % AURORA_WANDER_JITTER_MS_A) * 256U /
                                        AURORA_WANDER_JITTER_MS_A) +
                             (uint32_t)sid * 37U) & 0xffU;
        const uint32_t j2 = ((uint32_t)((t_ms % AURORA_WANDER_JITTER_MS_B) * 256U /
                                        AURORA_WANDER_JITTER_MS_B) +
                             (uint32_t)sid * 61U) & 0xffU;
        const int32_t js = (int32_t)s_sine_table[j1] + (int32_t)s_sine_table[j2];
        const uint8_t jitter_q8 = (uint8_t)(255U + js * (AURORA_WANDER_JITTER_PCT * 255 / 100) / 65534);

        /* 沿翼竖向行波：按 y 坐标错相，让极光有上下起伏而不是纯径向扫。 */
        const uint32_t sp = ((uint32_t)((t_ms % AURORA_WANDER_SWAY_MS) * 256U / AURORA_WANDER_SWAY_MS) +
                             (uint32_t)pos->y_q8 * 90U / 255U) & 0xffU;
        const int16_t ss = s_sine_table[sp];
        const uint8_t sway_q8 = (uint8_t)(255U + (int32_t)ss *
                                                    (AURORA_WANDER_SWAY_PCT * 255 / 100) / 32767);

        v = v * breath_q8 / 255U;
        v = v * sway_q8 / 255U;
        v = v * jitter_q8 / 255U;
        if (v > 255U) {
            v = 255U;
        }

        int32_t hue = st.hue;
        hue += right ? -warm_split : warm_split;
        hue += (int32_t)ss * AURORA_WANDER_SWAY_HUE_DEG / 32767;
        hue += (int32_t)js * AURORA_WANDER_JITTER_HUE_DEG / 65534;
        hue %= 360;
        if (hue < 0) {
            hue += 360;
        }

        dst[s_aurora_phys_index[sid]] =
            apply_app_brightness(butterfly_leds_hsv((uint16_t)hue, st.sat, s_gamma_table[v]));
    }
}

static void render_aurora_wander_frame(void)
{
    const int64_t now = esp_timer_get_time();
    if (s_aurora_wander_t0_us == 0) {
        s_aurora_wander_t0_us = now;
    }

    /* 用墙上时钟推进相位：60s 循环不受 LOW_POWER_FRAME_SCALE 影响。 */
    const uint32_t elapsed = (uint32_t)((now - s_aurora_wander_t0_us) / 1000);
    const uint32_t t_left = elapsed % AURORA_WANDER_DURATION_MS;
    const uint32_t t_right = (t_left + AURORA_WANDER_DURATION_MS -
                              AURORA_WANDER_WING_PHASE_MS) % AURORA_WANDER_DURATION_MS;

    /* group A = 左翼，group B = 右翼（沿用工程既有约定：温度告警走 A、湿度
     * 告警走 B，对应左/右翼）。 */
    aurora_wander_render_wing(s_group_a, t_left, false);
    aurora_wander_render_wing(s_group_b, t_right, true);

    s_current_led_a = INVALID_LED_INDEX;
    s_current_led_b = INVALID_LED_INDEX;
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

/* Sunrise and sunset use the spatial map instead of WS2812 buffer order.
 * L1/R1 are nearest the body and L9/R9 are the outer upper tips. */
static uint16_t sun_s_curve(uint16_t progress)
{
    uint32_t p = progress > 1000U ? 1000U : progress;
    return (uint16_t)(p * p * (3000U - 2U * p) / 1000000U);
}

static rgb_t sun_color_for_progress(bool sunrise, uint16_t progress)
{
    static const uint16_t sunrise_t[] = { 0, 200, 400, 667, 867, 1000 };
    /* 前两帧是"天光刚起"的调色。原值 (8,12,42) 的最大通道只有 42，即使把
     * 这颗 LED 的输出拉到 255，最终也只有 42×0.706 = 30/255 = 11.6% PWM，
     * 再乘上任何衰减就彻底看不见了——它是日出前几分钟看不见的第二个原因
     * （第一个是上面的 SUN_EFFECT_MIN_VALUE 落在 gamma 死区）。
     * 抬到深蓝白 (58,74,152) 保留色相，只抬绝对电平。 */
    static const rgb_t sunrise_colors[] = {
        { .r = 58, .g = 74, .b = 152 },
        { .r = 92, .g = 86, .b = 178 },
        { .r = 220, .g = 76, .b = 112 },
        { .r = 255, .g = 128, .b = 48 },
        { .r = 255, .g = 202, .b = 76 },
        { .r = 255, .g = 235, .b = 180 },
    };
    static const uint16_t sunset_t[] = { 0, 200, 400, 600, 800, 950, 1000 };
    static const rgb_t sunset_colors[] = {
        { .r = 255, .g = 235, .b = 180 },
        { .r = 255, .g = 202, .b = 76 },
        { .r = 255, .g = 128, .b = 48 },
        { .r = 236, .g = 92, .b = 104 },
        { .r = 132, .g = 62, .b = 180 },
        { .r = 62, .g = 42, .b = 150 },
        { .r = 8, .g = 12, .b = 42 },
    };

    const uint16_t *times = sunrise ? sunrise_t : sunset_t;
    const rgb_t *colors = sunrise ? sunrise_colors : sunset_colors;
    const size_t count = sunrise
                             ? sizeof(sunrise_t) / sizeof(sunrise_t[0])
                             : sizeof(sunset_t) / sizeof(sunset_t[0]);
    size_t index = 0;
    while (index + 1 < count && progress >= times[index + 1]) {
        ++index;
    }
    if (index + 1 == count) {
        return colors[count - 1];
    }

    uint16_t span = (uint16_t)(times[index + 1] - times[index]);
    uint16_t local = span == 0U ? 1000U : (uint16_t)((progress - times[index]) * 1000U / span);
    return mix_rgb(colors[index], colors[index + 1], sun_s_curve(local));
}

static uint8_t sun_value_for_progress(bool sunrise, uint16_t progress)
{
    uint16_t eased = sun_s_curve(progress);
    if (sunrise) {
        return (uint8_t)(SUN_EFFECT_MIN_VALUE +
                         (uint32_t)eased * (SUN_EFFECT_MAX_VALUE - SUN_EFFECT_MIN_VALUE) / 1000U);
    }
    return (uint8_t)(SUN_EFFECT_MAX_VALUE -
                     (uint32_t)eased * (SUN_EFFECT_MAX_VALUE - SUN_EFFECT_MIN_VALUE) / 1000U);
}

static uint16_t sun_front_radius(bool sunrise, uint16_t progress)
{
    uint16_t eased = sun_s_curve(progress);
    if (sunrise) {
        return (uint16_t)(8U + (uint32_t)eased * 247U / 1000U);
    }
    return (uint16_t)(255U - (uint32_t)eased * 247U / 1000U);
}

static uint16_t sun_spatial_coverage(bool sunrise, uint8_t radius, uint16_t front, uint16_t spread)
{
    (void)sunrise;
    if (radius <= front) {
        return 1000;
    }

    uint16_t distance = (uint16_t)radius - front;
    if (distance >= spread) {
        return SUN_COVERAGE_FLOOR;
    }

    uint16_t local = (uint16_t)((spread - distance) * 1000U / spread);
    return (uint16_t)(SUN_COVERAGE_FLOOR +
                      (uint32_t)sun_s_curve(local) * (1000U - SUN_COVERAGE_FLOOR) / 1000U);
}

static uint32_t sun_elapsed_ms(bool sunrise, int64_t now_us)
{
    int64_t elapsed_us = now_us - s_sun_transition_start_us;
    if (elapsed_us <= 0) {
        return 0;
    }

    uint32_t duration_ms = sunrise ? SUNRISE_DURATION_MS : SUNSET_DURATION_MS;
    int64_t duration_us = (int64_t)duration_ms * 1000LL;
    if (elapsed_us >= duration_us) {
        return duration_ms;
    }
    return (uint32_t)(elapsed_us / 1000LL);
}

static void render_sun_wing(rgb_t *dst, bool sunrise, uint32_t elapsed_ms)
{
    uint32_t duration_ms = sunrise ? SUNRISE_DURATION_MS : SUNSET_DURATION_MS;
    uint16_t progress = (uint16_t)((uint64_t)elapsed_ms * 1000U / duration_ms);
    uint16_t front = sun_front_radius(sunrise, progress);
    uint16_t spread = sunrise
                          ? (uint16_t)(28U + (uint32_t)progress * 44U / 1000U)
                          : (uint16_t)(34U - (uint32_t)progress * 14U / 1000U);
    uint8_t scene_value = sun_value_for_progress(sunrise, progress);
    rgb_t scene_color = sun_color_for_progress(sunrise, progress);
    const rgb_t night_color = { .r = 7, .g = 10, .b = 32 };

    for (uint8_t sid = 0; sid < BOARD_WS2812_LEDS_PER_GROUP; ++sid) {
        const aurora_led_pos_t *pos = &s_aurora_wing_pos[sid];
        uint16_t coverage = sun_spatial_coverage(sunrise, pos->radius_q8, front, spread);
        rgb_t color = mix_rgb(night_color, scene_color, coverage);
        uint16_t value = 2U + (uint32_t)scene_value * coverage / 1000U;
        if (value > 255U) {
            value = 255U;
        }
        uint8_t output_value = s_gamma_table[value];
        if (sunrise) {
            uint8_t sunrise_floor = (uint8_t)(
                SUNRISE_MIN_OUTPUT_START +
                (uint32_t)progress * (SUNRISE_MIN_OUTPUT_END - SUNRISE_MIN_OUTPUT_START) / 1000U);
            if (output_value < sunrise_floor) {
                output_value = sunrise_floor;
            }
        }

        dst[s_aurora_phys_index[sid]] =
            apply_app_brightness(scale_rgb_value(color, output_value));
    }
}

/* Wall-clock driven, non-blocking day transition. Sunrise expands from the
 * body to the wing tips; sunset retracts from the tips back to L1/R1. */
static void render_sun_frame(bool sunrise)
{
    const int64_t now_us = esp_timer_get_time();
    const uint32_t elapsed_ms = sun_elapsed_ms(sunrise, now_us);
    uint32_t right_elapsed_ms = elapsed_ms;
    if (right_elapsed_ms > SUN_WING_PHASE_MS) {
        right_elapsed_ms -= SUN_WING_PHASE_MS;
    } else {
        right_elapsed_ms = 0;
    }

    render_sun_wing(s_group_a, sunrise, elapsed_ms);
    render_sun_wing(s_group_b, sunrise, right_elapsed_ms);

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
/* 行波采样：三角波，0..255，周期 MUSIC_WAVE_PERIOD。
 * 峰在半周期处（p=12 -> 255），谷在两端（p=0 / p=23 -> 0/21），最大值为 255
 * 不会溢出 uint8。 */
static uint8_t music_wave_sample(uint8_t phase)
{
    const uint8_t p = (uint8_t)(phase % MUSIC_WAVE_PERIOD);
    const uint8_t d = (p < MUSIC_WAVE_PERIOD / 2) ? p : (uint8_t)(MUSIC_WAVE_PERIOD - p);
    return (uint8_t)((uint32_t)d * 510u / MUSIC_WAVE_PERIOD);
}

static void render_music_frame(void)
{
    uint8_t energy = s_music_energy;
    if (esp_timer_get_time() - s_music_energy_rx_us > MUSIC_ENERGY_STALE_US) {
        energy = 0;
    }

    /* energy 驱动两件事：这条波有多大（amp），以及它走得多快（advance）。
     * 速度也交给音乐，否则蝴蝶闪的是自己的节拍而不是房间的节拍。 */
    const uint16_t hue = (uint16_t)((uint32_t)energy * MUSIC_ENERGY_HUE_MAX / 255);
    const uint8_t amp = (uint8_t)((uint32_t)(255 - MUSIC_ENERGY_FLOOR) * energy / 255);
    s_music_frame += (uint32_t)energy * MUSIC_WAVE_ADVANCE_MAX / 255u;

    for (size_t i = 0; i < BOARD_WS2812_LEDS_PER_GROUP; ++i) {
        /* index 铺开相位（翼根->翼尖），per-device 偏移错开不同蝴蝶，
         * 累加的推进量让波前进——三者相加取模得到这颗灯此刻的相位。 */
        const uint8_t phase = (uint8_t)((i * MUSIC_LED_PHASE_STEP + s_music_phase +
                                         s_music_frame) %
                                        MUSIC_WAVE_PERIOD);
        const uint8_t value =
            MUSIC_ENERGY_FLOOR + (uint8_t)((uint32_t)amp * music_wave_sample(phase) / 255);
        /* 色相沿翅膀铺开一点，同色系但有层次，不再是"一整块同色"。 */
        const uint16_t led_hue =
            (uint16_t)(hue + (uint32_t)i * MUSIC_HUE_SPREAD /
                                 (BOARD_WS2812_LEDS_PER_GROUP - 1));
        rgb_t color = apply_app_brightness(butterfly_leds_hsv(led_hue, 255, value));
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
        /* floor 抬到 160 → cap180 下 final=64/255=25% PWM，肉眼清晰；
         * 触手仍高于非触手保留"深层灯带浮动"的对比。 */
        uint8_t value = tentacle
                            ? (uint8_t)(160 + (uint16_t)breath * 60 / 255 + (uint16_t)ripple * 34 / 255)
                            : (uint8_t)(160 + (uint16_t)breath * 40 / 255);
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
    /* floor 全部抬到 160（cap=180 下 final ≥ 25% PWM，肉眼清晰可见）；
     * ceiling 抬到 ≥240 保证呼吸跌宕感。 */
    static const uint8_t s_planet_breath_min[] = { 160, 160, 160, 160, 160, 160, 160, 160, 160 };
    static const uint8_t s_planet_breath_max[] = { 240, 244, 240, 248, 240, 240, 244, 240, 240 };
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
        return on ? 255 : 160;  /* off 段也保持 25% PWM，避免一闪一黑看不见 */
    }

    uint8_t breath = triangle_wave_u8(s_env_alert_frame, ENV_ALERT_BREATH_FRAMES);
    /* floor 160，峰 240：cap=180 下 25%~70% PWM 区间，全段肉眼可见。 */
    return 160 + (uint16_t)breath * 80 / 255;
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
    case PAPILLON_BLE_MODE_SUNRISE:
    case PAPILLON_BLE_MODE_SUNSET:
        /* 15/20 分钟的极慢渐变，50 ms 刷新毫无意义，还给 RMT 和 PM 添负担。
         * 显式列出来而不是掉进 default 分支，是因为 default 分支是
         * LOOP_TICK_MS —— 将来改 LOOP_TICK_MS 时日出会跟着变，而这种慢特效
         * 的节奏不该被任务节拍隐式决定。 */
        return SUN_FRAME_MS;
    case PAPILLON_BLE_MODE_MUSIC:
        return MUSIC_FRAME_MS;
    case PAPILLON_BLE_MODE_WAVE:
        return WAVE_FRAME_MS;
    case PAPILLON_BLE_MODE_JELLYFISH:
        return JELLYFISH_FRAME_MS;
    case PAPILLON_BLE_MODE_AURORA:
        return AURORA_WANDER_FRAME_MS;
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

uint32_t papillon_sun_effect_duration_ms(papillon_ble_mode_t mode)
{
    return mode == PAPILLON_BLE_MODE_SUNSET ? SUNSET_DURATION_MS : SUNRISE_DURATION_MS;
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
    /* 每帧只读一次 mode：下面 refresh_frame_brightness() 用的亮度下限和 switch
     * 的分发必须来自同一个快照，否则 cmd_task 若在两次取锁之间改模式，这一帧
     * 会用另一个模式的下限去渲染。顺带把整帧对 runtime 的取锁压到 1 次。 */
    const papillon_ble_mode_t mode = papillon_runtime_get_mode();
    refresh_frame_brightness(mode);

    if (env_alert_output_active()) {
        render_env_alert_frame();
        render_show();
        s_leds_dark = false;
        return;
    }

    switch (mode) {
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
        render_aurora_wander_frame();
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
    s_meteor_frame = 0;
    /* 0 = "未开始"：下一次进入 AURORA_WANDER 时从墙上时钟重新起算，
     * 保证每次切进去都是从 0s（极光苏醒）开始。 */
    s_aurora_wander_t0_us = 0;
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
    /* 律动复用同一个 MAC 偏移，但按灯的相位步长放大：这样三只蝴蝶各自落在
     * 行波的不同位置，同听一段音乐也不会同步闪烁。 */
    s_music_phase = (uint8_t)(s_wave_phase * MUSIC_LED_PHASE_STEP);
    ESP_LOGI(TAG, "wave phase=%u music phase=%u (mac ...%02x%02x)", (unsigned)s_wave_phase,
             (unsigned)s_music_phase, mac[4], mac[5]);
}
