# PAPILLON Nest — 固件工程指引（AGENTS.md）

> 给在此目录工作的 AI 助手与工程师的本地规则。**动代码前先读完本文件。**
> 仓库级通用规则见 `../AI/AGENTS.md`（协作分工、四类资料、事实源优先级）。本文件只写
> papillon_nest 特有的部分；与之冲突时以本文件为准。

---

## 0. 项目快照

| 项 | 值 |
|---|---|
| MCU | ESP32-S3R8，`CONFIG_IDF_TARGET="esp32s3"`，8MB PSRAM |
| Flash | 16MB QSPI NOR；单一 `factory` app 分区（`0xF00000`） |
| 板卡 | ESP32-S3-Touch-LCD-1.85（V2），360×360 圆屏（ST77916 QSPI） |
| 框架 | ESP-IDF **v6.0.2** + LVGL 9.x（`managed_components/lvgl__lvgl`） |
| 语言 | **纯 C（C11）**。不引入 C++ |
| 规模 | `main/` 26 个 `.c` TU、约 2 万行 |
| 产品容量 | **9 只蝴蝶同时存在**（手册 §5.2/§5.9/§6.8）。传输分工见 §8.2 |

这是一个**固件**项目，不是桌面程序。时序、内存占用、引脚归属是一等约束。

配套固件 `../papillon-wing`（ESP32-C3 蝴蝶外设）：与本项目共用 BLE/ESP-NOW 协议，
并共用仓库根的 `../scripts/_idf_env.sh` 工具链引导脚本。改协议要两边同步。

---

## 1. 事实源与冲突处理

优先级从高到低：

1. **实测数据 / 用户确认** —— 真机现象、串口日志、示波器
2. `docs/FINAL/PAPILLON_Nest_V2.0_产品开发手册_定版_v2.md` —— 已冻结的产品规格。
   代码注释里引用的 `§4.1`、`§6.3`、`§14` 都指向它，**改行为前先查它**
3. `docs/PLAN/architecture_and_tasks_2026-09-18.md` —— 任务书、批次划分、硬门禁
4. **当前代码 + 构建配置** —— `sdkconfig.defaults`、`main/CMakeLists.txt`
5. `README.md` —— **只是原理图/接口分析文档，不是行为规格**。不要拿它当"当前功能说明"
6. `docs/ARCHIVE/` —— 历史资料，可能已过期

硬性要求：

- 未确认的信息必须写「待确认」，**不得写成已验证结论**。
- 资料冲突时：**记录矛盾 + 给修正建议**，不要静默选一个了事。
- 改行为前先判断：这是「手册规定」还是「当前实现的巧合」？后者改动要显式说明。

---

## 2. 分层与依赖方向（架构硬规则）

```text
L4 APP        app_main、nest_page_manager
L3 UI/WORLD   nest_ui、nest_music、nest_world_nature、nest_wifi_ui
L2 SERVICE    nest_effect、nest_radio、nest_audio_source、nest_season、
              nest_music_profile、nest_player
L1 DOMAIN     nest_page_state、nest_response、nest_device_store
L0 HAL        nest_i2c、nest_lcd、nest_touch、nest_audio、nest_sd、nest_rtc、
              nest_wifi、nest_wifi_prov、nest_ble_central、nest_espnow
```

依赖**只允许向下**（L3 → L2 → L1 → L0）。违反分层是缺陷，不是风格偏好。

四条最容易踩的：

1. **世界层不碰传输。** 世界的输出只能是 `butterfly_response_t`（L1 语义契约），
   由 `nest_effect_apply_response()` 翻译成硬件动作。世界层**不得**直接调
   `nest_radio_*`、BLE、ESP-NOW。
2. **BLE / ESP-NOW 回调里禁止调 LVGL。** 先写 device store，由 `nest_ui` 的定时器刷新。
3. **HAL 之间不得反向借用。** RTC / Codec 取 I2C 一律走 `nest_i2c`，**不要再 include
   `nest_lcd.h`**（T13 刚解掉这个反向依赖，别引回来）。
4. **音源所有权只归仲裁器。** 只有 `nest_audio_source.c` 可以调
   `nest_audio_start/write/stop`。`nest_player.c` 已**不** include `nest_audio.h` ——
   请保持，这样「解码任务绕过仲裁器」会直接编译失败，而不是在真机上静默。

自查手段（改完分层相关代码后跑一遍）：

```bash
cd main
# 1. 全模块的跨模块 include，人工核对有无向上依赖
grep -H '^#include "nest_' *.c
# 2. 三个具体禁令（都无输出 = 通过）
grep -nE 'nest_audio_(start|write|stop)' nest_player.c   # 应空：只能用 nest_audio_source_*
grep -n 'nest_lcd' nest_rtc.c nest_audio.c               # 应空：只能走 nest_i2c
grep -n 'nest_radio\|nest_ble_central' nest_world_*.c nest_ui.c   # 应空：世界层不碰传输
```

---

## 3. 模块清单（现状）

| 模块 | 层 | 职责 / 现状 |
|---|---|---|
| `app_main` | L4 | 唯一策略点。触摸事件分发、页面切换、Wi-Fi 状态轮询 |
| `nest_page_manager` | L4 | 页面切换与过渡上下文（`transition_context_t`） |
| `nest_page_state.h` | L1 | `nest_page_t`：`TIME / COSMOS / NATURE / MUSIC / RHYTHM` |
| `nest_response.h` | L1 | `butterfly_response_t` 跨世界语义契约 + source 枚举 |
| `nest_device_store` | L1 | 蝴蝶设备快照（容量 `CONFIG_PAPILLON_NEST_MAX_DEVICES`，原型 3 / 目标 9）；BLE 回调只写这里 |
| `nest_ui` | L3 | LVGL 全部界面：5 页 + 调色盘覆盖层 + boot 动画 + toast |
| `nest_music` | L3 | MUSIC 世界：曲目列表、播放控件 |
| `nest_world_nature` | L3 | NATURE 世界：360×360 粒子场（Layer A）+ 信息提示浮层（Layer D，T16）。私有 50ms 定时器，离屏暂停 |
| `nest_effect` | L2 | 把 `butterfly_response_t` 翻译成输出动作（含节流） |
| `nest_radio` | L2 | 传输统一出口：单蝶 BLE 单播 / 多蝶 ESP-NOW 广播（§8.2） |
| `nest_audio_source` | L2 | **音源仲裁器**，唯一持有 `s_owner` |
| `nest_season` | L2 | 纯算法：Meeus 太阳黄经 → 24 节气 / 72 候、连续插值、候名查询。**不含 ESP-IDF/LVGL** |
| `nest_season_table.h` | — | **生成物**（`scripts/gen_solar_term_table.py`），勿手改 |
| `nest_season_microseason_table.h` | — | **生成物**（`scripts/gen_microseason_table.py`），72 候名，勿手改 |
| `nest_music_profile` | L2 | 曲目元数据 |
| `nest_i2c` | L0 | 共享 I2C 总线（MAIN / TOUCH 两个实例） |
| `nest_lcd` / `nest_touch` | L0 | 屏与触摸。屏经 TCA9554 扩展 IO |
| `nest_audio` | L0 | I2S TX → ES8311 → PA。仅由仲裁器调用 |
| `nest_sd` | L0 | TF 卡挂载（SDMMC 1-bit） |
| `nest_player` | L2 | MP3/WAV 解码任务，经仲裁器取音频输出 |
| `nest_rtc` / `nest_wifi` / `nest_wifi_prov` | L0 | PCF85063；Wi-Fi 连接与配网 |
| `nest_wifi_ui` | L3 | 配网界面（含 LVGL） |
| `nest_ble_central` | L0 | 单蝶 BLE 链路（central + GATT 订阅） |
| `nest_espnow` | L0 | 多蝶 ESP-NOW 广播（无连接，不占 BLE 连接槽） |

**RHYTHM 仍是占位页**（等 H1 门禁）。`nest_beat`、`nest_pair`、`nest_saver`、
`nest_world_time/cosmos` 尚未创建，别在代码里假设它们存在。

---

## 4. 硬件事实与门禁

### 4.1 已确认

| 项 | 值 |
|---|---|
| I2C MAIN | `I2C_NUM_0`，SDA=GPIO11 / SCL=GPIO10，400kHz。挂 TCA9554(0x20)、PCF85063、ES8311(0x18) |
| I2C TOUCH | `I2C_NUM_1`，SDA=GPIO1 / SCL=GPIO3，400kHz。**独占**，只挂 CST816 |
| 触摸 | CST816，INT=GPIO4，reset 走 TCA9554 EXIO1；8ms 轮询 |
| LCD QSPI | D0–D3=GPIO46/45/42/41，CLK=GPIO40，CS=GPIO21，BL=GPIO5，reset 走 TCA9554 EXIO2 |
| RTC INT | GPIO9 |
| I2S | MCK=GPIO2，BCK=GPIO48，WS=GPIO38，DOUT=GPIO47，PA=GPIO15（使能后延时 40ms） |

**不要**把 RTC / 传感器挪到触摸总线上 —— 板子就是这么分的。

### 4.2 ⛔ H1 / H2 门禁（未闭合前禁止开工）

详见 `docs/PLAN/H1_H2_硬件门禁结论_2026-09-19.md`。

- **H1 —— 未闭合，硬门禁。** 原理图标注录音数据入 ESP32 的网络是 `NLI2S0DINNLIO47`，
  且 `IO39` 是 `MIC_SD` **使能脚而非数据脚**；但当前固件把 `IO47` 当**播放 DOUT**。
  两者不可能同时成立，必须实测裁定。判定动作：查 ES7210 pin11(SDOUT1) 网络标签；
  播 1kHz 正弦看 IO47 相对 BCK 有无跳变。
  → **T10（`nest_beat` + I2S RX）与 T11（RHYTHM）在裁定前禁止 Coding。**
- **H2 —— 已降级**为选型决策，不阻塞。默认 Standard I2S / 16kHz / 16bit / mono；
  `nest_beat` 只吃能量包络，将来切 TDM 也不用推翻边界定义。

因此 `nest_audio_source` 里请求 MIC 是 **编译期错误**（`sizeof(char[-1])` 守卫）。
**H1 裁定前不要拆掉这个守卫** —— 编译失败优于真机静默无声。

---

## 5. 构建与验证

### 5.1 完整构建

```bash
bash scripts/build_v6_0_2.sh          # 内部 source ../scripts/_idf_env.sh 后 idf.py build
```

`_idf_env.sh` 负责把 `IDF_PYTHON_ENV_PATH` 钉到真实存在的 venv（否则 IDE 注入的
Python shim 会让 IDF 去找不存在的 `idf6.0_py3.13_env` 并直接失败），并清掉
`PYTHONPATH` 污染。**不要**绕过它去手写 `source export.sh`。

构建后确认 `.bin` 真的生成、体积合理，不只看到 `Project build complete` 就收工。

### 5.2 单文件编译检查（完整构建被环境挡住时的替代手段）

从 `build/compile_commands.json` 取真实参数（去掉 `-o`、`-c` 与源文件），追加
`-Wall -Wextra -Werror -fsyntax-only` 逐个 TU 检查。这能验证语法与告警，
**但不能替代链接与 E2E 构建** —— 汇报时必须说清是哪一种。

> 若构建卡在最后 staging 阶段（`esptool elf2image` 参数不认 / `ldgen` 报
> `load_deprecated`），那是 Python 包版本问题，不是代码问题。处置见
> `docs/PLAN/T08_nature_2026-09-18.md` §4。

### 5.3 纯算法模块的宿主单测

`nest_season` 这类不依赖 ESP-IDF/LVGL 的模块**必须能在宿主机上测**：

```bash
cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
   scripts/test_nest_season.c main/nest_season.c -lm -o /tmp/t && /tmp/t

# 跨固件的协议编解码（0x0a-0x0d 带参命令）
cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
   scripts/test_nest_papillon_protocol.c main/nest_papillon_protocol.c -o /tmp/t2 && /tmp/t2
```

新增纯算法模块时请沿用这个模式（保持 TU 无 ESP-IDF 依赖），并在 `docs/PLAN/`
记录跑过的用例与结论。协议编解码是跨固件契约，不要只断言"返回了 7 字节"——
要像 `test_nest_papillon_protocol.c` 那样把接收侧解析器镜像进来做 round trip，
否则字节序错了照样能通过。

### 5.4 验收纪律

- 无法完整验证时，**明确写出「检查了什么、什么仍未验证」**，不要含糊成"已验证"。
- 真机相关改动（初始化顺序、时序、引脚）需烧录确认。构建通过 ≠ 硬件正确。
- 编译后检查新引入的 warning。

---

## 6. 编码规范

- 沿用 `nest_*` C 模块风格：**头文件薄、模块私有状态放 `.c`**。
- 静态分配优先。**RTOS 任务启动后不再 malloc**；需要缓冲则在初始化期用
  `heap_caps_malloc` 一次性分配并持有。
- 栈大小要算，不要猜；上线前用 `uxTaskGetStackHighWaterMark()` 校核。
- ⛔ **`app_main()` 调用链上禁止任何 KB 级局部数组**（`CONFIG_ESP_MAIN_TASK_STACK_SIZE=3584`，
  单位是**字节**）。2026-10-03 实测：`nest_mic_probe` 里一个 `char line[1536]` 的局部数组
  就把板子打进重启循环，探针一段输出都打不出来。同一个文件里已经因为"要把 3.4 KB 工作区
  挪上堆"而写过正确注释，转头又在同一文件里犯了同一个错 —— **凡超过几百字节的缓冲一律
  `heap_caps_malloc`，在初始化期分配一次并持有。**
- **禁止无超时阻塞**：不用 `portMAX_DELAY`，等锁/等队列一律给明确超时
  （现有代码统一 500ms）。卡死的任务往往表现为"没反应"，最难定位。
- 所有 ESP-IDF API 返回值必须检查（`esp_err_t`）。
- ISR 保持简短，用 `FromISR` 变体，把活丢给队列/任务。
- 日志用 `ESP_LOGI/W/E`，`TAG` 按模块命名 —— 串口日志是本项目第一诊断面。
- 硬件副作用（codec 上电、PA 开关、I2C 传输）**不要放在 LVGL 锁内**，也不要在
  LVGL 事件回调里同步做耗时操作（一次 codec 关断约 40ms，会明显卡顿）。

### 6.1 性能相关的构建配置（改动等同改行为）

`sdkconfig.defaults` 里这些项都带着注释理由，**不是为了好看，是被坑过**：

| 配置 | 为什么不能退 |
|---|---|
| `CONFIG_COMPILER_OPTIMIZATION_PERF=y` | LVGL 软件渲染，`-Og` 会让像素循环慢 2–4 倍，直接体现为触摸延迟 |
| `CONFIG_ESP32S3_DATA_CACHE_64KB=y` + `LINE_64B` | 4k 字形的 CJK 字库在 flash，缓存小则字形查询命中率下降 |
| `CONFIG_LV_DEF_REFR_PERIOD=10` | 10ms 才能让按键在下一帧就出现，而不是最多晚 33ms |
| `CONFIG_ESP_MAIN_TASK_AFFINITY_CPU1=y` | 主任务钉到核 1，避免与 Wi-Fi/BLE 抢核 0 |
| `CONFIG_FREERTOS_HZ=1000` | 1ms tick；改小会破坏既有的超时与节流粒度 |
| `CONFIG_SPIRAM_MODE_OCT=y` / `SPEED_80M` | 板载 PSRAM 是八线 80MHz |

调这些值之前先在真机上量触摸延迟，不要凭感觉"优化"。

---

## 7. 生成物与资源（禁止手改）

`main/assets/*.c`、`main/nest_season_table.h`、`main/nest_season_microseason_table.h`
都是**生成物**。

| 目标 | 做法 |
|---|---|
| 中文字库 `nest_font_16.c` | 改 `scripts/nest_font_16_symbols.txt` → 跑 `bash scripts/gen_nest_font_16.sh`。工具版本已固定 `lv_font_conv@1.5.3`，换版本会整体改变输出 |
| 节气/候表 `nest_season_table.h` | 跑 `scripts/gen_solar_term_table.py` |
| 72 候名 `nest_season_microseason_table.h` | 改 `scripts/microseason_72.txt` → 跑 `python3 scripts/gen_microseason_table.py` |
| 调色盘 `color_palette.c` | 跑 `scripts/gen_color_palette.py` |
| 缺字审计 | `python3 scripts/audit_font_glyphs.py`（`--fix` 追加缺字到字集文件） |

新增文案涉及生僻字时，**先跑审计再生成字库**，否则真机上会渲染成空白方块。
`gen_nest_font_16.sh` 里的 `--lv-include lvgl.h` 不能省（本工程未定义
`LV_LVGL_H_INCLUDE_SIMPLE`，省略会生成编译不过的 include 分支）。

### ⚠ 候索引的起点差（改候名相关代码前必读）

两张表对「一年从哪开始」的约定不同：

- `nest_season` 的 `microseason`（0–71）以**小寒初候**为 0（节气表第一个黄经 285°）。
- `scripts/microseason_72.txt` 的行号以**立春初候**为 1（传统七十二候顺序）。

**相差 6 个索引**，直接把行号当索引用会把「大寒三候·水泽腹坚」显示成
「小寒三候」。换算只发生在 `scripts/gen_microseason_table.py` 里，它会在换算前
逐组核对节气名与 `nest_season` 的顺序并校验字库覆盖；**不要手工换算**，改数据
文件后重跑生成脚本即可。

---

## 8. 协议与联动

- 改命令字节、包结构、状态解码 → **同步更新** `README.md` 与相关文档，并同步
  `../papillon-wing` 对应实现。

### 8.1 目标容量：**9 只蝴蝶**

产品终态是 9 只蝴蝶同时存在（手册 §5.2 星系形成、§5.9「一个主注意力 + 八个背景生命」、
§6.8、§8.5 编号 `01–09`）。

⚠ **`CONFIG_PAPILLON_NEST_MAX_DEVICES=3` 与 `CONFIG_BT_NIMBLE_MAX_CONNECTIONS=4`
是原型阶段的取值，不是目标值。** 别把它们当作设计容量去推导结论。
设备表容量（`MAX_DEVICES`）终态要扩到 9。

### 8.2 传输分工：多蝶为什么必须走 ESP-NOW

手册 §8.4 已冻结分工：

```text
1 只   → BLE Unicast
2–9 只 → ESP-NOW Broadcast（无连接）
```

这不是风格偏好，是被 **ESP32-S3 的连接数上限**逼出来的：

| 限制 | S3 上的值 | 依据 |
|---|---|---|
| NimBLE 主机并发连接 | **最大 9** | `BT_NIMBLE_MAX_CONNECTIONS` 的 `range 1 9`。S3 **没有**定义 `SOC_ESP_NIMBLE_CONTROLLER`（只有 c2/c5/c61/h2/c6 有），拿不到那条 `range 1 70` |
| 控制器 BLE 活动实例 | **最大 10**（默认 6） | `BT_CTRL_BLE_MAX_ACT`，`range 1 10`。**连接、扫描、adv 都占实例**，每个 828 字节 |

所以「9 只蝴蝶全用 BLE 连接」= 9 连接 + 1 扫描 = **10，正好顶到控制器天花板**，
且没给手机 GATT 留位置 —— 这条路不成立。ESP-NOW 广播不占连接槽，是唯一可行解。

推论：终态下 BLE 连接需求反而**降到** 1（单蝶）+ 1（手机）= 2。

### 8.3 实现现状与边界

`nest_radio` 是统一出口（手册 §5.15 明令：页面层不得直接操作 BLE / ESP-NOW）：

- `nest_radio_send_current_*` —— 当前是**双发**：ESP-NOW 就绪时先广播一次（返回值忽略），
  再走 BLE 单播给 current 设备。**这是过渡形态，不是终态语义**，改它之前先读手册 §8.4。
- `nest_radio_broadcast_*` —— 纯 ESP-NOW 广播，即多蝶路径。
- `nest_espnow` 目前只有 `simple / brightness / color / music_energy / wave` 几种
  广播帧（`NEST_ESPNOW_MAX_PAYLOAD=16`），**还没有按蝶寻址与编号**；
  手册 §8.5 的编号属于 RHYTHM 的连接管理状态，尚未落地。

### 8.4 BLE 角色与链路

- **BLE 是多角色并存**，`sdkconfig.defaults` 把四个角色全部显式钉住
  （CENTRAL / OBSERVER / PERIPHERAL / BROADCASTER）。用途划分：
  central 连蝴蝶、peripheral + broadcaster 做配网 GATT server、observer 供扫描。
  别删这些 pin —— 注释里写了原因：NimBLE 默认值一变就会静默失去 GATT server 能力。
- **链路操作是串行的**：`nest_ble_central.c` 用 `s_connecting` / `s_scanning` 互斥，
  同一时刻只允许一个连接或扫描流程；可同时持有的连接数由设备表容量
  （`nest_device_store_connection_count() < MAX_DEVICES`）约束，每个设备各带 `conn_handle`。

### 8.5 协议债务

蝴蝶协议尚不能承载 `breath` / `flow` / `spread` / `group_sync`，所以 NATURE 目前只下发
颜色且**不动亮度**（见 `docs/PLAN/T08` 遗留项 G15）。在协议扩展前不要"顺手"把亮度
写进 NATURE 通道。多蝶群组语义同样要等这套扩展。

**status 包版本不同步（T15 发现，P2，暂不修）**：蝴蝶侧 `PAPILLON_BLE_STATUS_VERSION`
已是 **v4 / 20 字节**（`papillon-wing/main/papillon_ble.c:202`，多出 `wifi_status` /
固件 semver / `battery_percent`），本侧仍钉 `NEST_PAPILLON_STATUS_VERSION 3` 且
`STATUS_PACKET_LEN` 为 15，于是 v4 包被 `nest_papillon_decode_status()` 拒掉，
`has_status` 恒为 false（双重拦截：缓冲区不足 + 版本不等，见 `nest_ble_central.c:369`）。

影响面已核实：只在 UI（`nest_ui.c` 那行 MAC 后缀与读数），**不影响连接与命令**——
`nest_radio_current_ready()` 判的是 `device->state`，由连接事件驱动，与状态包无关；
而按手册 §4.1「TIME 只负责时间」，那行显示本就违反冻结条款、待随页面迁移删除。
**因此暂不修**；将来要用到电量 / 固件版本时，必须先把包长放到 20 并同时接受
v3/v4 两种 `version`。`scripts/test_nest_papillon_protocol.c` 有一条用例在演示它。

---

## 9. 文档与提交纪律

- **不擅自提交、推送、合并、打标签** —— 除非用户明确要求。
- 每完成一个任务，在 `docs/PLAN/T<NN>_<slug>_<日期>.md` 写施工记录：
  决策与理由、改动文件清单、验证方式与结果、遗留项。图放 `docs/PLAN/assets/`。
- 提交前 `git checkout -- dependencies.lock` —— 借用环境产生的版本降级是噪声，
  不要跟着提交。
- 提交信息用 `feat(nest):` / `fix(nest):` / `docs(plan):` / `refactor(nest):` 前缀。
- 作者身份须为 `HuHonglin <344712093@qq.com>`；本机 git 默认会取 hostname
  生成错误身份，提交后核对 `git log -1 --format="%an <%ae>"`。
- **git 锁竞争的真实成因是沙箱，不是外部 IDE**（2026-09-20 实测订正）：沙箱内执行
  **任何** git 命令——包括只读的 `git status`——都会在 `.git/` 留下 `index.lock`。
  git 刷新索引后要 unlink 掉自己的锁，这个 unlink 被沙箱拒绝：
  `warning: unable to unlink '.git/index.lock': Operation not permitted`。
  规避：把 git 读写整段放进**同一个关沙箱脚本**里一次跑完（输出里出现
  `⚠️ Sandbox bypassed` 才算真的关掉，没打印就是没生效）。
  详见 skill `git-lock-and-github-push`。

---

## 10. 安全与卫生

- 不提交密钥、Wi-Fi 密码、本地偏好、构建产物。
- **Wi-Fi 凭据只写 `main/wifi_config_local.h`**（已 gitignore）。真正生效的宏是
  `main/wifi_config.h` 里的 `PAPILLON_WIFI_*`，可被那个本地头覆盖。
  `sdkconfig` / `sdkconfig.defaults` 里**不该**出现 SSID 或密码：历史上
  `Kconfig.projbuild` 定义过一组同义的 `PAPILLON_NEST_WIFI_*` 项，在 `main/` 源码里
  零引用（G-J），已于 T15 删除——填它们既不生效，又有跟随 `sdkconfig` 泄露的风险。
- `components/lvgl/` 视为第三方 vendored 代码，**不要编辑**；确需改动请显式说明。
- 不做与任务无关的重构。改动尽量小且局限在正在处理的模块内。
- 不改 `sdkconfig.defaults` 里与硬件/构建故事相关的项，除非任务明确要求。
- UI 设计护栏见 `../AI/AGENTS.md` §5.1：避免通用 AI 视觉，标题层级清楚，
  不把说明文案泄漏进主操作 UI，多设备界面不自动切换用户选中的设备。
