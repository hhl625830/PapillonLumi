# T36 · IMU 姿态语境（静置 / 拿起·轻倾 / 放回）— 2026-10-16

## 1. 产品语义（用户定案）

```
静置与陪伴
  ↓ 拿起 / 轻倾
宇宙或自然场温和回应
  ↓ 明确进入 RHYTHM
Nest 聆听环境节奏并与 Butterfly 共振
  ↓ 离开 / 放回
体验回到安静状态
```

IMU 因此只回答一件事：**现在是"静置陪伴"还是"被拿起/轻倾"**，外加一个强弱量供"温和回应"做渐变。

排除项照 `PRODUCT.md:66` 原文执行：不得变成导航、删除、配对、健康/活动追踪、罗盘或绝对姿态。
也没有"拿起唤醒屏幕" —— FROZEN 手册 §4.1 明确「IMU 拿起唤醒本版不启用」。

## 2. 硬件事实与门禁

| 项 | 值 | 依据 |
|---|---|---|
| 器件 | QMI8658（官方无尾缀 C；项目沿用 QMI8658C 待丝印复核） | `H0_vendor_facts_waveshare_2026-10-05.md` D-B |
| 总线 / 地址 | I2C MAIN（SDA=IO11 / SCL=IO10）@ **0x6B** | AGENTS.md §5.2；2026-10-11 上板扫描 0x6B 有 ACK |
| WHO_AM_I | 0x00 读回 **0x05** | 两份厂商代码一致（见下） |
| 中断 | INT1=EXIO5 / INT2=EXIO4（经 TCA9554PWR） | H0 D-C，2026-10-05 闭环；**极性仍待实测** |
| 门禁 | **H2** | AGENTS.md §5.3；本记录是 H2 在 IMU 侧的闭环手段 |

寄存器地址取自两份**互相独立**的厂商代码并交叉核对一致：
- 微雪 ESP32-S3-Touch-LCD-1.54 官方 BSP `components/esp_bsp/bsp_qmi8658.h` 的 `qmi8658_reg_t` 枚举
- 微雪 Arduino SensorLib `src/REG/QMI8658Constants.h`

二者在 `WHOAMI=0x00 / RESET=0x60(写0xB0) / STATUS0=0x2E / AX_L=0x35 / CTRL1=0x02 / CTRL2=0x03 / CTRL3=0x04 / CTRL7=0x08` 上完全吻合。
按 AGENTS.md §2.3 与 §1 的「厂商资料只能参考，不得直接复制」，只采信寄存器事实，驱动代码为本工程自写。

## 3. 一个必须记下来的厂商矛盾

BSP 里同时存在：

```c
#define ACC_SENSITIVITY (4 / 32768.0f)   // 4G
...
bsp_qmi8658_reg_write_byte(QMI8658_CTRL2, (uint8_t[]){0x95}, 1);
```

按 SensorLib 的 `configAccelerometer()` 反解（`writeRegister(CTRL2, 0x8F, range << 4)`，即量程落在 bits[6:4]），
`0x95` 的 bits[6:4] = `010` = **ACC_RANGE_8G**。4G 与 8G 差一倍。

这个矛盾在厂商侧从未暴露，因为 `ACC_SENSITIVITY` 在 BSP 里**根本没被使用**（读数函数直接用原始 int16 算角度）。

⇒ **固件不得写死量程**。改由探针在静置时实测：重力是唯一已知的加速度，`|accel|` 就是 1g。
测出的值通过 `nest_imu_probe_run(&one_g_lsb)` 交给 `nest_motion` 做换算。

## 4. 物理：为什么只看模长会漏掉"轻倾"

- **纯旋转（轻倾）时 `|accel|` 仍然 ≈ 1g**，只是方向变了。
- **只有移动（拿起）才有线性加速度**，模长才会偏离 1g。

所以 `nest_motion` 同时看三个信号：

| 信号 | 计算 | 捕捉 |
|---|---|---|
| jolt | `\| \|accel\| − 1g \| / 1g` | 拿起 / 放下 / 磕碰 |
| tilt | `1 − dot(unit(accel), unit(baseline))` | **轻倾**（模长不变也可见） |
| gyro | `\|gyro\| / fullscale` | 角速度 |

基线重力方向**只在 REST 期间**以 1/32 步长慢跟随。两个理由：
- 跟随 → 桌面沉降、温漂不会被当成"轻倾"；
- **只在 REST 跟随** → 一直倾斜拿着不会被慢慢吸收成"静置"（宿主测试第 7 条断言）。

## 5. 落地

| 文件 | 层 | 说明 |
|---|---|---|
| `main/nest_imu_qmi8658.c/.h` | L0 HAL | 走 `nest_i2c`（R3），持 handle，WHO_AM_I 校验，可降级不 `ESP_ERROR_CHECK` |
| `main/nest_motion.c/.h` | L2 | 纯 C 无 SDK 依赖；迟滞 + 最小驻留 + one-shot 边沿 |
| `main/nest_imu_probe.c/.h` | 诊断 | 一次性探针 + 1g 标定 + 可选的晃动观察窗 |
| `scripts/test_nest_motion.c` | 宿主 | 21 checks / 0 failures |

**一期不做中断**：INT1/INT2 的极性未实测，而"拿起/放回"是秒级事件，20 Hz 轮询绰绰有余。
等极性实测清楚再考虑换中断（可省电），不要提前引入未知。

**采样 20 Hz 而非主循环的 5 ms**：一次采样是两笔 I2C 事务（STATUS0 + 12 字节数据），100 kHz 下约 1.3 ms，
200 Hz 会把四分之一 CPU 花在轮询总线上。

状态机阈值全部标 `TODO(H2)`：探针标定前它们是工程占位，不是已验证常量（AGENTS.md §2.3）。

## 6. 尚未接线：视觉回应

主循环里两个边沿已消费并打日志，但**没有**接到 L3 的世界对象上。两个原因：

1. **层级约束**：`nest_world_nature_*` / `nest_ui` 的入口必须在 LVGL 任务内、持锁调用
   （`nest_world_nature.h` 头部明写）。从 app task 直接调违反 R6。需要一层"边沿 → LVGL 定时器"的转接。
2. **更根本**：IMU 还停在 H2 后面。在探针给出 GO 之前，为一个可能不存在的器件设计视觉行为是浪费。

探针出 GO 后要接的是：onset → 当前世界的"温和回应"（NATURE 已有 `nest_world_nature_disturb()` 扰动入口可作落点，
COSMOS 九行星是 `nest_ui.c` 的私有静态实现，需另开出口）；settle → 回到安静。
**具体"温和回应"长什么样属视觉设计，需单独拍板，不在本记录范围内。**

## 7. 验证

- 宿主：**20 suites / 0 failed**（新增 motion 21 checks / 0 failures）
- 固件：构建通过
- **待用户上板**：烧录后看串口 `nest_imu_probe` 段的 `[0]..[3]` 与 `VERDICT`
  - `GO · ... 1g = NNNN LSB` → H2 的 IMU 侧闭环，`NNNN` 应接近 4096（8G）或 8192（4G）
  - `NO-GO · nothing answers at 0x6B` → 器件不在或总线不通，需查 R30/R64/R46 选配电阻

烧录前必须手动进下载模式：按住 BOOT(GPIO0) → 点 EN/RESET → 约 1 s 后松 BOOT，再 `idf.py -p /dev/cu.usbmodem3101 flash`。
