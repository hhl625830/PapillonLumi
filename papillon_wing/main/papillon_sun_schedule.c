/* Papillon sunrise/sunset autonomous scheduler. See papillon_sun_schedule.h. */

#include "papillon_sun_schedule.h"

#include <stdlib.h>
#include <time.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "papillon_flash_guard.h"
#include "sdkconfig.h"

static const char *TAG = "sun_sched";

#define SUN_NVS_NS          "papillon"
#define SUN_NVS_SR_KEY      "sun_sr"
#define SUN_NVS_SS_KEY      "sun_ss"
#define SUN_NVS_EPOCH_KEY   "sun_epoch"

/* Fire window: once the local minute reaches the event minute we arm the
 * effect; we keep it armed for this many minutes so a device that boots up a
 * little late (within the window) still catches the show instead of skipping
 * it. Past the window the "played today" guard prevents a late re-trigger. */
#define SUN_FIRE_WINDOW_MIN 2

/* Unix epoch sanity floor (2021-01-01). Anything older means the clock was
 * never meaningfully set, so we must not pretend to know the time. */
#define SUN_EPOCH_FLOOR     1609459200U

/* How often the running epoch is written back to NVS. Only bounds the error
 * after a sudden power loss; it has no effect while the device is up, because
 * the soft clock advances from esp_timer in RAM.
 *
 * Fallback matters: this file is compiled before sdkconfig.h has been
 * regenerated on a fresh checkout, and an undefined macro in the #if below
 * would silently evaluate to zero and disable the whole mechanism. */
#ifndef CONFIG_PAPILLON_CLOCK_PERSIST_MINUTES
#define CONFIG_PAPILLON_CLOCK_PERSIST_MINUTES 15
#endif
#define CLOCK_PERSIST_INTERVAL_MIN CONFIG_PAPILLON_CLOCK_PERSIST_MINUTES

static bool     s_valid;
static uint8_t  s_sr_h, s_sr_m, s_ss_h, s_ss_m;

static bool     s_clock_set;
static uint32_t s_clock_epoch;   /* Unix seconds at the moment s_clock_us was stamped */
static int64_t  s_clock_us;      /* esp_timer_get_time() captured alongside s_clock_epoch */

/* Distinguishes "the clock was seeded at some point" from "the clock was
 * seeded since this boot". See papillon_sun_schedule_clock_fresh() in the
 * header: a rebooted device replays a stale NVS epoch, so its clock is behind
 * by the whole outage and nothing may use it to justify going to sleep. */
static bool     s_clock_fresh;
static uint32_t s_persist_elapsed_ms;

/* "Played today" guards keyed on tm_yday so each event fires at most once per
 * local day. They reset naturally when tm_yday changes (midnight / new day). */
static int      s_played_sr_yday = -1;
static int      s_played_ss_yday = -1;

static uint32_t now_epoch(void)
{
    if (!s_clock_set) {
        return 0;
    }
    int64_t dt_us = esp_timer_get_time() - s_clock_us;
    return s_clock_epoch + (uint32_t)(dt_us / 1000000LL);
}

static bool now_local_tm(struct tm *t)
{
    if (!s_clock_set || !t) {
        return false;
    }
    time_t tt = (time_t)now_epoch();
    if (tt < (time_t)SUN_EPOCH_FLOOR) {
        return false;
    }
    localtime_r(&tt, t);
    return t->tm_year >= (2024 - 1900);
}

/* tm_yday of the current local day, or -1 when the clock is unusable. Keyed on
 * the local day (not a counter) so it rolls over at midnight in the configured
 * timezone, which is exactly when the "played today" guards must expire. */
static int current_yday(void)
{
    struct tm now;
    if (!now_local_tm(&now)) {
        return -1;
    }
    return now.tm_yday;
}

void papillon_sun_schedule_init(void)
{
    /* The soft clock interprets the pushed Unix epoch in the device's
     * configured timezone, so sunrise/sunset local times line up with the
     * wall clock the user actually experiences. */
    setenv("TZ", CONFIG_PAPILLON_TIMEZONE, 1);
    tzset();

    nvs_handle_t h;
    esp_err_t r = nvs_open(SUN_NVS_NS, NVS_READONLY, &h);
    if (r != ESP_OK) {
        ESP_LOGI(TAG, "no saved sun schedule");
        return;
    }

    uint16_t v = 0;
    if (nvs_get_u16(h, SUN_NVS_SR_KEY, &v) == ESP_OK) {
        s_sr_h = (uint8_t)(v >> 8);
        s_sr_m = (uint8_t)(v & 0xff);
    }
    if (nvs_get_u16(h, SUN_NVS_SS_KEY, &v) == ESP_OK) {
        s_ss_h = (uint8_t)(v >> 8);
        s_ss_m = (uint8_t)(v & 0xff);
    }
    uint32_t e = 0;
    if (nvs_get_u32(h, SUN_NVS_EPOCH_KEY, &e) == ESP_OK && e >= SUN_EPOCH_FLOOR) {
        s_clock_epoch = e;
        s_clock_us = esp_timer_get_time();
        s_clock_set = true;
    }
    nvs_close(h);

    /* 必须显式排除「日出 == 日落」。全新 NVS / 刚擦除过的 NVS 读出来是
     * 00:00 / 00:00，四个数都合法，只判范围会得出 s_valid = true —— 于是
     * 一台从没配过时刻的蝴蝶会：
     *   - check() 在 00:00~00:02 命中，每天半夜放一次日出；
     *   - phase() 里 day_len 退化，昼夜相位判断全错。
     * 以前这条路径走不到（没配过时刻就没有 NVS 记录，s_clock_set 也为假，
     * check() 先被 !s_clock_set 挡下）；加上「时刻省略、只校时钟」的 0x23
     * 之后，s_clock_set 为真而 s_valid 仍可能是假的 00:00，故障就可达了。 */
    s_valid = (s_sr_h < 24 && s_sr_m < 60 && s_ss_h < 24 && s_ss_m < 60 &&
               !(s_sr_h == s_ss_h && s_sr_m == s_ss_m));
    /* A clock restored from NVS is deliberately not marked fresh: it is
     * behind by however long the device was powered down, and that unknown is
     * exactly what the day/night scheduler must not base a sleep decision on.
     * It is still good enough to run sunrise/sunset effects, which is why
     * s_clock_set is true here. */
    ESP_LOGI(TAG, "loaded sun schedule sr=%02u:%02u ss=%02u:%02u clock=%s (%s)",
             s_sr_h, s_sr_m, s_ss_h, s_ss_m, s_clock_set ? "yes" : "no",
             s_clock_set ? "stale until phone reconnects" : "never set");
}

static void persist(void)
{
    esp_err_t g = papillon_flash_guard_acquire(pdMS_TO_TICKS(1000));
    if (g != ESP_OK) {
        return;
    }
    nvs_handle_t h;
    if (nvs_open(SUN_NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u16(h, SUN_NVS_SR_KEY, (uint16_t)((s_sr_h << 8) | s_sr_m));
        nvs_set_u16(h, SUN_NVS_SS_KEY, (uint16_t)((s_ss_h << 8) | s_ss_m));
        nvs_set_u32(h, SUN_NVS_EPOCH_KEY, s_clock_epoch);
        nvs_commit(h);
        nvs_close(h);
    }
    papillon_flash_guard_release();
}

/* Defined with the clock/phase API below. Forward-declared here because
 * papillon_sun_schedule_set() seeds through the same path: a 0x23 push
 * configures the day *and* calibrates the clock, and having two copies of
 * that logic is how they drift apart. */
static void seed_clock(uint32_t epoch_utc);

void papillon_sun_schedule_set(uint8_t sunrise_h, uint8_t sunrise_m,
                               uint8_t sunset_h,  uint8_t sunset_m,
                               uint32_t epoch_utc)
{
    if (sunrise_h >= 24 || sunrise_m >= 60 || sunset_h >= 24 || sunset_m >= 60) {
        ESP_LOGW(TAG, "reject invalid sun times %02u:%02u %02u:%02u",
                 sunrise_h, sunrise_m, sunset_h, sunset_m);
        return;
    }
    /* 日出 == 日落 有两个截然不同的来源，必须分开处理：
     *
     * 1) 全 0（00:00 / 00:00）= 小程序的「时刻省略」标记：没授权定位、云函数
     *    没部署、或这次连接还没取到。它不是时刻，是"我不知道"。
     *    → 只校时钟、不写时刻，s_valid 保持原状。设备不会拿假时刻去排日程
     *      （宁可不配，也不能配一个假的），但时钟是准的，昼夜相位判断可用，
     *      日出/日落窗口提示等纯时钟功能不受影响。
     *    这条分支是"每次连接都校准时钟"能落地的前提：小程序在完全没有网络
     *    与定位的情况下也照样发 0x23，设备照样拿到 epoch。
     *
     * 2) 非零但相等 = 数据异常。真 · 极昼至少也要有 minute 级的差。放行会让
     *    phase() 里的 day_len 退化成 1440（全天当白天，夜间永不休眠），而
     *    check() 只会在 00:00~00:02 命中午夜——两个错误叠加，白天永远看不到
     *    日出。拒帧。 */
    if (sunrise_h == sunset_h && sunrise_m == sunset_m) {
        if (sunrise_h == 0 && sunrise_m == 0) {
            ESP_LOGI(TAG, "clock-only sync epoch=%u local_min=%d until_sunrise=%d min",
                     (unsigned)epoch_utc,
                     papillon_sun_schedule_local_minute(),
                     papillon_sun_schedule_minutes_until_sunrise());
            seed_clock(epoch_utc);
            return;
        }
        ESP_LOGW(TAG, "reject degenerate sun times (sunrise == sunset) %02u:%02u",
                 sunrise_h, sunrise_m);
        return;
    }

    /* 是否真的换了时刻。**必须先于赋值比较**：见下面 played 守卫的处理。 */
    const bool times_changed = (s_sr_h != sunrise_h || s_sr_m != sunrise_m ||
                               s_ss_h != sunset_h || s_ss_m != sunset_m);

    s_sr_h = sunrise_h;
    s_sr_m = sunrise_m;
    s_ss_h = sunset_h;
    s_ss_m = sunset_m;
    s_valid = true;

    /* Same seeding path as a pure clock sync, so a 0x23 push both configures
     * the day and calibrates the clock in one frame. */
    seed_clock(epoch_utc);

    /* 以前这里无条件清零 played 守卫。小程序改成"每次连接都发 0x23"之后，
     * 这个无条件清零就变成了真 bug：只要手机在日出窗口那 2 分钟内重新连上
     * （BLE 刚好在那一刻重连很常见），check() 会再次返回 SUNRISE，
     * set_mode() 随之 reset_effect_phase()，正在播的 15 分钟日出被拽回第 0 秒
     * 重播。窗口内每次重连都会再来一次，最坏情况日出永远播不完。
     * 现在只有"时刻真的变了"或"已经是新的一天"才清零。
     * 时刻比较要求上面的种子时钟已经就位（tm_yday 依赖它），所以这一步
     * 必须排在 seed_clock() 之后。 */
    /* 两个守卫必须**各自独立**判断。写成
     *   if (changed || sr != today || ss != today) { 清零两个; }
     * 是错的：日出播完之后 sr==today 但 ss 仍是 -1，那个 -1 != today 会连带把
     * 已经播过的日出守卫一起清掉，重连又一次拖回来重播。 */
    const int today = current_yday();
    if (times_changed || s_played_sr_yday != today) {
        s_played_sr_yday = -1;
    }
    if (times_changed || s_played_ss_yday != today) {
        s_played_ss_yday = -1;
    }

    persist();
    ESP_LOGI(TAG, "set sun schedule sr=%02u:%02u ss=%02u:%02u epoch=%u clock=%s local_min=%d "
                  "until_sunrise=%d min",
             sunrise_h, sunrise_m, sunset_h, sunset_m, (unsigned)epoch_utc,
             epoch_utc >= SUN_EPOCH_FLOOR ? "updated" : "unchanged",
             papillon_sun_schedule_local_minute(),
             papillon_sun_schedule_minutes_until_sunrise());
}

bool papillon_sun_schedule_has_times(void)
{
    return s_valid;
}

/* ---------------------------------------------------------------------------
 * Clock + day-phase query API
 * ------------------------------------------------------------------------ */

/* Seed the soft clock from the phone without touching the sun times.
 *
 * The phone's value is taken at face value, including a backwards step: a
 * phone that just corrected its own clock, or a device carried across
 * timezones, legitimately moves the epoch backwards, and refusing that would
 * strand the device on a wrong clock with no way to recover until it drifts
 * past the phone again. What we do instead is *log* any jump larger than a
 * day, because that is the signature of a genuinely broken phone clock
 * (manual time, epoch in ms, cached value) and it is the first thing anyone
 * will want in the log when the sunrise fires at the wrong hour. */
static void seed_clock(uint32_t epoch_utc)
{
    if (epoch_utc < SUN_EPOCH_FLOOR) {
        return;
    }

    if (s_clock_set) {
        uint32_t current = now_epoch();
        uint32_t delta = epoch_utc > current ? epoch_utc - current : current - epoch_utc;
        if (delta > 86400u) {
            ESP_LOGW(TAG, "clock jumped by %u s (device %u -> phone %u)",
                     (unsigned)delta, (unsigned)current, (unsigned)epoch_utc);
        }
    }

    s_clock_epoch = epoch_utc;
    s_clock_us = esp_timer_get_time();
    s_clock_set = true;
    s_clock_fresh = true;
}

void papillon_sun_schedule_set_clock(uint32_t epoch_utc)
{
    if (epoch_utc < SUN_EPOCH_FLOOR) {
        ESP_LOGW(TAG, "reject clock sync epoch=%u (below floor)", (unsigned)epoch_utc);
        return;
    }

    seed_clock(epoch_utc);
    persist();
    ESP_LOGI(TAG, "clock synced epoch=%u local_min=%d", (unsigned)epoch_utc,
             papillon_sun_schedule_local_minute());
}

bool papillon_sun_schedule_clock_set(void)
{
    return s_clock_set;
}

bool papillon_sun_schedule_clock_fresh(void)
{
    return s_clock_fresh;
}

int papillon_sun_schedule_local_minute(void)
{
    struct tm now;
    if (!now_local_tm(&now)) {
        return -1;
    }
    return now.tm_hour * 60 + now.tm_min;
}

/* Shared by the phase query and the deep-sleep timer: both need "how far is
 * sunrise", measured the same way, or the device could compute a wakeup for a
 * phase it is not actually in. */
static int minutes_since_sunrise(int now_min, int sr_min, int ss_min, int *day_len_out)
{
    int day_len = (ss_min - sr_min + 1440) % 1440;
    if (day_len == 0) {
        day_len = 1440; /* polar day: sunrise and sunset collapse onto each other */
    }
    if (day_len_out) {
        *day_len_out = day_len;
    }
    return (now_min - sr_min + 1440) % 1440;
}

int papillon_sun_schedule_minutes_until_sunrise(void)
{
    int now_min = papillon_sun_schedule_local_minute();
    if (!s_valid || !s_clock_set || now_min < 0) {
        return -1;
    }
    int since_sr = minutes_since_sunrise(now_min, s_sr_h * 60 + s_sr_m, s_ss_h * 60 + s_ss_m, NULL);
    return 1440 - since_sr;
}

papillon_sun_phase_t papillon_sun_schedule_phase(uint16_t predawn_minutes)
{
    int now_min = papillon_sun_schedule_local_minute();
    if (!s_valid || !s_clock_set || now_min < 0) {
        return PAPILLON_SUN_PHASE_UNKNOWN;
    }

    int day_len = 0;
    int since_sr = minutes_since_sunrise(now_min, s_sr_h * 60 + s_sr_m, s_ss_h * 60 + s_ss_m, &day_len);
    if (since_sr < day_len) {
        return PAPILLON_SUN_PHASE_DAY;
    }

    int until_sr = 1440 - since_sr; /* 1..1440 */
    if (predawn_minutes > 0 && until_sr <= (int)predawn_minutes) {
        return PAPILLON_SUN_PHASE_PREDAWN;
    }
    return PAPILLON_SUN_PHASE_NIGHT;
}

/* The persisted epoch is a snapshot, and a rebooted device has no idea how
 * long it was powered down, so the snapshot goes stale the moment the power
 * goes away. Re-writing it periodically bounds that error to the interval
 * instead of to the uptime. Idle-task context: the NVS commit runs under the
 * flash guard and can block for up to a second, which is fine once every few
 * minutes but is the reason this must not be called from the render task. */
void papillon_sun_schedule_tick(uint32_t elapsed_ms)
{
    if (!s_clock_set) {
        return;
    }

    s_persist_elapsed_ms += elapsed_ms;
    if (s_persist_elapsed_ms < (uint32_t)CLOCK_PERSIST_INTERVAL_MIN * 60000u) {
        return;
    }
    s_persist_elapsed_ms = 0;

    s_clock_epoch = now_epoch();
    s_clock_us = esp_timer_get_time();
    persist();
    ESP_LOGD(TAG, "clock snapshot refreshed epoch=%u local_min=%d",
             (unsigned)s_clock_epoch, papillon_sun_schedule_local_minute());
}

papillon_ble_mode_t papillon_sun_schedule_check(void)
{
    if (!s_valid || !s_clock_set) {
        return 0;
    }

    struct tm now;
    if (!now_local_tm(&now)) {
        return 0;
    }

    int yday = now.tm_yday;
    int now_min = now.tm_hour * 60 + now.tm_min;
    int sr_min = (int)s_sr_h * 60 + s_sr_m;
    int ss_min = (int)s_ss_h * 60 + s_ss_m;

    if (s_played_sr_yday != yday &&
        now_min >= sr_min && now_min < sr_min + SUN_FIRE_WINDOW_MIN) {
        s_played_sr_yday = yday;
        return PAPILLON_BLE_MODE_SUNRISE;
    }
    if (s_played_ss_yday != yday &&
        now_min >= ss_min && now_min < ss_min + SUN_FIRE_WINDOW_MIN) {
        s_played_ss_yday = yday;
        return PAPILLON_BLE_MODE_SUNSET;
    }
    return 0;
}
