# 昼夜作息（V45）— 小程序对齐说明

这份文档是给**小程序端**看的：固件侧已经把「电子蝴蝶自己走时钟、按日出日落作息」做完了，
小程序只需要改几处很小的行为。改完之后，蝴蝶不需要小程序在前台也能自己日出苏醒、日落休眠。

---

## 0. 先说结论：小程序要改什么

| # | 改什么 | 从 | 到 |
|---|--------|----|----|
| 1 | `0x23 SET_SUN_TIMES` 的发送时机 | 首次连接时发一次 | **每次连接建立后都发一次**（这是唯一的时钟校准手段） |
| 2 | 时钟校准与日出日落**解耦** | 拿不到日出日落就整个 `0x23` 不发 | 时刻未知也照样发 `0x23`（时刻字节全 0），**只校准时钟**（见 §1.1） |
| 3 | 状态包 `[9]` 的 `BIT7` | 未使用 | 置位 = 设备处于**夜间休眠**，UI 显示「夜间休眠」并给出说明行 |

> **关于"删掉日出/日落窗口自动下发"**：这条从清单里撤掉了。逐行核对过
> `miniprogram/pages/index/index.js` —— 小程序**本来就没有**窗口自动下发逻辑：
> `sendSunEffectCmd()` 只有一个调用链，起点是用户点击 `onSunEventTap`；
> `tickSunWindow()` 每秒只 `setData` 一次视图，不下发任何命令。
> `SUN_WINDOW_MINUTES = 45` 只用于 UI 文案（"日出 45 分钟播放窗口"），
> 与固件 2 分钟的 fire window 不是一回事，别去对齐。
> **结论：自动下发部分保持现状，一行都不用动。**

另外**不用改**的：帧格式、UUID、ACK、状态包长度（仍是 20 字节）、`0x1b`/`0x1c` 命令本身。

---

## 1. 权威帧格式：`0x23 SET_SUN_TIMES`

```
偏移  长度  含义
[0]   1     0x23
[1]   1     sunrise_h    日出小时（设备时区本地时间，0-23）
[2]   1     sunrise_m    日出分钟（0-59）
[3]   1     sunset_h     日落小时（设备时区本地时间，0-23）
[4]   1     sunset_m     日落分钟（0-59）
[5..6] 2   epoch 低 16 位（LE）
[7..8] 2   epoch 高 16 位（LE）
```

共 **9 字节**，落在现有 `papillon_ble_parse_command()` 的 12 字节解析缓冲内。

### 三条必须遵守的约定

1. **`epoch` 是 UTC Unix 秒**，不是毫秒、不是本地时间戳。
   固件用它 `setenv("TZ", CONFIG_PAPILLON_TIMEZONE)` 之后换算成本地时间。
2. **`sr_h/sr_m/ss_h/ss_m` 必须是"设备时区"的本地时间**，和 `CONFIG_PAPILLON_TIMEZONE`
   一致（当前 `sdkconfig.defaults` 里是 `CST-8`）。
   固件没有动态时区通道，`0x23` 帧里也不带时区字段——小程序若直接把手机所在时区的
   日出时间下发，而设备时区不同，日出就会在错误的钟点触发。
3. **每次连接都发**，且越早越好（订阅 notify 之后 1 秒内）。
   这是设备唯一的时间来源：ESP32-C3 没有电池后备 RTC，断电期间时间不前进。

### 为什么"每次连接都发"就够了

设备用 `esp_timer`（时钟源是 40 MHz 晶振）在 RAM 里推进软时钟，**运行期间一天只漂 1~2 秒**。
所以只要每次连接校准一次，日出前苏醒窗口的精度就稳定在分钟级。
另外固件每 15 分钟把当前 epoch 回写 NVS 一次，把"突然断电再上电"的时钟误差压到
15 分钟以内（详见 §4 的失败模式）。

### 重复下发 0x23 的语义（V45.1 变更，重要）

小程序可以放心地"每次连接都发"，固件不会因此在窗口内反复重播：

- 固件内部有 **`s_played_sr_yday` / `s_played_ss_yday`** 两个"当天已播"守卫，
  按本地 `tm_yday` 键控，日出日落各一个。
- **只有在"时刻真的变了"或"已经是新的一天"时**，`0x23` 才会清零对应的守卫。
  重复下发**同一组时刻**不会清零当天已经播过的那条记录。
- 之前这里是**无条件清零**。那在"每次连接都发"的新约定下会变成真故障：
  只要手机在日出窗口（ `[sr, sr+2min)` ）内重连一次，`check()` 就会再次返回
  SUNRISE，`set_mode()` 随之 `reset_effect_phase()`，**正在播的 15 分钟日出被
  拽回第 0 秒重播**；窗口内每次重连重来一遍，最坏情况是日出永远播不完。
- 两个守卫**各自独立**判断（见 `papillon_sun_schedule_set()`）：日出播完之后
  `sr == today` 而 `ss` 仍是 `-1`，若用"或起来一起清零"的写法，那个 `-1 != today`
  会连带把日出守卫清掉，故障复现。

### 1.1 `sunrise == sunset` 的两种含义（V45.2 变更，重要）

`papillon_sun_schedule_set()` 现在把 `sr == ss` 拆成两种情况处理：

| 帧内容 | 固件行为 | 日志 |
|---|---|---|
| `00:00 / 00:00` | **时刻省略**：只校准软时钟，**不写时刻**（`s_valid` 保持原状） | `clock-only sync epoch=… local_min=…` |
| 非零但相等（如 `06:20 / 06:20`） | **拒帧**，整帧丢弃 | `reject degenerate sun times` |

**为什么必须区分**：`0:0 / 0:0` 的真实含义是"小程序这次没拿到时刻"（未授权定位 /
云函数没部署 / 没网），而不是"今天的日出在午夜"。如果连它一起拒掉，等于
**把时钟校准和日出日落绑成了一件事** —— 只要定位拿不到，蝴蝶的软时钟就永远停在
出厂值，整套昼夜作息全部算错。反之如果放行（当成一个真时刻），`phase()` 里
`day_len` 退化成 1440，全天判为**白天**（夜间永不休眠），而 `check()` 只会
在 `00:00~00:02` 命中窗口 —— 两个错误叠加，表现为"白天永远看不到日出"。

所以：`00:00/00:00` = 我不知道，只校时钟；非零但相等 = 数据异常，拒帧。
**宁可不配，也不要配一个假的。**

小程序侧配套做法（已实现）：把最后一次成功下发的时刻持久化到
`papillon_sun_times_cache` 的 `lastKnown` 槽位（**不带 dateKey / 经纬度校验**，
与 `today` / `booking` 两个带校验的槽位分开）。下次连接若拿不到新时刻，就沿用
`lastKnown` 配一个新 epoch —— 固件对"时刻没变"的处理是**不清零已播守卫**，
所以这个组合是安全的。一份 `lastKnown` 都没有时才发 `00:00/00:00`。

> **同一个改动顺带修掉的真 bug**：`papillon_sun_schedule_init()` 原来只按范围判断
> `s_valid = (sr_h < 24 && sr_m < 60 && ss_h < 24 && ss_m < 60)`。全新 / 刚擦除的
> NVS 读出来是 `00:00 / 00:00`，四个数**全部合法**，于是 `s_valid = true` ——
> 一台从没配过时刻的蝴蝶会在 `00:00~00:02` 命中，每天半夜放一次日出。
> 以前这条路径走不到（没配过时刻就没有 NVS 记录，`s_clock_set` 也为假，
> `check()` 先被 `!s_clock_set` 挡下）；**加了"时刻省略、只校时钟"之后
> `s_clock_set` 为真而 `s_valid` 仍可能是假的，故障就可达了**，所以必须一起修。
> 现在 init 也显式排除 `sr == ss`。

---

## 2. 状态包新增：`[9]` flags 的 BIT7

```
BIT0  传感器存在
BIT1  传感器读取成功
BIT2  BLE 已连接
BIT3  notify 已开启
BIT4  传感器滤波已收敛
BIT5  温度告警
BIT6  湿度告警
BIT7  【新增】夜间休眠中
```

`BIT7` 置位时 `[1] mode` 会是 `0`（OFF）。**老版本小程序完全不用改**：未知 bit 直接忽略，
它看到的就是"已关闭"，行为不变。想区分"用户手动关灯"和"设备自己睡了"的版本才需要读这一位。

---

## 3. 完整时序（以日出 06:20 / 日落 18:40、默认配置为例）

固件侧参数：`PREDAWN_WAKE_MINUTES=60`、`NIGHT_SLEEP_IDLE_MINUTES=60`、
`SUNRISE_DURATION=15 min`、`SUNSET_DURATION=20 min`、`idle timeout=5 min`。

| 时刻 | 触发者 | mode | 亮度表现 |
|------|--------|------|----------|
| 18:40 | 设备本地时钟跨过 `ss` | `SUNSET`(17) | 日落特效曲线（自带亮度包络） |
| 19:00 | 日落时长走完（`check_sun_effect_timeout`） | `DEFAULT`(5) | 亮度下限 208 → 20.4%~57.6% PWM |
| 19:00 | 进入 DEFAULT，**夜间静止计时开始** | — | — |
| 20:00 | 静置满 60 min、无人连接、无命令 | `OFF`(0) | 灭灯；`flags.BIT7=1` |
| 05:20 | 日出前 60 min，设备**自己苏醒** | `DEFAULT`(5) | 亮度上限 96 → 9.4%~26.7% PWM |
| 06:20 | 本地时钟跨过 `sr` | `SUNRISE`(16) | 日出特效曲线，上限解除 |
| 06:35 | 日出时长走完 | `DEFAULT`(5) | 恢复下限 208 |

任何时刻只要**小程序连上**，设备立刻苏醒（恢复 DEFAULT），并因为收到 `0x23` 顺带校准时钟。
夜间休眠期间 CPU 和 BLE 广播都还在，手机随时能连上。

### 功耗（24 颗 WS2812，满量程约 480 mA）

| 状态 | PWM | 约电流 |
|------|-----|--------|
| 白天 DEFAULT（下限 208） | 20%~58% | ~190 mA |
| 日出前 1 小时（上限 96） | 9%~27% | ~86 mA |
| 夜间休眠（灭灯） | 0 | 只剩系统 ~20 mA |

灭灯这一步就省掉了约 96% 的负载，这也是为什么默认**不**做 deep sleep——见 §5。

---

## 4. 失败模式与边界（固件侧已处理，小程序侧要知道）

| 情况 | 固件行为 | 原因 |
|------|----------|------|
| 从未收到过 `0x23` | 时钟"未知"：**不休眠**，日出日落也不自动触发 | 没有可信时间就不能判断昼夜 |
| 冷启动后还没连上手机 | 日出日落照常触发，但**不进入休眠** | 断电期间时钟不前进，重启后落后量 = 停机时长且无法测量。宁可错亮一晚，也不要在大白天熄灯（看起来像坏了） |
| 手机时钟本身不准 | 照单全收；跳变超过 1 天时打 `WARN` 日志 | 手机也可能在纠正自己的时钟，拒绝反而卡死 |
| 用户在夜间手动切了别的灯效 | 5 min idle 后回 DEFAULT，然后再静置 60 min 才睡 | 尊重用户当下的选择 |
| 夜间小程序连着 | 永不休眠 | 用户就在旁边，不能在他眼皮底下熄灯 |
| 环境告警（温湿度超限）触发 | **照常亮灯**，不受休眠和亮度上限影响 | 告警走 `alert_brightness()`，独立于用户亮度链 |
| 日出时设备恰好关机 | 错过，不补播 | `played today` 守卫按 `tm_yday` 计，跨天自动复位 |
| 时区与设备不一致 | 日出日落会在错误钟点触发 | 见 §1 约定 2 |

---

## 5. 为什么"休眠"默认只是灭灯，不是 deep sleep

这是本次实现里最重要的一个取舍，需要小程序端理解：

1. **时钟精度**。这块板子是 `CONFIG_RTC_CLK_SRC_INT_RC`——没有外部 32.768 kHz 晶振。
   deep sleep 期间只有内部 RC 在跑（约 ±5%），8 小时下来唤醒误差可达几十分钟，
   比"日出前 1 小时"这个窗口本身还大，`esp_timer` 也会停。
   保持 CPU 运行，软时钟的误差是**每天 1~2 秒**。
2. **可达性**。deep sleep 时射频完全断电，小程序整晚连不上设备。
   而 `board_config.h` 现在一个按键 / 充电检测 GPIO 都没定义，用户也没有办法把它叫醒。
3. **收益**。LED 熄掉省 ~460 mA，deep sleep 再省 ~20 mA。差 23 倍，却要付出上面两条代价。

deep sleep 的代码已经写好并在 `papillon_daynight_arm_sleep()` 里留了接口，
由 `CONFIG_PAPILLON_NIGHT_DEEP_SLEEP` 控制，默认关闭。
**在补上外部 32 kHz 晶振和一个唤醒 GPIO 之前不要打开**——Kconfig 的 help 里也写了同样的警告。

---

## 6. 联调步骤（不用等到真正的日出日落）

用 `0x23` 把日出/日落设到"几分钟后"即可，不需要改固件：

1. 手机连上设备，确认串口出现
   `command SET_SUN_TIMES sr=.. ss=.. epoch=.. local_min=NNN clock_fresh=1`。
   `local_min` 应该和手机上的本地时间（分钟数）对得上——对不上就是时区问题。
2. **测日落**：把 `sunset` 设为当前时间 +2 min，断开连接。
   预期：跨过该分钟 → `SUNSET` → 20 min 后回 `DEFAULT` → 再 60 min 后 `OFF`，
   日志出现 `night quiet for 60 min — going dark`。
3. **测休眠等待太久**：临时把 `CONFIG_PAPILLON_NIGHT_SLEEP_IDLE_MINUTES` 改成 `2`（menuconfig），
   重烧后重做第 2 步，2 分钟就能看到熄灯。
4. **测日出前苏醒**：把 `sunrise` 设为当前时间 +62 min，等进入日出前窗口，
   预期日志 `pre-dawn brightness cap -> 96`，灯变成很暗的呼吸。
5. **测苏醒后的日出**：继续等到 `sunrise`，预期切 `SUNRISE`，15 min 后回 `DEFAULT`，
   日志 `pre-dawn brightness cap -> 0`。
6. **测手机唤醒**：夜间休眠中连上小程序，预期立刻恢复 DEFAULT + 收到 `0x23` 校准。
7. **测重复触发**：在日出特效播放中途再下发一次 `0x1b`，预期日志
   `ignore duplicate sunrise trigger: effect already running`，特效不从头重放。

---

## 7. 已作废的旧草案（重要）

`docs/phase4_completion.md` 末尾有一节「待实现 BLE 协议草案」，提议新增：

- `0x20 SET_DEVICE_TIME`
- `0x21 SET_SUN_SCHEDULE`

**这两个命令号已经不能用，草案作废**：`0x20` 现在是 `JELLYFISH`、`0x21` 现在是 `AURORA`
（见 `main/papillon_ble.h`）。设备侧实际落地的是 **`0x23 SET_SUN_TIMES`**（9 字节，一帧同时带
日出日落时刻和 epoch），本文 §1 是唯一权威描述。该文档里"8 字节解析缓冲"的说法也已过时，
实际是 12 字节。

另外该草案里"设备完全离线时不能自行判断日出/日落时间"的限制（V2 暂缓原因）
在本次实现中被解除了——代价与边界见 §4、§5。

---

## 8. 日出灯效「看不见」的根因与修复（V45.1）

现象：到达日出时刻后设备确实切进了 `SUNRISE` 模式，但肉眼几乎看不到任何变化，
前几分钟尤其像"没工作"。这不是"没有触发"，而是**渲染出来的电平太低**——
触链路已用主机仿真验证过（完整夜晚 → 06:20 命中 → 18:40 命中，均正常）。

### 亮度链是四连乘，任何一个小因子都会把整体乘没

```
final_max = color_max × γ[v] / 255 × user_brightness / 255 × WS2812_MAX_BRIGHTNESS / 255
```

γ 是 **2.2 次幂编码**（不是 decode），γ[64] = 12（约 5% 输出）。旧代码里三个因子
同时很小，于是乘积塌在路上：

| 因子 | 旧值 | 问题 |
| --- | --- | --- |
| `SUN_EFFECT_MIN_VALUE` | 64 | 日出起始 `scene_value` 整段落在 γ 的死区里 |
| `sunrise_colors[0]` | `(8,12,42)` | 最大通道只有 42，即使该 LED 输出 255，`42 × 0.706` 也只有 30/255 |
| `SUNRISE_MIN_OUTPUT_START/END` | 64 → 128 | 全程高于 γ[v]，把 12 颗 LED 抬到**同一个输出值**，空间梯度被抹平 |

第三点是"看起来不像日出"的关键：原本设计是"光从翼根向外扩散"，但因为下限高于
所有 LED 的实际 γ 输出，实测 progress 0~700 期间最亮与最暗 LED **数值完全相同**，
扩散感完全不存在。

### 实测对照（user=255, cap=180）

| progress | 时刻 | 最亮 LED（旧） | 最亮 LED（新） | 亮暗对比（旧 → 新） |
| --- | --- | --- | --- | --- |
| 0 | 0 s | 7/255 = 2.7% | 33/255 = 12.9% | 1.0× → 16.5× |
| 200 | 3 min | 20/255 = 7.8% | 44/255 = 17.3% | 1.0× → 11.0× |
| 500 | 7.5 min | 60/255 = 23.5% | 88/255 = 34.5% | 1.0× → 22.0× |
| 1000 | 15 min | 96/255 = 37.6% | 153/255 = 60.0% | 全翼同亮（设计如此） |

参考基准：DEFAULT 呼吸谷 25.2% / 峰 70.6% PWM。修复后日出起步即可见，
峰值 60% 仍低于呼吸峰，不会因为要叫醒用户而刺眼。日落共用同一组值区间，
收尾仍落到 3.5% PWM 的近黑（日落的下缘是 `scene` 走到 MIN，且不套取的下限）。

### 顺带修掉的三件事

1. **日出也纳入"用户不在滑杆前"的下限策略**（与 DEFAULT 同一档 208）。
   用户睡前把亮度拉到 20、指望闹钟式日出叫醒自己，结果日出在 20 上跑 = 看不见。
   这比 DEFAULT 看不见更糟，因为它是一次性的、当天不会重播。
   日落**不**纳入：它是"按下天黑"的方向，用户调暗它才是意图一致。
2. **显式给 SUNRISE/SUNSET 一个帧间隔**（`SUN_FRAME_MS 100`），不再掉进
   `base_frame_interval_ms()` 的 `default: LOOP_TICK_MS` 分支——15 分钟的慢渐变
   不该被任务节拍隐式决定，改 `LOOP_TICK_MS` 时也不该跟着变。
3. **未波及区的覆盖率下限 40 → 90**，给出一层极淡底噪，读起来是"暗夜有微光"
   而不是"一半灯没启用"。

---

## 9. 小程序侧本轮改动（V45.2，已完成）

改动文件：`miniprogram/pages/index/index.js` / `index.wxml` / `index.wxss`。
**自动下发逻辑未改动**（见 §0 的说明）。

### 9.1 每次连接必校时钟，且不等定位、不等云函数

```
ensureSunTimesOnConnect(deviceId)
  ├─ 时刻已就绪 → pushSunScheduleToButterfly()      // 完整帧：时刻 + 时钟
  └─ 时刻未就绪 → syncClockToButterfly()            // 先只把 epoch 送过去
                  └→ resolveSunGeo() → fetchSunTimesNow() → 取到后再补发完整帧
```

关键点是**第二条分支**：原来的实现里，时刻没就绪时只会去拉定位/云函数，
两者任一失败就整帧不发 —— 蝴蝶的软时钟停在出厂值，昼夜作息全部算错。
现在时钟先行，时刻后补。

配套新增：

- `buildSunTimesFrame(srIso, ssIso)` —— 统一组帧，时刻缺失时四个时刻字节发 0。
- `syncClockToButterfly(deviceId)` —— 用 `lastKnown` 组帧下发；没有 `lastKnown`
  就发纯时钟帧。
- `readLastKnownSunTimes()` / `writeLastKnownSunTimes()` —— 持久化槽位
  `lastKnown`，**不带 dateKey 与经纬度校验**（`today` / `booking` 两个槽位都带，
  隔天或换城市就失效，不能拿来做时钟兜底）。

`pushSunTimesToButterfly()` 原来在缺时刻时直接 `return`，现在退回 `lastKnown` 补上
时刻再发，并在成功后写入 `lastKnown`。

### 9.2 状态包 BIT7 → 夜间休眠回显

| 位置 | 改动 |
|---|---|
| `STATUS_FLAGS` | 新增 `nightAsleep: 0x80`（状态标志字节最后一位） |
| `createDefaultFlags()` | 新增 `nightAsleep: false` |
| `parseStatus()` | 解析 BIT7 → `parsedFlags.nightAsleep`，并进 `this.data.flags` |
| `sunBadgeText` | 休眠时优先显示「夜间休眠」，压过"日出/日落窗口"文案 |
| `index.wxml` | 徽章加 `sun-panel-badge-sleep`；卡片下新增说明行 |
| `index.wxss` | 新增 `.sun-panel-badge-sleep` / `.sun-sleep-hint` |

休眠状态翻转只写一条日志、不弹 Toast：它每小时最多两次，且发生在夜间无人值守
时，弹窗只会吵到用户。留痕是为了回答"灯为什么自己灭了"。

**不需要**为休眠做唤醒处理：`app_main.c::cmd_task` 对**任意**一条 BLE 命令都会
调用 `papillon_daynight_notify_activity()`，所以用户在休眠状态下点"立即日出"，
设备会自动苏醒并切到 SUNRISE。小程序不用额外补一帧唤醒命令。

### 9.3 版本门禁：新小程序配老固件也不会出事

只升一边是危险的 —— 新小程序会发 `00:00/00:00`，老固件把它当"日出 = 日落 = 午夜"
放行，于是每天 `00:00~00:02` 命中，**半夜放一次日出**。所以加了能力协商：

| 侧 | 变更 |
|---|---|
| 固件 `papillon_ble.h` | `PAPILLON_BLE_STATUS_VERSION` **3 → 4**（状态包第 0 字节） |
| 固件 `sdkconfig` / `sdkconfig.defaults` | 语义版本 **1.3.0 → 1.4.0** |
| 小程序 | 新增 `SUN_CLOCK_ONLY_STATUS_VERSION = 4` 与 `canSendClockOnlyFrame()` |

判据用**状态包第 0 字节的协议版本**而不是 semver：它在 10 字节包里就有
（semver 要 19 字节），而且它就是为能力协商准备的，跟已有的
`hasEnvAlertFlags = byteLength >= 15 && version >= 3` 是同一套写法。

关键时序问题：**连接就绪那一刻还没有状态包**，拿不到版本，而「时刻省略」帧又不能
无版本盲发。处理成**挂起 + 收口**：

```
enableNotify success → ensureSunTimesOnConnect()
                         ├─ 时刻已就绪 → 发完整帧（真时刻，老固件也安全）
                         └─ 时刻未就绪 → this._pendingClockSync = { deviceId }
                                          ↓
parseStatus()（第一个状态包，最坏 2 秒后）→ flushPendingClockSync(deviceId, version)
                                          ├─ version >= 4 → syncClockToButterfly()
                                          └─ version <  4 → 记一行日志，不发
```

超过 60 秒才回来的状态包不认（那已经不是"连接后的第一个包"，期间可能断连重连过）。

BIT7 侧天然兼容：老固件该位恒 0 → `nightAsleep` 恒 false → 徽章与说明行都不渲染。

> **顺手修掉的隐患**：语义版本原来只写在 `sdkconfig` 里，而 Kconfig 的 default 是
> `1.2.1`。一旦重新 reconfigure 或删掉 `sdkconfig`，上报版本就悄悄回退到 1.2.1，
> 而 build 计数器还在往上爬 —— OTA 日志里会出现"1.2.1 build 66"这种对不上的号。
> 现在版本也写进了 `sdkconfig.defaults`。

---

## 10. 验证状态（V45.2）

- 固件 `check_syntax.py`（真实编译参数 + `-Wall -Werror=all -Wextra`）：
  `papillon_sun_schedule.c` / `papillon_daynight.c` / `app_main.c` /
  `papillon_effects.c` 全部 **0 诊断**。
- 主机桩件仿真（真实 `papillon_sun_schedule.c` 在 macOS 上编译运行）4 个场景全绿：
  - **A**：整夜跑到 06:20 命中 SUNRISE，再跑到 18:40 命中 SUNSET。
  - **C**：窗口内重连重发 `0x23`，不再重播日出。
  - **D**：08:00 才配时刻，不会补放 06:20 的日出。
  - **E（新增）**：`00:00/00:00` 只校时钟不排日程；后续真实时刻正常生效；
    之后的时钟帧不会清掉已配时刻；`06:20/06:20` 仍被拒帧。
- 小程序 `node --check index.js` 通过。
- **真实构建已通过**：`bash scripts/build_v6_0_2.sh` → `version_code 67`，
  1.4.0，1377888 B，app 分区余 32%。`riscv32-esp-elf-nm` 确认
  `papillon_daynight_*` / `papillon_sun_schedule_*` 全部链接进 ELF。

---

## 11. 一起升的检查清单

固件与小程序必须同批发布，否则会出现"新小程序 + 老固件 → 半夜放日出"。

| 步骤 | 固件侧 | 小程序侧 |
|---|---|---|
| 1 | `PAPILLON_BLE_STATUS_VERSION` = 4 | `SUN_CLOCK_ONLY_STATUS_VERSION` = 4 |
| 2 | 语义版本 1.4.0（`sdkconfig` + `sdkconfig.defaults`） | — |
| 3 | `bash scripts/build_v6_0_2.sh` | 微信开发者工具上传 |
| 4 | 核对 `firmware_manifest.json`（`version_name` / `version_code`） | — |
| 5 | 合并 `docs/FIRMWARE_RELEASES.md` 里重复的版本条目 | — |
| 6 | 刷机后串口确认 `daynight phase=… clock=times/fresh` | 徽章可显示「夜间休眠」 |

**回滚**：只退小程序是安全的（老小程序不发 `00:00/00:00`）；只退**固件**不安全
—— 老固件 + 仍发省略帧的小程序会在 `00:00` 误触发。要么两端一起退，要么先把
小程序的 `SUN_CLOCK_ONLY_STATUS_VERSION` 提到一个还没发布的版本号。
