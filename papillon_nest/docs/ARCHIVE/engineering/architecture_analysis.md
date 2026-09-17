# PAPILLON Nest · 软件架构分析

> 角色：架构师（高见远）｜团队：software-papillon-nest｜主理人：齐活林
> 上游客商契约：`docs/engineering/screen_contract.md`（产品经理许清楚，255 行，带行号级证据）
> 输入基线：`PAPILLON_Nest_V2.0.1_..._FROZEN.md`、`PAPILLON_Nest_计划工作_V1.9.md`、`PAPILLON_Nest_完整对话记录_V1.8.5.md`、`README.md`、`AGENTS.md`、`main/*.c/.h`、`docs/ESP32-S3-Touch-LCD-1.85C_HW_interface_analysis.md`、`docs/phase4_ble_provisioning.md`
> 工程事实：ESP-IDF v6.0.2｜ESP32-S3R8（双核 LX7 @240 MHz / 8 MB PSRAM / 16 MB Flash）｜LVGL 9.2.2（managed component）｜纯 C（`AGENTS.md:60` 禁 C++）
>
> 本文所有架构断言均带 **文件路径:行号** 证据。结论先给，理由后置。

---

## 0. 一句话结论

| 结论 | 内容 |
|---|---|
| 当前分层层级 | **两层半**：`app_main`（手势+页面+业务分发）→ `nest_lcd`（HAL + I2C 总线所有者 + LVGL 宿主 + 面板驱动）→ 各 `nest_*` 设备模块。**缺少 domain/core 层与 service 层** |
| 最严重的分层越界 | ① `app_main.c:134-267` 同时承担 Gesture Manager + Page Manager + 业务命令分发；② `nest_lcd.c:591-644` 让「显示屏驱动」成为 RTC/ES8311 的 I2C 总线所有者（跨职责）；③ `nest_ble_central.c:326,389` 从 BLE 回调直接调 `nest_ui_on_device_updated()`，**违反** `README.md:114-116` 明写的「BLE 回调不碰 LVGL」约定 |
| 必须重写的模块（**Q2=B 定案后：4 → 3**） | `nest_ui.c`（拆 Page Manager + 世界视觉）、`app_main.c`（抽出 Gesture/Page Manager）、`nest_device_store.c`（DeviceRecord 基础改造；**3→9 槽部分随多蝶后置**，见 §14）。<br>~~`nest_music.c`（播放器 UI → Listening Field）~~ → **本期不改**（**Q2=B 定案**：屏 4 保留原生 LVGL 播放器，仅频谱数据换真实能量 R19；见 §14） |
| 纯接线即可的模块 | `nest_audio.c`（ES8311 已出声，仅缺 I2C 互斥与 PA 时序回归）、`nest_rtc.c`/`nest_time.c`（链路已通，仅缺 I2C 互斥） |
| 新增模块 | `nest_domain.h`、`nest_page_manager`、`nest_gesture`、`nest_saver`、`nest_audio_source`、`nest_effect`、`nest_radio`、`nest_pair`、`nest_diag`、`nest_world_nature`、`nest_beat`（**本期实现**）、`nest_world_rhythm`（**本期新建**）— **Q3 已反转为 A，见 §15** |
| 主要不可行点 | 见 §9「工程不可行点」：契约 R03 把**触摸**列为 GPIO10/11 共享总线成员，与代码事实不符（触摸走独立总线 `I2C_NUM_1`）。已给替代方案 |

---

## 1. 现状架构实描

### 1.1 模块职责（一句话）

| 模块 | 一句话职责 | 证据 |
|---|---|---|
| `app_main.c` | 启动编排 + 触摸事件总线 + **手势识别分发 + 页面路由 + 业务命令发送** + 5 s 状态轮询 | `app_main.c:309-411`、`:134-267` |
| `nest_lcd.c` | ST77916 QSPI 面板驱动 + 背光 LEDC + LVGL 移植与任务 + **共享 I2C0 总线所有者**（TCA9554 / RTC / ES8311 均借道） | `:26-49`、`:480-535`、`:591-644` |
| `nest_touch.c` | CST816 触摸采样（独立 I2C1）+ 手势分类（swipe/tap）→ 事件结构 | `:14-19`、`:166-184`、`:287-388` |
| `nest_ui.c` | 4 页 UI 全部视觉 + 命中测试 + toast + 启动动画 + 时钟/行星/调色盘 | `:83-129`、`:508-688`、`:1175-1278` |
| `nest_music.c` | 第 4 页 = LVGL music demo 移植（频谱环/封面/进度条） | `:1-14`、`:30-116` |
| `nest_player.c` | 播放状态机 + MP3/WAV 解码任务 + 律动同步任务 | `:500-571`、`:590-617`、`:623-657` |
| `nest_audio.c` | ES8311 DAC + I2S TX + PA(GPIO15) 音频输出 | `:1-13`、`:358-484` |
| `nest_sd.c` | TF 卡 1-bit SDMMC 挂载 + 根目录音频文件扫描 | `:124-169` |
| `nest_device_store.c` | 蝴蝶设备表（最多 3）+ 状态缓存 | `nest_device_store.h:13-15` |
| `nest_ble_central.c` | NimBLE central：扫描/连接/发现/订阅/状态解码；peripheral 由 prov 注册 | `:437-466` |
| `nest_espnow.c` | ESP-NOW 广播（`50 4E 01` 帧头）+ 18 帧突发任务 | `:99`、`nest_espnow.h:12-25` |
| `nest_papillon_protocol.c` | 命令/状态包编解码（含行星 `0E~16`） | `nest_papillon_protocol.h:22-68` |
| `nest_rtc.c` | PCF85063 读写（**借道 nest_lcd 的 I2C**） | `:41,63,112` |
| `nest_time.c` | 系统时区 + RTC 恢复 + SNTP 校时回写 RTC | `:78-111` |
| `nest_wifi.c` | STA 五态状态机 + NVS 凭据 + 阻塞扫描 | `nest_wifi.h:22-28,35-68` |
| `nest_wifi_ui.c` | 屏上配网覆盖层（AP 列表 + 键盘）；覆盖层打开时**吞掉全部触摸** | `:774-828`、`:962-965` |
| `nest_wifi_prov.c` | BLE 配网 GATT（`9f7d0010~0013`）+ 按需广播 | `nest_wifi_prov.h:50-70`、`phase4_ble_provisioning.md:30-39` |
| `nest_font_16_loader.c` | 中文 4k 字库独立 TU 加载 | `:1-8` |

### 1.2 真实依赖关系图（边方向与代码一致）

```mermaid
graph TD
    subgraph APP["应用编排层"]
        APPMAIN["app_main.c\n手势分发+页面路由+业务命令"]
    end

    subgraph UIL["UI 层"]
        UI["nest_ui.c"]
        MUSIC["nest_music.c"]
        WFUI["nest_wifi_ui.c"]
    end

    subgraph SVC["服务/业务（现状：散落）"]
        PLAYER["nest_player.c"]
        ESPNOW["nest_espnow.c"]
        PROV["nest_wifi_prov.c"]
    end

    subgraph HAL["HAL / 设备层"]
        LCD["nest_lcd.c\n面板+LVGL+SHARED-I2C0"]
        TOUCH["nest_touch.c\nI2C1"]
        AUDIO["nest_audio.c"]
        SD["nest_sd.c"]
        RTC["nest_rtc.c"]
        TIME["nest_time.c"]
        WIFI["nest_wifi.c"]
        BLE["nest_ble_central.c"]
        STORE["nest_device_store.c"]
        PROTO["nest_papillon_protocol.c"]
    end

    APPMAIN --> UI
    APPMAIN --> TOUCH
    APPMAIN --> BLE
    APPMAIN --> WIFI
    APPMAIN --> PROV
    APPMAIN --> WFUI
    APPMAIN --> ESPNOW
    APPMAIN --> PLAYER
    APPMAIN --> TIME
    APPMAIN --> AUDIO
    APPMAIN --> SD
    APPMAIN --> STORE

    UI --> MUSIC
    UI --> LCD
    UI --> TIME
    UI --> STORE
    MUSIC --> PLAYER
    MUSIC --> LCD
    WFUI --> WIFI
    WFUI --> PROV
    WFUI --> LCD

    PLAYER --> SD
    PLAYER --> AUDIO
    PLAYER --> ESPNOW
    ESPNOW --> PROTO
    PROV --> WIFI
    PROV --> WFUI
    PROV --> BLE

    AUDIO -.借道 I2C.-> LCD
    RTC -.借道 I2C.-> LCD
    TOUCH --> LCD
    TIME --> RTC
    BLE --> STORE
    BLE --> UI
    BLE --> PROV
    BLE --> PROTO
    STORE --> PROTO
```

**图中与「理想单向分层」冲突的边（重点）：**

| 边 | 方向问题 | 证据 |
|---|---|---|
| `BLE → UI` | 传输层反向依赖 UI 层（`nest_ble_central.c` 调 `nest_ui_on_device_updated`） | `nest_ble_central.c:326`、`:389` |
| `AUDIO → LCD`、`RTC → LCD` | 设备驱动反向依赖「显示屏驱动」（借道其 I2C 访问函数） | `nest_audio.c:120,125`、`nest_rtc.c:41,63,112` |
| `APPMAIN → 几乎全部` | 编排层直接握有所有业务命令（无 Effect/Radio/Page 中间层） | `app_main.c:69-132`、`:134-267` |
| `PROV ↔ WFUI`（双向） | `WFUI → PROV`（`nest_wifi_ui.c:1010,1027`）与 `PROV → WFUI`（`phase4_ble_provisioning.md:97,162`，`apply_pending_credentials()` 调 `nest_wifi_ui_close()`）形成环 | 见上 |

### 1.3 分层越界的证实（逐条给行号）

**越界 1：`app_main.c` 兼任 Gesture Manager + Page Manager（证实）**

- 手势→页面的映射全部硬编码在 `app_main.c:223-255`（左右滑 `nest_ui_next_page`、上下滑切效果/切歌）；
- 页面→控件→业务命令的映射全部在 `app_main.c:190-219`（MUSIC 控件、EFFECT/COLOR 控件、ENV 的 Wi-Fi 入口）；
- 命令发送（ESP-NOW + BLE + toast）在 `app_main.c:69-132`。
- 页面本身的状态却存在 `nest_ui.c`（`s_ui.page`，`nest_ui.c:122`）。→ **页面状态被两个模块共同拥有**，这是分层的直接证据缺陷。

**越界 2：`nest_lcd.c` 是「显示屏驱动」却承担共享 I2C 总线所有者（证实）**

- `nest_lcd.c:591-644` 暴露 `nest_lcd_i2c_write_reg/read_reg`，RTC（`nest_rtc.c:41`）与 ES8311（`nest_audio.c:120`）都借道；
- 每次调用都 `i2c_master_bus_add_device()` + `i2c_master_bus_rm_device()`（`nest_lcd.c:603,617,636,639`），**句柄生命周期与应用级互斥完全缺失**。

**越界 3：BLE 回调直接进 UI（证实，且违反自定约定）**

- `nest_ble_central.c:326`（`BLE_GAP_EVENT_DISC`）与 `:389`（`BLE_GAP_EVENT_NOTIFY_RX`）直接调 `nest_ui_on_device_updated()`；
- 该函数内部 `nest_lcd_lock(1000)` 并写 LVGL label（`nest_ui.c:1115-1122`）。
- 而 `README.md:114-116` 与 `AGENTS.md:62-63` 明写「BLE callbacks must not call LVGL directly」。→ 约定与代码不一致，且它在 NimBLE host 任务上持 LVGL 锁，会 stall 蓝牙时序。

**越界 4：HOLD 全套未实现（证实）**

- `nest_touch.h:23` 已能上报 `NEST_TOUCH_EVENT_LONG_PRESS`，但 `app_main.c:257-262` 把它与 `SINGLE_CLICK`/`DOUBLE_CLICK` 合并处理为「刷新快照」，**无 HoldStage 推进入口**。
- 现有长按阈值 `NEST_TOUCH_LONG_PRESS_MS=700`（`app_main.c:33`）与设计 1s/3s/5s 不同层（契约交叉矩阵差距 2，`screen_contract.md:170`）。

**越界 5：SWIPE 是整页瞬时切换（证实）**

- `app_main.c:223-235` → `nest_ui_next_page(±1)` → `nest_ui.c:1159-1173` → `set_page_visible_locked()`（`nest_ui.c:381-396`，直接 `LV_OBJ_FLAG_HIDDEN` 切换）。**无进度、无速度、无反向、无中断**。

---

## 2. 目标架构

### 2.1 分层与单向依赖方向

```mermaid
graph TD
    APP["L4 app\napp_main.c（仅编排/装配，不含业务判断）"]
    UI["L3 ui\nnest_ui / nest_world_* / nest_overlay_color / nest_music(Listening Field)"]
    SVC["L2 service\nnest_page_manager / nest_gesture / nest_saver / nest_audio_source /\nnest_effect / nest_radio / nest_pair / nest_diag / nest_beat(占位)"]
    DOM["L1 domain/core\nnest_domain.h（纯数据，无 ESP-IDF / 无 LVGL）"]
    HAL["L0 hal\lnest_lcd / nest_touch / nest_audio / nest_sd / nest_rtc /\nnest_time / nest_wifi / nest_wifi_prov / nest_espnow /\nnest_ble_central / nest_device_store"]

    APP --> SVC
    APP --> UI
    UI --> DOM
    UI --> HAL
    SVC --> DOM
    SVC --> HAL
    HAL --> DOM
```

**强制方向规则（写进 coding_plan 共享知识）：**
1. `nest_domain.h` **不得** include 任何 `esp_*` / `lvgl.h` / `host/*`（保持可单测、可跨工程复用）。
2. `hal` **不得** include 任何 `nest_ui*` / `nest_page_manager*` / `nest_gesture*`。
   - 现状违反者 `nest_ble_central.c:18`（`#include "nest_ui.h"`）+ `:326,389` 必须删除。
3. `ui` **不得**调用 `service` 的写操作（只读 `nest_page_manager_get()` / 领域查询）；视觉刷新一律走 `lv_timer`。
4. `service` **不得**调用 `ui`。跨层通知改为「置状态 + LVGL 定时器自取」（沿用 `nest_device_store` 既有模式）。
5. I2C 总线所有权从 `nest_lcd` 上收到 **HAL 内部的 `nest_i2c` 极薄总线模块**（见 §6.4），RTC/ES8311 不再依赖 `nest_lcd`。

### 2.2 模块清单（对齐 V1.9 §10 的 12 个模块）

| V1.9 §10 模块 | 判定 | 现状对应 | 目标文件 |
|---|---|---|---|
| Page Manager | **需改造** | 散落于 `app_main.c:134-267` + `nest_ui.c:1141-1173`（`s_ui.page`） | `main/nest_page_manager.c/.h` |
| Gesture Manager | **需改造** | `app_main.c:134-267` + `nest_touch.c`（分类保留） | `main/nest_gesture.c/.h` |
| Global Saver | **新建** | 无 | `main/nest_saver.c/.h` |
| Audio Source Manager | **新建** | 无（SD/MIC 互斥尚无所有者） | `main/nest_audio_source.c/.h` |
| Nest Audio | **已有** | `nest_audio.c` | 保持（仅加 I2C 互斥） |
| Beat Engine | **新建（本期实现）** | 无（**Q3 反转为 A**，见 §15） | `main/nest_beat.c/.h`（**实现**；批次 7） |
| Radio Manager | **新建** | `nest_espnow.c`（广播）+ BLE 命令写（散落 `app_main.c:69-132`） | `main/nest_radio.c/.h`（汇聚 broadcast / unicast） |
| Pair Manager | **新建** | 无（槽分配隐含在 device_store） | `main/nest_pair.c/.h` |
| Device Store | **需改造** | `nest_device_store.c`（3 槽） | 改造（9 槽 + `device_record_t` + Slot Allocator） |
| BLE Manager | **已有** | `nest_ble_central.c` + `nest_wifi_prov.c` | 保持（移除 `nest_ui` 依赖） |
| Effect Manager | **新建** | 效果命令硬编码于 `nest_ui.c:139-149` + `app_main.c:69-87` | `main/nest_effect.c/.h` |
| Telemetry / Diagnostics | **新建** | 无（当前只有散落 `ESP_LOGI`） | `main/nest_diag.c/.h` |

**世界屏视觉模块（契约 §3 要求的 5 世界，不属于 V1.9 的 12 模块但必须落位）：**

| 世界 | 判定 | 现状 | 目标文件 |
|---|---|---|---|
| 1 TIME（Presence） | **改名 + 内容收口** | `NEST_UI_PAGE_ENV`（`nest_ui.h:13`），时钟/温湿度在 `nest_ui.c:508-587` | `main/nest_world_time.c/.h` |
| 2 COSMOS（Explore） | **收窄：单蝶 + 行星选择 + 星空视觉（R28）**（**非**交互语义重做） | 行星选择器 `nest_ui.c:604-615,1202-1264` | `main/nest_world_cosmos.c/.h` |
| 3 NATURE（Living） | **新建** | 无 | `main/nest_world_nature.c/.h` |
| 4 MUSIC（Listening） | **本期不改（Q2=B）** | `nest_music.c` 播放器 UI（**保留**） | **不重写**；仅频谱数据换真实能量（R19 升 P1），播放链路（`nest_player`/`nest_audio`/`nest_sd`）保留 |
| 5 RHYTHM（Resonance） | **新建（本期做）** | 无 | `main/nest_world_rhythm.c/.h`（**Q3 反转为 A**，批次 7，见 §15） |
| — COLOR（现第 3 页） | **降级为跨屏浮层** | `NEST_UI_PAGE_COLOR`（`nest_ui.h:15`） | `main/nest_overlay_color.c/.h`（Q5=A） |

---

## 3. 差距矩阵（本文核心）

一行一个目标模块。`R 编号` 列对应契约需求池（`screen_contract.md:196-220`）。

| 目标模块 | 现状 | 差距 | 依赖 R | 风险 | 处理动作 |
|---|---|---|---|---|---|
| `nest_domain.h` | 不存在（结构散在注释/设计文档 C++ 里） | 19 个 `_t` 全部转 C 并集中 | R05,R08,R09,R10,R11,R14 | 低 | **新建**（§4 已给全字段） |
| `nest_page_manager` | 页面状态在 `nest_ui.c:122`，路由在 `app_main.c:223-235` | 无独立页面状态机；无转场；无 page_state | R08,R09,R10,R11 | 中 | **新建**，`nest_ui` 改为渲染订阅者 |
| `nest_gesture` | 硬编码于 `app_main.c:134-267` | 无 HoldStage；无覆盖层通用仲裁；无 Attention 优先级 | R05,R08,R09 | 中 | **新建**，`app_main` 只留装配 |
| `nest_saver` | 无 | 5 min 无触摸 → 降亮/停高频动画 | R12 | 低 | **新建**（LVGL 定时器实现，不开任务） |
| `nest_audio_source` | 无 | SD/MIC 唯一所有者 + 互斥 | R12,R16 | 中（MIC 未接线） | **新建**，本期仅 `AUDIO_OFF/AUDIO_SD` 落地 |
| `nest_effect` | `nest_ui.c:139-149` 环形图 + `app_main.c:69-87` 发送 | EffectCommand 模型缺失；语义→字节映射分散 | R15,R19,R20 | 中 | **新建**，行星 `0E~16` 保留为下发手段 |
| `nest_radio` | `nest_espnow.c`（广播已通）+ BLE 写散落 | 无 unicast / Identify；无统一「谁下发」 | R13,R15,R20 | 中 | **新建**（广播先包，unicast 后置） |
| `nest_pair` | 无（`MAX_DEVICES=3`，无 Slot Allocator） | 8 条 Slot 规则缺失；无 `pair_session_t` | R13,R14 | 中高 | **新建**（Q3 不影响，本期可先做 NVS+slot） |
| `nest_device_store` | 3 槽固定数组；`nest_device_store.h:28-47` | 3→9；`device_record_t`；family_color/capabilities | R01,R13,R14 | 中 | **改造** |
| `nest_ble_central` | 功能可用；从回调直接进 UI | 删 `nest_ui` 依赖；`MAX_DEVICES` 3→9；加 unicast | R01,R13,R15 | 中 | **改造**（接线级为主） |
| `nest_saver`/`nest_diag` | 无 | 堆/运行时长/丢包诊断 | R23 | 低 | **新建**（薄） |
| `nest_world_time` | `nest_ui.c:508-587` | 改名收口；温湿度降级（Q1=B） | R06,R07 | 低 | **改造**（几何基线直接复用） |
| `nest_world_cosmos` | 行星选择器 `nest_ui.c:1202-1264` | **单蝶 + 行星选择收口 + 星空视觉（R28）**；Tap=Attention（不每次全体响应） | R28,R09,R10 | 中 | **改造 / 收窄**（**非**交互语义重做） |
| `nest_world_nature` | 无（现第 3 页是 COLOR） | 节气→氛围；`SHOW don't TELL`；非按钮化 | R07,R17 | 中 | **新建** |
| `nest_music`（Listening Field） | LVGL demo 播放器 UI | 设计目标 Listening Field **后置**（Q2=B：保留原生播放器）；仅**频谱数据**需换真实能量（R19） | ~~R18~~,R19,Q2 | 中 | **本期不改**（Q2=B 定案，见 §14）；仅**频谱数据**由 demo 假数据换成真实 PCM RMS（R19 **升 P1**，批次 4）。播放链路（`nest_player`/`nest_audio`/`nest_sd`）保留 |
| `nest_overlay_color` | `NEST_UI_PAGE_COLOR` 占第 3 个世界位 | 移出世界序列，降级为跨屏浮层 | Q5,R05 | 中（命中逻辑要迁移） | **改造** |
| `nest_beat` | 无 | 音频分析 + BeatFrame（`计划工作_V1.9:316-328`）；起音检测 | R16,Q3 | 高（须 ES7210 接线，C8） | **新建实现**，排入**批次 7**（**Q3 反转为 A**，见 §15） |
| `nest_i2c`（极薄总线模块） | 「锁」不存在；总线所有权在 `nest_lcd` | 应用级互斥 + 句柄缓存 | R03,R04 | 中高 | **新建**（§6.4 方案） |

---

## 4. C 数据模型设计（C++ → C 全量转换）

> 全部落于 **`main/nest_domain.h`**。硬约束：只 include `<stdbool.h> <stdint.h>`，**不 include 任何 `esp_*` / `lvgl.h` / `host/*`**（保证 domain 可单测）。
> 转换规则（契约裁决 #12，`screen_contract.md:47`）：`enum` → `typedef enum { … } xxx_t;`；`struct` → `typedef struct { … } xxx_t;`；`const T& ctx` → `const xxx_t *ctx`。

### 4.1 页面 / 生命关系

```c
/* 5 个世界 + 控制浮层不占世界位（Q5=A）。rhythm 本期占位。 */
typedef enum {
    PAGE_WORLD_TIME   = 0,   /* Presence */
    PAGE_WORLD_COSMOS = 1,   /* Explore  */
    PAGE_WORLD_NATURE = 2,   /* Living   */
    PAGE_WORLD_MUSIC  = 3,   /* Listening*/
    PAGE_WORLD_RHYTHM = 4,   /* Resonance (占位) */
    PAGE_WORLD_COUNT  = 5,
} page_id_t;

typedef enum {
    LIFE_MODE_EMPTY = 0,   /* 0 只：Nest 自身响应 */
    LIFE_MODE_SOLO  = 1,   /* 1 只：自我回应 */
    LIFE_MODE_DUET  = 2,   /* 2 只：彼此回应 */
    LIFE_MODE_TRIAD = 3,   /* 3 只：三点空间场 */
    LIFE_MODE_SWARM = 4,   /* 4–8 只：影响场 */
    LIFE_MODE_UNITY = 5,   /* 9 只：整体共振 */
    LIFE_MODE_COUNT = 6,
} life_mode_t;

life_mode_t life_mode_from_count(uint8_t connected_count);
```

### 4.2 转场（契约差距 1）

```c
typedef enum {
    TRANSITION_DRIFT = 0,    /* TIME  → COSMOS */
    TRANSITION_GROW,         /* COSMOS→ NATURE */
    TRANSITION_FLOW,         /* NATURE→ MUSIC  */
    TRANSITION_RESONATE,     /* MUSIC → RHYTHM */
    TRANSITION_CONTRACT,     /* RHYTHM→ MUSIC  */
    TRANSITION_FADE,         /* MUSIC → NATURE */
    TRANSITION_SETTLE,       /* COSMOS→ TIME   */
    TRANSITION_TYPE_COUNT,
} transition_type_t;

typedef enum {
    SWIPE_DIR_NONE = 0,
    SWIPE_DIR_LEFT, SWIPE_DIR_RIGHT, SWIPE_DIR_UP, SWIPE_DIR_DOWN,
} swipe_direction_t;

typedef struct {
    page_id_t          from_page;
    page_id_t          to_page;
    swipe_direction_t  direction;
    float              progress;      /* 0.0–1.0，可反向重入 */
    float              velocity;      /* 归一化进度速度，快滑快速提交 */
    transition_type_t  type;
    life_mode_t        life_mode;
    bool               interactive;   /* 慢拖显示进度 */
    bool               interruptible; /* 允许中途反向/被打断 */
} transition_context_t;
```

### 4.3 Recovery（对话记录 §19）

```c
typedef enum {
    RECOVERY_RELEASE = 0,        /* hold 提前松手 */
    RECOVERY_REVERSE,            /* swipe 反向 */
    RECOVERY_REATTENTION,        /* repeated tap 累积 attention */
    RECOVERY_DEVICE_OFFLINE,
    RECOVERY_DEVICE_RETURN,
    RECOVERY_AUDIO_LOST,
    RECOVERY_AUDIO_RETURN,
    RECOVERY_TIMEOUT,
    RECOVERY_INTERRUPTED,
} recovery_reason_t;

typedef struct {
    recovery_reason_t reason;
    life_mode_t       life_mode;
    float             current_progress;
    float             current_energy;
    uint8_t           focus_slot;      /* 0xFF = 无焦点 */
    bool              audio_active;
    bool              communication_active;
    uint32_t          timestamp_ms;
} recovery_context_t;
```

### 4.4 Hold（契约 R08，当前完全缺失）

```c
typedef enum {
    HOLD_IDLE = 0,
    HOLD_NOTICE,             /* 0–1 s */
    HOLD_INTENT,             /* 1–3 s */
    HOLD_EXIT_ARMED,         /* >= 3 s：抬手即「提交/退出」 */
    HOLD_DESTRUCTIVE_ARMED,  /* >= 5 s：需二次意图确认（Dissolve） */
    HOLD_COMMIT,
} hold_stage_t;
```

### 4.5 空间模型（对话记录 §5）

```c
typedef enum {
    SPATIAL_NOTICE = 0, SPATIAL_RESPOND, SPATIAL_FOLLOW, SPATIAL_CALL,
    SPATIAL_CHASE, SPATIAL_MIRROR, SPATIAL_GATHER, SPATIAL_SCATTER,
    SPATIAL_SYNC, SPATIAL_RESONATE, SPATIAL_RETURN,
} spatial_behavior_t;

typedef enum { RING_INNER = 0, RING_MIDDLE, RING_OUTER, RING_COUNT } spatial_ring_t;   /* R45/R85/R125 */
typedef enum { ROLE_CORE = 0, ROLE_BODY, ROLE_AURA } spatial_role_t;
typedef enum { WING_PHASE_W0 = 0, W1, W2, W3, W4, W5 } wing_phase_t;

typedef struct {
    uint8_t         slot;
    float           x, y, z;
    spatial_ring_t  ring;
    float           angle;          /* 0° / 120° / 240° 等 */
    spatial_role_t  role;
    float           energy;
    float           attention;
    float           influence;
} spatial_node_t;

typedef struct {
    uint8_t source;
    uint8_t target;
    float   distance;
    float   angle;
    float   height_delta;
    float   influence;
    float   directionality;
} spatial_relation_t;

typedef struct {
    spatial_behavior_t behavior;
    uint8_t            source_slot;
    float              energy;
    float              radius;
    float              duration_ms;
    bool               directional;
    bool               ring_aware;
} spatial_intent_t;

typedef struct {
    uint8_t       target_slot;
    float         influence;
    float         phase_offset;
    float         delay_ms;
    wing_phase_t  wing_phase;
    float         intensity;
} spatial_response_t;
```

### 4.6 音频（对话记录 §6/§23）

```c
typedef struct {
    uint32_t seq;
    uint32_t timestamp_ms;
    float    energy;
    bool     onset;
    float    bpm;
    float    confidence;
    float    phase;
} beat_frame_t;

typedef struct {
    float energy;
    float smooth_energy;
    float low;
    float mid;
    float high;
    float transient;
    float confidence;
    float warmth;
    float motion;
} music_state_t;

typedef enum {
    AUDIO_OFF = 0,
    AUDIO_SD,
    AUDIO_MIC,            /* 本期实现（Q3 反转为 A，见 §15） */
    AUDIO_PAIRING,
    AUDIO_SCREEN_SAVER,
    AUDIO_ERROR,
} audio_source_state_t;
```

### 4.7 设备 / 配对 / 页面状态 / 效果命令（对话记录 §22/§27）

```c
/* domain 自带设备生命周期枚举，避免 include host/ble_gap.h */
typedef enum {
    DEV_STATE_EMPTY = 0, DEV_STATE_DISCOVERED, DEV_STATE_CONNECTING,
    DEV_STATE_CONNECTED, DEV_STATE_READY, DEV_STATE_DISCONNECTED,
} device_life_state_t;

#define NEST_DOMAIN_DEVICE_NAME_LEN 24
#define NEST_DOMAIN_MAX_SLOTS 9
#define NEST_DOMAIN_SLOT_NONE 0xFF

typedef struct {
    uint8_t             device_id;
    uint8_t             mac[6];
    char                name[NEST_DOMAIN_DEVICE_NAME_LEN];
    uint8_t             slot;              /* 0–8，NEST_DOMAIN_SLOT_NONE = 未分配 */
    uint8_t             family_color[3];   /* RGB */
    device_life_state_t state;
    uint32_t            last_seen_ms;
    uint16_t            capabilities;
    uint8_t             protocol_version;
} device_record_t;

typedef struct {
    uint32_t nest_id;
    uint32_t nonce;
    uint32_t start_ms;
    uint32_t timeout_ms;
    uint8_t  candidate_mac[6];
    uint8_t  candidate_id;
    uint8_t  assigned_slot;
} pair_session_t;

typedef enum { SAVER_AWAKE = 0, SAVER_DIMMING, SAVER_DEEP } saver_state_t;

typedef struct {
    page_id_t           page_id;
    uint32_t            entered_ms;
    saver_state_t       saver_state;
    audio_source_state_t audio_source;
    bool                interaction_lock;
} page_state_t;

typedef struct {
    uint16_t effect_id;     /* 语义 id（BREATH/HEARTBEAT/…） */
    uint8_t  intensity;
    uint8_t  color[3];
    uint32_t duration_ms;
    uint8_t  target_slot;   /* NEST_DOMAIN_SLOT_NONE = 广播全体 */
    uint32_t seq;           /* 单调递增，late-drop 用 */
} effect_command_t;
```

---

## 5. 接口设计（每个「需改造 / 新建」模块的公共 API）

> 全部纯 C：**无引用传参、无模板、无类、无命名空间**。标注 `[异步]` 的 API 只置状态/入队，**不得同步等待 LVGL 或射频**；调用者若在 BLE 回调或触摸路径上，必须先 post。

### 5.1 `nest_domain.h`（纯函数）
```c
life_mode_t        life_mode_from_count(uint8_t connected_count);
transition_type_t  transition_type_for(page_id_t from, page_id_t to);
const char        *page_id_name(page_id_t page);
```
调用者：page_manager / gesture / ui。

### 5.2 `nest_page_manager.h`
```c
void        nest_page_manager_init(void);
page_id_t   nest_page_manager_get(void);                         /* 只读快照 */
void        nest_page_manager_tick(uint32_t now_ms);             /* LVGL timer 驱动 */
void        nest_page_manager_request(page_id_t to, swipe_direction_t dir, float velocity); /* [异步] 发起转场 */
void        nest_page_manager_set_progress(float progress);      /* 拖动中直接设进度 */
float       nest_page_manager_get_progress(void);
void        nest_page_manager_interrupt(recovery_reason_t why);  /* [异步] */
const transition_context_t *nest_page_manager_context(void);     /* 只读 */
```
调用者：`nest_gesture`、`nest_saver`、`app_main`（init）。
被调：`nest_domain`；**不调** `nest_ui`（UI 用 `nest_page_manager_get_context` 在 lv_timer 里拉取）。

### 5.3 `nest_gesture.h`
```c
typedef bool (*nest_overlay_fn)(const nest_touch_event_t *event, void *ctx);

void nest_gesture_init(void);
void nest_gesture_feed(const nest_touch_event_t *event);  /* 取代 app_main.c:134-267 */
void nest_gesture_tick(uint32_t now_ms);                  /* 推进 HoldStage */
hold_stage_t nest_gesture_hold_stage(void);               /* 只读，供 UI 反馈 */
void nest_gesture_push_overlay(nest_overlay_fn fn, void *ctx); /* [异步] 覆盖层仲裁（§6.5） */
void nest_gesture_pop_overlay(void);
```
调用者：`app_main`（feed/tick/init）。
被调：`nest_domain`、`nest_page_manager`、`nest_effect`。

### 5.4 `nest_effect.h`
```c
void nest_effect_init(void);
void nest_effect_apply(const effect_command_t *cmd);             /* [异步] → nest_radio */
void nest_effect_apply_planet(uint8_t planet_index);             /* 复用 0E~16 */
void nest_effect_attention(uint8_t slot, float energy);          /* Tap=Attention，非全体响应 */
```
被调：`nest_radio`（下发）、`nest_domain`。`planet_index` 与 `NEST_PAPILLON_CMD_PLANET_MERCURY..PLUTO`（`nest_papillon_protocol.h:36-44`）一一对应，**命令字节不变**。

### 5.5 `nest_radio.h`
```c
void nest_radio_init(void);
void nest_radio_broadcast_simple(nest_papillon_command_id_t id);   /* [异步] 复用 nest_espnow */
void nest_radio_broadcast_color(uint8_t r, uint8_t g, uint8_t b);
void nest_radio_broadcast_brightness(uint8_t value);
void nest_radio_broadcast_music_energy(uint8_t energy);
void nest_radio_unicast_simple(uint8_t slot, nest_papillon_command_id_t id); /* [异步] P1 */
bool nest_radio_unicast_available(void);
```

### 5.6 `nest_audio_source.h`
```c
void                 nest_audio_source_init(void);
audio_source_state_t nest_audio_source_get(void);
esp_err_t            nest_audio_source_request(audio_source_state_t want); /* [异步] SD/MIC 互斥仲裁 */
```
本期 `AUDIO_OFF`/`AUDIO_SD` 落地；**`AUDIO_MIC` 本期实现（Q3 反转为 A，批次 7，见 §15）**；ES7210 未接线时安全降级（不崩溃）。

### 5.7 `nest_saver.h`
```c
void nest_saver_init(void);
void nest_saver_note_touch(void);          /* [异步] 由 nest_gesture 调用 */
void nest_saver_tick(uint32_t now_ms);     /* LVGL timer，5 min 判定 */
saver_state_t nest_saver_state(void);
bool nest_saver_is_dimming(void);
```

### 5.8 `nest_pair.h`（Slot Allocator 8 规则）
```c
void    nest_pair_init(void);
uint8_t nest_pair_alloc_slot(void);            /* 规则 1–8；9/9 返回 NEST_DOMAIN_SLOT_NONE */
bool    nest_pair_begin(const uint8_t mac[6]);
bool    nest_pair_commit(void);
void    nest_pair_abort(void);
const pair_session_t *nest_pair_session(void);
```

### 5.9 `nest_diag.h`
```c
void     nest_diag_init(void);
void     nest_diag_log_heap(void);
uint32_t nest_diag_uptime_ms(void);
uint32_t nest_diag_dropped_events(void);       /* 触摸队列丢弃计数，见 app_main.c:303-306 */
```

### 5.10 `nest_audio_source` / `nest_radio` 的异步契约（重要）
以下 API **必须异步（post 事件而非同步阻塞）**，否则会在 NimBLE host 任务或 LVGL 任务上自锁：
- `nest_page_manager_request` / `nest_page_manager_interrupt`（LVGL timer 消费）
- `nest_gesture_push_overlay` / `pop_overlay`
- `nest_effect_apply*`（只入 radio 队列，不阻塞等射频）
- `nest_radio_*`（沿用 `nest_espnow.c:99` 的 burst 任务队列模型）
- `nest_saver_note_touch`（只更新时间戳）
- `nest_wifi_prov_set_mode`（既有实现已是「只置标志 + 主循环 poll」，`nest_wifi_prov.h:55-56`；新模块必须沿用）

---

## 6. 运行时设计

### 6.1 FreeRTOS 任务划分表（含实测核绑定）

> 核绑定证据 = 代码里 `xTaskCreatePinnedToCore` 的实参；未绑 = 使用 `xTaskCreate`。

| 任务名 | 职责 | 栈 | 优先级 | 绑核 | 周期/触发 | 证据 |
|---|---|---|---|---|---|---|
| `app_main`（主任务） | 启动编排 + 触摸采样 + 5 s 状态轮询 + prov poll | IDF 默认 | 1 | **CPU1**（`CONFIG_ESP_MAIN_TASK_AFFINITY_CPU1=y`） | 5 ms | `app_main.c:30,378-410`、`sdkconfig.defaults:40` |
| `lvgl` | LVGL 渲染 + 全部 `lv_timer`（UI/时钟/touch dispatch） | 6144 | 2 | **未绑** | `lv_timer_handler` | `nest_lcd.c:68-69,532` |
| `nest_player` | MP3/WAV 解码 + I2S 写 + 能量计算 | 6144 | 4 | **CPU1** | 队列驱动 | `nest_player.c:30-32,638-640` |
| `nest_music_sync` | 律动 `1E <energy>` 广播 | 4096 | 3 | **CPU0** | 80 ms | `nest_player.c:33-36,649-650` |
| `nest_espnow`（burst） | 18 帧命令突发 | 4096 | 4 | **未绑** | 命令驱动 | `nest_espnow.c:99` |
| NimBLE host | BLE 协议栈事件 | Kconfig 默认 | 默认 | **未绑** | 事件驱动 | `nest_ble_central.c:429-435,464` |
| `wf_scan` | Wi-Fi 阻塞扫描（临时） | 4096 | 4 | **未绑** | 按需创建/自删 | `nest_wifi_ui.c:486,436-472` |
| Wi-Fi | 协议栈内部任务 | — | — | — | — | 由 `esp_wifi` 内部创建，**未在代码中显式钉核** |

**已核实的关键事实与一处代码注释错误：**

- `nest_player.c:7` 注释称「pinned to core 1 while LVGL/touch run from the app_main loop on core 0」。**该注释已过期**：`app_main` 被钉在 **CPU1**（`sdkconfig.defaults:40`），`lvgl` 任务**未绑核**（`nest_lcd.c:532`）。→ 结论：**解码任务与 `app_main` 实际共处 CPU1**，存在潜在争核。这是 `nest_player.c:1-8` 需要修正的注释，也是 §8 风险 5 的依据。
- 触摸采样在 `app_main` 循环（CPU1）里做 I2C 读（`app_main.c:381`），每次 8–20 ms 门控（`nest_touch.c:33-36`）。

**新增任务的绑核建议：**

| 新增物 | 建议形态 | 绑核/宿主 | 理由 |
|---|---|---|---|
| 转场引擎（`nest_page_manager` tick） | **不建任务**，用 `lv_timer` | LVGL 任务 | 转场改的就是 LVGL 对象属性，放 LVGL 任务免锁竞态 |
| Global Saver（`nest_saver_tick`） | **不建任务**，用 `lv_timer` | LVGL 任务 | 只改亮度/动画频率，无 I/O |
| Gesture Manager（`nest_gesture_tick`） | **不建任务**，用 `lv_timer` | LVGL 任务 | 与既有 touch dispatch timer（`app_main.c:344`）同宿主 |
| Beat Engine（**Q3=A 本期做**，批次 7） | 独立任务 | **绑 CPU1** | Audio Source Manager 保证 SD/MIC 永不同时 active（`screen_contract.md:151`），故与解码任务时间互斥，可安全共用 CPU1（音频核）；**音频分析 20 ms + DSP 占用须上机实测**（§15.5） |

### 6.2 与 LVGL 的线程边界（硬约定）

- **唯一 LVGL 宿主**：`nest_lcd.c:480-493` 的 `lvgl_task`。所有 LVGL 调用必须持递归锁 `nest_lcd_lock/unlock`（`nest_lcd.c:560-576`）。
- **既有约定**（`README.md:114-116`、`AGENTS.md:62-63`）：BLE 回调不碰 LVGL，先落 `nest_device_store`，`nest_ui` 定时器自取。
- **现状违反**：`nest_ble_central.c:326,389` 直接调 `nest_ui_on_device_updated()`（内部持锁写 label）。**新模块一律不得复制此模式**：改为置 `device_record_t.attention/state`，由 `nest_wifi_prov_poll` 同级的「主循环 poll + LVGL timer」拉取。
- **新模块边界规则**：`nest_page_manager` / `nest_gesture` / `nest_saver` / `nest_effect` 内部**零 LVGL 调用**，只在 `lv_timer` 回调里读它们的状态快照。

### 6.3 触摸 → 事件 → 分发的既有链路（保持）

`nest_touch_poll`（`app_main.c:381`）→ `post_touch_event`（`:294-307`，队列 8，满则丢最旧）→ `touch_dispatch_timer_cb`（`:272-292`，**在 LVGL 任务内、已持锁**）→ `handle_touch_event`（`:134-267`）。此链路安全，**保留**；只把 `handle_touch_event` 的实体从 `app_main.c` 迁到 `nest_gesture.c`。

### 6.4 I2C 总线互斥方案（契约 R03）

**先纠正一个前提**（见 §9「工程不可行点」）：**触摸不在这条共享总线上。**

| 总线 | 端口 | GPIO | 挂载器件 | 证据 |
|---|---|---|---|---|
| 独立触摸总线 | `I2C_NUM_1` | SDA=GPIO1 / SCL=GPIO3（INT=GPIO4） | CST816 | `nest_touch.c:14-17`；`README.md:23`；`AGENTS.md:22` |
| **共享总线** | `I2C_NUM_0` | SDA=GPIO11 / SCL=GPIO10 | TCA9554(0x20)、PCF85063(0x51)、ES8311(0x18)、ES7210(0x40, 未接线) | `nest_lcd.c:46-50`；`nest_rtc.c:11`；`nest_audio.c:39`；`HW_interface_analysis.md:208` |

**结论：R03 需要的互斥对象是共享总线 `I2C_NUM_0`，触摸无关。**

**现有锁状况（实测）**：共享总线上**没有任何应用级锁**。`nest_lcd` 只有一把 LVGL 递归锁（`nest_lcd.c:83,498`），它保护的是 LVGL 对象，**不保护 I2C**。`nest_player` 的 `s_state_lock`（`nest_player.c:65`）是自身状态自旋锁。`nest_wifi_prov` 的 `s_lock`（`nest_wifi_prov.c:87`）是它自己的模块锁。→ **R03 成立。**

**并发场景（真实存在）**：ES8311 写寄存器发生在播放任务（CPU1，`nest_audio_start/stop` 由 `nest_player.c:289,325` 调用）；RTC 写寄存器发生在 SNTP 回调 `sync_rtc_from_system`（`nest_time.c:39`，跑在 lwip/event 任务）。两者抢 `I2C_NUM_0`。此外 `nest_lcd_i2c_*` **每次调用都 add/rm 设备句柄**（`nest_lcd.c:603,617,636,639`），并发的句柄登记/注销不是原子的。

**加锁点与粒度（方案）**：

```
新建 main/nest_i2c.c/.h —— 极薄共享总线模块（HAL 内部，位于 nest_lcd 之下）
  esp_err_t nest_i2c_init(void);                                   /* 建 I2C_NUM_0 + s_i2c_lock */
  esp_err_t nest_i2c_write_reg(uint8_t addr, uint8_t reg, const uint8_t *d, size_t n);
  esp_err_t nest_i2c_read_reg (uint8_t addr, uint8_t reg, uint8_t *d, size_t n);
  esp_err_t nest_i2c_set_bit  (uint8_t addr, uint8_t reg, uint8_t mask, bool level); /* TCA9554 用 */
```
- **粒度**：**单次事务**（`add_device`(缓存命中则免) + `transmit/receive` + 释放）为临界区，锁为普通 `xSemaphoreCreateMutex()`（非递归；临界区内部不再调本模块，无自锁风险）。
- **句柄缓存**：内部 `struct { uint8_t addr; i2c_master_dev_handle_t dev; }` 小表（≤ 8 项），首次出现时 `add_device` 并常驻，**杜绝每次 add/rm**（同时修复 `nest_lcd.c:603,617` 的抖动）。
- **迁移**：`nest_lcd.c` 的 TCA9554 访问、`nest_rtc.c`、`nest_audio.c` 全部改调 `nest_i2c_*`；`nest_lcd_i2c_write_reg/read_reg` 保留为**薄兼容壳**（`nest_lcd.h:24-25` 的调用方先不动，减少一次改动面），内部转发到 `nest_i2c_*`。
- **触摸不动**：`nest_touch.c` 在独立总线上，保持原样（`nest_touch.c:224-242`）。
- **切换耗时**：临界区仅一次 I2C 事务（≤ 数十 µs @400 kHz），不会显著阻塞 BLE/LVGL。

### 6.5 「浮层打开时手势让位」的仲裁策略（复用既有模式）

**现有模式（`nest_wifi_ui`）**：
- `app_main.c:140-143`：`if (nest_wifi_ui_is_open()) { nest_wifi_ui_touch(event); return; }` —— 覆盖层打开时**整条触摸流直通覆盖层**，页面手势被吞。
- `nest_wifi_ui.c:774-828`：`nest_wifi_ui_touch` 对非 DOWN/MOVE/UP 事件返回 `true`（消费），并自带「下滑关闭」逃生口（`:783-790`）。

**通用化方案（Q5 需要，COLOR 浮层 + MUSIC 目录浮层都要用）**：
- `nest_gesture` 维护一个**覆盖层栈**（深度 ≤ 4）：
  ```
  void nest_gesture_push_overlay(nest_overlay_fn fn, void *ctx);  /* [异步] */
  void nest_gesture_pop_overlay(void);
  ```
- 分发顺序：**栈顶优先**。栈非空时，事件先给栈顶 `fn`；`fn` 返回 `true` 即消费，不再向下传；返回 `false` 时（栈顶明确放行）才走页面手势。
- 覆盖层必须**自带逃生口**（沿用 `nest_wifi_ui.c:783-790` 的下滑关闭），保证圆屏上永远不会「被困住」。
- 迁移：`nest_wifi_ui` 从 `app_main.c:140-143` 的硬编码改为注册一个覆盖层；`nest_overlay_color`、MUSIC 目录浮层同样注册。

---

## 7. 资源预算

| 资源 | 现状实测 | 余量 | 新增模块估算 | PSRAM 分配建议 |
|---|---|---|---|---|
| Flash（app） | `build/papillon_nest.bin` = **3,341,568 B ≈ 3.19 MiB** | app 分区 `0xF00000` = **15 MiB**（`partitions.csv:5`），余量 >11 MiB | 新模块（含 NATURE/COSMOS 代码）预计 **+80~150 KB** | — |
| 内部 SRAM | LVGL 双 draw buffer = 2 × 360×40×2 = **115.2 KB**（`nest_lcd.c:507-512`） | S3 内部 SRAM ~512 KB（含 DMA 能力限制） | domain 结构体 < 4 KB；Saver/Gesture/Page Mgr 状态 < 2 KB | **不占 PSRAM** |
| PSRAM | 8 MB **基本闲置**；仅解码 input buffer 用（`nest_player.c:174`，16 KB SPIRAM） | ~8 MB | COSMOS 星场（约 64 节点 × 24 B ≈ 1.5 KB）；MUSIC 目录列表（≤256 × ~80 B ≈ 20 KB） | 大颗粒视觉缓冲（星场、目录）放 PSRAM；**LVGL draw buffer 必须留内部 DMA** |
| CPU | 双核 240 MHz；解码置于 CPU1（`nest_player.c:32`） | 见 §8 风险 5 | 转场/Saver 都在 LVGL 任务的 lv_timer 里，增量 < 5% | — |
| NVS | `nvs` 分区 24 KB（`partitions.csv:3`） | 够 | 9 槽 DeviceRecord 持久化（~9 × 64 B）+ family_color ≈ 1 KB | — |

**分区表结论**：**无需调整**。当前 bin 3.19 MiB / 15 MiB app 分区，即便叠加全部新增模块与新世界视觉，仍远低于上限。Q4 的 OTA 版本号方案只改版本字段，不动分区布局。

---

## 8. 风险清单（按 概率 × 影响 排序）

| # | 风险 | 概率 | 影响 | 缓解手段 |
|---|---|---|---|---|
| 1 | **共享 I2C0 并发**（ES8311 写 vs RTC 写；句柄 add/rm 非原子） | 高 | 中 | §6.4 的 `nest_i2c` 互斥 + 句柄缓存；R03 列为 **P0** |
| 2 | **可中断转场状态机复杂度**（进度/速度/反向/中断/三层同步） | 中 | 高 | 先落 `transition_context_t` + 窄接口（只有 `request/set_progress/interrupt/tick`）；转场纯视觉在 `nest_world_*` 内做，**不放业务判断**；分两批实现（骨架 → 交互） |
| 3 | **ES7210 未接线**（`nest_audio.h:19`；`page4_music_plan.md:26`） | **高（本期做）** | **高** | **Q3 反转为 A：本期纳入**。`nest_beat` **实现**；**ES7210 必须接线**（**P0 级阻塞**，契约 C8）；接线**超 `AGENTS` 边界**，须**单独评审**（§15.2） |
| 4 | **中文字库 / FATFS 文件名编码**（GBK vs UTF-8） | 中 | 中 | 视觉：`nest_font_16` 已可显示中文（`nest_ui.c:665`）；文件名转换列 R21（P2），本期只保证 ASCII 曲名（`nest_sd.c:103-114` 现状） |
| 5 | **LVGL（未绑核）与解码任务（CPU1）争核** | 中 | 中 | 修正 `nest_player.c:7` 注释；把转场/Saver 放 lv_timer（不新增任务）；`nest_lcd` 的 lvgl 任务建议**显式绑定 CPU0**（留 CPU1 给 app_main+解码），此项列为批次 1 的验证项 |
| 6 | **`MAX_DEVICES=3 → 9` 扩展路径** | 中 | 中 | `Kconfig.projbuild:5` range 1–6 必须放宽到 1–9；`CONFIG_BT_NIMBLE_MAX_CONNECTIONS=4`（`sdkconfig.defaults:14`）需提到 **10**（9 蝶 + 1 手机）；`CONFIG_BT_NIMBLE_MAX_BONDS` 评估；每连接 RAM 开销需实测（`ble_gap_conn_desc` + GATT 发现状态） |
| 7 | **LVGL 9 组件不可改**（`managed_components/lvgl__lvgl` 9.2.2，`AGENTS.md:49-50`） | 高（持续） | 中 | 一切视觉必须用公开 API 组合（现状已如此：`lv_line`/`lv_arc`/`lv_image`/transform）；禁用 `CONFIG_LV_USE_DEMO_MUSIC` 并删除对 demo 资产的依赖（`nest_music.c:26,31-46`）后，MUSIC 重写不得回退依赖 demo |
| 8 | **`nest_ui.c` 单文件 51 KB 拆分风险** | 中 | 中 | 拆为 `nest_ui.c`（框架/命中/toast）+ `nest_world_*`；几何常量（§契约 2.0）先抽到 `nest_geometry.h` 固化，避免拆分时漂移 |
| 9 | **契约 R03 把触摸误列为共享总线成员** | 高（文档层） | 低 | 见 §9，按代码事实修正 |

---

## 9. 工程不可行点 / 与契约不一致点（直接指出，不给和稀泥）

**① 契约 R03 把「触摸」列为 GPIO10/11 共享总线成员——与代码事实不符。**

- 契约原文（`screen_contract.md:200`）：「I2C 互斥：ESP8311/RTC/IMU/TCA9554/**触摸**共享总线加锁」。
- 代码事实：触摸走**独立** I2C 主机总线 `I2C_NUM_1`，引脚 SDA=GPIO1 / SCL=GPIO3（`nest_touch.c:14-16`），与 GPIO10/11 **物理分离**；`README.md:23-24`、`AGENTS.md:22,24-25` 亦如此声明。
- 硬件文档自身冲突：`HW_interface_analysis.md` §11（`:208`）写「I2C0（GPIO10/11）：TP 触摸、PCF85063A RTC、ES8311、ES7210、TCA9554」，与代码/README/AGENTS 矛盾。
- **替代方案（本文采用）**：互斥只覆盖共享总线 `I2C_NUM_0`（TCA9554/RTC/ES8311/ES7210），**触摸不纳入**。R03 的验收标准相应改为「共享总线 `I2C_NUM_0` 的 RTC 读写与 ES8311 寄存器读写在并发下无损坏」。若后续上机发现触摸实际挂在 GPIO10/11，再补一条锁即可（方案已预留 `nest_i2c` 单点，扩展成本极低）。

**② 契约交叉矩阵称「上下滑 = 切效果/切歌」（`screen_contract.md:161-164`），但设计固定 `Swipe = Move`（V2.0.1 §7，`..._FROZEN.md:310`）。**

- 二者语义冲突：契约「代码现状」列承认现状是切效果/切歌，「设计目标」列又要求并入 Move。**架构上的可解做法**：`SWIPE_UP/DOWN` 在 COSMOS/MUSIC 两屏映射为「Move 的一个轴分量」（改变星场/声场偏移），**不再**作为独立「切效果/切歌」动作；切歌/切效果沿用 `Tap` 到具体对象。此决策已写进 `coding_plan` 批次 3，**不发明新语义**，仅按 FROZEN 文档收口。

**③ 「5 屏互斥切换」与「HOLD 3–<5s 释放 = Page 5 → Page 4」原先在 Q3=B（无第 5 屏）下无法上机验证；⚠ Q3 反转为 A 后，本期可在批次 7 上机验证（见 §15.7）。**

- 结论：HOLD 的 **状态机本体**（`hold_stage_t` + 阈值）本期实现并可在任意屏上机验证；但「提交到 Page 5 / Dissolve」这条**只在第 5 屏存在时才可达**。→ 本期把 3–5 s 释放的提交目标改为**通用回调**（`nest_page_manager_request(target, …)`），第 5 屏到位后只换参数，不改状态机。

**④ R09「Tap = Attention，`0–100 ms` 本地响应优先」与现有点按链路存在时序风险。**

- 现有链路：触摸采样（`app_main.c:381`，5 ms 轮询 + 8/20 ms 门控）→ 队列 → LVGL 任务 dispatch（10 ms 周期，`app_main.c:40,344`）→ `lv_refr_now`（`:290`）。**最坏路径已接近/超过 100 ms 预算**。
- 替代方案：Attention 的「本地响应」必须在**采样层就地触发**（`nest_gesture_feed` 里对 DOWN 事件立即置本地视觉标志），不等待队列 round-trip；命令下发仍走异步。此点列为批次 3 的**必测项**（`app_main.c:40` 的 10 ms dispatch 周期可能需要下调或改为「DOWN 直发、其余入队」）。

---

## 10. 因 Q1–Q5 假设而不同的设计分支

> 采用值：**Q1=B / Q2=B（已定案）/ Q3=**A（已定案，见 §15）** / Q4=B / Q5=A**。**用户拍板后仅需局部调整本节所列项，不必重写。**
>
> ⚠️ **Q2 已由用户定案为 B**（原话「4 屏就是目前就是 lvgl 播放器」）——下表 Q2 行按**定案**更新，"推翻播放器 UI（A）"**降级为注**，不再作为主路径。

| 问题 | 本设计采用的分支 | 该分支导致的**具体**设计选择 | 若改为另一选项，需改变什么 |
|---|---|---|---|
| **Q1** 温湿度 | **B：保留但降级** | `nest_world_time` 保留 `temp`/`humi` 两个 label（复用 `nest_ui.c:551-554` 的 `(-68,-46)/(+68,-46)` 对齐）；**默认 `LV_OBJ_FLAG_HIDDEN`**；仅在 `RECOVERY_REATTENTION`（Tap）时短暂显示 ~3 s。R06 验收＝「默认不可见，Tap 后可见并自动隐藏」 | 改选 **A（移除）**：删除这两个 label 与 `env_temp_color/env_humi_color`（`nest_ui.c:204-222`），R06 变为「无温湿度代码残留」；`nest_ui_show_device_snapshot`（`:1038-1080`）简化 |
| **Q2** MUSIC | **✅ B（已定案）：保留原生 LVGL 播放器 UI** | `nest_music.c` **不重写**；**保留** `CONFIG_LV_USE_DEMO_MUSIC=y`（`sdkconfig.defaults:62`）与 demo 资产；`nest_player`/`nest_audio`/`nest_sd` 原样保留为 `AUDIO_SD` 音源；**仅**把屏 4 频谱数据由 demo 假数据换成**真实 PCM RMS**（R19 **升 P1**，批次 4 的 `B4-08`）。**Listening Field 设计目标后置（§14）**。 | 若改回 **A（推翻播放器 UI）**：`nest_music.c` 重写为 Listening Field；**删除**对 LVGL demo 资产/频谱表依赖（`nest_music.c:26,31-46`）与 `CONFIG_LV_USE_DEMO_MUSIC=y`；`music_state_t` 由 `nest_player` 现有能量值扩展填充；批次 4 恢复 `B4-06/B4-07/B4-09`。**注：本项已定案，A 仅作历史存档** |
| **Q3** RHYTHM/MIC | **✅ A（已定案）：本期要做** | 第 5 屏**本轮新建** → **批次 7**：ES7210 采集（I2S RX）+ `nest_beat` **实现** + 律动广播（单蝶 BLE / 多蝶 ESP-NOW）+ 屏 5 视觉 + 中央彩蝶 HOLD；**ES7210 须接线**（**P0 级阻塞**，契约 C8；超 `AGENTS` 边界须单独评审）。详见 §15 | 若改回 **B（不纳入）**：删除批次 7 与 R16 实现，仅保留 `nest_beat.h` 占位、`AUDIO_MIC` 返回 `ESP_ERR_NOT_SUPPORTED`。**注：本项已由用户定案为 A，B 仅作历史存档** |
| **Q4** 发布版本 | **B：以产品号 V1.9.0 为发布目标** | 见 `coding_plan.md` §3.4 的「产品版本 ↔ 固件 `version_code`」映射表；本期固件 `version_code` 定为 **10900**（公式 `major*10000+minor*100+patch`），`build` 沿用 OTA 单调计数（当前 75 → ≥76） | 改选 **A（沿用 68/75 体系，产品号旁挂）**：不引入公式，只在 README/发布说明维护两列对照表；好处是零改动，坏处是无法从 `version_code` 反推产品版本 |
| **Q5** COLOR 页 | **A：降级为跨屏控制浮层** | `NEST_UI_PAGE_COLOR` 从 `nest_ui_page_t`（`nest_ui.h:12-17`）**移除**，世界枚举变为 5 项；颜色/亮度环迁入 `nest_overlay_color`，经 §6.5 的覆盖层栈注册；命中逻辑 `nest_ui.c:1184-1194` 迁走；`app_main.c:197-206` 的 COLOR 分支删除。→ **第 3 屏位置空出给 NATURE** | 改选 **B（并入 COSMOS）**：`NEST_UI_PAGE_COLOR` 并入 COSMOS 屏作为其控制入口，世界枚举仍为 5（COLOR 不占独立位但耦合进 COSMOS）；`nest_overlay_color` 不建，改为 `nest_world_cosmos` 的子面板；迁移面更小但违反「控制页不属于任何世界」的 FROZEN 原则 |

---

## 11. 待明确（工程性，非产品问题）

| 编号 | 待明确项 | 需要的输入 | 影响 |
|---|---|---|---|
| A1 | `nest_lcd` 的 `lvgl` 任务是否应显式绑核（建议 CPU0） | 一次上机 `vTaskGetRunTimeStats` 采样 | 风险 5；批次 1 验证项 |
| A2 | 9 蝶 BLE 常连接时的内部 RAM 增量 | 上机实测 `esp_get_free_internal_heap_size` | 风险 6 的可行情报；决定 3→9 是否分两步 |
| A3 | 触摸实际总线（GPIO1/3 vs GPIO10/11） | 上机用逻辑分析仪/改线验证 | §9 ①；若触摸确在 GPIO10/11 需补锁 |
| A4 | `CONFIG_BT_NIMBLE_MAX_CONNECTIONS` 上限对 9 蝶是否足够 | 查 NimBLE controller `BT_CTRL_BLE_MAX_ACT` | 风险 6 |
| A5 | 现有 `bin 3.34 MB` 是否含 PSRAM 镜像 | 看 `idf.py size` 明细 | 风险 7 的 Flash 预算精化 |

---

## 12. 联网调研结论（Web Research）

> **本节性质**：用户已授权联网检索。本节针对评审中标注为「待明确」的两项可行性做**第三方来源核实**：**调研项 A** = ES7210 录音 + Beat Engine 在 ESP-IDF v6.0.2 上是否可行（决定 `Q3=B` 是否仍成立）；**调研项 B** = LVGL 9 在 ESP32-S3 + QSPI 360×360 上能否实现「可中断转场 + 星场/氛围动效」（决定批次 ③/④ 的"原生可用 vs 必须自研"分界）。
>
> **方法**：每条结论附来源链接与可信度标签；**查不到可靠来源者明确写「未找到可靠来源」，不做推测**。可信度标签口径如下：
> - **`官方文档`** —— 芯片/组件官方文档、官方仓库 changelog、官方示例（Espressif / LVGL / ESPHome 官方）。
> - **`有实测数据的工程`** —— 可运行的开源工程/组件，带实测或可复现配置。
> - **`仅博客观点`** —— 个人博客/论坛，未经官方或工程交叉验证。
>
> **编号说明**：本节编号定为 **§12**——因为本文件 §11 已被「待明确（工程性，非产品问题）」占用，为保持编号唯一且**不改动既有小节**，新节续编为 §12（与 §11 同属"工程性待明确/核实"范畴）。

---

### 12.1 调研项 A：ES7210 录音 + Beat Engine 在 ESP-IDF v6.0.2 上的可行性

**结论先行**：软件栈（编解码器驱动 / I2S 拓扑 / 实时节拍算法）已被**官方与工程实践双重证明可行**，风险显著低于 §8 风险 3 的原始估计；但本项目的**唯一硬阻塞是硬件 ES7210 未接线**（`nest_audio.h:19`）。⚠️ **修订（Q3 反转）**：原本据此推出的「`Q3=B` 本期不纳入」**已作废**——用户本轮定 **Q3=A（屏 5 本期要做）**，故**唯一障碍收敛为"ES7210 接线"**（契约 C8，P0 级）；本节"**软件可行**"的核实结论**仍有效且被采用**（见 §15）。

#### 12.1.1 esp_codec_dev 对 ES7210 的支持与 IDF v6.0 兼容性

| 事项 | 核实结论 | 来源 | 可信度 |
|---|---|---|---|
| ES7210 是否被 esp_codec_dev 支持 | **支持（仅录音）**：支持列表 `ES7210 Playback=N / Record=Y` | [esp_codec_dev README（espressif/esp-adf）](https://github.com/espressif/esp-adf/tree/60054d26e02b358de2ac3db0d2b631a46ae240b8/components/esp_codec_dev) | **官方文档** |
| IDF v6.0 构建是否可行 | **可行**：v1.5.11 修复「**Fixed ADC codec build error on IDF v6.0 and master**」；v1.5.4 修复「header dependency issue for compatibility with ESP-IDF v6.0」 | [esp_codec_dev v1.5.11 changelog](https://components.espressif.com/components/espressif/esp_codec_dev/versions/1.5.11/changelog) | **官方文档** |
| 本项目（IDF v6.0.2）建议版本 | **≥ v1.5.11**（含 v6.0 修复）；v1.6.x 亦可（v1.6.1 修 ES8374 构建隐患）。**不要用 v2.0.0-beta1** | 同上 + [v2.0.0-beta1 changelog](https://components.espressif.com/components/espressif/esp_codec_dev/versions/2.0.0-beta1/changelog) | **官方文档** |
| v2.0.0-beta1 是否可用 | **不建议**：最低 IDF 提到 v5.4.4，**移除 legacy I2C 路径**，ES7210 MIC 选择从静态构造字段**移到 `esp_codec_dev_open()`**（破坏性 API 变更），且为 beta | [v2.0.0-beta1 changelog](https://components.espressif.com/components/espressif/esp_codec_dev/versions/2.0.0-beta1/changelog) | **官方文档** |
| 独立 ES7210/ES8311 驱动是否还在维护 | **已废弃**：esp-bsp 中 ES7210/ES8311 独立驱动标注 deprecated，统一迁入 esp_codec_dev | [esp-bsp commit b637e64](https://github.com/espressif/esp-bsp/commit/b637e64b8f07a502036759ed26862af920a3e835) | **官方文档** |

> **对本项目的直接含义**：`nest_audio.h:19` 记录的"录音路径未接线"是**硬件问题，不是驱动问题**。一旦 ES7210 焊装，`esp_codec_dev ≥ v1.5.11` 在 IDF v6.0.2 上可编译可用。

#### 12.1.2 ES8311(DAC) + ES7210(ADC) 共用同一 I2S 端口

| 事项 | 核实结论 | 来源 | 可信度 |
|---|---|---|---|
| 是否有官方 4 麦 TDM 例程 | **有**：ESP-IDF 官方示例 `peripherals/i2s/i2s_codec/i2s_es7210_tdm`，**ESP32-S3 在支持目标列表内**，用 TDM 模式录 4 个 MIC；ES7210 的 4 种 TDM 模式（I2S/LJ/DSP_A/DSP_B）均映射到 I2S TDM 驱动 | [ESP-IDF i2s_es7210_tdm 示例](https://github.com/espressif/esp-idf/tree/97d95853/examples/peripherals/i2s/i2s_codec/i2s_es7210_tdm) | **官方文档** |
| I2S 全双工是否支持 | **支持**：全双工 = 在**同一 I2S 端口**同时注册 TX + RX channel，二者**共享 BCLK/WS**；**STD 与 TDM 两种通信模式均支持全双工**（PDM 不支持） | [ESP-IDF I2S 文档](https://docs.espressif.com/projects/esp-idf/en/v5.4/esp32s3/api-reference/peripherals/i2s.html) | **官方文档** |
| DAC+ADC 同端口全双工是否有工程范式 | **有（最贴合本项目）**：LiveKit `custom_hardware` 用一个 **duplex I2S channel，TX=STD（ES8311 播放） + RX=TDM（ES7210 录音，抓 SLOT0/SLOT1，用于 AEC 参考）**，基于 `esp_codec_dev`；ES8311=0x30/0x18，ES7210=0x80/0x40 | [LiveKit client-sdk-esp32 custom_hardware (DeepWiki)](https://deepwiki.com/livekit/client-sdk-esp32/4.4-example-utilities) | **有实测数据的工程** |
| 单总线共享是否常见 | **是**：ESPHome BOX-3 / Waveshare 板——ES7210(ADC) + ES8311(DAC) **共享一条 I2S 总线**（共享 LRCLK/BCLK/MCLK）；**ES7210 默认地址 0x40** | [ESPHome ES7210 组件文档](https://esphome.io/components/audio_adc/es7210) | **官方文档** |

> **与本项目的差异（不影响结论）**：本项目 MCLK=GPIO2 / BCK=GPIO48 / LRCK=GPIO38 / DIN=GPIO47（`nest_audio.h`、契约），与上述板卡**引脚不同但拓扑一致**——**同一 I2S 端口，DAC 走 STD/TX、ADC 走 TDM/RX**；ES7210 I2C 地址 0x40 与 ESPHome BOX-3 一致。→ **方案照搬即可，只需替换引脚宏。**

#### 12.1.3 ESP32-S3 上的实时节拍检测（onset / BPM / phase）与算力

| 事项 | 核实结论 | 来源 | 可信度 |
|---|---|---|---|
| S3 上能否实时做 onset/BPM/phase | **能**：`esphome-audio-reactive`（absent42）提供**实时 onset/beat 检测、BPM 估计+相位跟踪、频带能量、谱描述子、静音检测**，采用**片上 FFT + 专用 FreeRTOS 任务**；**Pro 档（ESP32-S3 + 8MB PSRAM）**：2048-pt FFT @44.1kHz、**BTrack（comb+Viterbi+DP）节拍跟踪**、SuperFlux onset、7 个音乐频带 | [absent42/esphome-audio-reactive](https://github.com/absent42/esphome-audio-reactive) | **有实测数据的工程** |
| 是否已有 ES7210 板卡的现成配置 | **有**：该组件明确支持 **Waveshare ESP32-S3 Audio Board（ES7210 ADC + ES8311 DAC）**，并暴露 `FFT Task Cycle (mean/peak, µs)` 传感器（说明**自带算力仪表**） | [esphome-audio-reactive（device 列表）](https://github.com/absent42/esphome-audio-reactive) | **有实测数据的工程** |
| 可复用的算法库 | **有**：`aubio-esp32`（phatpaul）为 ESP-IDF 组件封装 aubio，提供 onset（energy/hfc/complex/phase/specflux/kl/mkl）、pitch、tempo/beat；**但 License = GPL-3.0（copyleft）** | [aubio 官网](https://aubio.org/?desc=1) / [phatpaul/aubio-esp32](https://github.com/phatpaul/aubio-esp32) | **官方文档 / 工程库** |
| 算法管线参考 | **有**：aubio onset = phase vocoder → 谱描述子 → 自适应峰拾取；默认 min inter-onset 50ms、silence -70dB | [aubio 算法（DeepWiki）](https://deepwiki.com/aubio/aubio/3.4-audio-analysis-algorithms) | **有实测数据的工程** |
| **ES7210+Beat Engine 在 S3 上的绝对 CPU%/毫秒级开销** | **未找到可靠来源**：官方与公开工程均未给出可引用的量化值（`esphome-audio-reactive` 有仪表接口，但未公开具体数值） | — | **未找到可靠来源** |

> ⚠️ **许可风险（必须提示）**：`aubio` / `aubio-esp32` 为 **GPL-3.0**。若 Papillon 固件为闭源产品，**直接链接会触发 GPL 传染**。建议：**自研轻量 onset/BPM**（1024/2048 点 FFT + 谱通量峰拾取即可覆盖"节奏驱动灯光"需求），或选用非 copyleft 实现。`esphome-audio-reactive` 为 MIT（可作**思路参考**，非直接依赖第三方代码）。

#### 12.1.4 对 `Q3` 的判定（⚠ 标题原为「对 `Q3=B` 的最终判定」，**Q3 已反转为 A**）

| 维度 | 联网核实结论 | 对 `Q3=B` 的影响 |
|---|---|---|
| 编解码器驱动 | `esp_codec_dev ≥ v1.5.11` 已修 IDF v6.0 构建，ES7210 录音受支持 | ✅ 软件可行 |
| 硬件拓扑 | ES8311(DAC)+ES7210(ADC) 共 I2S 全双工有**官方示例 + 工程范式** | ✅ 软件可行 |
| 节拍算法 | 官方/工程已有 S3 实时 onset+BPM+phase 实现 | ✅ 软件可行 |
| 算力量化 | **未找到可靠来源** | ⚠️ 需上机实测（残余不确定） |
| **本项目硬件** | ES7210 **未接线**（`nest_audio.h:19`；`page4_music_plan.md:26`） | ❌ **硬阻塞（与软件无关）** |

**判定（⚠ 已按 Q3=A 修订）**：上表**软件侧 3 项全部"可行"**、**唯一 ❌ 是硬件未接线**。原据此得出「`Q3=B` 仍然成立」——**该结论已作废**（用户本轮定 **Q3=A**）。**修订后判定**：
1. **软件侧无阻塞**（本表前 3 行）；
2. **唯一且决定性的先决条件 = ES7210 接线**（C8，**P0 级**）；
3. 屏 5 **本期要做**（批次 7，见 §15）。

**若硬件接线到位**，软件侧风险建议从 §8 风险 3 的「高×高」**下调为「中×中」**：可直接复用 `esp_codec_dev`（录音）+ 官方 `i2s_es7210_tdm` 模板（TDM）+ 自研轻量 Beat Engine（避 GPL）。⚠️ **本次修订（Q3 反转为 A）**：原「**本期维持 Q3=B**：`nest_world_rhythm.c` 占位 + `nest_beat.h` 接口 + `AUDIO_MIC` 枚举，`nest_audio_source_request(AUDIO_MIC)` 返回 `ESP_ERR_NOT_SUPPORTED`」**作废**——屏 5 本期要做（批次 7，见 §15）；**接线仍是唯一先决条件**（C8）。

---

### 12.2 调研项 B：LVGL 9 可中断转场 + 星场/氛围动效

**结论先行**：LVGL 9 **原生不提供**可中断 / 可反向 / 可读进度的屏幕转场——`lv_screen_load_anim` 在动画期间**禁用全部输入**、**无进度读取 API**、**无反向接口**（官方文档明确）。→ **可中断转场状态机**与**星场/氛围动效的编排层**必须**自研**；但**动画图元**（`lv_anim` 缓动路径、`lv_canvas`、`lv_line`、`lv_arc`、`lv_image` transform）是原生的、可直接复用。性能上，ESP32-S3 QSPI 360×360 RGB565 官方基准 **55–60 FPS**，余量充足。**对批次 ③ 无设计变更（自研状态机是既定方案）；对批次 ④ 是利好（星场可用 `lv_canvas` + PSRAM 缓冲实现）。**

#### 12.2.1 `lv_screen_load_anim` 的能力边界（原生可中断性）

| 能力 | LVGL 9 原生是否支持 | 证据 | 可信度 |
|---|---|---|---|
| 一次性方向转场（OVER/OUT/MOVE/FADE/NONE） | ✅ 支持 | 官方 API 列举全部 transition_type | **官方文档** |
| 转场期间**读取进度 / progress** | ❌ **无 API** | 文档仅描述动画时长/延迟，**无进度读取接口** | **官方文档** |
| 中途**反向（reverse mid-way）** | ❌ **不支持** | 无相关 API | **官方文档** |
| 中途**中断 / 接管（interrupt）** | ❌ **不支持** | 原文：**"All inputs are disabled during the screen animation."** / **"All input device events (e.g. touch, keys, etc) are disabled during the Screen's animation."** | **官方文档** |
| 动画结束自动删除旧屏 | ✅ (`auto_del`) | 官方 | **官方文档** |

来源：[LVGL 9.0 Objects 文档](https://docs.lvgl.io/9.0/overview/obj.html)、[LVGL 9.5 Screens 文档](https://lvgl.io/docs/open/9.5/common-widget-features/screens)。

> **结论**：`lv_screen_load_anim` 只适用于**"一次性、不可中断、动画期间冻结输入"**的简单转场（如预置淡入）。本项目要求的**手势驱动、可反向、可中断、三层同步**转场**必须自研**——**印证** §6.5 / §8 风险 2 与批次 ③ 的 `transition_context_t` 设计，**无需修改**。

#### 12.2.2 性能边界（60FPS 可达性，官方基准）

| 指标 | 官方基准值 | 来源 | 可信度 |
|---|---|---|---|
| ESP32-S3 QSPI 360×360 RGB565 | **55 fps**（另一 S3 变体行 **60 fps**） | [ESP-Techpedia LCD Overview](https://docs.espressif.com/projects/esp-techpedia/en/latest/esp-friends/advanced-development/lcd-application-note/overview.html) | **官方文档** |
| 该基准 SRAM 占用 | **≈ 518 KB**（≈ 2×全屏缓冲 360×360×2=253KB×2，即**全屏双缓冲**） | 同上 | **官方文档** |
| 基准测试方法 | `esp_lvgl_adapter` + **LVGL v9.4.0** 官方 Benchmark | 同上 | **官方文档** |
| QSPI 双屏异显 360×360 | **≈ 20 fps**（说明 QSPI 带宽是敏感瓶颈） | [ESP-Techpedia SPI/QSPI 问题总结](https://docs.espressif.com/projects/esp-techpedia/zh_CN/latest/esp-friends/advanced-development/lcd-application-note/spi-qspi-summary.html) | **官方文档** |

**官方优化要点（可直接落 sdkconfig / 驱动，供 Engineer 使用）** —— 来源：[ESP-Techpedia SPI/QSPI 总结](https://docs.espressif.com/projects/esp-techpedia/zh_CN/latest/esp-friends/advanced-development/lcd-application-note/spi-qspi-summary.html)、[esp_lvgl_adapter 文档](https://documentation.espressif.com/projects/esp-iot-solution/en/latest/display/tools/esp_lvgl_adapter.html)（均 **官方文档**）：

| 项 | 官方建议值 | 说明 |
|---|---|---|
| `spi_bus_config_t.max_transfer_sz` | **`LCD_H_RES × 20~60 行 × 2`** | 分行 DMA；块越小，PSRAM→SRAM 回退拷贝临时缓冲越小 |
| `esp_lcd_panel_io_spi_config_t.trans_queue_depth` | **2~4** | 排队事务越少，同时存在的缓冲副本越少 |
| SPI ISR 与 LVGL 任务核 | **固定同一 CPU 核**（`isr_cpu_id` = `xTaskCreatePinnedToCore` 的 core） | 官方指出 `spi_bus_lock` 多核有竞态 |
| `LV_ATTRIBUTE_FAST_MEM_USE_IRAM` | **关闭**（省内部 SRAM） | 默认已关闭 |
| `CONFIG_SPIRAM_XIP_FROM_PSRAM` | `y`（S3） | 释放 cache 给 DMA |
| `CONFIG_LV_OBJ_STYLE_CACHE` | `y` | 样式缓存提速 |
| `CONFIG_LV_DRAW_SW_DRAW_UNIT_CNT` | **2**（S3/P4） | 双绘制线程并行渲染 |
| `CONFIG_LV_DEF_REFR_PERIOD` | **15**（≈66FPS） | 刷新周期 |
| `CONFIG_FREERTOS_HZ` | **1000** | 提升定时精度 |

> ⚠️ **PSRAM→SRAM 回退拷贝风险（官方明确）**：ESP-IDF SPI 驱动**不能直接 DMA PSRAM 数据**，会在内部 SRAM 重新分配临时缓冲并 `memcpy`，Wi-Fi/BLE 并存时可能导致 `color trans fail` / **LVGL 任务 WDT 复位**（来源同上，**官方文档**）。
> → **对本项目的直接含义**：**LVGL draw buffer 必须留内部 DMA SRAM**（§7 已如此，`nest_lcd.c:507-512` 的 360×40×2=115.2KB 分行缓冲符合要求）；星场像素缓冲放 PSRAM 可以，但**参与 flush 的颜色数据必须可 DMA**，否则触发上述回退拷贝。

#### 12.2.3 开源参考（星场 / 粒子 / 氛围）

| 项目 | 内容 | 平台 / 许可 | 可信度 |
|---|---|---|---|
| [stuartparmenter/lvgl-canvas-fx](https://www.github.com/stuartparmenter/lvgl-canvas-fx) | 基于 **LVGL Canvas** 的 20+ 效果，含 **`starfield`（闪烁星 + 偶发流星）**、`warp`（超空间星场）、`plasma`/`aurora` 等；**实测 FPS：64×64=60、128×64≈30、800×480≈7**；须 PSRAM | ESPHome / LVGL Canvas | **有实测数据的工程** |
| [thomasrunge/esp32megademo](https://github.me/thomasrunge/esp32megademo) | 经典 demo 效果（**starfield**、vectorballs、scroller、image rotation），算法源自 `flightcrank/demo-effects` | Arduino / LovyanGFX / ESP32 | **工程（可运行 demo）** |
| [CSDN《LVGL 粒子系统》](https://blog.csdn.net/gitblog_00204/article/details/150955212) | **粒子池预分配** + `lv_anim` 缓动路径（linear/ease/bounce/overshoot）+ 按 FPS **动态增减粒子数** | LVGL（博客代码） | **仅博客观点** |
| LVGL 官方 animation | `lv_anim` 缓动/路径、`lv_timer` | LVGL | **官方文档** |

> **要点**：星场/氛围效果的**公共范式**只有两种——①「**`lv_canvas` 像素缓冲 + `lv_timer` 逐帧更新**」（画质/密度高，但**分辨率越高帧率掉得越快**，`lvgl-canvas-fx` 实测 64×64@60FPS → 800×480@7FPS）；②「**大量小对象 + `lv_anim`**」（对象多时 LVGL 渲染压力大）。**二者都不属于 LVGL "原生转场"能力，都需自研编排。**

#### 12.2.4 「原生可用 vs 必须自研」分界结论 + 对批次 ③/④ 的影响

| 能力项 | 原生可用 | 必须自研 | 影响的批次/风险 |
|---|---|---|---|
| 一次性转场（淡入/推入） | ✅ `lv_screen_load_anim` | — | 仅用于简单场景 |
| **可中断/可反向/读进度转场** | ❌ | ✅ **转场状态机**（progress / reverse / interrupt / tick） | **批次 ③**（`transition_context_t`，**无设计变更**） |
| 动画缓动 / 时间线 | ✅ `lv_anim` 路径、`lv_timer` | — | 复用于粒子/呼吸/相位 |
| 星点/粒子/连线**图元** | ✅ `lv_line` / `lv_arc` / `lv_canvas` / `lv_obj` transform | — | 批次 ④ 图元层 |
| 星场/氛围**编排层** | ❌ | ✅ spawn / update / cull + 与事件相位耦合 | **批次 ④**（COSMOS 星场） |
| **转场期间输入解冻** | ❌（原生动画强制禁输入） | ✅ 自研转场**自行管理输入解冻时机** | 批次 ③ 交互体验 |

**对编码批次的影响**：
- **批次 ③（交互引擎）——无设计变更**：`lv_screen_load_anim` 本就不能满足需求，**自研状态机是既定方案**（§6.5、§8 风险 2、`coding_plan.md` 批次 ③）。**新增确认点**：因原生动画期间**强制禁输入**，自研转场**必须自己管理输入解冻时机**，不能依赖 LVGL 的输入状态。
- **批次 ④（五世界 + 覆盖层）——利好**：COSMOS 星场用 `lv_canvas` + **PSRAM 缓冲** + `lv_timer` 增量更新**可行**；结合 S3 QSPI 360×360 官方 **55–60 FPS** 基准，余量充足。落地注意：**draw buffer 留内部 DMA SRAM**（§7），`max_transfer_sz` / `trans_queue_depth` / **SPI ISR 与 LVGL 同核**按 §12.2.2 官方参数执行。
- **§8 风险重估**：**风险 2**（转场状态机）维持「中×高」，但**边界已由官方文档证实**——原生确实不支持，自研是**唯一路径**而非重复造轮子；**风险 5**（LVGL 未绑核）获**官方**支撑（SPI ISR 与 LVGL 同核），建议**批次 1 的绑核验证项提升优先级**；**风险 7**（LVGL 组件不可改）不受影响——本节所有方案**只用公开 API**。

---

### 12.3 来源清单（含可信度标签）

| # | 来源 | URL | 可信度 | 用于 |
|---|---|---|---|---|
| 1 | esp_codec_dev v1.5.11 changelog | https://components.espressif.com/components/espressif/esp_codec_dev/versions/1.5.11/changelog | 官方文档 | A-1（IDF v6.0 构建修复） |
| 2 | esp_codec_dev v2.0.0-beta1 changelog | https://components.espressif.com/components/espressif/esp_codec_dev/versions/2.0.0-beta1/changelog | 官方文档 | A-1（beta 破坏性变更） |
| 3 | esp_codec_dev README（支持列表） | https://github.com/espressif/esp-adf/tree/60054d26e02b358de2ac3db0d2b631a46ae240b8/components/esp_codec_dev | 官方文档 | A-1（ES7210 支持） |
| 4 | esp-bsp commit（ES7210/ES8311 驱动废弃） | https://github.com/espressif/esp-bsp/commit/b637e64b8f07a502036759ed26862af920a3e835 | 官方文档 | A-1 |
| 5 | ESP-IDF `i2s_es7210_tdm` 示例 | https://github.com/espressif/esp-idf/tree/97d95853/examples/peripherals/i2s/i2s_codec/i2s_es7210_tdm | 官方文档 | A-2（TDM 4 麦，S3 支持） |
| 6 | ESP-IDF I2S 文档（TDM / 全双工） | https://docs.espressif.com/projects/esp-idf/en/v5.4/esp32s3/api-reference/peripherals/i2s.html | 官方文档 | A-2（同端口全双工） |
| 7 | LiveKit `custom_hardware`（DeepWiki） | https://deepwiki.com/livekit/client-sdk-esp32/4.4-example-utilities | 有实测数据的工程 | A-2（ES8311+ES7210 全双工范式） |
| 8 | ESPHome ES7210 组件 | https://esphome.io/components/audio_adc/es7210 | 官方文档 | A-2（共享 I2S，地址 0x40） |
| 9 | absent42/esphome-audio-reactive | https://github.com/absent42/esphome-audio-reactive | 有实测数据的工程 | A-3（S3 实时 onset/BPM/phase，ES7210 板） |
| 10 | aubio 官网 / phatpaul/aubio-esp32 | https://aubio.org/?desc=1 / https://github.com/phatpaul/aubio-esp32 | 官方文档 / 工程库 | A-3（算法库，GPL-3.0） |
| 11 | aubio 算法（DeepWiki） | https://deepwiki.com/aubio/aubio/3.4-audio-analysis-algorithms | 有实测数据的工程 | A-3（onset 管线） |
| 12 | LVGL 9.0 Objects / 9.5 Screens 文档 | https://docs.lvgl.io/9.0/overview/obj.html / https://lvgl.io/docs/open/9.5/common-widget-features/screens | 官方文档 | B-1（禁输入、无进度/反向） |
| 13 | ESP-Techpedia LCD Overview（FPS 基准） | https://docs.espressif.com/projects/esp-techpedia/en/latest/esp-friends/advanced-development/lcd-application-note/overview.html | 官方文档 | B-2（S3 QSPI 360×360 = 55–60 fps） |
| 14 | ESP-Techpedia SPI/QSPI 问题总结 | https://docs.espressif.com/projects/esp-techpedia/zh_CN/latest/esp-friends/advanced-development/lcd-application-note/spi-qspi-summary.html | 官方文档 | B-2（优化参数、回退拷贝、绑核） |
| 15 | esp_lvgl_adapter 文档 | https://documentation.espressif.com/projects/esp-iot-solution/en/latest/display/tools/esp_lvgl_adapter.html | 官方文档 | B-2（sdkconfig 调优） |
| 16 | stuartparmenter/lvgl-canvas-fx | https://www.github.com/stuartparmenter/lvgl-canvas-fx | 有实测数据的工程 | B-3（starfield 实测 FPS） |
| 17 | thomasrunge/esp32megademo | https://github.me/thomasrunge/esp32megademo | 工程（demo） | B-3（starfield 实现） |
| 18 | CSDN 粒子系统 / CSDN 转场优化 | https://blog.csdn.net/gitblog_00204/article/details/150955212 | 仅博客观点 | B-3（粒子池思路） |

> **未找到可靠来源的项**：**ES7210 + Beat Engine 在 ESP32-S3 上的绝对 CPU 占用率 / 毫秒级算力开销**（仅 `esphome-audio-reactive` 暴露仪表接口，未公开具体数值）。本节**未编造**该项数据，已标记为需上机实测。

**一句话总结**：**调研项 A**——软件栈（`esp_codec_dev ≥ v1.5.11` + IDF v6.0.2 + 官方 `i2s_es7210_tdm` 例程 + 可复用的 S3 实时节拍检测工程）**已被官方与工程证明可行，风险低于原估**；⚠️ **原"`Q3=B` 仍成立"已作废**——用户本轮定 **Q3=A**，**唯一障碍收敛为"ES7210 未接线"**（`nest_audio.h:19`，C8/P0，见 §15）；**调研项 B**——LVGL 9 原生 `lv_screen_load_anim` **不支持中途反向 / 读进度 / 中断**（官方文档），**可中断转场状态机与星场/氛围编排层必须自研**（印证批次 ③/④ 既定设计），但**星点/粒子可用 `lv_line`/`lv_arc`/`lv_canvas` + `lv_anim` 原生图元组合**，QSPI 360×360 官方实测 **55–60 FPS** 余量充足。

---

## 13. 增量设计：开机节气动画 + 联网天气

> **本节性质**：用户在确认**屏 0（开机动画）**与**屏 1（表盘）**后提出的两条**增量需求**，其中"屏 1 天气改为联网获取"**推翻**原设计（不再从电子蝴蝶 HDC1080 取温湿度）。本节**只追加**，不改 §0–§12 已有结论；对既有结论的修正（如 `coding_plan.md` §3.1「本期不新增第三方组件」）在**本节内**显式标注。
>
> **可信度口径**同 §12：`官方文档` / `有实测数据的工程` / `仅博客观点`；查不到写「未找到可靠来源」，**不编造接口名/字段名/额度数字**。

---

### 13.0 结论先行（TL;DR）

| 议题 | 结论 |
|---|---|
| **天气数据源** | **首选 和风天气 QWeather**（国内精度高、免费 **5 万次/月**、字段全、HTTPS、带 GeoAPI 定位）；**备选 心知天气 Seniverse / 彩云 Caiyun**（二者免费版**均限非商用**，商用需授权）；**降级方案** OpenWeatherMap（免 Key 门槛低但**中国区精度低**）。商用条款须逐家确认（见 §13.2） |
| **"当地"如何确定** | **推荐：小程序配网时下发城市码（③）→ 落 NVS 持久化（②）为主；IP 定位（①）仅作可选兜底、默认关闭**（ip-api 免费版**禁商用且 HTTPS 要付费**） |
| **证书包体积** | ⚠️ **预期风险不成立**：`CONFIG_MBEDTLS_CERTIFICATE_BUNDLE` **早已开启并已链接进当前 bin**（`sdkconfig:2744,2749`；`build/papillon_nest.map:41923` 实测 `0x107d0 ≈ 66 KB`）→ **增量 ≈ 0**（详见 §13.3.6） |
| **最大体积风险项** | **不是天气链路**（增量约 50–100 KB），而是**节气开机美术资源若按"24 套独立素材"做**——按现有彩蝶 `0.8 MB/套` 估算将达 **≈ 19 MB > app 分区 15 MB**，**物理上不可行**。→ **必须走参数化（方案②），增量 ≈ 0**（详见 §13.6） |
| **节气模块排批** | `nest_solar_term`（纯整数、零依赖）**排入批次 2**（被批次 6 开机动画与批次 4 NATURE 复用）；开机节气动画 + 联网天气 → **新增批次 6**。**批次 1–5 顺序不变** |
| **天气任务绑核** | **新建独立任务 `nest_weather`：绑 core 0、优先级 3、栈 8 KB**，由通知/定时驱动，**绝不阻塞** `app_main`（CPU1）与解码任务（`nest_player.c:32` = CPU1） |
| **节气判据** | ✅ **已定 B（按当天所处节气）** —— 常驻，约每 15 天缓变；**A（仅交节日）作布尔分支保留**。详见 §13.7 |

---

### 13.1 增量需求 A：屏 1 天气改为联网获取 —— 现状盘点（读代码，逐条给行号）

| # | 检查项 | 现状 | 证据（`file:line`） |
|---|---|---|---|
| A1-1 | `esp_http_client` 是否已声明 | **否**。`PRIV_REQUIRES` 无 `esp_http_client` / `esp-tls` / `esp_http_client` | `main/CMakeLists.txt:23-43` |
| A1-2 | `esp_netif` / `esp_wifi` / `lwip` | **已有** | `main/CMakeLists.txt:33`（esp_netif）、`:35`（esp_wifi）、`:40`（lwip） |
| A1-3 | TLS 根证书包 | **已启用且已链接进 bin**：`CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y`、`_DEFAULT_FULL=y`、`MAX_CERTS=200` | `sdkconfig:2744`、`:2749`、`:2754` |
| A1-4 | 证书包**实际体积** | 已链接：`x509_crt_bundle.S.obj` 的 `.rodata = 0x107d0 ≈ 66 KB`；官方样例贡献 `67,810 B` | `build/papillon_nest.map:41919-41923`；官方 IDF Size 文档 |
| A1-5 | TLS 栈 | mbedTLS（默认）；wolfSSL 支持已在 v6.0 移除 | `sdkconfig:1444`（`ESP_TLS_USING_MBEDTLS=y`）；IDF v6.0 迁移指南 |
| A1-6 | HTTPS 客户端开关 | **已开** | `sdkconfig:1689`（`ESP_HTTP_CLIENT_ENABLE_HTTPS=y`） |
| A1-7 | JSON / cJSON | ⚠️ **IDF v6.0 已移除内置 `json` 组件**——必须改用 `espressif/cjson` 组件 | IDF v6.0 迁移指南（官方）；`main/idf_component.yml:1-6`（现仅 idf+lvgl） |
| A1-8 | 现有第三方依赖 | 仅 `idf` + `lvgl/lvgl 9.2.2` | `main/idf_component.yml:1-6`、`dependencies.lock` |
| A1-9 | **SNTP 同步完成点** | 回调 `sntp_sync_cb()` → 置 `s_time_synced` + 回写 RTC；查询接口 `nest_time_is_synced()` | `nest_time.c:48-54`、`:113-116` |
| A1-10 | **Wi-Fi `CONNECTED` 如何被上层感知** | **轮询**（无公开事件/回调注册）：`nest_wifi_get_state()` 返回静态 `s_state`；上层在 `app_main` 主循环轮询 | `nest_wifi.c:208-210`、`:24`；`app_main.c:395-400`；置 CONNECTED 于 GOT_IP：`nest_wifi.c:125` |
| A1-11 | 开机动画触发点 | `nest_ui_show_boot()`（晚于 `nest_lcd_init` / `nest_time_init`） | `app_main.c:332`；`nest_lcd_init` 在 `:314`、`nest_time_init` 在 `:328` |
| A1-12 | 温湿度协议字段 | `temperature_c_x100` / `humidity_percent_x100`（状态包 v3，15 B） | `nest_papillon_protocol.h:56-57`、`:11-12` |
| A1-13 | 温湿度 UI 使用点 | 见 §13.4 逐条处置 | `nest_ui.c:205-222`、`:550-554`、`:1049-1077` |
| A1-14 | 分区/Flash | app = `0xF00000` = **15 MiB**；当前 bin ≈ 3.19 MiB | `partitions.csv:5`；`build/papillon_nest.bin`（3,341,568 B） |
| A1-15 | 主任务 affinit | `app_main` 绑 **CPU1** | `sdkconfig.defaults:40`（`CONFIG_ESP_MAIN_TASK_AFFINITY_CPU1=y`） |

**关键更正（相对 team-lead 的预期）**：team-lead 担心"TLS 证书包是最易漏掉的体积项"——**实测该包早已在 bin 内（≈66 KB），增量≈0**。真正的大体积风险是**节气美术资源**（§13.6）。

**现状 → 需要新增的依赖（对比）**：

| 依赖 | 现状 | 增量动作 |
|---|---|---|
| `esp_http_client` | 未声明 | 加入 `main/CMakeLists.txt` 的 `PRIV_REQUIRES` |
| `esp-tls` | 间接（mbedTLS 在） | 显式加入 `PRIV_REQUIRES`（可选，`esp_http_client` 会拉） |
| `espressif/cjson` | **缺**（IDF v6.0 已移除内置 json） | 加入 `main/idf_component.yml`：`espressif/cjson: "^1.7.19"` |
| TLS 根证书包 | 已开已链接 | **无需改动** |

---

### 13.2 增量需求 A：联网调研 —— 天气数据源与"当地"定位

#### 13.2.1 国内可用免费天气 API 横向对比

| 服务商 | 是否需注册/Key | 实名/企业认证 | 免费额度与限流 | 返回字段（温/现象/湿/风/AQI） | HTTPS | 商用条款 | 稳定性口碑 | 可信度 |
|---|---|---|---|---|---|---|---|---|
| **和风天气 QWeather** | 需 Key（+UID） | 需**实名** | 免费 **5 万次/月**（2025-04-01 起，由"1000 次/天"改为按月）；超量**按量计费**而非断流 | 温和现象/风/AQI 全；湿度在实况中 | ✅ | 免费订阅许可由 CC BY-SA 4.0 改为**和风开发者许可协议**；**适用范围含企业开发者**（须按协议确认商用） | 国内头部，节点多 | `官方文档` |
| **心知天气 Seniverse** | 需 Key（+UID） | 个人可注册 | 免费版 **10 万次/月、1 次/秒、国内 370 城、3 项数据**；V3 接口 | 免费版仅"天气现象+气温"、3 天预报；湿度/AQI 需付费档 | ✅ | **免费版"适合个人开发者"；商用需付费**（开发者套餐 ¥99/年**明确不可商用**） | 面向 IoT/智能硬件 | `官方文档` |
| **彩云天气 Caiyun** | 需 Key | 个人可自助开通 | 免费 **1000 次/天**（另一页面写"免费版 20 次"试用）；付费 ¥300/月起 | 温/湿/风/AQI/现象全，含分钟级降水 | ✅ | 商用需**付费套餐**（个人 ¥8/万次起） | 分钟级降水见长 | `官方文档` |
| **OpenWeatherMap** | 需 Key | 无需实名 | 免费 **1000 次/天**（60 次/分）；经典端点 **~100 万次/月** | 温/现象/湿/风全；AQI 单独端点 | ✅（One Call 3.0 需绑卡） | 免费档面向个人/小应用；商用建议付费 | **中国区站点少→精度下降**（官方/第三方自述） | `官方文档` + `仅博客观点`（精度评价） |

> **未找到可靠来源**：各服务商"**长期稳定性 SLA 的逐年实测数据**"——公开资料仅有各家自述（如彩云"99.9% 可用"），无独立第三方长期抽样；**未编造**。

**推荐（首选 / 备选 / 降级）**：
- **首选：和风天气 QWeather**——免费额度最大（5 万/月，约等于本项目 30–60 min 一次刷新绰绰有余）、字段最全（温度/现象/风/AQI）、自带 GeoAPI（城市搜索/经纬度反查）、国内节点延迟低。**商用前须按"和风天气开发者许可协议"确认免费档是否可商用**。
- **备选：心知天气 / 彩云天气**——均需商用授权（心知 ¥599/年起；彩云 ¥300/月起）。若产品对"分钟级降水/AQI"有强需求，彩云更合适。
- **降级方案**：无 Key 或合同未定时，可用 **OpenWeatherMap 免费档**（门槛最低），但接受**中国区精度较低**；或在**完全离线**时仅显示 RTC 时间 + 上次缓存（见 §13.3.4 降级）。

#### 13.2.2 "当地"如何确定（三方案对比）

| 方案 | 可行性 | 成本 | 离线表现 | 用户操作负担 | 合规/商用坑 | 可信度 |
|---|---|---|---|---|---|---|
| ① **IP 地理定位** | 可（无需输入） | 低 | ❌ 无网即失效 | **零**（自动） | **ip-api.com 免费版禁止商用、且 HTTPS 为付费特性**（官方 FAQ 明示）；`ip.taobao.com` 有行政区划码但为**非官方、无文档保障**的接口；高德/百度 IP 定位需 Key+审核 | `官方文档`（ip-api）/ `仅博客观点`（高德/百度） |
| ② **手动选城市（存 NVS 城市码）** | 可 | 低 | ✅ **离线可用** | 中（用户需选一次） | 无网络依赖，最干净 | `官方文档`（和风 LocationID / 行政区划码） |
| ③ **小程序下发** | 可（复用现有 BLE 配网/小程序链路） | 低 | ✅（已存 NVS） | 低（配网时顺带） | 需扩展配网协议字段（BLE provisioning） | `有实测数据的工程`（`nest_wifi_prov.*` 现有链路） |

**推荐**：**③ + ② 组合为主**——**"小程序配网时顺带下发城市码 → 写 NVS"**，既零额外用户负担，又**离线可用**（重启后立即可显示上次城市）。**① 仅作可选兜底且默认关闭**（因 ip-api 免费版禁商用）。城市标识统一用**和风 LocationID 或国标行政区划码**（存 NVS，与 provider 解耦，见 §13.3.3）。

---

### 13.3 增量需求 A：固件落地设计（本文核心）

#### 13.3.1 新模块 `nest_weather.c/.h` —— 对外接口（纯 C）

```c
/* nest_weather.h —— thin header + 私有状态放 .c（沿用 nest_* 风格，AGENTS.md:58-59） */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "esp_err.h"

typedef enum {
    NEST_WEATHER_IDLE = 0,   /* 未开始 / 无城市 */
    NEST_WEATHER_FETCHING,   /* 正在拉取 */
    NEST_WEATHER_OK,         /* 数据新鲜 */
    NEST_WEATHER_STALE,      /* 有数据但已过新鲜期 / 拉取失败仍展示旧值 */
    NEST_WEATHER_ERROR,      /* 无城市 / 连续失败超阈值 */
} nest_weather_state_t;

/* 天气现象为"归一化"枚举，与 provider 私有 code 解耦（adapter 负责映射） */
typedef enum {
    NEST_WEATHER_COND_UNKNOWN = 0,
    NEST_WEATHER_COND_CLEAR,     /* 晴 */
    NEST_WEATHER_COND_CLOUDY,    /* 多云 */
    NEST_WEATHER_COND_OVERCAST,  /* 阴 */
    NEST_WEATHER_COND_RAIN,      /* 雨 */
    NEST_WEATHER_COND_SNOW,      /* 雪 */
    NEST_WEATHER_COND_FOG,       /* 雾/霾 */
} nest_weather_cond_t;

typedef struct {
    bool      valid;          /* 是否有可用数据 */
    bool      stale;          /* 是否陈旧（UI 据此降级显示） */
    int16_t   temp_c_x100;    /* 气温 ×100（与协议同标度，便于复用格式化） */
    uint16_t  humidity_x100;  /* 湿度% ×100，可为 0 表示未知 */
    uint16_t  wind_kph_x10;   /* 风速 ×10，可为 0 表示未知 */
    uint8_t   cond;           /* nest_weather_cond_t */
    uint8_t   aqi;            /* 空气质量，0=未知 */
    time_t    observed_at;    /* provider 报告的观测时间（未知则=fetched_at） */
    time_t    fetched_at;     /* 本地成功抓取时间 */
} nest_weather_snapshot_t;

esp_err_t nest_weather_init(void);                        /* 建任务 + 载入 NVS 城市 */
void      nest_weather_set_city(const char *city_id);     /* 写 NVS + 触发刷新 */
const char *nest_weather_get_city(void);
void      nest_weather_request_refresh(void);             /* 手动触发（配网完成/进屏1） */
const nest_weather_snapshot_t *nest_weather_get(void);    /* 只读快照（KISS，无回调） */
nest_weather_state_t nest_weather_state(void);
```

> **不编造 provider JSON key/字段**：所选 provider 的响应字段名（如各家的 `now.temp` 结构）**待选型定后由 adapter 填写**，本节只定义**归一化内部模型**。这与 team-lead"不要编造任何接口或字段"的要求一致。

#### 13.3.2 内部状态机与刷新策略

```mermaid
stateDiagram-v2
    [*] --> IDLE
    IDLE --> FETCHING: 有城市 且 Wi-Fi CONNECTED 且 SNTP 已同步
    FETCHING --> OK: HTTP 200 + 解析成功
    FETCHING --> STALE: 失败 且 已有旧数据
    FETCHING --> ERROR: 失败 且 无旧数据 / 连续失败>N
    OK --> STALE: 超过新鲜期(TTL) 且 今日未成功刷新
    STALE --> FETCHING: 到达退避后的重试时刻
    ERROR --> FETCHING: 到达退避后的重试时刻
    OK --> FETCHING: 到达刷新周期
```

| 策略 | 取值 | 理由 |
|---|---|---|
| 成功刷新周期 | **30–60 min**（建议 30 min） | 天气变化慢；远离 provider 限流；流量可忽略（见 §13.3.6） |
| 失败退避 | **指数退避**：5 min → 10 → 20 → 40 → 封顶 60 min；或限流(429)时退避到"下一个整点" | 避免无网/被限流时空转打点 |
| 新鲜期 TTL | = 刷新周期 × 1.5 | 超过即标记 `STALE`（UI 表达"陈旧"） |
| 触发前置条件 | `nest_wifi_is_connected()` **且** `nest_time_is_synced()` | HTTPS 验签需正确系统时间（见 §13.3.5 时序） |

**断网降级**：拉取失败时**不清空数据**——保留上次 `OK` 快照，置 `stale=true`；UI 由"陈旧"信号自行降级（如温度标签转灰/加时间戳/加 `·` 前缀）。`snapshot.valid==false` 时（从未成功过）UI 显示占位 `--`。

#### 13.3.3 缓存策略（**绝不高频写 NVS**）

| 数据 | 存放 | 理由 |
|---|---|---|
| 城市码 `city_id` | **NVS**（写频率=用户改城时） | 重启需恢复；写入低（用户级操作） |
| 最后一次成功抓取时间戳 `fetched_at` | **NVS**（仅在成功刷新时写，≤1 次/30 min） | 用于判断重启后缓存是否仍新鲜 |
| **最后一次成功的天气数据**（温度/现象/AQI…） | **NVS**（仅在成功刷新时整块写一条 blob，≤1 次/30 min） | 使**重启后可立即显示**上次天气（离线友好）；30 min 写入间隔对 NVS 磨损可忽略 |
| 当前 `STALE/ERROR` 等运行时状态 | **仅 RAM** | 无需持久化 |
| 退避计数 / 下次重试时刻 | **仅 RAM**（可由 `fetched_at` 重算） | 减少写入 |

> **反例（明确禁止）**：把"每次拉取/每次进屏"都写 NVS —— 会显著消耗 NVS 擦写寿命并引入 flash 操作抖动。**写 NVS 的唯一入口 = 成功刷新（≥30 min 一次）**。

#### 13.3.4 任务模型与绑核（**核心**）

**结论：新建独立 FreeRTOS 任务 `nest_weather`，绑 core 0、优先级 3、栈 8 KB；由通知/定时驱动，HTTP 阻塞只发生在该任务内。**

| 参数 | 取值 | 依据 |
|---|---|---|
| **绑核** | **core 0** | CPU1 已被占用：`app_main` 忙循环（`sdkconfig.defaults:40`，5 ms 周期 `app_main.c:30`）+ 解码任务（`nest_player.c:32` `NEST_PLAYER_TASK_CORE=1`）。天气走网络 I/O + 短时 TLS 加解密，绑 CPU0 既贴近 Wi-Fi 栈（Wi-Fi/BLE 系统任务默认在 CPU0）又不与解码抢核 |
| 优先级 | **3** | 低于 `app_main`（LVGL/交互优先）与解码（prio 4，`nest_player.c:31`）；与 `nest_music_sync`（prio 3，core 0）同级，二压均不敏感 |
| 栈 | **8 KB** | TLS 握手（mbedTLS）+ cJSON + 响应缓冲是栈大户；参考现有任务栈：解码 6 KB、music_sync 4 KB（`nest_player.c:30,33`） |
| 驱动方式 | `xTaskNotify` / 定时 `vTaskDelay` 轮询状态 | **不 busy-poll**；`notify` 由 IP_EVENT 或配网完成回调触发一次 |
| 与主循环关系 | 主循环（CPU1）**只读** `nest_weather_get()` 快照刷新 UI | **HTTP 绝不在 `app_main` 循环里同步调用**（会卡死 5 ms 主循环） |

> **与既有任务的核分配全景**（避免争核）：CPU0 = Wi-Fi/BLE 系统 + `nest_music_sync`(prio3) + **`nest_weather`(prio3, 新)** + 未绑核的 LVGL(`nest_lcd.c:532` `xTaskCreate`，无 affinity) 与 ESP-NOW burst(`nest_espnow.c:99`) / Wi-Fi 扫描(`nest_wifi_ui.c:486`)；CPU1 = `app_main` + `nest_player`。**天气任务不与解码/主循环争 CPU1**。（LVGL 未绑核问题见 §12.2.2 与 §8 风险 5，建议批次 1 验证项显式绑核。）

#### 13.3.5 时序：SNTP 与 HTTPS 的先后（挂接点）

```mermaid
sequenceDiagram
    participant WIFI as nest_wifi (CPU0)
    participant TIME as nest_time
    participant SNTP as esp_netif_sntp
    participant WX as nest_weather task (CPU0)
    participant HTTP as esp_http_client + mbedTLS
    participant HEAP as NVS

    WIFI->>TIME: IP_EVENT_STA_GOT_IP (nest_wifi.c:125 置CONNECTED)
    TIME->>SNTP: start_sntp_once() (nest_time.c:56-67)
    SNTP-->>TIME: sntp_sync_cb() 置 s_time_synced (nest_time.c:48-54)
    Note over WX: WX 任务轮询: nest_wifi_is_connected() && nest_time_is_synced()
    WX->>HEAP: 读 city_id (NVS)
    WX->>HTTP: GET https://<provider>?location=<city_id>  (需时间正确→验签)
    HTTP-->>WX: 200 JSON
    WX->>WX: cJSON 解析 → 归一化 snapshot
    WX->>HEAP: 写 fetched_at + 天气 blob (≤1次/30min)
    WX->>WX: 置 state=OK
    Note over WX: UI(CPU1) 只读 nest_weather_get()
```

**挂接点结论**：天气拉取**必须排在 `nest_time_is_synced()==true` 之后**（`nest_time.c:113`）；`nest_weather` 任务以 `nest_wifi_is_connected()`（`nest_wifi.h:38`）与 `nest_time_is_synced()` 两个**只读谓词**作为前置门，**不侵入 `nest_time`/`nest_wifi`**（无需新增回调，符合"读快照、无回调风暴"约定）。

#### 13.3.6 资源预算（增量）

| 资源 | 增量估算 | 依据 |
|---|---|---|
| **Flash：TLS 根证书包** | **≈ 0**（已链接 ≈66 KB） | `build/papillon_nest.map:41923`（`0x107d0`）；官方 ~67,810 B |
| Flash：`esp_http_client` + `esp-tls` 代码 | 约 **+20~40 KB**（估） | 现有 bin 已含 mbedTLS；HTTP 客户端代码为净增；`仅估计，需 `idf.py size-components` 实测` |
| Flash：`espressif/cjson` | 约 **+10~30 KB**（含 parse/print）；单文件最小形态约 2 KB | `仅博客观点`（实测 ~2 KB 最小）+ 工程常识 |
| Flash：`nest_weather.c` 代码 | 约 **+3~6 KB** | 状态机 + adapter + NVS 读写 |
| **Flash 合计（估）** | **约 +50~100 KB** | 相对 app 15 MiB（余量 >11 MiB）**无压力** |
| RAM：任务栈 | **8 KB**（静态） | §13.3.4 |
| RAM：TLS 握手瞬时峰值 | 约 **30~50 KB**（临时，握手后释放） | `MBEDTLS_SSL_IN_CONTENT_LEN=16384`+`OUT=4096`（`sdkconfig:2706-2707`）+ 会话缓冲；**走内部堆，非 PSRAM** |
| RAM：JSON 响应缓冲 | 约 **4~8 KB**（临时） | 单次响应通常 1~3 KB |
| **每日流量** | 约 **48 次 × 1~3 KB ≈ 50~150 KB/天**（30 min 一次） | 可忽略 |

> **注意**：`esp_http_client` 的 `esp-tls` 会引入 mbedTLS 客户端代码路径；若此前 bin **未走 TLS 客户端**，mbedTLS 的握手/证书链代码可能为**净增**（数万字节）。**建议实现后以 `idf.py size-components` 核实**（本项为估算，非实测）。

---

### 13.4 增量需求 A：温湿度字段的去留（裁决 + 逐处处置）

**裁决：保留协议解析，UI 不再显示。** 理由：`nest_papillon_status_t` 属 **BLE 状态包 v3**（`nest_papillon_protocol.h:11-12,50-62`），**改协议会与 `../papillon` 蝴蝶固件不同步**，违反 `AGENTS.md:95-97`「协议字节变更必须同步 README 与蝴蝶固件」。**驳掉"删字段"**，只做 UI 侧裁剪。

| 位置（`file:line`） | 现状 | **处置** |
|---|---|---|
| `nest_papillon_protocol.h:56-57` | `temperature_c_x100` / `humidity_percent_x100` 字段 | **保留**（协议同步义务，`AGENTS.md:95-97`） |
| `nest_papillon_protocol.c`（解码） | 解析 v3 包 | **保留**（不改解码逻辑） |
| `nest_device_store.h:45` | `nest_papillon_status_t status` 成员 | **保留**（供未来/调试；不显示） |
| `nest_ui.c:204-212` `env_temp_color()` | 温度→颜色映射 | **删除**（改天气后无引用，避免 dead code 警告） |
| `nest_ui.c:214-222` `env_humi_color()` | 湿度→颜色映射 | **删除**（同上） |
| `nest_ui.c:89-90` | `clock_temp` / `clock_humi` label 成员 | **改用途**：重命名/替换为**天气显示 label**（温度/现象） |
| `nest_ui.c:550-554` | 创建温湿度 label（固定槽） | **替换**为天气 label 创建 |
| `nest_ui.c:1049-1054` | 无蝴蝶时置 `--` | **随天气显示逻辑重写** |
| `nest_ui.c:1056-1059` | `clock_status` 文本内联温湿度 | **去掉温湿度部分**，仅保留 mac + 状态 |
| `nest_ui.c:1060-1068` | 用 `env_temp_color`/`env_humi_color` 上色 | **删除**该分支 |
| `nest_ui.c:1072-1077` | `--` 占位 | **随天气显示逻辑重写** |

> ⚠️ **对既有批次的修正（不改原文，在此标注）**：`coding_plan.md` 批次 1 的 **B1-08（R06 温湿度降级：默认隐藏 + Tap 短暂显示）** 被本需求**推翻**——蝴蝶温湿度**不再显示**（无论是否 Tap）。B1-08 相应改为「**删除蝴蝶温湿度 UI，改为天气显示**」（见 §13.8 / `coding_plan.md` 增量）。

---

### 13.5 增量需求 B：开机动画按节气嵌入元素 —— 硬约束与初始化时序

**硬约束**：节气数据可用时机 **从屏 3 提前到开机阶段**——`nest_solar_term` 必须在**开机动画开始前**就绪。

| 项 | 结论 | 依据 |
|---|---|---|
| 模块名 | **`nest_solar_term.c/.h`**（team-lead 命名；`nature_screen_research.md` 用的是 `nest_season.h`，**建议统一为 `nest_solar_term`**，两文档取其一） | — |
| **初始化调用点** | 插在 `app_main()` 的 **`nest_time_init()`（`app_main.c:328`）之后、`nest_ui_show_boot()`（`app_main.c:332`）之前**（即 ≈`:331`） | 节气需**当前日期**，而日期由 `nest_time_init()` 从 RTC 恢复系统时间（`nest_time.c:83-96`）；boot 动画（`:332`）需要节气 |
| 数据来源 | 查表法：`static const uint8_t s_term_day[301][24]`（1900–2200），**纯整数、运行期零浮点** | `nature_screen_research.md` §1.3/§1.5 |
| Flash / 段 | 表放 **`.rodata`（const，随 flash cache 读取）**，体积 **≈7.1 KB** | 同上 §1.5 |
| **是否拖慢开机** | **否**——纯整数查表（表 7.1 KB 已在 flash，cache 命中即 1 次数组索引），开销 **≪ 1 ms**，远小于 `nest_lcd_init()`（QSPI 面板初化）；**已核实**：`nest_time_init` 本身只做 RTC 读 + 事件注册（`nest_time.c:78-111`） | 推算 |

> **注意**：若采用 2-bit 压缩表（`nature_screen_research.md` §1.3，~1.8 KB），来源须**自算生成**（勿直接搬香港天文台表，见该文 §5.1 版权）。

---

### 13.6 增量需求 B：节气 → 动画元素的资源组织（**影响体积与工期最大的一项**）

现状 `main/assets/` = **7.0 MB**（`nest_font_16.c` 2.77 MiB、`color_palette.c` 2.63 MiB、`butterfly_color.c` 0.76 MiB、`butterfly_white.c` 0.32 MiB、`planets/` 0.5 MiB；`nest_font_planet_20.c` 13 KB）。

| 方案 | 体积代价 | 工期 | 与设计/既有资料的关系 | 可行性 |
|---|---|---|---|---|
| **① 24 套独立美术资源**（图片/序列帧） | **巨大**：若每套接近现有彩蝶 `butterfly_color.c`（**0.8 MB**），24 套 ≈ **19 MB > app 分区 15 MiB → 物理不可行**；即便每套仅 1 张 ~50 KB 静态图，也 ≈ **1.2 MB** + 素材生产 | 高（24 套美术 + 24 次导入） | 无复用 | ❌ 不可行 / ⚠️ 高代价 |
| **② 参数化**（复用白蝶/彩蝶资源，节气只调制**颜色 tint、粒子密度、光晕、飞行节奏、色温/亮度**） | **≈ 0**（仅一张 24 行参数表，几百字节） | 低（填 24 行 + 接线到 boot 渲染） | **天然复用** `nature_screen_research.md §3.2` 的 24 行视觉参数（色温/亮度/breath 周期/粒子密度/主色） | ✅ **推荐** |
| ③ 折中（少量分层素材 + 参数化） | 中 | 中 | 部分复用 | 🟡 备选 |

**推荐：方案 ② 参数化**。理由：① 体积≈0 且复用现有 6.6 MB 资产；② 与设计约束"抽象/克制、不做直白四季配色""节气不是按钮"一致（`nature_screen_research.md §3.1`）；③ 直接复用已交付的 `nest_season_visual_t` 24 行参数（该文 §3.3），**几乎零额外美术工期**；④ 与 §13.7 的"连续插值"（该文 §3.4）天然契合。

**对 `coding_plan.md` 批次的影响**：开机节气元素 = **一个小任务**（改 `nest_ui` boot 渲染读 `nest_solar_term` 参数），**不引入大体积资源，不改既有批次顺序**（见 §13.8）。

---

### 13.7 增量需求 B：节气判据 —— 两种判据（**已定 B，A 作布尔分支保留**）

用户原话"**如果当天是 24 节气的一个**"——但**每一天都落在某个节气里**，故判据有两种。**用户已定案 B（按当天所处节气）**（原"须产品确认"作废，见 §13.0 / `coding_plan.md` §8.5）。

| | **判据 A：交节日** | **判据 B：所处节气** |
|---|---|---|
| 语义 | 当天**恰好是交节日**（一年仅 24 天会"变"） | 当天**所处**的节气区间（约每 15 天变一次） |
| 判据函数 | `is_term_day(today)`：比较 `today == (month,day)` 是否命中 24 个交节日期之一 | `current_term(today)`：由 `days_since_term_start` 落到哪个 term（查表 + 区间判断） |
| 元素是否**常驻** | **否**——仅 24 天出现，其余日子开机动画**无节气元素** | **是**——每天都有，随节气**缓变**（配合 §3.4 插值） |
| 与设计一致性 | 弱（"24 天才有"易被感知为偶发彩蛋） | **强**（与"24 节气=连续世界状态""节气不是按钮"一致） |
| 与 NATURE 屏复用 | 需两套判据 | **与 NATURE 屏共用 `current_term`**（`nature_screen_research.md` §1.5） |
| 采用 | — | ✅ **已定 B（定案）**；**A 作布尔分支保留**（不再"须产品确认"） |

**返工防护**：两者**只需换一个判据函数 + 一个"是否常驻"开关**——接口层预留 `nest_solar_term_is_term_day()` 与 `nest_solar_term_current()`，无论产品选哪套都**不改渲染管线**。设计上**按 B 为主路径实现、A 作为布尔分支保留**。

---

### 13.8 增量对 Coding 规划的影响（**批次排布建议**，详见 `coding_plan.md`）

| 新增模块/能力 | 排入批次 | 依赖 | 理由 |
|---|---|---|---|
| **`nest_solar_term.c/.h`**（查表 + 第几候 + 24 行参数） | **批次 2**（追加任务） | B1-09（几何基线，可选）→ 实为**零依赖** | 纯整数、无 UI、无网络，符合批次 2"Domain + 骨架"定位；被**批次 6 开机动画**与**批次 4 NATURE**共同复用 |
| **屏 0 开机节气动画**（参数化元素） | **新增批次 6** | 批次 2 的 `nest_solar_term`；屏 0/1 契约定稿 | 依赖 boot 渲染（`nest_ui.c` 既有 boot 逻辑）+ 节气参数 |
| **屏 1 联网天气**（`nest_weather.c/.h` + 依赖 + NVS 缓存） | **新增批次 6** | 批次 1 的 B1-06（时间链路收口）；`espressif/cjson` + `esp_http_client` | 天气**必须**排在 SNTP 之后（§13.3.5），故依赖批次 1 的时间收口；与批次 3/4 无强耦合，可并行 |
| **温湿度 UI 删除**（§13.4） | 并入**批次 6**（或提前到批次 1 的 B1-08 改写） | 批次 1 | 与"天气显示"同屏，一起改更省回归 |

**对批次顺序的影响（批次重算后）**：**原批次 5（9 蝶扩展 + Saver + 打磨）整体移出本期**（见 §14），故本期执行序列为 **1 → 2 → 3 → 4 → 6**；仅**批次 2 追加 1 个纯模块任务**（`nest_solar_term`）+ **批次 4 收窄**（Q2=B：删 MUSIC 重写，新增 R27/R28，R19 升 P1）。若产品把屏 0/1 前置，**批次 6 可整体提前到"批次 2 之后"**（其依赖仅为 批次 1 + `nest_solar_term`），不影响 3/4 的相对顺序。

---

### 13.9 来源清单（含可信度标签）

| # | 来源 | URL | 可信度 | 用于 |
|---|---|---|---|---|
| 1 | 和风天气开发者定价博客（2025-03） | https://blog.qweather.com/post/update-pricing-253/ | 官方文档 | A2（免费 5 万/月、按量计费） |
| 2 | 和风天气免费订阅变更 | https://blog.qweather.com/atom.xml | 官方文档 | A2（1000/天→5 万/月；许可协议变更） |
| 3 | 心知天气 产品价格方案 | https://www.seniverse.com/pricing | 官方文档 | A2（免费版非商用；商用套餐） |
| 4 | 彩云天气 API 价格单 | https://caiyunapp.com/api/pricing.html | 官方文档 | A2（免费 1000/天；商用付费） |
| 5 | OpenWeatherMap 官网 / 聚合说明 | https://openweathermap.org/ ；https://freeapihub.com/apis/openweathermap-api | 官方文档 / 仅博客观点 | A2（免费 1000/天；中国区精度低） |
| 6 | ip-api.com FAQ（禁商用 + HTTPS 付费） | https://ip-api.com/ | 官方文档 | A2（"当地"①方案坑） |
| 7 | 淘宝 IP 归属地接口（非官方） | http://ip.taobao.com/instructions | 仅博客观点/工程 | A2（行政区划码来源） |
| 8 | IP 定位选型实测（高德/百度/ip-api） | https://www.sheratonhq.com/news/101064 | 仅博客观点 | A2（①方案合规坑） |
| 9 | **ESP-IDF v6.0 迁移指南：`json` 组件已移除** | https://docs.espressif.com/projects/esp-idf/en/v6.0.2/esp32s2/migration-guides/release-6.x/6.0/protocols.html | 官方文档 | A1-7（必须用 `espressif/cjson`） |
| 10 | ESP-IDF IDF Size（证书包 67,810 B 样例） | https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32c61/api-guides/tools/idf-size.html | 官方文档 | A1-4（证书包体积） |
| 11 | ESP x509 Certificate Bundle API | http://esp-idf.readthedocs.io/en/v4.4.8/api-reference/protocols/esp_crt_bundle.html | 官方文档 | A1-3/§13.3.6 |
| 12 | cJSON 在 ESP-IDF 的集成与体积（~2 KB 最小） | https://blog.csdn.net/weixin_29663861/article/details/161412391 | 仅博客观点 | §13.3.6（cJSON 体积，估） |
| 13 | 和风天气开发文档（GeoAPI/LocationID） | https://dev.qweather.com/docs/ | 官方文档 | A2（"当地"城市码） |

> **未找到可靠来源**：各天气服务商的**独立第三方长期稳定性实测**、`esp_http_client`/cJSON 在**本工程**上的**精确增量**（须 `idf.py size-components` 实测）。本节**未编造**这些数字。

---

**一句话总结（本节）**：**天气数据源推荐 和风天气 QWeather（首选）/ 心知或彩云（备选，均需商用授权）/ OpenWeatherMap（降级）**，"当地"用**小程序配网下发 + NVS 持久化**为主、IP 定位仅兜底；`nest_solar_term` **排入批次 2**、开机节气动画 + 联网天气 **= 批次 6**（**批次 1–4 顺序不变；原批次 5 整体移出本期**，见 §14）；天气任务**绑 core 0 / prio 3 / 栈 8 KB**（不占 CPU1 的 app_main 与解码）；**最大体积风险项不是天气链路（+50~100 KB、证书包已存在≈0）而是"节气 24 套独立美术"（≈19 MB 物理不可行）——必须走参数化**。

---

## 14. 因多蝶未定 / Q2=B / 用户后置而暂缓的项（**后置簇 · 未来重新拾取的唯一入口**）

> **本节性质**：登记本轮定案（Q2=B + 多蝶交互未定 + 用户后置）后**本期不做**的全部项，作为**未来重新拾取的唯一入口**。**本节只登记事实与保留项，不发明任何方案**。
>
> ⚠️ **硬纪律（多蝶交互）**：**多蝶交互（2/3/9 蝶）用户明确「还没想好」——本节只登记"未决"，不给任何设计建议 / 方案**。
>
> ⚠️ **核心原则：数据结构保留 / 行为后置（两栏对照）**：下表右两列成对——**"保留的数据结构"随 Domain 层在批次 2 落地于 `main/nest_domain.h`，绝不删除；"后置的行为"才是未来拾取时要补的部分**。未来重新拾取时**只写行为、不动模型**。

### 14.1 因「多蝶交互未定」暂缓 —— **数据结构保留 / 行为后置**

| # | 后置项 | 归属 R | 暂缓理由 | **保留的数据结构（批次 2 落地，不删）** | **后置的行为** |
|---|---|---|---|---|---|
| 1 | 9 蝶 Slot / NVS / Slot Allocator | **R13** | 多蝶交互未定 | `device_record_t`、`pair_session_t`、`#define NEST_DOMAIN_MAX_SLOTS 9`（§4） | 9 槽扩容、Slot Allocator 8 规则、NVS 持久化 |
| 2 | **Spatial Director 编排逻辑** | （R09–R11 的多蝶部分） | 多蝶交互未定 | `spatial_node_t`、`spatial_relation_t`、`spatial_intent_t`、`spatial_response_t`、`spatial_ring_t`、`spatial_role_t`（§4.4–4.6） | 空间场编排 / 调度行为 |
| 3 | Effect Engine 多蝶部分 | R15/R19/R20 的多蝶部分 | 多蝶交互未定 | `effect_command_t`、`spatial_behavior_t` 枚举（§4） | **多蝶协同效果**（**单蝶 Attention 本期仍做**，批次 4） |
| 4 | `MAX_DEVICES` 3→9 扩展 | R13 | 多蝶交互未定（扩到 9 无落地场景） | `nest_device_store` 数组、`NEST_DOMAIN_MAX_SLOTS` | `Kconfig` range 1→9、`CONFIG_BT_NIMBLE_MAX_CONNECTIONS` 4→10 |
| ~~5~~ | ~~RHYTHM / MIC（Beat Engine）~~ → **已移出本后置簇** | ~~R16~~ | **Q3 反转为 A**（屏 5 本期要做）——R16 **不再后置**，见 §15 / `coding_plan.md` §10 | （`AUDIO_MIC` 枚举、`nest_beat.h` 接口命名保留并本期落地） | **本期做**（批次 7） |
| 6 | R15 的 BLE 侧（单蝶 Unicast + Identify） | **R15** | 用户后置（价值依赖 ≥2 蝶；判据见 `coding_plan.md` §9.4） | 命令 / 帧结构（`nest_papillon_protocol.h`） | BLE unicast 定向写 + Identify 只亮目标蝶 |

> **`life_mode_t` 说明**：`life_mode_t`（含 `LIFE_MODE_DUET/TRIAD/SWARM/UNITY`，§4.1）**保留**；本期单蝶仅走 `LIFE_MODE_SOLO`，**多蝶档位的"行为"后置**。`life_mode_from_count()` 函数签名保留（批次 2 落地）。

### 14.2 因「Q2=B / 用户后置」暂缓

| # | 后置项 | 归属 R | 暂缓理由 | 与本文件的关系 |
|---|---|---|---|---|
| 1 | MUSIC 目录浮层 + 在线双源 | **R18** | **Q2=B 定案**：屏 4 保留原生 LVGL 播放器，不新增目录浮层 / 双源 | §3 差距矩阵 `nest_music` 行已注「本期不改」；§10 Q2 行已按定案更新 |
| 2 | Listening Field 视觉重写（设计目标） | （Q2 派生） | **Q2=B**：不推翻原生播放器 | §0「必须重写的模块」4→3；§2 世界表 MUSIC 行已注「本期不改」 |
| 3 | 在线音源 `nest_netstream` | **R22** | 用户后置（P2）；依赖 R18 音频源扩展 | `coding_plan.md` §9.2 |
| 4 | Global Saver | **R12** | 用户后置（打磨项）；随原批次 5 移出 | `coding_plan.md` §9.2 |
| 5 | 24 LED Renderer 规范占位 | **R20** | 用户后置；依赖 PCB（无硬件可验） | `coding_plan.md` §9.2 |
| 6 | 中文曲名编码 | **R21** | 用户后置（P2）；随 MUSIC 相关项后置 | `coding_plan.md` §9.2 |
| 7 | 视觉微调 / 动效曲线 | **R23** | 用户后置（打磨项）；待世界重做（批次 4）后再评 | `coding_plan.md` §9.2 |

### 14.3 本轮定案对本文件既有结论的修订索引（**仅列被改处，便于回溯**）

> 「行号」为本文件**本次修订后**的行号（可直接跳转核对）。

| 位置 | 本文件行号 | 原文 | 修订后 | 依据 |
|---|---|---|---|---|
| §0 一句话结论 · 必须重写的模块 | `:18` | 「必须重写的模块」**4 个**（含 `nest_music.c`） | **3 个**（移出 `nest_music.c`） | **Q2=B 定案** |
| §2 世界表 · MUSIC 行 | `:218` | 「重做视觉表达」 | 「**本期不改（Q2=B）**」 | Q2=B |
| §2 世界表 · COSMOS 行 | `:216` | 「重做交互语义」 | 「**收窄：单蝶 + 行星选择 + 星空视觉（R28）**」 | R28 + 屏 2 收窄单蝶 |
| §3 差距矩阵 · `nest_music` 行 | `:244` | 「重写视觉」 | 「**本期不改（Q2=B）**；仅频谱数据换真实能量（R19 升 P1）」 | Q2=B |
| §3 差距矩阵 · `nest_world_cosmos` 行 | `:242` | 「**重写**」 | 「**改造 / 收窄**（非交互语义重做）」 | R28 |
| §10 分支表 · Q2 行 | `:759` | 采用 **A：推翻播放器 UI** | ✅ **B（已定案）：保留原生播放器**；A 降级为注 | Q2=B |
| §13.0 TL;DR · 节气判据 | `:968` | 「推荐 B，**须产品确认**」 | ✅ **已定 B**；A 作布尔分支保留 | W1 定案 |
| §13.7 标题 + 采用行 | `:1236`、`:1247` | 「须产品确认」 | ✅ **已定 B（按当天所处节气）**；A 作布尔分支保留 | W1 定案 |

> 说明：上表为**架构文档内**的修订索引；对应的 Coding 侧修订索引见 `coding_plan.md` §9 / §1 / §3.3 / §7 / §8.5（同批落盘）。

---

## 15. 增量设计：屏 5 RHYTHM（**Q3 由「不做」反转为「要做」**）

> **本节性质**：用户本轮确认**屏 5（RHYTHM）= 要做**，**推翻 Q3=B**。本节**只追加**，不改 §0–§14 已有结论；对 Q3/R16 既有结论的**就地标注 + 修订索引**见 §15.9。证据全部 `file:line`；纯 C；查不到写「未找到可靠来源」。
>
> **用户原话（照抄，未改写）**：
> > 5屏 nest 和蝴蝶交互 实现音乐律动 一只蝴蝶用蓝牙 多只蝴蝶直接esp now 广播连接 当聆听到外界音频时 蝴蝶随音乐律动 但要考虑 与一只蝴蝶 2只蝴蝶 以及 加入进来的蝴蝶 最终9只蝴蝶的律动 当长按 中间彩蝶3秒后 退到4屏界面 这是只和 nest 播放互动 不聆听外界

### 15.0 结论先行（TL;DR）

| 议题 | 结论 |
|---|---|
| **批次重算** | **新增「批次 7 — 屏 5 RHYTHM」，排在最后**；本期执行顺序 **1 → 2 → 3 → 4 → 6 → 7**（批次 5 仍在后置簇，见 §14）。理由见 §15.1 |
| **硬件前置** | ⚠️ **ES7210 record path 未接线**（`main/nest_audio.h:19`）→ **无 MIC 则屏 5 无法交付**；接线**超出 `AGENTS`「不改 GPIO/PCB」边界**，须**单独评审**。清单见 §15.2 |
| **★ 音频源可替换抽象** | **`nest_audio_source` 正式启用为「音源生命周期唯一所有者 + 归一化音频帧发布者」**（对齐 §23 `AUDIO_SD`/`AUDIO_MIC`）：Beat Engine / 律动广播 / 屏 5 视觉**只消费 `nest_audio_frame_t`，不见来源** → **先用现有 `AUDIO_SD` 的 PCM RMS 开发**（`pcm_rms_energy_u8`，`nest_player.c:112` **已存在**），MIC 焊好**只换生产者、不动下游**。见 §15.3 |
| **单蝶/多蝶分发** | **1 只 → BLE unicast**（`nest_ble_central_send_current_*`，**已具备**）；**多只 → ESP-NOW 广播**（`nest_espnow_*`，**已具备**）；切换判据 = **`nest_device_store_connection_count()`**（`READY/CONNECTED` 计数）+ **去抖**。见 §15.4 |
| **复用命令（蝶固件零改动）** | **确认**：`MUSIC_MODE`=0x1D、`MUSIC_ENERGY`=0x1E、`WAVE`=0x1F（`nest_papillon_protocol.h:45-47`）；蝶**同一套命令 id 同时接受 BLE 与 ESP-NOW**（`nest_espnow.h:21-22`）→ 屏 5 **只换"能量来源"（SD PCM → MIC 分析），命令字节不变**。**起音(onset)用既有 `1F WAVE`，不新增字节** |
| **三频率（分离）** | **音频分析 20 ms / UI ~33 ms（30 FPS）/ 无线：`1E` 每 80 ms + `1F` 起音事件驱动**（**不按 30 ms 广播**，蝶本地插值）。见 §15.5 |
| **多蝶递进（本期做）** | **同一节拍广播 + 蝶由 MAC 派生相位**（`nest_espnow.h:41-42`，**既有能力**）→ 数量越多相位越丰富，**"递进"是涌现的**，不涉及"谁响应谁"。见 §15.6 |
| **空间编排（仍未决）** | **"谁响应谁 / Influence / Relation" 仍留 §14 后置簇**，**不因屏 5 解锁**（用户前轮"2/3/9 只交互还没想好"仍有效） |
| **中央彩蝶 HOLD** | 命中区 = 圆屏圆心 (180,180)、**半径 R=45**（=设计 `INNER/CORE` 环 `R45`，`..._FROZEN.md:619-624`）；**3–<5 s 释放 → Page 5 → Page 4**（`..._FROZEN.md:404`、`计划工作_V1.9:196`）；退出**副作用 = MIC off → SD restore**。见 §15.7 |
| **屏 4/5 互斥** | 由 `nest_audio_source` 保证 **`SD + MIC` 永不同时 active**（§23 `:1714-1726`）；屏 4 = `AUDIO_SD`（**只和 nest 播放互动，不聆听外界**）｜屏 5 = `AUDIO_MIC`。见 §15.8 |

---

### 15.1 批次重算：新增「批次 7 — 屏 5 RHYTHM」，排最后

**结论：屏 5 本体作为独立批次 7，排在本期最后。执行顺序 `1 → 2 → 3 → 4 → 6 → 7`。**

| 批次 | 目标 | 与屏 5 的关系 |
|---|---|---|
| 1 | P0 稳定收口 | — |
| 2 | Domain + 骨架 | 含 **`nest_audio_source` 骨架 + 音频源抽象接口**（`B2-06` 扩展 + 追加 **`B2-13`**） |
| 3 | 交互引擎 | 含 **HoldStage 状态机**（屏 5 的 HOLD 依赖它，`B3-03`） |
| 4 | 世界重做 + 浮层 | 含 **世界容器/命中转发**（屏 5 作为第 5 个世界挂进来，`B4-01`） |
| 6 | 开机节气 + 联网天气 | — |
| **7（新）** | **屏 5 RHYTHM**：MIC 采集 + Beat Engine + 律动广播 + 屏 5 视觉 + 中央彩蝶 HOLD | 见 §15.3–15.7 |

**为什么是"独立批次、排最后"（而非并入 4/6）**：

1. **硬件阻塞隔离**：唯一硬阻塞是 ES7210 接线（`nest_audio.h:19`），**不在软件可控范围**。独立批次使 **1–4、6 可先交付**，接线评审/落实与软开发解耦（若并入批次 4，会把整批拖在硬件上）。
2. **风险最高**：新增「I2S **RX** 通道 + ES7210 寄存器 + 实时音频分析 + 新屏」，是本期风险最集中的一处（§12.1 已确认软件可行但需实测 CPU）。
3. **依赖天然靠后**：屏 5 依赖 **批次 2（`nest_audio_source`）+ 批次 3（HoldStage）+ 批次 4（世界容器）**，故**必须**排在 4 之后。
4. **契合 Freeze Order**：`计划工作_V1.9:712-727` 把 `Audio Source Manager`(5) → `Beat Data Model/Timing`(6) → `Spatial Director`(7) 排在 Page Navigation/Long Press 之后——屏 5 落最后与冻结序一致。

> **软开发可"前置"（不改变批次归属）**：借助 §15.3 的音频源抽象，**Beat Engine / 律动广播 / 屏 5 视觉**可**在 MIC 到位前**用 `AUDIO_SD` 的能量流开发与验证（`B7-02/B7-04/B7-05`），与批次 4 尾部**并行**；**只有"切到 MIC + 上机验收"（`B7-03/B7-07`）硬依赖接线**。这样**软件不被硬件卡住**。

---

### 15.2 硬件前置阻塞：ES7210 接线清单（⚠ 超出 `AGENTS` 边界，须单独评审）

**前提事实**：`main/nest_audio.h:19` 明写 **"M1 scope: DAC playback only (ES7210 record path not wired)"**；当前固件**只建了 I2S TX 通道**（`nest_audio.c:399` `i2s_new_channel(&chan_cfg, &s_audio.tx_chan, NULL)`），DPCM 只出不进。**屏 5 要"聆听外界音频"，必须先有 MIC 输入**。

**所需信号（信号级清单）**：

| # | 信号 | 作用 | GPIO（来源） | 现状 |
|---|---|---|---|---|
| 1 | `I2S_MCLK` | 位主时钟 | **IO2**（HW §6:93） | 已有（ES8311 共用） |
| 2 | `I2S_BCK` | 位时钟 | **IO48**（HW §6:94） | 已有（共用） |
| 3 | `I2S_LRCK` | 帧时钟 | **IO38**（HW §6:95） | 已有（共用） |
| 4 | **ES7210 ADC 数据 → ESP32**（数据**入**线） | 采集数据 | **见下方冲突表** | ⚠ **冲突，未定** |
| 5 | `MIC_SD`（麦克风使能/关断） | 给 ES7210 上/下电 | **IO39**（HW §6:97） | ⚠ **冲突，未定** |
| 6 | `I2C SCL/SDA` | ES7210 寄存器（地址 **0x40**） | **IO10/IO11**（HW §11:208） | 已有（共享 I2C0，须经 `nest_i2c` 锁） |
| 7 | 电源域 `A3V3` | 模拟 3.3V | HW §2:27、§12 | 板载已有 |

**⚠ 引脚冲突（历史记录，**已裁决** → 见下）**：

| 信号 | `main/nest_audio.c:5,30-34`（固件注释/宏） | `docs/ESP32-S3-Touch-LCD-1.85C_HW_interface_analysis.md:89-98`（硬件分析） | 结论 |
|---|---|---|---|
| IO47 | **DOUT**（ESP→codec） | **I2S_DIN**（codec/mic→ESP） | ✅ **已裁决（非真矛盾，见下）** |
| IO39 | **DIN**（标 unused） | **MIC_SD**（麦克风使能） | ✅ **已裁决：HW 文档对，固件宏错** |

**✅ 引脚裁决（原理图网标实测，本轮新增 → 落地 `B7-01` 验收前置）**

团队从原理图 `docs/ESP32-S3-Touch-LCD-1.85C_V2.pdf` 直接提取网标（方法：PDF 内容流 zlib 解压 → 抽 `(...)` 文本片段 → 搜网标 `NL(IOxx) NL(信号名)`）后裁决，**比"两来源矛盾"更精确**：

| 事实 | 原理图网标证据（`\|` 为字段分隔） |
|---|---|
| 板上**只有一条 I2S 数据线**，网标 **`I2S0DIN` → IO47** | `PIU909\|NLI2S0DIN\|NLIO47\|PIC6701\|PIU4043` |
| **不存在 `I2S0DOUT` 网标**（全网标枚举只有 `I2S0BCK`/`I2S0DIN`/`I2S0LRCK`/`I2S0MCLK` 四条） | 全网标枚举 |
| `I2S0BCK`→IO48、`I2S0LRCK`→IO38、`I2S0MCLK`→IO2；**ES7210(U12) 挂在 BCK 与 LRCK 上** | `PIU906\|PIU1209\|NLI2S0BCK\|NLIO48` / `PIU908\|PIU12010\|NLI2S0LRCK\|NLIO38` |
| **`IO39` 的网标是 `MIC0SD`**（麦克风关断控制），**不是 I2S 数据脚** | `NLIO39\|NLMIC0SD` |
| 旁证 `NLIO15\|NLPA0CTRL`、`NLIO16\|NLSD0D0`、`NLIO17\|NLSD0CMD` | 与既有勘误（HW §10）一致，证明提取可信 |

**裁决结论 —— 两处文档谁对谁错**：
- **HW 文档 §6（`:89-98`）正确**：`IO47` = I2S 数据线、`IO39` = `MIC_SD`。
- **固件宏/注释 `main/nest_audio.c:5,30-34` 有误**：`:34` `#define NEST_AUDIO_I2S_DIN GPIO_NUM_39` —— **错**，`IO39` 是 `MIC0SD`（麦克风关断）；且 `:411` 把 `NEST_AUDIO_I2S_DIN`（=GPIO39）配成 `.din`。（目前只做 TX 播放、`.din` 未被真正使用，故**播放正常**、缺陷**未暴露**。）
- **`IO47` 的"DOUT vs I2S_DIN"并非真矛盾**：网标名 `I2S0DIN` 是**从 codec 视角命名**（codec 的"输入" = ESP 的"输出"）。**播放正常反证 IO47 当 `.dout` 正确**（`nest_audio.c:410` `.dout = NEST_AUDIO_I2S_DOUT` = GPIO47 走同一条物理线）。

> **⚠ 仍待确认（未找到可靠来源）**：本裁决**已确认 ES7210(U12) 落在 BCK/LRCK 上**，但**其 I2S 数据输出脚落在哪个 IO 尚未从网标中确证**——因板上**只有一条数据线 `IO47`**，需进一步**按原理图 + 实测**确认 ES7210 数据脚与 IO47 的连接（是否分时复用）。**该项确认完成前不得接线。**

> **→ 升级为 `B7-01` 验收前置（硬性）**：**接线前必须先按原理图确认 ES7210 数据脚**；**绝对不得沿用 `nest_audio.c:34` 的 `GPIO_NUM_39` 定义**（那是 `MIC0SD`，若配成 I2S 数据脚会误驱动麦克风关断脚）。

**软件侧配套（接线后仍需实现）**：
- 现有 TX 通道是 **TX-only**（`nest_audio.c:399`），需**新增 RX 通道**（同 I2S 端口全双工，或独立 RX）；参考 §12.1 已核实的「DAC+ADC 同端口全双工」范式（`architecture_analysis.md:811`、来源 §12.9 #6/#7）。
- ES7210 走 **TDM**（4 麦 + AEC）：官方模板 `i2s_es7210_tdm`（`architecture_analysis.md:929`）。
- `MIC_SD` 需配置为 GPIO 输出并在 `AUDIO_MIC` 请求时拉高（§15.8 的 off/on 语义）。

**边界声明**：接线与 PCB 层面**超出本规划「不改 GPIO/PCB」边界**（`coding_plan.md` §6 不做清单 #1；`AGENTS.md`），**属独立评审项**，须**用户明确表态**（契约 **C8**，`screen_contract.md:346`）。

---

### 15.3 ★ 音频源可替换抽象（**本节最重要**：让软件不被硬件卡住）

**核心思路**：把「音源」抽象成**一个只读的归一化音频帧流**。**Beat Engine / 律动广播 / 屏 5 视觉 只依赖该帧流，永不直接碰 SD 或 MIC**。于是：**开发者用现有 `AUDIO_SD` 的能量流就能把屏 5 全链路做完；MIC 焊好后只换"生产者"，下游一行不改。**

**唯一所有者 = `nest_audio_source`**（对齐 §23「Audio Source Manager 是音源生命周期唯一所有者」，`完整对话记录:1689`；架构侧已列该模块 `architecture_analysis.md:201,234`、`coding_plan.md` §2 `B2-06`）。

```c
/* nest_audio_source.h —— 音源生命周期唯一所有者 + 归一化音频帧发布者（纯 C） */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "nest_domain.h"   /* audio_source_state_t（§4.6） */

/* §23 状态（AUDIO_OFF/SD/MIC/PAIRING/SCREEN_SAVER/ERROR）由 nest_domain.h 定义 */

/* ★ 归一化音频帧：下游只见此结构，不见来源（SD / MIC 皆可） */
typedef struct {
    uint8_t  energy;    /* 0–255，RMS，标度与现有 s_music_energy 一致（nest_player.c:112-126） */
    bool     onset;     /* 本帧是否检测到起音（能量上升沿/阈值，轻量） */
    uint16_t seq;       /* 单调序号 */
    int64_t  t_us;      /* esp_timer 时间戳（µs） */
} nest_audio_frame_t;

esp_err_t nest_audio_source_init(void);
/* 唯一入口：请求音源；SD 与 MIC 互斥（§23:1716）。旧源先 off，再切新源 */
esp_err_t nest_audio_source_request(audio_source_state_t want);
audio_source_state_t nest_audio_source_state(void);
/* 只读快照（KISS，无回调风暴）：生产者写、消费者读 */
const nest_audio_frame_t *nest_audio_source_latest(void);

/* —— 生产者接口（仅两个生产者可调用）—— */
void nest_audio_source_publish(const nest_audio_frame_t *frame);   /* 由 SD 路径 / MIC 路径分别驱动 */
```

**两个"生产者"（换了它就换了音源，下游不变）**：

| 音源 | 状态 | 生产者（谁 publish） | 数据来源 | 何时可用 |
|---|---|---|---|---|
| `AUDIO_SD` | §4.6 | `nest_player` 侧 | 现有 `pcm_rms_energy_u8`（`nest_player.c:112`，**已存在**）；起音由能量上升沿推断 | **现在立刻可用**（本期先用它把屏 5 打通） |
| `AUDIO_MIC` | §4.6 | **批次 7 新增** | ES7210 RX（TDM）→ 同一 RMS/onset 计算 | **须 ES7210 接线后**（§15.2/C8） |

**消费者（只认 `nest_audio_frame_t`，与音源无关）**：

| 消费者 | 读什么 | 输出 |
|---|---|---|
| **Beat Engine**（`nest_beat`，批次 7） | `nest_audio_source_latest()` | `BeatFrame{seq,timestamp_ms,energy,onset,bpm,confidence,phase}`（`计划工作_V1.9:316-328`） |
| **律动广播**（批次 7） | BeatFrame 或帧 | `1D`/`1E`/`1F`（§15.4） |
| **屏 5 视觉**（`nest_world_rhythm`，批次 7） | BeatFrame / 帧 | 基础共振可视化（C9） |

> **接口约束**：`pcm_rms_energy_u8` 目前是 `nest_player.c` 内的 **`static`**（`:112`）→ 需**提升为可复用**（迁到薄 util 或经 `nest_audio_source_publish` 暴露），**不改其算法**（标度 0–255 保持不变，兼容现网蝶固件）。
> **`AUDIO_MIC` 请求**：本期由"占位返回 `ESP_ERR_NOT_SUPPORTED`"（`architecture_analysis.md:566`）升级为**真实实现**（批次 7）；在 MIC 未就绪时仍安全降级。

---

### 15.4 单蝶 BLE unicast vs 多蝶 ESP-NOW 广播 —— 切换判定

**用户要求**：**一只蝴蝶用蓝牙；多只蝴蝶直接 ESP-NOW 广播**。

**判定条件（唯一依据 = 已连接蝶数量）**：

| 条件 | 判据 | 下行通道 | 依据（`file:line`） |
|---|---|---|---|
| **1 只** | `nest_device_store_connection_count() == 1` | **BLE unicast**：`nest_ble_central_send_current_simple()`（`nest_ble_central.h:20`）/ 新增 payload 写用于 `1E` | 现状已具备（`nest_ble_central.c:100-111` `write_current_command` → `ble_gattc_write_no_rsp_flat`） |
| **≥2 只** | `...connection_count() >= 2` | **ESP-NOW 广播**：`nest_espnow_send_simple()`/`nest_espnow_send_music_energy()`/`nest_espnow_send_wave()` | 现状已具备（`nest_espnow.h:31-42`） |
| **0 只** | `== 0` | 无下行；屏 5 仅本地可视化 | — |

**边界情况与过渡瞬间**（关键设计点）：

| 场景 | 处理 |
|---|---|
| **"第 2 只蝶刚连上"（1→2）** | **去抖**：计数须**连续 N 次 poll 且蝶处于 `READY`**（排除 `CONNECTING/DISCOVERED` 抖动，`nest_device_store.h:24-29`）方切换；切换时**先发一条 `1D`（MUSIC_MODE）经 ESP-NOW**（广播，覆盖在场全部蝶，含新蝶），**再**续发 `1E` → 避免新蝶停在"非律动"态 |
| **"第 2 只蝶掉线"（2→1）** | 反向去抖；切换时**经 BLE 给剩余那只补发 `1D`**，再走 BLE `1E` |
| **"加入中的蝴蝶"（mid-join）** | 新蝶作为**广播接收者**中途接入即生效；其**相位由自身 MAC 派生**（`nest_espnow.h:41-42`），**无需 nest 重新编排**（见 §15.6） |
| **通道切换不改语义** | 因**同一命令 id 同时被 BLE 与 ESP-NOW 接受**（`nest_espnow.h:21-22`），切换**只换传输**，蝶侧行为一致 |

**复用现有命令（确认）**：`MUSIC_MODE`=0x1D、`MUSIC_ENERGY`=0x1E、`WAVE`=0x1F（`nest_papillon_protocol.h:45-47`）。屏 5 现状链路（`nest_player.c:585-615`）已发 `1D`/`1E`。
→ **确认 team-lead 判断：屏 5 应复用同一命令字节，只换"能量来源"（SD PCM → MIC 分析），蝶固件零改动。**

**一处必须澄清（否则会破坏"零改动"）**：屏 5 若需**独立的 onset 信号**，**不得新增命令字节/载荷位**（会改蝶固件）。设计上**用既有 `1F WAVE` 承载起音**（`nest_espnow_send_wave()`，`:194`；蝶对 `WAVE` 已有实现）→ **保持蝶固件零改动**。**若产品坚持新增 onset 位，则必须同步蝶固件**（`AGENTS.md:95-97` 协议同步义务），属**额外工作**。

> **BLE unicast `1E` 的小缺口**：现公开 API `nest_ble_central_send_current_simple()`（`:518`）**只发无载荷命令**；`1E` 需 1 字节能量 → 需**新增**一个带载荷的公开包装（内部已有 `write_current_command(cmd,len)`，`:100`，**改动极小**）。

---

### 15.5 三个频率（分离）+ BLE 带宽判断

设计明令 **`wireless frequency` 与 `UI frame rate` 必须分离**（`完整对话记录:1136-1162`、`:1932`；验收项）。

| 时间尺度 | 取值 | 依据 |
|---|---|---|
| **音频分析** | **20 ms（50 Hz）** | 设计区间 **10–30 ms**（`完整对话记录:1140`）；取中值：起音检测延迟 ≤20 ms，算力可控（Beat Engine 绑核见下） |
| **UI 刷新** | **~33 ms（30 FPS）** | 设计区间 **30–60 FPS**（`:1144`）；屏 5 建议**取 30 FPS**（下界）——因 MIC 采集 + DSP 与新屏同时运行，留 CPU 余量（LVGL 在 QSPI 360×360 实测 55–60 FPS 有余量，`architecture_analysis.md:944`） |
| **无线广播** | **`1E` 每 80 ms（≈12.5 Hz）+ `1F` 起音事件驱动** | **设计：不能每 30 ms 广播；onset 立即发、state frame 周期发、蝶本地插值**（`完整对话记录:1148-1154`）。**80 ms 直接复用现有 `NEST_PLAYER_MUSIC_SYNC_PERIOD_MS=80`**（`nest_player.c:36`）——与屏 4 同节奏，蝶已有插值行为 |

> **三者解耦后**：音频每 20 ms 产帧 → **UI 30 FPS 采样**、**无线 80 ms 采样**，各取所需；起音走事件通道即时发。**不把 UI 帧率当广播频率**（设计红线）。

**BLE 带宽 / 连接间隔判断（1 只蝶、80 ms 一条）**：
- 速率：**12.5 条/s**，每条 `1E` 载荷 ≈ **2 字节**（命令 + 能量）；即便含 ATT 开销（数字节/条），总吞吐 **< 0.1 kB/s**。
- 机制：走 **write-no-response**（`nest_ble_central.c:110` `ble_gattc_write_no_rsp_flat`），**无逐条应用层 ACK 延迟**。
- 结论：**BLE 带宽与连接间隔均足够**（BLE 可轻松支撑数十~上百条/s 的写）。
- ⚠ **未找到可靠来源**：**蝶侧 NimBLE 实际连接间隔**与**本设备 BLE 写吞吐实测**（公开资料无本工程实测）→ **不编造**；**建议上机以"写间隔抖动 / 丢帧率"验收**。风险次要（1 只蝶、低频、无 ACK）。

---

### 15.6 多蝶律动的"数量递进"（1 / 2 / 加入中 / 9）—— **与"空间编排"严格区分**

> ⚠ **硬纪律**：**不发明"谁响应谁"的多蝶空间编排**（用户前轮明确"接入 2/3/9 只的交互还没想好"）。本节**只做"律动递进"**，**"空间编排"继续留在 §14 后置簇**。

| | **律动递进（本期做）** | **空间编排（仍未决 → §14）** |
|---|---|---|
| 定义 | **同一节拍广播**给所有在场蝶；表现随数量**涌现式**变化 | **谁响应谁 / Influence / Relation**（谁指挥谁、空间关系如何编排） |
| 实现 | `1D`+`1E`+`1F` 广播；**蝶由自身 MAC 派生相位** | Spatial Director 编排（`spatial_intent_t/relation_t`） |
| 依赖 | **无多蝶耦合**（单蝶即可跑，多蝶自然扩散） | **依赖多蝶交互定型**（未决） |

**递进如何"涌现"（不涉及编排）**：

| 数量 | 表现 | 机制（既有能力） |
|---|---|---|
| **1 只** | 独奏律动（单相位） | 蝶 phase 由 MAC 派生单值 |
| **2 只** | 双相位、天然错开 | 同一广播 + 两蝶 MAC→两相位 |
| **加入中** | 新蝶中途接入即融入 | 广播接收即生效；相位由 MAC 派生，**无需重排** |
| **9 只** | 相位铺满、空间感最强 | 同一广播 + 九蝶 MAC→九相位（= 设计「UNITY ≠ IDENTICAL」`..._FROZEN.md:591-611`） |

**可选（同一字节内、不改协议）**：nest 侧可依 `connection_count()` 微调**广播强度/衰减包络**以强化"越多人越丰富"的体感——**只改 nest 侧映射，命令字节不变**（不破坏蝶固件零改动）。

> **结论**：屏 5 的"多蝶"= **同一节拍广播 + MAC 派生相位**（与契约 **C6** 推荐 ① 一致，`screen_contract.md:344`），**不涉及空间编排**。

---

### 15.7 屏 5 HOLD：中央彩蝶命中区 + 接线点 + 退出副作用

**用户要求**：**长按「中央彩蝶」3 秒 → 退回屏 4**。设计一致：**3 秒是"武装"（EXIT_ARMED），松手才退**（`..._FROZEN.md:404`、`计划工作_V1.9:193-198`、契约 **C7**）。

**(a) 中央彩蝶命中区**：

| 项 | 取值 | 依据 |
|---|---|---|
| 圆心 | **(180, 180)** | 屏为 360×360，全 UI 以 (180,180) 为圆心（`nest_ui.c:240,413,521`） |
| 命中半径 | **R = 45 px**（直径 ~90） | = 设计 **`INNER / CORE` 环 `R45`**（`..._FROZEN.md:619-624`）；即**命中区 = 最内层 CORE 区域**，与屏 5 的 `MIDDLE(R85)`/`OUTER(R125)` 三层**天然不重叠** |
| 与其它元素冲突 | **无**：屏 5 的外圈/能量可视化在 R>45；中心仅"中央彩蝶" | —— |
| 建议 | 该半径随屏 5 布局在 **`nest_geometry.h` 冻结**（R07 / Freeze-6） | `coding_plan.md` `B1-09` |

> 参考参照：现中心元素尺寸——COSMOS「太阳」36×36（`nest_ui.c:596`）、COLOR「色核」116×116（`:622`）；`R45` 命中区位于两者之间，语义上对应"核心"。

**(b) HOLD 接线点**：`nest_gesture` 的 **HoldStage 状态机**（批次 3，`B3-03`）在 **DOWN 采样层**记录命中控件 = **新增 `NEST_UI_CONTROL_RHYTHM_CORE`**（对照 `nest_ui.h:19-29` 现有 `NEST_UI_CONTROL_*`）：

| 阶段 | 阈值 | 屏 5 行为 |
|---|---|---|
| NOTICE / INTENT | 0–3 s | 中心彩蝶视觉蓄势；**未武装，松手即取消**（回归生命，`..._FROZEN.md:397-402`） |
| **EXIT_ARMED** | **≥3 s** | 进入"武装"（可达退出）；**此时松手才提交** |
| **提交** | **3–<5 s 释放** | `nest_page_manager_request(PAGE_WORLD_MUSIC)` → **Page 5 → Page 4**（`..._FROZEN.md:404`、`V1.9:196`） |
| DESTRUCTIVE_ARMED | ≥5 s | `DISSOLVE_ARMED`；真 Dissolve **需第二次意图确认**（`V1.9:197-198`）——**本期按 C9 先做基础**，Dissolve 行为可随 R23 细化 |

> **依赖**：屏 5 的 HOLD **硬依赖批次 3** 的 `HoldStage`（`B3-03`）+ 批次 4 的世界容器（`B4-01`）→ 写进 §15.1 的批次依赖。

**(c) 退出动作的完整副作用（与 `nest_audio_source` 切换）**：抵达 `3–<5 s 释放` 时：

```
HOLD 提交(PAGE_WORLD_MUSIC)
  → nest_audio_source_request(AUDIO_SD)   /* MIC off → SD restore（§23:1723-1726） */
  → 停 Beat Engine 广播（1D/1E/1F 停止）
  → 卸载屏 5 视觉（nest_world_rhythm 隐藏）
  → nest_page_manager 切到 PAGE_WORLD_MUSIC（屏 4，AUDIO_SD）
```

即**严格按 §23 `Page5→Page4 = MIC off / SD restore`**（`完整对话记录:1723-1726`），**与契约 C7/§6.4 一致**。

---

### 15.8 屏 4 / 屏 5 音源互斥（由 `nest_audio_source` 保证）

| 屏 | 音源 | 语义（用户） | 下行 |
|---|---|---|---|
| **屏 4 MUSIC** | **`AUDIO_SD`** | **「只和 nest 播放互动，不聆听外界」**（用户末句） | 复用现有 `music_sync`（`1D`/`1E`，`nest_player.c:585-615`） |
| **屏 5 RHYTHM** | **`AUDIO_MIC`** | **「聆听外界音频」**（"当聆听到外界音频时"） | 批次 7 律动广播 |

**互斥保证**：**「SD + MIC 永不同时 active」**（§23 `:1716`）由 **`nest_audio_source` 作为唯一所有者**落实（`architecture_analysis.md:201,234`）；切换点：`Page4→5 = SD off / MIC on`、`Page5→4 = MIC off / SD restore`（`完整对话记录:1718-1726`）。→ **确认 team-lead 第 6 点：互斥已由该模块保证**（`screen_contract.md:151,175` 同结论）。

---

### 15.9 本轮（Q3 反转）对既有结论的修订索引（**仅列被改处**）

> 「行号」为本文件**本次修订后**行号。

| 位置 | 本文件行号 | 原文 | 修订后 | 依据 |
|---|---|---|---|---|
| §0 一句话结论 · 新增模块 | `:20` | `nest_beat`（仅占位，**Q3=B**） | `nest_beat`（**本期实现**）、`nest_world_rhythm`（**本期新建**） | **Q3=A** |
| §2 模块表 · Beat Engine | `:203` | 新建（占位）；`Q3=B：本期不实现` | **本期实现**（批次 7） | Q3=A |
| §2 世界表 · 5 RHYTHM | `:219` | 新建（占位，`Q3=B`） | **本期新建**（批次 7） | Q3=A |
| §3 差距矩阵 · `nest_beat` | `:246` | 新建占位，**不排编码批次** | **排入批次 7** | Q3=A |
| §4.6 `AUDIO_MIC` | `:436` | `本期占位（Q3=B）` | **本期实现**（批次 7） | Q3=A |
| §5 音频源接口说明 | `:566` | `AUDIO_MIC` 返回 `ESP_ERR_NOT_SUPPORTED`（占位） | MIC **真实实现**（MIC 未接线时仍安全降级） | Q3=A |
| §8 风险 3 · ES7210 | `:716` | `Q3=B：本期不纳入` | **Q3=A：本期纳入**；ES7210 **须接线**（**P0 级阻塞**，C8） | Q3=A |
| §10 分支表 · Q3 行 | `:758` | 采用 **B：本期不纳入** | ✅ **A（已定案）：本期要做**；B 降级为注 | Q3=A |
| §12.1 结论 | `:791,844` | `Q3=B 仍成立` | **Q3 已反转为 A**；§12.1 的"软件可行"结论**仍有效且被采用** | Q3=A |
| §14.1 后置簇 · R16 | `:1308` | R16 列入**后置** | **R16 移出后置簇 → 本期批次 7**（**空间编排仍留在后置簇**） | Q3=A |

> **后置簇不变部分**：**"谁响应谁 / Spatial Director / Effect Engine 多蝶协同" 仍留 §14**（多蝶交互未决，未被屏 5 解锁）；**数据结构（`spatial_*_t`/`life_mode_t`/`effect_command_t`）继续保留**（§14.1 原表）。

---

### 15.10 来源清单（本节新增引用）

| # | 来源 | 位置 | 用于 |
|---|---|---|---|
| 1 | 用户原话（屏 5 要做 / 单蝶 BLE / 多蝶 ESP-NOW / 中央彩蝶 3s 退回） | 本轮用户消息 | §15.0–15.7 |
| 2 | Audio Source Manager（唯一所有者；`AUDIO_SD/MIC`；SD+MIC 不同时 active；Page4↔5 切换） | `docs/PAPILLON_Nest_完整对话记录_V1.8.5.md:1685-1727` | §15.3/§15.8 |
| 3 | 三时间尺度分离（Audio 10–30ms / UI 30–60FPS / 不按 30ms 广播） | 同上 `:1136-1162` | §15.5 |
| 4 | 验收（~10% 丢包连续运动；3s/5s 无误触；SD/MIC 不同时；无线与 UI 频率分离） | 同上 `:1916-1932` | §15.5/§15.7 |
| 5 | Hold 时间语言（3s EXIT_ARMED；3–5s 释放 = Page5→Page4；5s DISSOLVE） | `..._FROZEN.md:371-408`；`计划工作_V1.9:186-198` | §15.7 |
| 6 | 三层空间 R45/R85/R125；UNITY≠IDENTICAL | `..._FROZEN.md:615-638,591-611` | §15.6/§15.7 |
| 7 | BeatFrame 结构 | `计划工作_V1.9:316-328` | §15.3 |
| 8 | Freeze Order（Audio Source Manager→Beat Timing→Spatial Director） | `计划工作_V1.9:712-727` | §15.1 |
| 9 | I2S 引脚 / ES7210 / MIC_SD / I2C 0x40 | `docs/ESP32-S3-Touch-LCD-1.85C_HW_interface_analysis.md:86,89-98,208-209`；`architecture_analysis.md:932`（ESPHome 0x40） | §15.2 |
| 10 | 固件现状（仅 TX、`pcm_rms_energy_u8`、`1D/1E`@80ms、ESP-NOW 广播/WAVE、BLE current-write） | `main/nest_audio.c:5,30-34,399`；`main/nest_player.c:36,112,585-615`；`main/nest_espnow.{h,c}`；`main/nest_ble_central.{h,c}`；`main/nest_papillon_protocol.h:45-47` | §15.2–15.7 |
| 11 | 契约（屏 5、C6/C7/C8/C9、R16） | `docs/engineering/screen_contract.md:162-175,239,340-349` | 全节 |

> **未找到可靠来源**（**不编造**）：① **蝶侧 NimBLE 实际连接间隔 / 本设备 BLE 写吞吐实测**（§15.5）；② **ES7210 在本工程上的精确 CPU 占用率**（§12 已记，须上机实测）；③ **IO47/IO39 的最终方向**（须原理图 + 实测裁决，§15.2）。

---

*（文档结束。配套 Coding 规划见 `docs/engineering/coding_plan.md`，后置簇的 Coding 侧登记见该文 §9、屏 5 批次见该文 §10。）*
