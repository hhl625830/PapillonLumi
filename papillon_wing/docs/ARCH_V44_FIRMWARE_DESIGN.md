# PAPILLON-Wing 固件架构设计 V44

目标平台：ESP32-C3FH4X ｜ ESP-IDF v6.0.2 ｜ 单核 RISC-V @160 MHz（DFS 40–160）
本文基于当前仓库实际代码（非设计意图）编写，所有结论都标了文件与行号，可逐条复核。

---

## 1. 先把约束钉死

架构是被约束推出来的，不是被偏好推出来的。这台设备的硬约束：

| 维度 | 约束 | 来源 |
| --- | --- | --- |
| 核数 | **单核**，没有第二个核可以兜底 | ESP32-C3 |
| 算力 | 160 MHz 峰值，DFS 可降到 40 MHz | `sdkconfig:2355` / `:881` |
| 内存 | 400 KB SRAM，其中约 45% 被 Wi-Fi + NimBLE 静态保留，运行时堆 ≈173 KB | `README.md` |
| 无线电 | Wi-Fi(STA) + BLE 共存，同一根天线 | `CONFIG_ESP_COEX_SW_COEXIST_ENABLE=y` |
| 输出 | 2 × 12 颗 WS2812B，800 kHz 单线；**单帧串行发射 1.44 ms** | `butterfly_leds.c` |
| 帧周期 | 25 ms（AURORA）～ 180 ms（SCAN），DEFAULT 80 ms × 1.5 = 120 ms | `papillon_effects.c` |
| 供电 | USB 5 V，LED 软上限 `cap=180`（≈70% PWM，24 颗满白约 480 mA） | `board_config.h` |
| 可用性 | 无人值守长期运行；OTA 失败必须能回滚，不能变砖 | `sdkconfig.defaults:16` |

两条结论直接决定了后面所有取舍：

1. **没有第二个核** → 所有"实时任务"必须靠**优先级 + 最坏执行时间上界**来保证，不能靠核间隔离。
2. **LED 是最大功耗项，也是最大实时性负债** → 1.44 ms 的串行发射是不可压缩的物理时间（WS2812 协议没有握手，只能按时序推位）。它要么在低优先级任务里跑，要么在最坏路径上被计入高优先级任务的预算。

---

## 2. 分层：现状与规则

### 2.1 实测分层（as-is）

```
L5 编排    app_main.c ── 命令分发 / 6 个任务 / 看门狗 / idle 策略
              │
L4 协议    papillon_ble.c (NimBLE GATT, 命令解析)   [papillon_espnow.c 已下线]
              │
L3 呈现    papillon_effects.c (12 渲染器 + env_alert 状态机 + gamma)
              │
L2 域      papillon_runtime.c (mode/color/brightness/ota/idle, 互斥锁)
           papillon_sensor.c (采样 + 滤波 + 标定)   papillon_state.c (线上格式适配)
           papillon_sun_schedule.c (软时钟 + 日出日落触发)
              │
L1 服务    papillon_pm.c (DFS 锁)  papillon_flash_guard.c  papillon_persistence.c (NVS)
           papillon_ota.c  papillon_wifi.c  time_service.c  papillon_events.c
              │
L0 平台    butterfly_leds.c (RMT/WS2812)  blue_leds.c  hdc1080.c  papillon_battery.c
           led_strip_encoder.c  board_config.h
```

这套分层是真实存在的，不是画出来的：V42 把 `app_main.c` 从 2305 行砍到 1311 行、抽出 `papillon_effects.c`；V43.2 又把 mode/color/brightness 抽到 `papillon_runtime.c` 并用互斥锁保护，渲染器不再通过 `extern` 变量穿层读状态。**这个方向是对的**——状态域和呈现域分开之后，协议演进不会再牵动动画代码。

### 2.2 规则（希望后续改动遵守）

- **依赖方向严格单向，L(n) 只允许 `#include` L(≤n) 的头**。唯一的例外是 `app_main.c`，它是组合根，允许依赖所有层。
- **L2 的 `papillon_runtime` 是 mode/color/brightness 的唯一写入者，且写入动作只能由 `cmd_task` 发起。**（V43.2 立的规矩，见 §3.2）
- **协议字节（命令 ID / 状态包布局）改动必须同一次改动里同步 `papillon_nest` 与两个 README。**

### 2.3 一处已存在的分层违例（可直接修）

`papillon_state.c`（L2）里有：

```c
extern uint8_t status_flags(void);   // papillon_state.c:24
```

而 `status_flags()` 的**定义**在 `app_main.c:105`（L5）。于是依赖图上出现 `L2 → L5` 这条向上边，与 `L5 → L2` 构成环。C 链接期不在乎，但这意味着"分层"在编译期没有任何强制力，任何人下次可以照着这个先例继续穿层。

**建议**：把 `status_flags()` 从 `app_main.c` 搬到 `papillon_state.c`（它本来就是把 runtime/sensor/ble 的零散状态聚合成一个上报字节域的函数，天然属于 L2 的适配职责），`app_main.c` 的 `print_status()` 改为调用它。改动量约 ±20 行，一次性消除环。

---

## 3. RTOS 任务模型

### 3.1 实测任务表（`app_main.c:928–957`）

| 任务 | 优先级 | 栈 (字节) | 触发 | 最坏执行时间（估算） | TWDT |
| --- | --- | --- | --- | --- | --- |
| `cmd` | **5** | 4096 | 命令队列，1 s 超时 | **1.5 ms 标称 / 200 ms 故障态** ⚠ | ✔ |
| `render` | 4 | 4096 | 50 ms tick，按 `frame_interval_ms()` 门控 | ≈ 1.6 ms（1.44 ms 发射 + <0.2 ms 计算） | ✔ |
| `ota` | 3 | 10240 | 命令触发，一次性 | 分钟级（HTTPS 下载） | ✘ 有意排除 |
| `sensor` | 2 | — | 2 s | ≈ 1 ms @100 kHz I²C | ✔ |
| `notify` | 2 | 2048 | 2 s | <1 ms + BLE 栈 | ✔ |
| `persist` | 2 | — | 事件驱动 | 一次 NVS 提交 | ✔ |
| `idle` | 1 | **1024** | 50 ms | <0.5 ms | ✔ |
| `boot_validate` | 1 | 2048 | 延迟 20 s 一次 | ≈ 0 | ✘ |
| IDLE | 0 | — | — | — | — |

优先级分配的逻辑是清晰的，也写进了注释（`app_main.c:557–571`）：命令 > 渲染 > 传感器/上报/持久化 > 维护。`ota` 排除在 TWDT 之外是**正确的**——它阻塞在 HTTPS 下载上几分钟，纳管只会产生假阳性复位。

### 3.2 单核下的同步纪律

`papillon_runtime` 用静态 FreeRTOS 互斥锁保护状态快照，这是唯一的显式同步原语。渲染器内部状态（各 effect 的相位计数器、`s_group_a/b`）**没有锁**，靠的是这个不变量：

> 单核上，`cmd_task`(5) 优先级高于 `render_task`(4)，且 `cmd_task` 不在渲染中途让出 CPU；所以 `render_task` 要么看到 `cmd_task` 改状态前的完整帧，要么看到改后。最坏情况是 render 读到 50 ms 内的旧值，对 40 fps 的 LED 循环不可感知。

这个推理在**今天的**代码下成立（`handle_command` 里没有阻塞调用会主动让出）。但它是隐式的：一旦有人在 `handle_command` 里加一个 `vTaskDelay`、一次 `xQueueSend` 阻塞、或一次 flash 写入，不变量当场失效，而且失效方式是"偶发花屏"，极难定位。

**建议**：在 `papillon_effects.c` 顶部把这个不变量写成注释块，并在 `handle_command` 入口加一条 `configASSERT`-style 的说明；更彻底的做法见 §5 的 R1。

### 3.3 实时预算核算

WS2812 的物理时间是刚性的，先把这一项算清楚：

```
单帧发射 = 24 bit/LED × 1.25 µs/bit × 12 LED = 360 µs/组
两组串行 = 720 µs
加 RMT 装载与 rmt_tx_wait_all_done 调度开销 ≈ 1.4–1.6 ms
```

| 模式 | 帧周期 | 占空比 | render 任务 CPU 占用 |
| --- | --- | --- | --- |
| AURORA | 25 ms × 1.5 = 37.5 ms | 1.6/37.5 | **4.3%** |
| METEOR | 70 × 1.5 = 105 ms | 1.6/105 | 1.5% |
| DEFAULT | 80 × 1.5 = 120 ms | 1.6/120 | 1.3% |
| SCAN | 180 × 1.5 = 270 ms | 1.6/270 | 0.6% |

**最紧的是 AURORA，4.3% CPU。** 结论：实时预算非常宽裕，**算力不是风险，调度结构才是**。这也是为什么本设计把精力放在"最坏执行时间上界"而不是"平均帧率"上——一个 4% 占空的系统，任何一次 200 ms 的阻塞都是设计缺陷，不是性能不足。

---

## 4. 稳定性：失效隔离与恢复

现有设计中已经到位的部分（这部分质量很高，应保持）：

| 机制 | 位置 | 作用 |
| --- | --- | --- |
| RMT 有界等待 + 故障计数 + 自愈 | `butterfly_leds.c:33,136` | 100 ms 超时而非 `portMAX_DELAY`，卡死的外设被检测并复位，不挂死渲染任务 |
| RMT 自愈 1 s 冷却 | `V42/overview.md` §2.1 | 防"失败→reset→失败"日志刷屏死循环 |
| TWDT 覆盖 6 个周期任务 | `app_main.c:942–949` | OTA 有意排除 |
| 栈高水位周期上报 | `STACK_REPORT_INTERVAL_MS = 60 s` | 把"估算的栈尺寸"变成"实测的栈尺寸" |
| PM 锁四路（RMT/I²C/FLASH/OTA） | `papillon_pm.c` | DFS 40↔160 MHz 下 APB 时钟会变，RMT/I²C/Flash 必须持锁；`PAPILLON_POWER_SAVE_ENABLE=y` 已开，这些锁是**承重**的 |
| OTA 回滚网 | `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` + `boot_validation_task` 延迟 20 s 确认 | 新镜像必须活过 20 s 才取消回滚，早期 boot 故障可自愈 |
| 启动分区自校正 | `ensure_boot_partition_selected()` | otadata 与运行分区不一致时纠正，避免 OTA 后"越刷越旧" |
| NVS 写与 OTA 互斥 | `SYS_EVT_OTA_BUSY` + `papillon_flash_guard` | 避免 OTA 擦写期间撞车 |
| persistence_dirty 竞态 | `portMUX` 临界区 | 已经修过一轮 |
| 命令队列深度 16 | `app_main.c:872` | 抗 ESP-NOW burst + BLE 突发 |

**设计原则提炼**（供后续遵循）：每个外设访问都必须有**有界超时**，每个超时必须产生**可上报的计数器**，每个可复位资源都必须有**带冷却的自愈路径**。`butterfly_leds.c` 是这条原则的范本，`hdc1080.c` / `papillon_ota.c` 应向它看齐。

---

## 5. 风险清单

按"出问题的概率 × 定位难度"排序。R1–R3 建议在 V44 内处理。

| # | 级别 | 问题 | 证据 | 建议 |
| --- | --- | --- | --- | --- |
| **R1** | 高 | `cmd_task`（**最高优先级 5**）内联执行整帧 LED 发射。标称阻塞 1.5 ms 抢占所有任务；若 RMT 进入故障态，两组的超时各 100 ms，**最坏 200 ms**。NimBLE host 任务在这段时间无法运行。 | `app_main.c:220/385/398/533/553/610/615` 共 7 处 `render_current_mode()` | 让 `cmd_task` 只改状态、不发射；渲染交给 `render_task` 下一 tick。命令到可见的延迟最坏增加 50 ms，40 fps 下不可感知（OFF 需要立即变暗，可保留一处例外并把它放到 ACK 之后）。改动小、收益大 |
| **R2** | 高 | 8 处 `esp_event_post(..., timeout=0)` 的返回值全部丢弃。事件循环队列满时事件**静默丢失**，表现为小程序 UI 与设备状态偶发不同步，且日志里没有任何痕迹。 | `app_main.c:127/207/246/255/354/374/426/451` | 检查返回值，非 `ESP_OK` 时 `ESP_LOGW` 一次并计数；或调大 `CONFIG_ESP_SYSTEM_EVENT_QUEUE_SIZE` |
| **R3** | 中 | `command_cb` 在 NimBLE host 回调上下文里 `xQueueSend` 最长阻塞 20 ms（= 2 个 tick，`CONFIG_FREERTOS_HZ=100`）。阻塞 BLE 协议栈宿主任务。 | `app_main.c:519`, `COMMAND_QUEUE_SEND_TIMEOUT_MS` | 队列满时立即拒绝（超时 0），复用已有的 `ACK_REJECTED` 通路；队列深度 16 已经足够吸收突发 |
| **R4** | 中 | `s_last_command_received_us`（`int64_t`）在 BLE 回调上下文写、在 `cmd_task` 读，无同步。32 位平台上 64 位读**会撕裂**。影响面小（只污染 ACK 的 latency 字段），但属于 UB。 | `app_main.c:101/501/513` | 用 `portMUX` 临界区包住读侧，或拆成两个 32 位原子字段 |
| **R5** | 中 | 渲染器状态被 `cmd_task` 与 `render_task` 双写，保护手段是隐式调度不变量（§3.2），未注释、未断言。 | `papillon_effects.c` 相位计数器 | R1 落地后此风险自然消失（渲染器回到单线程）；在此之前至少补注释与断言 |
| **R6** | 中 | 栈尺寸是估值：`render`/`cmd` 各 4096 B、`idle` 仅 **1024 B**。`idle` 任务要跑 env_alert 状态机、idle 超时、蓝灯 tick，1 KB 偏紧。 | `app_main.c:928–935` | 用已有的 60 s 高水位上报做一次 ≥2 h soak，把实测值写进文档；`idle` 建议先抬到 2048 B |
| **R7** | 中 | `papillon_state.c` → `app_main.c` 反向依赖，分层图上出现环（详见 §2.3） | `papillon_state.c:24` | 把 `status_flags()` 下沉到 `papillon_state.c` |
| **R8** | 低 | env_alert 的亮度下限是**硬编码 96**，与新的"分模式下限"是两套机制；且函数里读了两次 runtime 亮度（两次取锁）。 | `papillon_effects.c:1250` | 统一到 `brightness_floor_for_mode(ENV_ALERT)`，顺带消掉重复取锁 |
| **R9** | 低 | `alert_brightness()` 返回值用于 `scale_rgb_value()`（值域 0–255），`apply_app_brightness()` 是亮度乘子——同一个"亮度下限"概念有两套语义不同的实现。 | 同上 | 在重构 R8 时明确两者语义差异并写注释 |

---

## 6. 本次需求：进入默认灯效时自动可见

### 6.1 问题

`PAPILLON_BLE_MODE_DEFAULT`（mode 5 / 命令 0x09）是本机的休眠/回退灯效，进入路径有三条，**三条路径下用户都不在滑杆前**：

1. 小程序显式下发 DEFAULT 命令（`app_main.c:269`）
2. 手机断开后 5 分钟 idle 超时（`app_main.c:526 update_idle_mode`）
3. 日出/日落时长走完后自动收尾（`app_main.c:538 check_sun_effect_timeout`）

而 `render_default_frame()` 要经过 `apply_app_brightness()`，也就是乘以用户亮度：

```
final_pwm = gamma[value] × user_brightness × BOARD_WS2812_MAX_BRIGHTNESS / 255 / 255
```

用户亮度**排在 cap 之前**，是整条链上的硬衰减器。用户上一次把亮度拉到 20，然后手机断开、设备回落到 DEFAULT —— 实测算例（cap=180）：

| user_b | 呼吸谷 v=160 → γ=91 | 呼吸峰 v=255 → γ=255 |
| --- | --- | --- |
| 20 | 5/255 = **2.0% PWM** | 14/255 = 5.5% PWM |
| 60 | 15/255 = 5.9% | 42/255 = 16.6% |
| 128 | 32/255 = 12.6% | 90/255 = 35.4% |
| 255 | 64/255 = 25.2% | 180/255 = 70.6% |

user=20 时整段呼吸落在 **2%–5.5% PWM**。用户看到的是"灯坏了"，不是"灯调暗了"。

注意表中的**振幅恒为 2.8×**：用户亮度是线性乘子，只缩放绝对电平，不改变呼吸对比度。这一条很重要——它意味着"抬下限"不会把呼吸压成常亮。

### 6.2 设计决策

**在渲染期对 DEFAULT 施加"有效亮度下限"，不改写 `papillon_runtime` 里的用户亮度。**

三个理由：

1. `runtime.brightness` 是**用户意图**，同时是状态包 `[2]` 上报给小程序滑杆的值。写回会让滑杆自己跳动，并在用户切回手控模式时留下一个假值。
2. V43.2 已划定边界：`cmd_task` 是 mode/color/brightness 的唯一写入者。呈现策略留在呈现层（L3），不反向污染状态域（L2）。
3. 同文件的 env_alert 用 `alert_brightness()`（下限 96）早就是这个模式。本设计只是把"亮度下限"从一次性特例提升为**按模式查表的通用规则**，为后续给其他模式加下限留出扩展点。

### 6.3 下限取值推导

不拍数字，先定判据。DEFAULT 是**夜间待机呼吸灯**，所以：

- 呼吸谷不能低于约 **1/5 满量程 PWM**（51/255）——低于这个值就有"灯灭了"的观感；
- 呼吸峰不能高于约 **60%**（153/255）——高于这个值夜间刺眼，且无谓抬功耗。

```
谷：91 × B × 180 / 255 / 255 ≥ 51   →   B ≥ 203.0
峰：255 × B × 180 / 255 / 255 ≤ 153 →   B ≤ 213.4
                              ⇒  B ∈ [203, 213]
```

取区间中值 **B = 208**：

```
谷 = 91 × 208 × 180 / 255 / 255  = 52.4 → 52/255  = 20.4% PWM
峰 = 255 × 208 × 180 / 255 / 255 = 146.8 → 146/255 = 57.3% PWM
振幅 = 146 / 52 = 2.8×（与 user=255 时完全一致）
```

**行为边界**：

- `user_b ≥ 208`：**逐字节无变化**（默认用户就是 255，所以默认体验完全不变）。
- `0 < user_b < 208`：抬到 208。这正是本需求命中的场景。
- `user_b == 0`：**不下限**。0 是用户显式关灯，抬上去才是 bug。

### 6.4 实现

改动四处，逻辑集中在一个函数：

**`main/papillon_effects.c`**

```c
static uint8_t brightness_floor_for_mode(papillon_ble_mode_t mode)
{
    switch (mode) {
    case PAPILLON_BLE_MODE_DEFAULT:
        return CONFIG_PAPILLON_DEFAULT_MIN_BRIGHTNESS;   /* 默认 208 */
    default:
        return 0;                                        /* 其他模式不变 */
    }
}

static void refresh_frame_brightness(papillon_ble_mode_t mode)
{
    uint8_t user  = papillon_runtime_get_brightness();
    uint8_t floor = brightness_floor_for_mode(mode);
    if (user != 0 && user < floor) {
        user = floor;
    }
    s_frame_brightness = user;
}

static rgb_t apply_app_brightness(rgb_t color)
{
    const uint8_t b = s_frame_brightness;      /* 帧内缓存，不再逐颗取锁 */
    color.r = (uint16_t)color.r * b / 255;
    color.g = (uint16_t)color.g * b / 255;
    color.b = (uint16_t)color.b * b / 255;
    return color;
}
```

`render_current_mode()` 入口快照一次：

```c
void render_current_mode(void)
{
    /* 每帧只读一次 mode：下限和 switch 分发必须来自同一个快照 */
    const papillon_ble_mode_t mode = papillon_runtime_get_mode();
    refresh_frame_brightness(mode);
    ...
    switch (mode) { ... }
}
```

**顺带的实时性收益**（不改行为，只减抖动）：原 `apply_app_brightness()` 每次调用要取 **3 次** runtime 互斥锁，而它是**逐颗 LED** 调用的（rainbow/demo/jellyfish/meteor 各 12 次，aurora 24 次）——单帧最多 72 次取锁。改后整帧取锁 **1 次**（`mode`）+ 1 次（`brightness`），帧内零取锁。同时保证"下限用的模式"和"实际渲染的模式"来自同一快照，不会在两次取锁之间被 `cmd_task` 改模式而错配一帧。

**`main/Kconfig.projbuild`** — 新增 `PAPILLON_DEFAULT_MIN_BRIGHTNESS`（int，default 208，range 0–255），带完整推导与代价说明。
**`sdkconfig` / `sdkconfig.defaults`** — 同步 `=208`，保持三处一致（Kconfig / sdkconfig / defaults，sdkconfig 优先）。

### 6.5 代价与副作用（必须知情）

- **功耗**：DEFAULT 是设备**停留时间最长**的状态，抬下限等于抬待机功耗。cap=180、floor=208 下最亮的 DEFAULT 配色（Saturn 238/206/142）单颗约为满量程 44%，24 颗约 **210 mA**——USB 供电无压力；**电池供电应把该值降到 128–160 或设 0**。
- **状态包语义**：`papillon_state_snapshot()` 上报的 `brightness`（`papillon_state.c:52`）仍是**用户值**，不是渲染有效值。即小程序滑杆显示 20%，实际灯是 208（57% PWM 峰）。这是本设计刻意的选择（保住用户意图、滑杆不跳动），但它是一个**真实的产品语义缺口**，见 §6.6。
- **env_alert 不受影响**：告警路径走 `alert_brightness()`，不经过 `apply_app_brightness()`，无回归。

### 6.6 待你决策的一件事

小程序滑杆显示"20%"、实际渲染在"208"，要不要同步？

| 方案 | 做法 | 代价 |
| --- | --- | --- |
| **A. 保持现状**（本次实现） | 上报用户值 20 | 滑杆与视觉观感不一致；但用户切回手控模式时行为可预期 |
| **B. 上报有效值** | `papillon_state_snapshot()` 的 `brightness` 换成 `max(user, floor)` | 小程序滑杆在进入 DEFAULT 时自己跳到 81%；用户接着拖滑杆会与策略"打架" |
| **C. 新增状态位** | 状态包 `flags`（`[9]`）里加一个 `BRIGHTNESS_FLOORED` 位，值仍报用户值，小程序自行提示 | 需要改协议 + 小程序，代价最大，语义最干净 |

我的建议是 **A**：本需求的原话是"自动调到肉眼可见的状态即可"，A 最小、不动协议、不动小程序。等你确认后再决定要不要走 C。

---

## 7. 验收与测试

### 7.1 本次改动的回归矩阵

| user_b | 进入路径 | 期望 | 验证方式 |
| --- | --- | --- | --- |
| 0 | 三路 | **全黑**（不被下限抬亮） | 串口 `print_status` 看 brightness / 肉眼 |
| 20 | 命令 0x09 | 呼吸可见，谷不黑 | 肉眼 + 记录 `SET BRIGHTNESS` 日志 |
| 20 | 5 min idle 超时 | 同上 | 断开手机等 5 min |
| 20 | 日出/日落收尾 | 同上 | 临时把 `CONFIG_PAPILLON_SUNRISE_DURATION_MS` 改小 |
| 208 | 任意 | 与改动前一致 | 逐帧对比 |
| 255 | 任意 | **逐字节无变化** | 对比改动前后 `.bin` 的 DEFAULT 帧序列 |
| 任意 | 切到 AURORA/FULL 等 | **不受影响** | 非 DEFAULT 模式 floor = 0 |

### 7.2 分层与质量门

- 静态：`grep` 双向确认新符号有定义也有调用点（`-Wall -Werror=all -Wextra` 下 `unused-function` 会直接报错，0 诊断即已接线）。
- 构建：`bash scripts/build_v6_0_2.sh`，与改动前对比 `.bin` 尺寸；新增 0 字节说明代码被 `--gc-sections` 消掉，即不可达。
- 链接：`nm build_v6_0_2/papillon_wing.elf | grep -i brightness`。
- 栈：soak ≥ 2 h，读 60 s 周期的 `uxTaskGetStackHighWaterMark` 上报，确认 `idle` 余量。
- 稳定性：连续 72 h，注入 RMT 故障（拔 LED 数据线）、BLE 频繁连断、OTA 中断，验证自愈与不崩。

---

## 8. 路线图

**V44（本次）**
1. ✅ DEFAULT 模式有效亮度下限（本文 §6）
2. 渲染路径取锁收敛：整帧 1 次（已随 §6 完成）

**V45（建议优先级从高到低）**
1. **R1**：`cmd_task` 去渲染化 → 最高优先级任务最坏执行时间从 200 ms 降到 µs 级
2. **R2/R3**：事件丢失可见化 + BLE 回调不阻塞
3. **R7**：`status_flags()` 下沉，消除分层环
4. **R6**：soak 实测栈并回填文档
5. **R8/R9**：亮度下限机制统一（env_alert 并入查表）

**V46**
- effect 函数指针表替代 switch（V42 待办遗留），消除"新增模式忘改 switch"的漏改类型
- 抽 `papillon_sensor.c` 的采样/滤波与标定分离（V42 待办遗留）
- 待机功耗评估：DEFAULT 帧率自适应（呼吸 120 ms → 200 ms 视觉几乎无差，功耗直降 40%）

---

## 附：本次改动文件清单

| 文件 | 改动 |
| --- | --- |
| `main/papillon_effects.c` | 新增 `brightness_floor_for_mode()` / `refresh_frame_brightness()` / `s_frame_brightness`；重写 `apply_app_brightness()`；`render_current_mode()` 入口改为单次 mode 快照 |
| `main/Kconfig.projbuild` | 新增 `PAPILLON_DEFAULT_MIN_BRIGHTNESS`（int, default 208, range 0–255） |
| `sdkconfig` | 新增 `CONFIG_PAPILLON_DEFAULT_MIN_BRIGHTNESS=208` |
| `sdkconfig.defaults` | 新增 `CONFIG_PAPILLON_DEFAULT_MIN_BRIGHTNESS=208` |

**协议兼容性**：BLE 命令包、状态包、NVS 键、默认 mode/color/brightness 全部未变。
