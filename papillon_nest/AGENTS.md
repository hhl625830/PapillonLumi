# AGENTS.md — PAPILLON Nest 工程铁律

> 本文件是 `papillon_nest` 固件的**工程规则事实源**。任何在本仓库写代码、改配置、跑构建的人，先读完本文件。
>
> 修订原则：**规则与实现冲突时，先判定谁是缺陷，不许静默绕规则**。若某条规则被合理违反，必须在此文件里写明「例外 + 理由 + 到期条件」，而不是在代码注释里暗示。
>
> 语言与本作者约定无关：本文件用中文撰写，代码注释可用英文（现有模块多为英文注释），但**注释里出现的数字、GPIO、文件名必须真实**。

---

## 1. 项目快照

| 项             | 事实                                                                                                |
| ------------- | ------------------------------------------------------------------------------------------------- |
| MCU           | **ESP32-S3R8**（Xtensa dual-core，`CONFIG_IDF_TARGET=esp32s3`）                                      |
| Flash / PSRAM | **16 MB Flash / 8 MB Octal PSRAM**                                                                |
| ESP-IDF       | **v6.0.2**（`dependencies.lock` 锁定）                                                                |
| LVGL          | **9.2.2**（`dependencies.lock` + `main/idf_component.yml` 锁定；来源 components.espressif.com）          |
| 语言            | **纯 C11。禁止 C++。** 不许出现 `.cpp`、类、`extern "C"` 之外的 C++ 语法、`<string>`/STL                            |
| 显示            | 360×360 圆屏，**ST77916 QSPI**（`main/lcd_driver/esp_lcd_st77916/`）                                   |
| 触摸            | **CST816S**，独占 I2C（`SDA=IO1 / SCL=IO3`，INT=IO4，复位经 TCA9554 **EXIO1**）                             |
| 板型            | **`ESP32-S3-Touch-LCD-1.85`（非 C 版）**。注意：绝大多数厂商样例、以及 `docs/` 下的 Arduino 例程都是 **C 版**，两者音频链路不同，不可照抄 |
| 分区            | `partitions.csv` 单 app：`nvs 0x6000 / phy_init 0x1000 / factory 0x10000 0xF00000`                  |
| 第三方           | 仅 `lvgl/lvgl` + 本地 vendored `components/libhelix_mp3`（MP3 解码）                                     |

### 1.1 已确认为「板上不存在」的器件（不要再为它们写代码）

- **ES8311**（播放 Codec）、**ES7210**（录音 ADC）、**NS4150B**（功放）——三者均**不在本板上**。
- 现有 `main/nest_audio.c` 仍是一整套 ES8311 寄存器序列，这是**已知待迁移项**，不是可以照抄的范本。
- 严禁为了「让 ES8311 初始化通过」去改 I2C 时序、上拉、总线速率。它不应答是正确的硬件反馈。

---

## 2. 事实源优先级

冲突时**自高向低**裁定，不得反向抬升：

```text
1. 真机实测与用户确认（串口日志 / 逻辑分析仪 / 万用表 / 目视）
       ↓
2. 对应 PCB 版本的原理图、BOM 与器件 datasheet
       ↓
3. V3.0 FROZEN 手册
   docs/PLAN/PAPILLON_Nest_V3.0_产品开发手册_FROZEN_2026-10-05.md
       ↓
4. 决策记录（T18_product_v3_hardware_redefinition_2026-10-04.md 等 docs/PLAN/T*.md）
       ↓
5. 本文件 AGENTS.md（工程规则；只管规则，不管产品定义）
       ↓
6. 当前代码与构建配置（sdkconfig / CMakeLists / Kconfig）
       ↓
7. README.md（已知滞后，见第 11 节）
       ↓
8. docs/ARCHIVE/** —— 只读归档，**禁止据此新增或恢复功能**
       ↓
9. 厂商样例、社区代码、网络资料（只能参考，不得直接复制）
```

三条派生规则：

1. **版本号大 ≠ 可信**：较新的草案不因其文件名就压过较旧的已确认结论。
2. **代码存在 ≠ 产品需求**：不许因为某个函数已经存在，就把它当作应该保留的功能。
3. **未确认一律标「待确认 / UNVERIFIED」**：未验证的 GPIO 路由、音频格式、寄存器值、阈值、协议字段与时序，**不准写成常量进固件**；先写成带 `TODO(门禁编号)` 的显式占位并登记到 `docs/PLAN/`。

当前未闭环的硬件门禁：**H2**（IMU 连通性与量程标定、麦克风选配电阻实装）、**H7**（板级射频并发 / 内存实测，见
`docs/PLAN/H7_实测判据表_2026-10-11.md`）。**麦克风采集已解除阻塞**（见下），纯算法与宿主侧模拟测试不受影响。

**IMU 一侧（2026-10-16 T36）**：驱动与姿态状态机已落地并可构建，但**仍停在 H2 后面** ——
`nest_imu_probe` 上板跑出 `GO` 之前，不得把姿态语境接到任何视觉行为上。探针同时承担 1g 量程标定。
IMU 中断极性（INT1=EXIO5 / INT2=EXIO4）仍未实测，故一期用 20 Hz 轮询，不走中断。

**麦克风 I2S 格式一项已于 2026-10-12 闭环**（上板实证，见
`docs/PLAN/T26_mic_listen_chain_established_2026-10-12.md`）：监听链路实测通，
可用配置为 **16-bit / 48 kHz / `mclk_multiple=256` / slot32 / ws32**。
根因是 24-bit 强制 `mclk_multiple=384`（18.432 MHz）在 ESP32-S3（**无 APLL**）上分频误差 3.5%，
导致采样点漂移；改 16-bit 用 256（12.288 MHz）后误差降到 0.16%，采样点锁住。
⇒ **麦克风采集一律用 16-bit + mclk 256**，不要退回 24-bit。

**H1（实物板型 / BOM 目视）已于 2026-10-12 闭环**（微雪原理图 + 官方示例包，见
`docs/PLAN/T24_hardware_facts_from_waveshare_2026-10-12.md`）：功放使能脚一项的答案是
**没有**，`CONFIG_PAPILLON_NEST_PA_GPIO = -1` 是终值而非占位。

---

## 3. 分层与依赖方向

```text
L4  APP         app_main · nest_page_manager · nest_gesture
        ↓
L3  UI / WORLD  nest_ui · nest_music · nest_world_nature · nest_world_rhythm · nest_wifi_ui
        ↓
L2  SERVICE     nest_audio_source · nest_beat · nest_radio · nest_effect · nest_player
                nest_music_profile · nest_season · nest_lunar · nest_pair · nest_saver · nest_selftest
                nest_rhythm_phase
        ↓
L1  DOMAIN      纯类型与纯算法，无 SDK 依赖：
                nest_page_state · nest_response · nest_device_store · nest_papillon_protocol
                nest_rhythm_layout · nest_rhythm_flight · nest_rhythm_orbit
        ↓
L0  HAL         nest_i2c · nest_lcd · nest_touch · nest_audio · nest_sd · nest_rtc · nest_time
                nest_ble_central · nest_espnow · nest_wifi · nest_wifi_prov · nest_mic_probe（诊断）
```

**只许向下依赖。** L1 头文件只允许包含 C 标准库；L0 不得知道任何上层概念。

### 3.1 四条最容易踩的禁令

| 编号     | 禁令               | 说明                                                                                                                                                                                                           |
| ------ | ---------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| **R1** | **世界层（L3）不碰传输**  | `nest_ui.c` / `nest_music.c` / `nest_world_*.c` 不得出现 `nest_radio_*`、`nest_espnow_*`、`nest_ble_central_*`、`esp_now_send`、`ble_gatt*`。世界只产出 `butterfly_response_t` 交给 L2 的 `nest_effect`。**L2 及以上**均不得出现传输原生符号 |
| **R2** | **传输回调禁调 LVGL**  | NimBLE 回调、ESP-NOW 接收回调、任何 task 的非 UI 路径，不得调用 `lv_*` 或直接改 UI 状态。UI 更新走队列 / `lv_timer` 到 LVGL 任务执行                                                                                                             |
| **R3** | **HAL 之间不得反向借用** | 任何需要 I2C 的设备（RTC、触摸、IMU、扩展 IO）**一律走 `nest_i2c`**，不许 `include "nest_lcd.h"` 去蹭 `nest_lcd_i2c_*_reg()`。同理 `nest_player` 不得 `#include "nest_audio.h"`，必须经 `nest_audio_source`                                   |
| **R4** | **音源所有权唯一**      | I2S TX / RX 的启停与所有权判定**只归 `nest_audio_source`**。页面与世界只发「我要哪个音源」的请求，不许自行判断另一条路径状态，不许直接 `i2s_*` 操作另一条路径                                                                                                        |

补充约定（来自 V3.0 架构设计）：

- **R5** L2 不得反向调用 L3。跨层的「权重/状态同步」必须由**上层 push 给下层**（例如转场权重由 L3 `nest_transition` push 给 L2 `nest_effect`）。
- **R6** 硬件副作用（NVS 写、I2C、I2S、BLE 回合）**不得在 LVGL 锁内进行**。见第 6 节。

### 3.2 L0 传输所有者清单

以下三个文件是**唯一**允许出现 NimBLE / ESP-NOW 原生符号的 TU（它们各自持有一份传输的所有权）：

| 文件                   | 持有的传输                                                   |
| -------------------- | ------------------------------------------------------- |
| `nest_ble_central.c` | Butterfly central GATT（同时也是唯一的 `nimble_port_init()` 入口） |
| `nest_espnow.c`      | Butterfly 组播（ESP-NOW）                                   |
| `nest_wifi_prov.c`   | Wi-Fi 配网 GATT 表（由 `nest_ble_central_init()` 内部注册）       |

> 这份清单是**枚举**，不是特权：三者依然不得引用 LVGL 或任何 L2/L3 状态。

**关于「调用点数量」**：第 4 节的三条自检**只约束符号出现在哪一层，不统计出现几次**。同一个 L0 文件内新增一个直发路径（例如 `nest_espnow.c` 里 burst 队列之外的单帧直发 `send_frame_once()`）是**允许的**，只要它：

1. 在同一个 L0 传输所有者文件内；
2. 是具名函数而不是散落的裸调用；
3. 没有把「谁该被下发、什么时候下发」这类策略搬进 L0。

刻意不去数调用点：一旦 CI 断言了次数，每次合法重构都会红，最后必然被 `|| true` 掉，规则反而失效。

**L0 表面积规则（新）**：L0 对外**只接受字节流**（`const uint8_t *payload, size_t len`），不得再新增**命令级**入口。命令 id 与线格式的组装属于 L1（`nest_papillon_protocol`）的纯函数职责，这样线格式可以在 host 上单测。既有命令级 L0 入口（`nest_ble_central_set_current_brightness/color/send_current_simple`、`nest_espnow_send_simple/brightness/color/music_energy`）列为**待废弃**，新代码不得调用。

### 3.3 已知存量例外（不许新增，只能由指定任务消除）

| 例外                                                                              | 位置                         | 到期条件                                                            |
| ------------------------------------------------------------------------------- | -------------------------- | --------------------------------------------------------------- |
| L4 `app_main.c` 直连 L0 `nest_ble_central_start_scan()` / `nest_wifi_prov_poll()` | `app_main.c:667,740`       | 由 `nest_pair`（L2）与配网服务收口后消除                                     |
| L3 `nest_wifi_ui.c` 直连 L0 `nest_wifi_prov_set_mode()`                           | `nest_wifi_ui.c:1010,1027` | 随配网路径切换消除                                                       |
| L0 `nest_lcd.c` 调用 `lv_*`                                                       | 全文                         | **永久例外**：它是 LVGL 显示端口的宿主                                        |
| L0 诊断 `nest_mic_probe.c` 读 `nest_beat.h`                                        | 全文                         | **临时例外**：`CONFIG_PAPILLON_NEST_MIC_PROBE=n` 时整 TU 编译为空，随 T05 删除 |

新增代码若需要违反分层，必须先把例外写进 3.3 并注明到期条件，否则视为缺陷。

---

## 4. 分层自检四条 grep（每次提交前必跑，输出必须为空）

**唯一可执行来源：`bash scripts/run_host_tests.sh`。** 该脚本在编译循环**之前**跑下面 A/B/C/D 四条，全空打印
`LAYER CHECK OK (R1/R2 clean, SoftAP removal intact)`，任一非空即列出命中行并 `exit 1`（fail-fast）。

> **2026-10-17 变更**：本条此前只以**手工粘贴片段**的形式存在于本节，**从未被自动化**（`grep -rn 'LAYER CHECK OK' scripts/` 零命中）。
> 也就是说这条规则当时"住在本文件里、但没人跑"。现已搬进脚本并新增 D 条，**本节的命令文本已删除**——
> **规则住在两个文件里，最后只会在一个文件里被遵守。** 本节只保留语义说明，不再提供可执行的第二份拷贝。

### 四条各自的语义

| | 约束 | 作用域 |
|---|---|---|
| **A** | L2 及以上不得出现传输原生符号（R1 下半段）：`esp_now_send` / `ble_gatt` / `ble_gap_` / `nimble_port` / `protocomm` / `wifi_prov_mgr` | **目录级** `main/*.c`（排除三个 L0 传输所有者 + vendored `main/lcd_driver/`） |
| **B** | 传输 / HAL 不得触碰 LVGL（R2 镜像方向）。`nest_lcd.c` 是 LVGL 显示端口宿主，属既定例外 | `nest_ble_central.c` / `nest_espnow.c` / `nest_wifi_prov.c` / `nest_i2c.c` / `nest_audio.c` / `nest_sd.c` / `nest_rtc.c` / `nest_touch.c` |
| **C** | 世界层不得出现任何传输调用（R1 正体） | `nest_ui.c` / `nest_music.c` / `nest_world_nature.c` / `nest_world_rhythm.c` |
| **D** | **SoftAP 配网通道不得回归**：`nest_wifi_prov_softap` / `nest_wifi_prov_portal` / `wifi_prov_mgr` / `network_provisioning` / `protocomm` | `main/`（含 `CMakeLists.txt`）、`scripts/`、`sdkconfig.defaults`、**`dependencies.lock`**（`espressif/network_provisioning` 原先 pin 在此，加回来是同一个回归、只是早一个文件） |

**A 用目录级扫描而非固定文件列表**：固定列表在有人新增/重命名 `.c` 时会**静默变绿**（新文件根本不在列表里，扫不到也不会红）。这是本节旧片段自带的缺陷。

### 实现时必踩的三个坑（2026-10-17 实测，均由"故意种回归"发现，读代码发现不了）

1. **不要把 `#` 加进通用注释过滤**。`sdkconfig.defaults` 用 `#` 注释，但 `#` 在 `.c` 里是**预处理符** ⇒
   会把 `#include "nest_wifi_prov_softap.h"` 当注释剥掉，**而 `#include` 正是该通道最可能的回归方式**。
   正确做法：C 源文件只剥 `*` / `/*` / `//`，构建与定义文件才剥 `#`；生效的 `CONFIG_...=y` 无前导 `#`，照样抓得到。
2. **模式串要大小写不敏感**。被删除的那行 sdkconfig 是 **`CONFIG_ESP_PROTOCOMM_...`（全大写）**，
   小写 `protocomm` 匹配不到 ⇒ 漏掉的正好是它本来要防的那个回归。
3. **断言会匹配到脚本自身**（模式串就写在脚本里）。排除时按 **basename**，不要按调用路径——否则绝对路径调用时会漏。

### 其它

- **不要写成裸 `grep` + `set -e`**：grep 无命中时退出码是 1，`set -e` 会把「干净」误判成「失败」。用命令替换 + `|| true` + 显式 `exit 1`。
- **行尾注释不算注释**：`int x = 1; // wifi_prov_mgr fallback` 必须判为命中。
- 记录删除理由的历史注释（`nest_radio_coex.h:30`、`nest_wifi_ui.c:87,394`、`nest_wifi_ui.h:31`）**必须保留**，靠"先剥注释再判命中"放过它们，**不许为了过断言去删**。

---

## 5. 硬件红线（写错就是板砖）

### 5.1 绝对不可动的 GPIO

| 引脚              | 归属                            | 红线                                                   |
| --------------- | ----------------------------- | ---------------------------------------------------- |
| **IO8**         | `BAT_ADC`（网络上带 **100 nF 对地**） | **禁作 I2C SCL / 任何数字外设**。电容会把边沿吃掉，表现为「总线时好时坏」这种最难查的故障 |
| **IO19 / IO20** | USB OTG (D-/D+)               | 禁复用；同时它们是 USB-serial-JTAG 下载/监控通道                    |
| **IO26–IO32**   | SPI Flash                     | 禁动                                                   |
| **IO33–IO37**   | Octal PSRAM                   | 禁动（8 MB PSRAM 的生命线）                                  |

### 5.2 已确认的外设资源

| 资源                                            | 归属                                                                                                                         |
| --------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------- |
| **I2C MAIN**（`NEST_I2C_BUS_MAIN`，I2C_NUM_0）   | `SDA=IO11 / SCL=IO10`；挂载 **TCA9554(0x20) · PCF85063 RTC(0x51) · QMI8658C IMU(0x6B)**                                       |
| **I2C TOUCH**（`NEST_I2C_BUS_TOUCH`，I2C_NUM_1） | `SDA=IO1 / SCL=IO3`，**独占**给 CST816，400 kHz。不许往这条总线上挂第二个设备                                                                  |
| **I2S0 播放**                                   | `BCK=IO48 / LRCK(WS)=IO38 / DOUT=IO47`，44.1 kHz / stereo / 16-bit 默认                                                       |
| **PCM5101A + APA2068A**                       | 播放链；**无 I2C 配置环节**，DAC 由 I2S 时钟自同步。MCK 不接（旧 `MCK=IO2` 与 `MIC_WS=IO2` 冲突）。**功放无软件使能脚**（H1 已闭环）：`CONFIG_PAPILLON_NEST_PA_GPIO = -1` 是**正确值**，不要"修好"它；功放硬件常开，固件无法静音或关断。2026-10-12 上板实测播放链路通（`nest_audio: audio stream started`，无 `init_std_mode failed`） |
| **MIC 网络**                                    | `WS=IO2 / SCK=IO15 / SD=IO39`（对应 **ICS-43434，走 I2S1**）。**注意芯片身份**：板子为 Rev 2.0，麦克风是 **ICS-43434（TDK InvenSense）**；BOM/旧原理图里的 `MSM261S4030H0R` 是**旧版条目**（已停产），两者引脚完全不同。2026-10-12 上板实测监听链路通，详见 §5.4 |

### 5.3 待确认资源（**H2 未闭环，禁止硬编码**）

- ~~麦克风采样格式：slot 宽度、位宽、对齐、采样率~~ **已闭环（2026-10-12，T26）**：
  **16-bit / 48 kHz / `mclk_multiple=256` / slot32 / ws32 / Philips+bit_shift**，实测拍手 RMS 动态跨度 >100 倍。
  ⚠ **不要用 24-bit**：ESP-IDF 强制其 `mclk_multiple` 为 3 的倍数（384 → 18.432 MHz），
  ESP32-S3 无 APLL 时该频率分频误差 3.5%，采样点会漂移，读出来是满量程方波。
- R30 / R64 / R46 等选配电阻实装与连通性 —— **H2 才行**。
  ⚠ `MIC_SD` 是 **Serial Data**，不是关断脚；`MIC_EN` 网络上没有 ESP32 GPIO。把 IO39 当使能脚推高低
  电平是错的（会与 I2S 数据线打架），固件侧已用 `NEST_MIC_ENABLE_GPIO = -1` 表达"硬件常开"。
  （ICS-43434 本身**没有 CHIPEN 使能脚**，`MIC_EN` 是沿用旧 MSM261 的网络名。）

### 5.4 麦克风（ICS-43434）已确认要点

| 项目 | 值 | 依据 |
| --- | --- | --- |
| 芯片 | **ICS-43434**（6 脚 LGA，非 MSM261 的 8 脚） | 微雪 FAQ「新旧版差异说明」原文 + 用户确认（Rev 2.0） |
| 引脚 | 1=WS 2=LR 3=GND 4=SCK 5=VDD 6=SD | ICS-43434 数据手册 DS-000069 v1.2 |
| 使能脚 | **无 CHIPEN**，麦克风硬件常开 | 同上；`MIC_EN` 网络为旧 MSM261 遗留名 |
| LR 声道 | 脚内 100 kΩ 下拉，悬空 = 左声道；**实测两槽数据完全相同**，取任一槽即可 | 数据手册 + 上板实测 |
| 采样率分档 | 高性能 23–51.6 kHz / 低功耗 6.25–18.75 kHz | 数据手册 |
| 帧格式 | 24-bit 装在 32-bit word，64 SCK/WS，MSB 延迟 1 SCK，SD 在 LSB 后三态（需 100 kΩ 下拉） | 数据手册 |
| **可用采集配置** | **16-bit / 48 kHz / mclk 256 / slot32 / ws32** | T26 上板实测（24-bit 因 mclk 分频误差不可用） |
- ~~APA2068A 是否有 SD/MUTE 使能脚~~ **已闭环（2026-10-12，T24 §3）**：**没有**。三条独立证据
  （原理图音频网络只有 `PCM_AUDIO_L/R` 与 `VOLP/N/RP/RN`、官方 ESP-IDF `PCM5101.c` 零 GPIO 操作、
  官方 Arduino 只有三脚 `setPinout`）一致。
- ~~QMI8658C 的 INT1/INT2 经 TCA9554 EXIO4/EXIO5~~ **已闭环（2026-10-05，微雪官方「内部硬件连接」表）**：**`IMU_INT1 = EXIO5`、`IMU_INT2 = EXIO4`**，IO 扩展器官方型号 **TCA9554PWR**。中断**极性**仍需实测。
  ⚠ 官方写 QMI8658（无尾缀 C），项目沿用的 QMI8658C 待实物丝印复核；官方另有「不同型号兼容性不同、依赖库不可通用」的提示，选型不要想当然。
  ⛔ FAQ 只列了板载地址 0x15/0x20/0x51，**没有 0x6B** —— 那是 FAQ 不全，**不得据此推断 IMU 不存在**；官方资源清单明确列出 QMI8658。完整厂商事实见 `docs/PLAN/H0_vendor_facts_waveshare_2026-10-05.md`。

这些项的固件侧正确写法是：**集中在单个 HAL 文件顶部的 `#define` 常量 + 注释标明「待 H2 确认」**，不许散落到调用点，也不许因为「样例工程这么写」就固化。

---

## 6. 内存与实时红线

### 6.1 栈

```text
CONFIG_ESP_MAIN_TASK_STACK_SIZE = 3584  字节（sdkconfig:2105 / 3745，务必不要调大来掩盖问题）
CONFIG_FREERTOS_ISR_STACKSIZE   = 1536
CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL = 1024    # ≤1 KB 的分配强制落在内部 DRAM
                                              # 实测值见 sdkconfig:2482 / sdkconfig.defaults:112。
                                              # 2026-10-17 修正：本文件此前记 16384 已滞后，按 AGENTS §2
                                              # 「事实源优先级」配置高于本文件，以 1024 为准。
                                              # 推论：>1 KB 的 malloc() 即可由 PSRAM 兜住，不再存在
                                              # 「16 KB 级分配必然落内部」这一约束。凡文档/判据中
                                              # 以 16 KB 为门槛的内存阈值，均已随之失效，须重算。
```

- **`app_main()` 调用链上禁止 KB 级局部数组**。超过几百字节一律：`heap_caps_malloc()` 在初始化期申请一次并长期持有，或改为 `static`。
- 用运行环境
  ```c
  ESP_LOGI(TAG, "stack left: %u", (unsigned)uxTaskGetStackHighWaterMark(NULL));
  ```
  核查，而不是等到 Guru Meditation 才回头查。
- **PSRAM 不是解的万能药**：上面那条 `ALWAYSINTERNAL=1024` 意味着 **≤1 KB** 的小分配必定落在内部 DRAM（>1 KB 可由 PSRAM 兜住）。实测参考：Wi-Fi 建链前内部约 117 KB / max_blk 73 KB，关联后约 61 KB / max_blk 31 KB。**BLE controller 必须在 Wi-Fi 起来之前初始化**（这是本项目历史上反复踩过的坑，见第 7 节）。
- **⚠ 连带影响（2026-10-17 上线前全检发现）**：这条从 16384 降到 1024 之后，所有以「16 KB」为门槛的内存判据都失效了——典型是 `docs/PLAN/H7_实测判据表_2026-10-11.md` 的锚点 B（M1/M2/M3/M4 的阈值全部由它推导）。**引用 16 KB 前先回本节核对**，不要沿用旧数。
  - 更进一步：锚点 B 的**因果假设本身是错的**。`sdkconfig.defaults:107-110` 自己写明 —— **DMA descriptors / I2S buffers / Wi-Fi / BLE / LVGL 一律走 `heap_caps_malloc()` 显式 caps，不受 `ALWAYSINTERNAL` 管辖**。即真正吃掉内部 DRAM 的分配器从来就不看这个 knob。不是"数字过期"，是"从一开始就不该由它推导"。
- **⚠ 本行上方那条「117 KB → 61 KB / max_blk 73 → 31 KB」实测参考，2026-10-17 上板对不上**：实测稳态为 `internal ≈ 18 KB / max_blk ≈ 10.5 KB / dma ≈ 11.4 KB`（`heap[run]` 打点，未进音频页、未连蝴蝶的最轻场景）。差异原因**未定**（疑为 PSRAM 相关配置变更后口径不同）。
  ⇒ **引用本行数字前必须重测，不要沿用**。已登记待核，不要凭本节旧数下任何内存结论。
  ⇒ 附带一条已坐实的风险：稳态 `max_blk ≈ 10.5 KB` **远低于** BLE controller 重建所需的 **>31 KB 连续块**（见 §7 与 `app_main.c:697`）⇒ **稳态下 BLE 一旦掉线就重建不回来**。这使 §6.1 末尾「BLE controller 必须在 Wi-Fi 起来之前初始化」那条从"历史教训"升级为"当前仍然成立的硬约束"。

### 6.2 阻塞与超时

- **禁用 `portMAX_DELAY`**。统一用有界等待，项目默认值 **500 ms**（`nest_audio_source.c` 的锁语义即此值）。确有理由要长等待的，写成具名常量并注释理由。
- ISR 内只用 `xQueueSendFromISR` / `xSemaphoreGiveFromISR` 等 `FromISR` 变体，末尾带 `portYIELD_FROM_ISR()`。
- 每个任务的等待都必须回答：满了怎么办 / 超时按什么降级。

### 6.3 返回值

- **所有 `esp_err_t` 必须检查。** 只有两类写法允许：
  1. 显式处理：`if (ret != ESP_OK) { ... }`；
  2. 初始化期的 `ESP_RETURN_ON_ERROR` / `ESP_ERROR_CHECK`（后者**只**用于致命、无法降级的初始化）。
- **可降级外设（IMU / SD / RTC / 音频 / 触摸）绝不许 `ESP_ERROR_CHECK`**——失败写降级位 + `ESP_LOGW`，不许重启、不许阻塞启动。唯一例外：`nest_i2c_init()`（总线全局失败属致命）。

### 6.4 锁顺序

- **硬件副作用不得在 LVGL 锁内进行**：NVS 写、I2C 事务、I2S 读写、BLE 回合**都不许**包在 `nest_lcd_lock()` 里（历史坑：一次配网写在 LVGL 锁里导致整屏卡住）。
- 先取锁的外 Orthodox —— 本项目既定锁等待上限：LVGL 锁 **1000 ms**、仲裁锁 **500 ms**；先取 LVGL 锁再取仲裁锁的顺序**不存在**，反序即死锁。

### 6.5 静态优先

- 优先静态分配（含 `static` 缓冲），动态分配集中在初始化期。
- 所有 ≥ 256 B 的缓冲必须是 `static` 或初始化期一次分配，并在文件顶部注释**标注字节数与所在内存域**（internal DRAM / DMA-capable / PSRAM）。
- DMA 可达的缓冲必须在内部 DRAM；不许把 PSRAM 缓冲直接交给 I2S/LCD DMA。

---

## 7. I2C 诊断铁律（踩一次坑记一次，这里是全集）

1. **扫总线必须带阴性对照**。只看到一个设备答应，不能推断总线正常；必须是「已知在位者答应 + 已知不在位者不答应」同时成立。**一个设备不答应 ≠ 总线死了**（ historically 因为播放 Codec 不 ACK，一次运行把整个总线判成 dead，导致真正需要跑的扫址一步没跑）。
2. **命中必须验 chip id**，不是验 ACK。读出来是 `0xFF` / `0x00` / 常数值，几乎一定是「这条总线有上拉但器件不在」，按**不在位**处理。
3. **地址要用 7 位形式**。datasheet 与 espressif 组件常常给 8 位写法（`ES7210_CODEC_DEFAULT_ADDR = 0x80` 实为 7 位 `0x40`）。本项目一切入参均为 7 位，见 `nest_i2c_probe()` 的注释。
4. \** ACK 要连续 3 次稳定\*\*才判定在位；单次 ACK 可能是总线噪声或残留电荷。
5. **不要把 I2C 的成功当成功能成功**。Codec ACK 了只说明它在位，不代表时钟/格式/采样正确。
6. **不要在 Arduino `setup()` 里长阻塞**（厂商样例常见）。固件里等价的法则是：**任何自检 / 探针都不许阻塞正常启动流程超过必要时间**；需要 `yield()` / `vTaskDelay()` 让出。
7. **总线速率不要为了"让某个器件答应"而调」。**：`CONFIG_PAPILLON_NEST_I2C_MAIN_FREQ_KHZ` 只影响寄存器事务，不影响 `i2c_master_probe()`（IDF v6.0.2 把探测时序写死 100 kHz）。「扫在 400 kHz 所以某器件不答应」这个解释**从来不成立**。


## 9. 模块清单（`main/` 现状，2026-10-12 复核）

层标注取自各文件头自述；「状态」列记的是**是否已满足 V3.0 手册要求**，不是「文件是否存在」。

### L4 APP

| 模块                       | 职责                                                 | 状态                                         |
| ------------------------ | -------------------------------------------------- | ------------------------------------------ |
| `app_main.c`             | 启动编排、触摸派发、主循环、看门狗式状态刷新                             | 存在待整理项：音源策略与触摸几何将迁出至各自 Service/手势模块（见 3.3） |
| `nest_page_manager.c/.h` | 世界切换的唯一出口，持有 `transition_context_t`                | **缺陷**：世界列表环绕，与 N5（线性不循环）冲突。**T6 转场已由 zoom 改 slide（T45）**：两页水平平移、边缘相接覆盖面板，LVGL 只画与面板相交的条带，每帧 2 屏→1 屏。位移方向必须与 T3 回卷解耦 —— `reverse()` 会翻转 `s_context.direction`，位移不能读它，否则取消落地那帧两页从 −141 px 瞬移到 +141 px（有宿主测试守着）。**五个页面圆点（原 D-22）已于 2026-10-18 整体删除**（用户指令）：它们 13 px 命中圈在底部弧上，是「点 MUSIC 按钮下半部＝跳世界」的根源 |
| `nest_gesture`           | 手势几何判定（N1/N4）、HOLD 五态机、按页绑定垂直滑与 HOLD（N2/N3） | **已建**（宿主单测 gesture 46 checks / 0 fail）。**HOLD 阶梯机目前无任何页面调用**（`hold_begin/poll/end` 在 main/ 零调用点）—— RHYTHM 侧 3 s / 5 s 语义已由 **T31 §3 永久取消**，不是「待接」。阶梯机本身保留：手册 §273-277 仍要求「全局 HOLD 状态机由交互层统一实现」，但 §10.4 阈值定义已随 T31 §3 删除 ⇒ 350/1000/3000/5000 现无手册依据，是否一并删除待 team-lead 裁定 |

### L3 UI / WORLD

| 模块                       | 职责                                               | 状态                                                                                                                                                                                                                  |
| ------------------------ | ------------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `nest_ui.c/.h`           | 主 UI、表盘、Wi-Fi 图标、屏保（sleep_layer）、页面容器 | ① 屏保 S1/S5/S6 已在 `nest_saver`（非 TIME 专属），本行旧备注作废。② 色盘 overlay：§9.3 定版规则否决，无入口即正确状态，**不是待修缺陷**。③ 页面圆点已于 2026-10-18 删除。④ 转场应用改为位移（`transition_style_locked` 用 `lv_obj_set_pos` + `nest_transition_offset_x`），不再是 `set_obj_transform` 缩放。⑤ 把玩球 timer 33 ms(30 Hz) + 缓动 3/10：τ≈1/(k·f)，30 Hz 下 2/5 会变成 83 ms 太贼，3/10 回到 ≈111 ms |
| `nest_music.c`           | MUSIC 页（LVGL demo 视觉 + 真实能量驱动环条 + 白色矢量控制行） | 2026-10-18 重做（T44，v3）：视觉语言回到 LVGL music demo —— 封面图（仅 `cover_1`，单张）+ 60 根环条 + `slider_knob`，`CONFIG_LV_USE_DEMO_MUSIC=y`；**但频谱数据源不回退**：仍由 `nest_player_get_music_energy()`（0–255 真实 RMS）经 band 权重 + `s_rnd_array` 每根起伏 + 攻击(×3/4)/衰减(>>2) + 慢速旋转驱动，**`spectrum_1/2/3` 预烘焙表保持移除**（T37 P0 修复）。环条画布 196×196（非全屏）+ 静止帧脏检查，守住 acb3577 的重绘带宽优化。**控制行是白色矢量形状，不用 demo 按钮 PNG**（`ctrl_btn_draw_cb`，`lv_draw_triangle`/`lv_draw_rect`，省 ~76KB）：play 72×72（1.5×）/ prev、next 56×56，命中 r 34/30，三键均 `remove_flag(CLICKABLE)`——本页由 `nest_touch` + `nest_music_control_at()` 驱动，没有 LVGL input device。**按钮状态唯一真相源是 `ui_timer_cb`**（镜像 `nest_player_get_state()`）：`nest_music_handle_control()` 不得乐观刷新，否则异步 post 未生效时图标"闪一下弹回"，把真故障伪装成"点了没反应"。行序自上而下：歌名 → 歌手 → 控制行 → 时间 → 进度条（可点的元素占最宽处，只读的让到下方窄带）。音频不可用态：`playback_available() = nest_audio_source_is_available(SD) && nest_player_is_ready()`，不可用时标题「音频输出不可用」+ 真实曲目数，无 ES8311 字样。控件与文案归属本文件，`nest_ui.c` 只做转发 |
| `nest_world_nature.c/.h` | NATURE 24 节气 / 72 候四层语义                          | **世界层范本**：正确的分层写法，照它写新世界                                                                                                                                                                                            |
| `nest_world_rhythm.c/.h` | RHYTHM 世界（五态、编号 01–09）                         | 五态机与 §8.5.2 视觉已落地，Beat 帧靠外部注入（`set_frame()`）。**HOLD 3 s 退出 / 5 s 结束仪式已由 T31 §3 全部取消**（T23 §3 仪式裁定、T28 §4 与 AC-6~8 连带作废），相关 API 已删除而非留未引用 —— **不要再按旧「待办」把它接回去**。真机 MIC 音源**已解除 H2 阻塞**（2026-10-12 T26，监听链路实测通）。V3.1 视觉（T29/T31/T33/T34）已落地并目视验收。**待办**：T29-06 真机标定与文档收口（所有 UNVERIFIED 数值回填） |
| `nest_wifi_ui.c`         | 自建 Wi-Fi 配置 UI（AP 列表 + 软键盘）                      | **缺陷**：属旧 BLE 配网路径残留，与 §4.1/H5-a 冲突；且 L3→L0 直连，见 3.3                                                                                                                                                                |

### L2 SERVICE

| 模块                                   | 职责                                     | 状态                                                                                                                                                  |
| ------------------------------------ | -------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------- |
| `nest_audio_source.c/.h`             | **音源唯一仲裁者**（OFF / SD / MIC）            | 待建：MIC 所有权；现存违规：`portMAX_DELAY`、编译期 MIC 守卫待 H2 后拆除                                                                                                  |
| `nest_beat.c/.h`                     | Beat 引擎纯算法（PCM→energy→onset→BPM/phase） | **已通过宿主单测 63 checks / 0 fail**，不要改字段                                                                                                                |
| `nest_beat_synth.c/.h`               | 合成 PCM 注入源（无硬件时的验收通道）                  | **已通过 68 checks / 0 fail**                                                                                                                          |
| `nest_effect.c/.h`                   | 语义 → 协议翻译、节流、降级                        | 待扩展：响应权重（T5 交叉淡化）                                                                                                                                   |
| `nest_radio.c/.h`                    | 传输（BLE / ESP-NOW）选择与去抖                 | 待扩展：`nest_radio_send_effect()`（STEP 06 要求项）                                                                                                         |
| `nest_player.c/.h`                   | 解码任务与播放状态机（libhelix MP3 + WAV 直通）      | **缺陷**：music-energy 常驻下发，与 §7.11 冲突                                                                                                                 |
| `nest_music_profile.c/.h`            | 播放态 → `butterfly_response_t`           | 待扩展：前台活性门控                                                                                                                                          |
| `nest_season.c/.h`、`nest_lunar.c/.h` | 节气 / 72 候 / 农历（纯算法）                    | 已完成，含生成表的 `_Static_assert` 自校验                                                                                                                      |
| `nest_pair`                          | Butterfly 槽位 01–09 与配对状态机（§16）         | **已落地，未接线**：文件与宿主测试（72/0）就绪，**但没有任何生产路径调用它**——`app_main.c:667` 的 5 s 扫描轮询仍直连 `nest_ble_central_start_scan()`（C21）。接线安排在 C21/T06 收口时。**文件存在 ≠ 功能接通** |
| `nest_saver`                 | 屏保仲裁（S1–S6 逐页计时 / 例外）                  | **已建**（宿主单测 saver 27 checks / 0 fail），由主循环 tick 驱动，配网期间可挂起                                                                                            |
| `nest_selftest`              | 静默启动自检与降级位（E1–E6）                      | **已建**（宿主单测 selftest 28 checks / 0 fail）                                                                                                            |
| `nest_radio_coex`            | 射频并发策略（T03A）：同步窗口 / 配网会话 / 音频作用域 / 图标点按裁决 | **已建**（宿主单测 coex 126 checks / 0 fail）。2026-10-12 落地 W3：只有**配网产生的连接**会被跨窗口保留并在退出 MUSIC/RHYTHM 时恢复；例行 24 h 校时窗口自己拨的连接"校完即断" |

### L1 DOMAIN（纯类型 / 纯算法，只许依赖 C 标准库）

| 模块                            | 职责                                                                 |                                                      |
| ----------------------------- | ------------------------------------------------------------------ | ---------------------------------------------------- |
| `nest_page_state.h`           | 世界枚举 + `transition_context_t`（T1 七字段）                              |                                                      |
| `nest_response.h`             | `butterfly_response_t` 跨世界语义契约（与手册 §9.2 一致，**不要加字段**）              |                                                      |
| `nest_device_store.h/.c`      | 设备槽位与连接状态（transport-independent 地址）                                |                                                      |
| `nest_papillon_protocol.h/.c` | Butterfly 协议编解码                                                    |                                                      |
| `nest_rhythm_layout`          | RHYTHM 九白蝶栖息位纯算法（§8.5.2）与几何自检                                      | **已接线**：宿主测试 130,920/0（含 V3.1 生命轨道扩展 `at_ext`） |
| `nest_rhythm_flight`          | 彩蝶六态 + 四类轨迹（Flight Language V1.0），含 freeze/restore                 | **已落地，未接线**：宿主测试 128,499/0，等 T29-05 接入 L3 |
| `nest_rhythm_orbit`           | 白蝶星系五态 + Form A/B/C + 相位偏移 + 抽稀选位（T29 §5）                       | **已落地，未接线**：宿主测试 6,398/0 |
| `*_table.h`                   | 生成产物（`nest_season_table.h`、`nest_lunar_table.h` 等）—— **禁止手改，改生成器** |                                                      |

### L0 HAL

| 模块                                           | 职责                                   | 状态                                        |
| -------------------------------------------- | ------------------------------------ | ----------------------------------------- |
| `nest_i2c.c/.h`                              | **共享 I2C 总线唯一持有者**（MAIN / TOUCH 两条）  | 稳定；RTX→QMI8658C 待接入                       |
| `nest_lcd.c/.h`                              | ST77916 QSPI + LVGL 端口 + LCD 互斥锁     | 稳定（`lv_*` 的既定例外）。**绘图缓冲 40 行×2 = 28.8 KB，优先 `MALLOC_CAP_SPIRAM｜DMA`，失败回退内部并打 `ESP_LOGW`**（T45）：40 行 > `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL`(16 KB) 才能真的离开内部 DRAM，满屏刷新 18→9 次 SPI 事务，内部堆净释出 57.6 KB。SPI PCLK 已是 80 MHz 上限，**全屏 253 KB ≈ 26 ms 是硬约束**，优化只能砍每帧像素量，不能靠提高刷新率 |
| `nest_touch.c/.h`                            | CST816 轮询与事件合成                       | 稳定；不接手势语义（N1 属 L4）                        |
| `nest_audio.c/.h`                            | I2S0 TX 播放（PCM5101A + APA2068A）      | **迁移已完成（2026-10-12）**：ES8311 序列已删，无 I2C 环节，音量走软件 PCM 缩放，功放无使能脚。上板实测播放通 |
| `nest_sd.c/.h`、`nest_rtc.c/.h`、`nest_time.c` | SD / PCF85063 / 时间 base              | 稳定                                        |
| `nest_ble_central.c/.h`                      | NimBLE 唯一入口 + Butterfly central GATT | 稳定；R2 合规（无 `lv_*`）                        |
| `nest_espnow.c/.h`                           | ESP-NOW 组播                           | 稳定                                        |
| `nest_wifi.c/.h`、`nest_wifi_prov.c/.h`       | Wi-Fi + 配网 GATT                      | **配网唯一通道（2026-10-16 定案）**：小程序 BLE。`wifi_prov_mgr` SoftAP 通道已整体删除（含 `nest_wifi_prov_softap.*` / `nest_wifi_prov_portal.*` 与外部依赖 `espressif/network_provisioning`），§4.1 的「待切换」作废 |
| `nest_mic_probe.c/.h`                        | 一次性麦克风硬件探针（诊断）                       | **已重写并结案（2026-10-12，T26）**：`BCK=15 / WS=2 / DIN=39 / MCK=NC`，`NEST_MIC_ENABLE_GPIO=-1`。含三项诊断能力：格式扫描（8 变体，判据=RMS 最低者胜）、悬空脚阴性对照（DIN 改 IO13）、原始位流 dump。监听链路实测通 |
| `nest_motion.c/.h`                           | **姿态语境**（静置 / 拿起·轻倾 / 放回），L2 | 已建（2026-10-16 T36）。纯 C 无 SDK 依赖，宿主测试 `scripts/test_nest_motion.c`。看三个信号：模长偏离、重力方向偏转、角速度——**只看模长会漏掉"轻倾"**（纯旋转时 \|accel\| 仍是 1g）。阈值全标 TODO(H2) 待标定。**视觉回应尚未接线**，待探针出 GO |（**不是** MSM261S4030H0R，那是旧版已停产型号） | **麦克风侧 H2 已解除**（采样格式已闭环，2026-10-12 T26）；可开工，配置照 §5.4：**16-bit / 48 kHz / `mclk_multiple=256` / slot32 / ws32**，两槽数据相同、取任一槽即可 |
| `nest_imu_qmi8658.c/.h`                      | **QMI8658** IMU（I2C MAIN @0x6B），L0 HAL  | 已建（2026-10-16 T36）。走 `nest_i2c` 持 handle、WHO_AM_I(0x05) 校验、可降级。**一期轮询不用中断**（INT1=EXIO5/INT2=EXIO4 的极性未实测）。寄存器取自两份厂商代码交叉核对。**量程未写死**——厂商样例自相矛盾，由探针实测 1g。**轮询 40 Hz**（`app_main` 的 `IMU_SAMPLE_PERIOD_MS=25`，T45）：对姿态**状态机** 20 Hz 已够（拿起/放下是秒级事件），提速是为了姿态**视觉**——连续倾斜在 20 Hz 下是 50 ms 一跳 |
| `lcd_driver/esp_lcd_st77916/`                | 第三方 ST77916 实现                       | 不改，除非必要                                   |

---

## 10. 编码规范

1. **命名**：文件 `nest_<模块>.c/.h`；公开符号 `nest_<模块>_<动词/名词>`；私有静态 `s_` 前缀；宏/常量 `NEST_<模块>_<语义>_<单位后缀>`（如 `NEST_TRANSITION_REVERSE_BOUNDARY_PERMILLE`）。
2. **头文件要薄**：放类型、对外函数、必要的内联查询；**不放私有状态**。私有状态一律进 `.c` 的 `static`。
3. **头文件必须自洽可编译**：`#pragma once` + `#ifdef __cplusplus extern "C" {` 守卫，只 include 它自己需要的最小集合。L1 头文件**只能** include C 标准库。
4. **注释写「为什么」，不写「做了什么」**，但凡涉及以下四类必须写清来源与门禁状态：GPIO 引脚、采样率/格式、阈值、协议的逐字段含义。写不下就引文档章节号。
5. **日志**：`ESP_LOGI/W/E` + 模块 TAG（`static const char *TAG = "nest_xxx";`，≤16 字符）。禁止裸 `printf`。同一次 change 里 TAG 不要改名，串口日志是别人的调试依据。
6. **单位进变量名或宏名**：`_ms` / `_us` / `_hz` / `_px_s` / `_permille`。混用 px 与 permille 是本项目转场逻辑的真实隐患。
7. **静态优先**，见 6.5。
8. **不得引入新第三方依赖**。要加组件，先在 `docs/PLAN/` 写清楚为什么现有能力不够，并走 team-lead 确认。
9. **配置集中在指定处**：`nest_ui.c` 顶部（屏保/呼吸参数）、`app_main.c`（无操作时长）、`Kconfig.projbuild`（跟踪设备等）。改之前先确认改动点是文档里记载的「调参位置」。
10. **不删既有失败日志**。看着碍眼的 `ESP_LOGE` 大概率是上一次值机的证据，要到 CHANGELOG 里说明为何可以移除。

---

## 11. 文档纪律

- **README.md 已滞后**（COSMOS 描述仍是旧版「行星灯效选择，当前只控制 1 只 Butterfly」）。以 `docs/PLAN/PAPILLON_Nest_V3.0_产品开发手册_FROZEN_2026-10-05.md` §2.1 为准。发现不一致时**改 README**，不要反过来改产品理解。
- **变更需登记**：每轮实质改动在 `docs/PLAN/T<编号>_<主题>_<日期>.md` 写明决策 / 理由 / 修改文件 / 验证方式 / 待办，禁止把未经解释的行为直接覆盖上去。
- **`docs/ARCHIVE/**` 只读**。不许从归档文档恢复已废弃的功能（历史教训：`nest_overlay_color`）。
- 决策类产品变更需 **team-lead / 用户确认**后才进代码； engineering-only 的改动也应在 TD 文档留一行。

---

## 12. 提交前 checklist

```text
□ 构建：bash scripts/build_v6_0_2.sh 通过，且 build/*.bin 真实生成、体积合理
□ 分层三条 grep（第 4 节）输出为空
□ 没有新增 KB 级局部数组；新增任务的栈已登记并用 uxTaskGetStackHighWaterMark 核过
□ 没有 portMAX_DELAY；所有等待有界且有降级路径
□ 所有 esp_err_t 已处理；可降级外设没有用 ESP_ERROR_CHECK
□ 没有在 LVGL 锁内做 NVS / I2C / I2S / BLE 副作用
□ 没有触碰第 5.1 节的红线 GPIO；待确认项写在单个 HAL 顶部并标 TODO(门禁编号)
□ 产品行为变更已映射到手册章节，并在 TD 文档登记决策与验证方式
□ 串口日志里有可判红绿的关键行（不要只打 "done" 这种给眼睛看的行）
```

---

*本文件由架构师于 2026-10-05 重写补齐（原文件被清空为 0 字节）。若发现规则与现实冲突，不要静默绕过——改规则或改实现，二选一，并把理由写在这里。*
