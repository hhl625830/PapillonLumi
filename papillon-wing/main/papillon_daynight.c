/* Papillon day/night schedule. See papillon_daynight.h. */

#include "papillon_daynight.h"

#include "esp_log.h"
#include "esp_sleep.h"
#include "sdkconfig.h"

#include "papillon_effects.h"
#include "papillon_runtime.h"
#include "papillon_sun_schedule.h"

/* Kconfig fallbacks: this file is compiled on fresh checkouts before
 * sdkconfig.h has been regenerated, and an undefined macro in the #if below
 * would evaluate to zero and silently disable the feature instead of failing
 * loudly. Same pattern as papillon_effects.c. */
#ifndef CONFIG_PAPILLON_NIGHT_SCHEDULE_ENABLE
#define CONFIG_PAPILLON_NIGHT_SCHEDULE_ENABLE 1
#endif
#ifndef CONFIG_PAPILLON_PREDAWN_WAKE_MINUTES
#define CONFIG_PAPILLON_PREDAWN_WAKE_MINUTES 60
#endif
#ifndef CONFIG_PAPILLON_NIGHT_SLEEP_IDLE_MINUTES
#define CONFIG_PAPILLON_NIGHT_SLEEP_IDLE_MINUTES 60
#endif
#ifndef CONFIG_PAPILLON_PREDAWN_MAX_BRIGHTNESS
#define CONFIG_PAPILLON_PREDAWN_MAX_BRIGHTNESS 96
#endif
#ifndef CONFIG_PAPILLON_NIGHT_DEEP_SLEEP
#define CONFIG_PAPILLON_NIGHT_DEEP_SLEEP 0
#endif

static const char *TAG = "daynight";

static papillon_daynight_phase_t s_phase = PAPILLON_DN_UNKNOWN;
static uint32_t                  s_quiet_ms;
static bool                      s_asleep;
static bool                      s_activity;
static papillon_ble_mode_t       s_resume_mode = PAPILLON_BLE_MODE_DEFAULT;

/* Last brightness cap pushed to the renderer, so the pre-dawn clamp is only
 * written when it actually changes instead of on every tick. */
static uint8_t s_applied_cap = 0xff;

static const char *phase_name(papillon_daynight_phase_t phase)
{
    switch (phase) {
    case PAPILLON_DN_DAY:
        return "day";
    case PAPILLON_DN_NIGHT:
        return "night";
    case PAPILLON_DN_ASLEEP:
        return "asleep";
    default:
        return "unknown";
    }
}

void papillon_daynight_init(void)
{
    s_phase = PAPILLON_DN_UNKNOWN;
    s_quiet_ms = 0;
    s_asleep = false;
    s_activity = false;
    s_resume_mode = PAPILLON_BLE_MODE_DEFAULT;
    s_applied_cap = 0xff;
    ESP_LOGI(TAG, "night schedule %s: predawn=%d min, quiet=%d min, predawn cap=%u, deep sleep=%s",
             CONFIG_PAPILLON_NIGHT_SCHEDULE_ENABLE ? "on" : "off",
             (int)CONFIG_PAPILLON_PREDAWN_WAKE_MINUTES,
             (int)CONFIG_PAPILLON_NIGHT_SLEEP_IDLE_MINUTES,
             (unsigned)CONFIG_PAPILLON_PREDAWN_MAX_BRIGHTNESS,
             CONFIG_PAPILLON_NIGHT_DEEP_SLEEP ? "yes" : "no");
}

void papillon_daynight_notify_activity(void)
{
    s_activity = true;
}

papillon_ble_mode_t papillon_daynight_resume_mode(void)
{
    return s_resume_mode;
}

papillon_daynight_phase_t papillon_daynight_phase(void)
{
    return s_asleep ? PAPILLON_DN_ASLEEP : s_phase;
}

const char *papillon_daynight_phase_name(void)
{
    return phase_name(papillon_daynight_phase());
}

bool papillon_daynight_is_asleep(void)
{
    return s_asleep;
}

/* Push the pre-dawn brightness clamp to the renderer, but only on a change.
 *
 * The cap and the DEFAULT-mode visibility floor are mutually exclusive on
 * purpose and the renderer enforces that: a cap means "the user asked for
 * dark", a floor means "the user asked for light but would see nothing".
 * Applying both would make the floor win every time and the pre-dawn window
 * would render at the full DEFAULT brightness, which is exactly the thing
 * this feature exists to avoid. */
static void apply_predawn_cap(uint8_t cap)
{
    if (cap == s_applied_cap) {
        return;
    }
    s_applied_cap = cap;
    papillon_effects_set_brightness_cap(cap);
    ESP_LOGI(TAG, "pre-dawn brightness cap -> %u", (unsigned)cap);
}

papillon_daynight_action_t papillon_daynight_tick(uint32_t elapsed_ms, bool peer_connected)
{
#if !CONFIG_PAPILLON_NIGHT_SCHEDULE_ENABLE
    (void)elapsed_ms;
    (void)peer_connected;
    (void)apply_predawn_cap;
    (void)phase_name;
    return PAPILLON_DN_ACT_NONE;
#else
    const uint16_t predawn = (uint16_t)CONFIG_PAPILLON_PREDAWN_WAKE_MINUTES;
    const papillon_sun_phase_t sun = papillon_sun_schedule_phase(predawn);

    /* ---------------------------------------------------------------------
     * Clock not trustworthy. This is the cold-boot state before the phone
     * has pushed an epoch, and the state where no sun times were ever
     * configured. Never sleep on it — a device that thinks it is 03:00
     * because its NVS epoch is three days old would go dark in the middle of
     * the afternoon. If we are somehow already asleep, get back up: being
     * wrongly awake is recoverable, being wrongly dark looks broken.
     * ------------------------------------------------------------------- */
    if (sun == PAPILLON_SUN_PHASE_UNKNOWN) {
        s_quiet_ms = 0;
        s_activity = false;
        if (s_asleep) {
            s_asleep = false;
            s_phase = PAPILLON_DN_UNKNOWN;
            apply_predawn_cap(0);
            ESP_LOGW(TAG, "clock unusable while asleep — waking up");
            return PAPILLON_DN_ACT_WAKE;
        }
        s_phase = PAPILLON_DN_UNKNOWN;
        return PAPILLON_DN_ACT_NONE;
    }

    /* Consume the activity flag: set from cmd_task on any command, so a user
     * who is actively driving the device keeps it awake even at 03:00. */
    bool activity = s_activity;
    s_activity = false;

    /* ---------------------------------------------------------------------
     * Wake path. Any of: a peer attached, a command arrived, the pre-dawn
     * window opened, or the sun came up.
     * ------------------------------------------------------------------- */
    if (s_asleep) {
        if (peer_connected || activity ||
            sun == PAPILLON_SUN_PHASE_DAY || sun == PAPILLON_SUN_PHASE_PREDAWN) {
            s_asleep = false;
            s_quiet_ms = 0;
            s_phase = (sun == PAPILLON_SUN_PHASE_DAY) ? PAPILLON_DN_DAY : PAPILLON_DN_NIGHT;
            ESP_LOGI(TAG, "wake: peer=%d activity=%d phase=%s resume_mode=%u",
                     (int)peer_connected, (int)activity, phase_name(s_phase),
                     (unsigned)s_resume_mode);
            return PAPILLON_DN_ACT_WAKE;
        }
        return PAPILLON_DN_ACT_NONE;
    }

    s_phase = (sun == PAPILLON_SUN_PHASE_DAY) ? PAPILLON_DN_DAY : PAPILLON_DN_NIGHT;

    /* Pre-dawn: awake, but held down to the dim cap. Only while nobody is
     * attached — a connected phone means the user is looking at the device
     * and their own brightness slider must win. */
    const bool dim_now = (!peer_connected && sun == PAPILLON_SUN_PHASE_PREDAWN);
    apply_predawn_cap(dim_now ? (uint8_t)CONFIG_PAPILLON_PREDAWN_MAX_BRIGHTNESS : 0);

    /* ---------------------------------------------------------------------
     * Sleep path: night, nobody attached, nothing happening for the whole
     * quiet window. Any of the three being false resets the timer, so the
     * full window must elapse uninterrupted — this is what makes "1 hour
     * with no state change" mean one hour, not "an hour's worth of ticks".
     *
     * 只有**本次上电被手机校准过**的时钟才允许把设备送进休眠。NVS 里存
     * 的 epoch 只在运行时每 15 分钟回写一次，断电期间不前进，所以冷启动
     * 后的时钟落后量等于"停机时长"，而这个量我们无法测量：停了 18.5 小时
     * 的设备会把第二天上午 09:00 当成前一天的 14:30，进而在大白天的下午
     * 熄灯。熄灯是用户眼里最像"坏了"的状态，代价远高于"没睡成"，所以
     * 这里用 clock_fresh() 卡死。
     *
     * 代价：任何一次重启后、手机重新连接之前，设备都不会进入夜间休眠，
     * 会按原来的行为亮一整夜 DEFAULT。这是有意的失败模式——错亮可以靠
     * 用户开一次小程序纠正，错黑看起来就是设备坏了。
     * ------------------------------------------------------------------- */
    const bool clock_trusted = papillon_sun_schedule_clock_fresh();

    /* "1 小时没有改变状态" 里的"状态"就是 DEFAULT：日落特效跑完会自动收尾到
     * DEFAULT（app_main.c::check_sun_effect_timeout），手机断开 5 分钟也会
     * idle 回退到 DEFAULT。计时从**进入 DEFAULT 的那一刻**开始，而不是从日落
     * 那一刻开始——否则 20 分钟的日落特效会被算进静置时间里，设备会在特效
     * 播到第 40 分钟（也就是 DEFAULT 后 20 分钟）就熄灯。 */
    const bool in_default = (papillon_runtime_get_mode() == PAPILLON_BLE_MODE_DEFAULT);

    if (clock_trusted && in_default && sun == PAPILLON_SUN_PHASE_NIGHT && !peer_connected && !activity) {
        s_quiet_ms += elapsed_ms;
    } else {
        s_quiet_ms = 0;
    }

    if (s_quiet_ms >= (uint32_t)CONFIG_PAPILLON_NIGHT_SLEEP_IDLE_MINUTES * 60000u) {
        s_quiet_ms = 0;
        s_asleep = true;
        /* Remember what was on screen. Restoring DEFAULT after a night's
         * sleep is the common case, but if the user left the device in a
         * planet or aurora mode that is what they expect to come back to. */
        /* 进入休眠的前置条件之一就是"当前是 DEFAULT"，所以这里记下来的几乎
         * 总是 DEFAULT。仍然走一遍取值而不是硬编码，是为了 OFF 这条兜底路径：
         * 万一将来静置条件放宽到别的模式，休眠后恢复成 OFF 就是"叫醒了但不
         * 亮"，比恢复成 DEFAULT 更糟。 */
        s_resume_mode = papillon_runtime_get_mode();
        if (s_resume_mode == PAPILLON_BLE_MODE_OFF) {
            s_resume_mode = PAPILLON_BLE_MODE_DEFAULT;
        }
        ESP_LOGI(TAG, "night quiet for %u min — going dark (resume mode %u)",
                 (unsigned)CONFIG_PAPILLON_NIGHT_SLEEP_IDLE_MINUTES, (unsigned)s_resume_mode);
        return PAPILLON_DN_ACT_SLEEP;
    }

    return PAPILLON_DN_ACT_NONE;
#endif
}

esp_err_t papillon_daynight_arm_sleep(void)
{
#if !CONFIG_PAPILLON_NIGHT_DEEP_SLEEP
    /* Deliberate no-op: lights are already off and the CPU staying up is what
     * keeps the phone able to reach the device — and keeps esp_timer running,
     * which is the only reason the soft clock is accurate enough to hit the
     * pre-dawn window. See the header for the hardware this would need. */
    return ESP_OK;
#else
    /* Deep sleep: the RTC timer is the only wake source wired up, so the
     * window is computed as "minutes until sunrise, minus the pre-dawn lead"
     * and floored at one minute — a zero or negative timer would either fire
     * immediately or be rejected by the driver.
     *
     * Two things to know before enabling this on real hardware:
     *   1. The RTC timer runs off the internal RC here (±5%), so an 8-hour
     *      sleep can wake tens of minutes off. Only accept that if the
     *      pre-dawn window is much larger than the expected error.
     *   2. The radio is off for the whole sleep, so the mini program cannot
     *      reach the device at all. Add a GPIO wake source (button /
     *      charge-detect) before shipping this to a user. */
    int until_sunrise = papillon_sun_schedule_minutes_until_sunrise();
    if (until_sunrise < 0) {
        ESP_LOGE(TAG, "deep sleep aborted: no usable sunrise time");
        return ESP_ERR_INVALID_STATE;
    }

    int64_t sleep_min = (int64_t)until_sunrise - (int64_t)CONFIG_PAPILLON_PREDAWN_WAKE_MINUTES;
    if (sleep_min < 1) {
        sleep_min = 1;
    }

    ESP_LOGW(TAG, "deep sleep for %lld min (sunrise in %d min, predawn %d min)",
             (long long)sleep_min, until_sunrise, (int)CONFIG_PAPILLON_PREDAWN_WAKE_MINUTES);
    esp_err_t ret = esp_sleep_enable_timer_wakeup((uint64_t)sleep_min * 60u * 1000000ull);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "esp_sleep_enable_timer_wakeup failed: %s", esp_err_to_name(ret));
        return ret;
    }
    esp_deep_sleep_start();
    return ESP_OK; /* not reached */
#endif
}
