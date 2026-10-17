#include "nest_motion.h"

/* 阈值。全部标 TODO(H2)：拿探针实测数据标定前，这些是**工程占位**而非
 * 已验证常量（AGENTS.md §2.3「未确认一律标待确认」）。
 *
 * 之所以做成具名常量而不是散在判断里：AGENTS.md §5.3 明令「集中在单个文件
 * 顶部的 #define + 注释标明待确认，不许散落到调用点」。 */
#define NEST_MOTION_ON_MILLI_G    120 /* 模长偏离 0.12g 视为"动了"     TODO(H2) */
#define NEST_MOTION_OFF_MILLI_G    40 /* 回落到 0.04g 以下才算"静了"   TODO(H2) */
#define NEST_MOTION_ON_GYRO_PERM    60 /* 角速度千分满量程              TODO(H2) */
#define NEST_MOTION_OFF_GYRO_PERM   20 /*                               TODO(H2) */

/* 倾斜：用 1 - dot(当前重力单位向量, 基线单位向量) 的千分数。
 * 1-cos(10°) ≈ 0.0152 → 15；1-cos(6°) ≈ 0.0055 → 6。 */
#define NEST_MOTION_ON_TILT_PERM  15 /* ≈ 10°                          TODO(H2) */
#define NEST_MOTION_OFF_TILT_PERM  6 /* ≈ 6°                           TODO(H2) */

/* 最小驻留：防止在阈值附近抖动时状态反复翻转（与 nest_rhythm_phase 的
 * hysteresis + minimum dwell 同一套路）。 */
#define NEST_MOTION_MIN_ASTIR_MS   400 /* 进了 ASTIR 至少待这么久       TODO(H2) */
#define NEST_MOTION_SETTLE_DWELL_MS 2500 /* 连续安静这么久才回 REST     TODO(H2) */

/* 基线重力方向的自适应：只在 REST 期间跟随，且很慢。
 * 慢跟随的目的：桌面的微小沉降、温度漂移不该被当成"轻倾"。
 * 只在 REST 跟随的目的：拿着不放时基线不会被拉过去，
 * 否则"一直倾斜拿着"会被误判成静置。 */
#define NEST_MOTION_BASELINE_SHIFT 5 /* 1/32 的指数平滑步长 */

/* 强度映射：motion/tilt 的千分数 -> 0..255 的拐点。超过即饱和。 */
#define NEST_MOTION_INTENSITY_FULL_PERM 200

/* T42 修正（2026-10-17）：IMU 帧→屏幕帧的安装重映射。详见 nest_motion.h
 * 里 nest_motion_tilt_screen() 的说明。两个独立符号旋钮，覆盖四种安装结果，
 * H2 待上板实测确认；若左右反了翻 X_FROM_Y，上下反了翻 Y_FROM_X。 */
#define NEST_TILT_SCREEN_X_FROM_Y (-1) /* 屏幕X = ±imu_y；左右反了→-1（H2 实测，2026-10-17） */
#define NEST_TILT_SCREEN_Y_FROM_X (+1) /* 屏幕Y = ±imu_x */

static nest_motion_config_t s_cfg;
/* 基线重力方向，单位向量放大 1000 倍存整数 */
static int32_t s_base_x, s_base_y, s_base_z;
static bool s_base_valid;

static nest_motion_posture_t s_posture = NEST_MOTION_REST;
static uint32_t s_last_change_ms;
static uint32_t s_quiet_since_ms;
static bool s_onset_edge;
static bool s_settle_edge;
static uint8_t s_intensity;
static int16_t s_tilt_x; /* T42：倾斜方向，千分数（相对基线） */
static int16_t s_tilt_y;
static int16_t s_grav_x; /* 绝对重力投影（板平≈0），滚动球用，与基线无关 */
static int16_t s_grav_y;

static int32_t isqrt32(int32_t v)
{
    /* 整数开方（牛顿法）。这里刻意不引 math.h：本模块要能原样编译进宿主
     * 测试，而平方比较已经够用，只有求模长需要开方。 */
    if (v <= 0) {
        return 0;
    }
    int32_t x = v;
    int32_t y = (x + 1) / 2;
    while (y < x) {
        x = y;
        y = (x + v / x) / 2;
    }
    return x;
}

void nest_motion_get_default_config(nest_motion_config_t *out)
{
    if (!out) {
        return;
    }
    out->accel_one_g_lsb = 4096; /* ±8G 档理论值 TODO(H2) 待探针标定 */
    out->gyro_fullscale_lsb = 32768; /* TODO(H2) 待标定 */
}

void nest_motion_init(const nest_motion_config_t *config)
{
    nest_motion_get_default_config(&s_cfg);
    if (config) {
        if (config->accel_one_g_lsb > 0) {
            s_cfg.accel_one_g_lsb = config->accel_one_g_lsb;
        }
        if (config->gyro_fullscale_lsb > 0) {
            s_cfg.gyro_fullscale_lsb = config->gyro_fullscale_lsb;
        }
    }
    s_base_valid = false;
    s_posture = NEST_MOTION_REST;
    s_last_change_ms = 0;
    s_quiet_since_ms = 0;
    s_onset_edge = false;
    s_settle_edge = false;
    s_intensity = 0;
    s_tilt_x = 0;
    s_tilt_y = 0;
}

static void update_baseline(int32_t ax, int32_t ay, int32_t az)
{
    if (!s_base_valid) {
        /* 首个采样直接作为基线，不平滑 —— 否则开机后要好几秒才收敛，
         * 而这段时间的姿态是没人关心的。 */
        s_base_x = ax * 1000 / (int32_t)s_cfg.accel_one_g_lsb;
        s_base_y = ay * 1000 / (int32_t)s_cfg.accel_one_g_lsb;
        s_base_z = az * 1000 / (int32_t)s_cfg.accel_one_g_lsb;
        s_base_valid = true;
        return;
    }
    const int32_t nx = ax * 1000 / (int32_t)s_cfg.accel_one_g_lsb;
    const int32_t ny = ay * 1000 / (int32_t)s_cfg.accel_one_g_lsb;
    const int32_t nz = az * 1000 / (int32_t)s_cfg.accel_one_g_lsb;
    s_base_x += (nx - s_base_x) / NEST_MOTION_BASELINE_SHIFT;
    s_base_y += (ny - s_base_y) / NEST_MOTION_BASELINE_SHIFT;
    s_base_z += (nz - s_base_z) / NEST_MOTION_BASELINE_SHIFT;
}

/* 1 - dot(unit(current), unit(baseline))，返回千分数。
 * 两个向量都在 1000 倍整数域，dot 后再各自除 1000*1000。 */
static int32_t tilt_permille(int32_t ax, int32_t ay, int32_t az)
{
    if (!s_base_valid) {
        return 0;
    }
    const int32_t one = (int32_t)s_cfg.accel_one_g_lsb;
    int32_t cx = ax * 1000 / one;
    int32_t cy = ay * 1000 / one;
    int32_t cz = az * 1000 / one;

    const int32_t len_c = isqrt32(cx * cx + cy * cy + cz * cz);
    const int32_t len_b = isqrt32(s_base_x * s_base_x + s_base_y * s_base_y + s_base_z * s_base_z);
    if (len_c == 0 || len_b == 0) {
        return 0;
    }

    /* dot 归一化：先各自缩到 1000 长度，再点积，避免 32 位溢出。 */
    cx = cx * 1000 / len_c;
    cy = cy * 1000 / len_c;
    cz = cz * 1000 / len_c;
    const int32_t bx = s_base_x * 1000 / len_b;
    const int32_t by = s_base_y * 1000 / len_b;
    const int32_t bz = s_base_z * 1000 / len_b;

    const int32_t dot = (cx * bx + cy * by + cz * bz) / 1000; /* 0..1000 */
    int32_t tilt = 1000 - dot;
    if (tilt < 0) {
        tilt = 0;
    }
    return tilt;
}

/* T42：把倾斜当成**方向**而不是强度。
 *
 * 用的还是 tilt_permille() 已经建好的两个归一化向量，只是不把 x/y 之差
 * 塌缩成 1 - dot，而是把它保留下来 —— 这样调用方才知道"往哪边倾"。
 * 与标量版用同一条基线、同一个采样，所以两者永远不会互相矛盾。 */
static void update_tilt_direction(int32_t ax, int32_t ay, int32_t az)
{
    if (!s_base_valid) {
        s_tilt_x = 0;
        s_tilt_y = 0;
        s_grav_x = 0;
        s_grav_y = 0;
        return;
    }
    const int32_t one = (int32_t)s_cfg.accel_one_g_lsb;
    int32_t cx = ax * 1000 / one;
    int32_t cy = ay * 1000 / one;
    int32_t cz = az * 1000 / one;

    const int32_t len_c = isqrt32(cx * cx + cy * cy + cz * cz);
    const int32_t len_b = isqrt32(s_base_x * s_base_x + s_base_y * s_base_y +
                                  s_base_z * s_base_z);
    if (len_c == 0 || len_b == 0) {
        s_tilt_x = 0;
        s_tilt_y = 0;
        s_grav_x = 0;
        s_grav_y = 0;
        return;
    }

    /* 各自归一到 1000 再相减，避免 32 位溢出（与 tilt_permille 同法）。 */
    cx = cx * 1000 / len_c;
    cy = cy * 1000 / len_c;
    /* 绝对重力投影：板平(重力沿Z)→(cx,cy)≈(0,0)，倾斜→沿对应轴分量。
     * 滚动球用这个而不是相对基线的 s_tilt_*，这样表盘水平时球必归零。
     * 符号沿镜面映射，与已校验的彩蝶/节气方向一致。 */
    s_grav_x = (int16_t)cx;
    s_grav_y = (int16_t)cy;
    const int32_t bx = s_base_x * 1000 / len_b;
    const int32_t by = s_base_y * 1000 / len_b;

    int32_t dx = cx - bx;
    int32_t dy = cy - by;
    if (dx > 1000) {
        dx = 1000;
    } else if (dx < -1000) {
        dx = -1000;
    }
    if (dy > 1000) {
        dy = 1000;
    } else if (dy < -1000) {
        dy = -1000;
    }
    s_tilt_x = (int16_t)dx;
    s_tilt_y = (int16_t)dy;
}

void nest_motion_feed(const nest_motion_sample_t *sample, uint32_t now_ms)
{
    if (!sample) {
        return;
    }

    const int32_t one = (int32_t)s_cfg.accel_one_g_lsb;
    const int32_t ax = sample->acc_x;
    const int32_t ay = sample->acc_y;
    const int32_t az = sample->acc_z;

    /* --- 信号 1：模长偏离 1g（拿起 / 移动） --- */
    const int32_t mag = isqrt32(ax * ax + ay * ay + az * az);
    int32_t dev = mag - one;
    if (dev < 0) {
        dev = -dev;
    }
    const int32_t jolt_perm = dev * 1000 / one;

    /* --- 信号 2：重力方向偏转（轻倾） --- */
    const int32_t tilt_perm = tilt_permille(ax, ay, az);
    /* 同一个采样、同一条基线，顺手把方向也留下来给 T42 的倾斜把玩用。
     * 放在状态机之前：下面 REST 分支会更新基线，晚一步算就吃到新基线了。 */
    update_tilt_direction(ax, ay, az);

    /* --- 信号 3：角速度 --- */
    const int32_t gm = isqrt32(sample->gyr_x * sample->gyr_x +
                               sample->gyr_y * sample->gyr_y +
                               sample->gyr_z * sample->gyr_z);
    const int32_t gyro_perm = gm * 1000 / (int32_t)s_cfg.gyro_fullscale_lsb;

    /* --- 状态机（迟滞 + 最小驻留） --- */
    if (s_posture == NEST_MOTION_REST) {
        const bool active = jolt_perm > NEST_MOTION_ON_MILLI_G ||
                            gyro_perm > NEST_MOTION_ON_GYRO_PERM ||
                            tilt_perm > NEST_MOTION_ON_TILT_PERM;
        if (active) {
            s_posture = NEST_MOTION_ASTIR;
            s_last_change_ms = now_ms;
            s_quiet_since_ms = now_ms;
            s_onset_edge = true;
        } else {
            /* 静置期间才让基线慢慢跟随 */
            update_baseline(ax, ay, az);
        }
    }

    if (s_posture == NEST_MOTION_ASTIR) {
        const bool quiet = jolt_perm <= NEST_MOTION_OFF_MILLI_G &&
                           gyro_perm <= NEST_MOTION_OFF_GYRO_PERM &&
                           tilt_perm <= NEST_MOTION_OFF_TILT_PERM;
        if (!quiet) {
            s_quiet_since_ms = now_ms;
        } else {
            const uint32_t quiet_for = now_ms - s_quiet_since_ms;
            const uint32_t held_for = now_ms - s_last_change_ms;
            if (quiet_for >= NEST_MOTION_SETTLE_DWELL_MS && held_for >= NEST_MOTION_MIN_ASTIR_MS) {
                s_posture = NEST_MOTION_REST;
                s_last_change_ms = now_ms;
                s_settle_edge = true;
                update_baseline(ax, ay, az);
            }
        }
    }

    /* --- 强度：给"温和回应"渐变用，取三个信号里最显著的 --- */
    int32_t perm = jolt_perm;
    if (tilt_perm > perm) {
        perm = tilt_perm;
    }
    if (gyro_perm > perm) {
        perm = gyro_perm;
    }
    int32_t level = perm * 255 / NEST_MOTION_INTENSITY_FULL_PERM;
    if (level > 255) {
        level = 255;
    }
    s_intensity = (uint8_t)level;
}

nest_motion_posture_t nest_motion_posture(void)
{
    return s_posture;
}

uint8_t nest_motion_intensity(void)
{
    return s_intensity;
}

void nest_motion_tilt(nest_motion_tilt_t *out)
{
    if (!out) {
        return;
    }
    out->x_permille = s_tilt_x;
    out->y_permille = s_tilt_y;
}

void nest_motion_tilt_screen(nest_motion_tilt_t *out)
{
    if (!out) {
        return;
    }
    /* IMU 帧 → 屏幕帧：见 nest_motion.h 该函数说明。默认值（+1,+1）是镜面
     * 映射，对应"IMU 转 90° + 疑似贴反面"，使向下倾→彩蝶向下、向右倾→向右。 */
    out->x_permille = (int16_t)(NEST_TILT_SCREEN_X_FROM_Y * (int32_t)s_tilt_y);
    out->y_permille = (int16_t)(NEST_TILT_SCREEN_Y_FROM_X * (int32_t)s_tilt_x);
}

/* 绝对重力投影（2026-10-17 修复"球水平不归零"）：直接用重力在器件 x-y 平面的
 * 分量，不经过基线。板平→(0,0)→球居中；倾斜→沿对应屏轴漂移。屏幕帧映射与
 * nest_motion_tilt_screen 共用同一对镜面符号宏，故方向与其一致（已校验）。 */
void nest_motion_tilt_gravity(nest_motion_tilt_t *out)
{
    if (!out) {
        return;
    }
    out->x_permille = (int16_t)(NEST_TILT_SCREEN_X_FROM_Y * (int32_t)s_grav_y);
    out->y_permille = (int16_t)(NEST_TILT_SCREEN_Y_FROM_X * (int32_t)s_grav_x);
}

bool nest_motion_take_onset(void)
{
    const bool v = s_onset_edge;
    s_onset_edge = false;
    return v;
}

bool nest_motion_take_settle(void)
{
    const bool v = s_settle_edge;
    s_settle_edge = false;
    return v;
}
