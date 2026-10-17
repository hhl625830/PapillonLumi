#pragma once

/* L0/HAL · QMI8658 六轴 IMU（加速度 + 陀螺仪），挂在 I2C MAIN @ 0x6B。
 *
 * 芯片身份：微雪官方资源清单写 **QMI8658**（无尾缀 C），本项目沿用的 QMI8658C
 * 待实物丝印复核（H0 D-B）。两者寄存器"基本兼容"，但厂商明确提示「不同型号
 * 兼容性不同、依赖库不可通用」，所以这里的每个寄存器值都只当作**待实测确认**，
 * 由 nest_imu_probe 上板核对，不因为"样例工程这么写"就固化（AGENTS.md §2.3）。
 *
 * 寄存器来源（两份厂商代码交叉核对，二者一致）：
 *   - 微雪 ESP32-S3-Touch-LCD-1.54 官方 BSP
 *     `components/esp_bsp/bsp_qmi8658.h` 的 qmi8658_reg_t 枚举 + .c 的初始化序列
 *   - 微雪 Arduino SensorLib `src/REG/QMI8658Constants.h`
 *   两者在 WHOAMI / RESET / STATUS0 / AX_L 上完全一致，可互为佐证。
 *
 * ⚠ 量程自相矛盾（厂商 BUG，不要照抄）：BSP 里 `ACC_SENSITIVITY (4/32768.0f)`
 * 写的是 4G，但它自己写进 CTRL2 的 0x95 按 SensorLib 的
 * `configAccelerometer(range)` 反解（mask 0x8F、value = range << 4）落在
 * **bits[6:4] = 010 = ACC_RANGE_8G**。4G 与 8G 差一倍，而这个常量在 BSP 里
 * 根本没被用到，所以矛盾从未暴露。⇒ 固件**不写死量程**，由探针在静置时
 * 实测 1g 对应的 LSB 数，再交给 nest_motion 配置（见 nest_imu_probe）。
 *
 * 中断：IMU_INT1 = EXIO5 / IMU_INT2 = EXIO4（经 TCA9554 扩展 IO，官方
 * 「内部硬件连接」表，2026-10-05 已闭环）。**极性仍需实测**，所以本驱动
 * 一期**不用中断**，纯轮询 STATUS0 的数据就绪位 —— 轮询对"拿起/放回"这种
 * 秒级姿态语境完全够用，且不需要先解决扩展 IO 的极性不确定问题。
 *
 * 降级：IMU 属"可降级外设"（AGENTS.md §6 红线），失败写降级位 + ESP_LOGW，
 * 绝不 ESP_ERROR_CHECK、绝不阻塞启动。
 */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 7-bit 地址。实测 I2C MAIN 扫描 0x6B 有 ACK（2026-10-11）。
 * ⚠ 若数据手册给你的是 0xD6（8-bit 写地址形式），要传 0xD6 >> 1 —— 本项目
 * 所有设备都以 I2C_ADDR_BIT_LEN_7 注册（见 nest_i2c.h 的 _7bit 说明）。 */
#define NEST_IMU_I2C_ADDR_7BIT 0x6B

/* 寄存器地址（两份厂商代码交叉确认一致） */
#define NEST_IMU_REG_WHO_AM_I 0x00 /* 期望值 0x05                            */
#define NEST_IMU_REG_CTRL1    0x02
#define NEST_IMU_REG_CTRL2    0x03 /* 加速度：量程 bits[6:4] + ODR bits[3:0]  */
#define NEST_IMU_REG_CTRL3    0x04 /* 陀螺仪：量程 bits[6:4] + ODR bits[3:0]  */
#define NEST_IMU_REG_CTRL7    0x08 /* bits[1:0]：bit0=加速度使能 bit1=陀螺仪使能 */
#define NEST_IMU_REG_STATUS0  0x2E /* bit0=加速度数据就绪 bit1=陀螺仪数据就绪   */
#define NEST_IMU_REG_AX_L     0x35 /* 起 12 字节：ax ay az gx gy gz，各 int16 LE */
#define NEST_IMU_REG_RESET    0x60 /* 写 0xB0 软复位                          */

#define NEST_IMU_WHO_AM_I_EXPECTED 0x05
#define NEST_IMU_RESET_MAGIC       0xB0

/* 初始化序列取自厂商 BSP（bsp_qmi8658_init）。数值含义未逐位反解，
 * 标 TODO(H2)：探针跑通后按需调整 ODR/量程，届时连同下方注释一起更新。 */
#define NEST_IMU_CTRL1_VALUE 0x40 /* TODO(H2) 厂商直给，位含义待查            */
#define NEST_IMU_CTRL7_VALUE 0x03 /* 加速度 + 陀螺仪使能（bits[1:0]，已确认）  */
#define NEST_IMU_CTRL2_VALUE 0x95 /* TODO(H2) 加速度量程/ODR，见文件头量程矛盾 */
#define NEST_IMU_CTRL3_VALUE 0xD5 /* TODO(H2) 陀螺仪量程/ODR                  */

#define NEST_IMU_STATUS0_ACCEL_READY 0x01
#define NEST_IMU_STATUS0_GYRO_READY  0x02

/* 原始采样。单位就是 LSB —— 不做任何换算，因为量程还没标定（见文件头）。
 * 换算交给 nest_motion，它配置 1g 对应多少 LSB。 */
typedef struct {
    int16_t acc_x;
    int16_t acc_y;
    int16_t acc_z;
    int16_t gyr_x;
    int16_t gyr_y;
    int16_t gyr_z;
} nest_imu_sample_t;

/* 探测并配置。可在 nest_i2c_init() 之后调用；可重复调用（幂等）。
 *
 * 返回值：ESP_OK 且 nest_imu_available() 为真才是真可用。
 * 任何失败都只是**降级**（esp_err 返回 + LOGW），调用方不得 ESP_ERROR_CHECK。 */
esp_err_t nest_imu_init(void);

/* WHO_AM_I 已核对为 0x05。这是"能不能用"的唯一判据 —— 不要拿
 * "读到了数据"当判据：总线上的残留电平同样满足（麦克风那条教训）。 */
bool nest_imu_available(void);

/* 读一组原始采样。数据未就绪时返回 ESP_ERR_NOT_FOUND（不是错误，是"还没好"）。 */
esp_err_t nest_imu_read(nest_imu_sample_t *out);

#ifdef __cplusplus
}
#endif
