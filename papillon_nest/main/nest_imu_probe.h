#pragma once

/* 一次性 IMU 硬件探针（诊断用，不新增产品可见行为）。
 *
 * 存在的理由只有一个：**它是 H2 在 IMU 这一侧的闭环手段**。AGENTS.md §2.3 与
 * §5.3 把 IMU 挡在"选配电阻实装与连通性未闭环"后面，而挡着的东西其实只需要
 * 上板跑一次就能问清楚。照 nest_mic_probe 的先例：一次开机自跑，打印事实，
 * 打一行 GO / NO-GO，人看着日志下结论。
 *
 * 它同时干第二件事：**标定 1g 对应的 LSB 数**。厂商样例的量程常量自相矛盾
 * （nest_imu_qmi8658.h 文件头），所以固件不能算，只能测 —— 静置时重力是唯一
 * 已知的加速度，|accel| 就是 1g。
 */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 开机自跑的完整探针。返回 true 表示"IMU 可用且已标定"。
 * 输出的 one_g_lsb 通过 out_one_g_lsb 带回（0 表示未测出）。 */
bool nest_imu_probe_run(uint32_t *out_one_g_lsb);

/* 单独跑的"晃动检测"段：静置基线测完后，等用户拿起/晃动，看信号有没有反应。
 * 判据与麦克风那条一样 —— 「数据有变化」不算数，必须是**静置与晃动完全不同**。
 * 会阻塞 duration_ms，仅诊断用。 */
void nest_imu_probe_watch(uint32_t duration_ms);

#ifdef __cplusplus
}
#endif
