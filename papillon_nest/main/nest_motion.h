#pragma once

/* L2 SERVICE · 姿态语境（posture context）。
 *
 * 产品语义（用户 2026-10-16 定案）：
 *
 *     静置与陪伴 → 拿起 / 轻倾 → 宇宙或自然场温和回应
 *              → 明确进入 RHYTHM → 聆听环境节奏并与 Butterfly 共振
 *              → 离开 / 放回 → 体验回到安静状态
 *
 * 所以 IMU 只回答一件事：**现在是"静置陪伴"还是"被拿起/轻倾"**，外加一个
 * 强弱量给"温和回应"做渐变。它不产出导航、不产出方向、不做计步、不做健康
 * 追踪、不做罗盘、不做绝对姿态（PRODUCT.md 明列的排除项）。
 *
 * 为什么是纯 C 无 SDK 依赖：这与 nest_rhythm_phase 是同一条路子 —— 状态机是
 * 产品逻辑里最容易错、也最该被测试的部分，而它一旦依赖 esp_timer / LVGL 就
 * 只能在板上调。这里只吃整数采样和时间戳，所以 scripts/test_nest_motion.c
 * 能在宿主上把迟滞、驻留、边沿全跑一遍。
 *
 * 两种物理信号必须分开看，否则会漏掉"轻倾"：
 *   - **纯旋转（轻倾）时 |加速度| 仍然 ≈ 1g**，只是方向变了 —— 只看模长会
 *     完全看不见有人把终端轻轻转了个角度。
 *   - **移动（拿起）时才有线性加速度**，模长才会偏离 1g。
 * 所以这里同时看「重力方向相对基线的偏转」和「模长偏离 + 角速度」。
 *
 * 层：L2。不得反向调用 L3（AGENTS.md R5）。
 */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NEST_MOTION_REST = 0,  /* 静置与陪伴：终端放着不动              */
    NEST_MOTION_ASTIR,     /* 拿起 / 轻倾：有人动了它                */
} nest_motion_posture_t;

/* 配置。1g 对应的 LSB 数**必须由探针实测后传入** —— 厂商样例的量程常量
 * 自相矛盾（见 nest_imu_qmi8658.h 文件头），固件不得先入为主地写死。 */
typedef struct {
    uint32_t accel_one_g_lsb; /* 静置时 |accel| 的实测值，例如 ±8G 档约 4096 */
    uint32_t gyro_fullscale_lsb; /* 陀螺仪满量程对应的 LSB（TODO(H2) 待标定） */
} nest_motion_config_t;

/* 采样输入。单位就是 LSB（原始），换算在本模块内用 config 做。 */
typedef struct {
    int32_t acc_x;
    int32_t acc_y;
    int32_t acc_z;
    int32_t gyr_x;
    int32_t gyr_y;
    int32_t gyr_z;
} nest_motion_sample_t;

/* 默认配置。accel_one_g_lsb 取 ±8G 档的理论值 32768/8 = 4096；
 * ⚠ 这是**待 H2 实测确认**的占位，不是已验证常量（AGENTS.md §2.3）。 */
void nest_motion_get_default_config(nest_motion_config_t *out);

void nest_motion_init(const nest_motion_config_t *config);

/* 喂一组采样。`now_ms` 由调用方给（便于宿主测试直接造时间）。 */
void nest_motion_feed(const nest_motion_sample_t *sample, uint32_t now_ms);

nest_motion_posture_t nest_motion_posture(void);

/* 0..255 的"动静强度"，给温和回应做渐变用（0 = 完全静置）。 */
uint8_t nest_motion_intensity(void);

/* 倾斜的**方向**，而不只是强度（T42，2026-10-17）。
 *
 * 「拿起 / 轻倾」只需要标量 —— 重力向量偏离基线多远就够了。但"倾斜把玩"
 * 需要方向：终端往哪边倾，决定 RHYTHM 中央彩蝶往哪边漂、NATURE 的节气粒子
 * 往哪边沉。这是同一个物理量的另一半，之前没导出。
 *
 * 分量 = 当前重力单位向量 − 基线单位向量，单位千分数：0 = 与基线同向，
 * ±1000 ≈ 倾斜 90°。
 *
 * ⚠ 这里的 x/y 是 **IMU 器件坐标系**，不是屏幕坐标系。IMU 相对那块圆屏
 * 怎么装的、贴在哪一面，决定了 IMU 帧→屏幕帧要不要旋转/翻转 —— 这是板级
 * 安装知识，标 TODO(H2)（2026-10-17 上板实测：IMU 相对 1.85 寸圆屏转了
 * 90° 且疑似贴在 PCB 反面，呈镜面映射）。见 nest_motion_tilt_screen()，
 * 不要在这里翻符号。 */
typedef struct {
    int16_t x_permille; /* IMU 帧：+ = 沿 IMU X 轴那一侧下沉 */
    int16_t y_permille; /* IMU 帧：+ = 沿 IMU Y 轴那一侧下沉 */
} nest_motion_tilt_t;

void nest_motion_tilt(nest_motion_tilt_t *out);

/* IMU 帧 → 屏幕帧（LVGL：+x 向右、+y 向下）的倾斜方向（T42 修正，2026-10-17）。
 *
 * `nest_motion_tilt()` 给的是 IMU 器件坐标系下的偏移，宿主测试（test_nest_motion
 * case 9）锁死它的语义：绕某轴倾 → 该轴正向分量。但 IMU 装在这块圆屏上转了 90°
 * （且疑似反面），所以**直接把它喂给渲染层会让"向下倾→彩蝶向右飞"**——
 * 这正是 2026-10-17 上板实测到的方向错位。
 *
 * 这个函数是唯一的"安装重映射"点：把 IMU 帧旋转/翻转到屏幕帧。两个独立
 * 符号旋钮把四种可能的安装结果都覆盖了，改一个即可，不碰 L1/L2 数学：
 *
 *   屏幕X = TILT_SCREEN_X_FROM_Y * imu_y
 *   屏幕Y = TILT_SCREEN_Y_FROM_X * imu_x
 *
 * 默认值（+1,+1 = 镜面映射）对应"IMU 转 90° + 贴在反面"：向下倾→屏幕Y正→
 * 彩蝶向下飞、向右倾→屏幕X正→彩蝶向右飞，符合用户"往哪边动往哪边飞"的诉求。
 * 若上板发现左右反了：把 TILT_SCREEN_X_FROM_Y 翻成 -1；上下反了翻
 * TILT_SCREEN_Y_FROM_X。这两个宏是 H2 待实测确认项。 */
void nest_motion_tilt_screen(nest_motion_tilt_t *out);

/* 绝对重力投影（T42 修复，2026-10-17）：与 nest_motion_tilt_screen 同屏帧映射，
 * 但走真实重力分量而非基线相对值，故表盘水平放置时球必归零。滚动球专用。 */
void nest_motion_tilt_gravity(nest_motion_tilt_t *out);

/* 两个 one-shot 边沿，照项目既有的 take_* 先例
 * （nest_radio_coex_take_provision_timeout / nest_wifi_prov_take_pending_connect）：
 * 状态是"问答"，事件是"边沿"，边沿必须被**消费**掉，否则一次拿起会被
 * 反复响应。读一次即清零。 */
bool nest_motion_take_onset(void);  /* REST -> ASTIR：拿起 / 轻倾 */
bool nest_motion_take_settle(void); /* ASTIR -> REST：放回 / 安静 */

#ifdef __cplusplus
}
#endif
