# PAPILLON Nest V2.0 Software Architecture Flow
## 架构流程图集 · 面向 Coding 的模块边界与调用秩序

> 状态：**ARCHITECTURE FLOW / 图集基线**
>
> 上游依据：`PAPILLON_Nest_V2.0_产品开发手册_定版_v2.md`（FROZEN，唯一产品依据）
> 承接文档：`PAPILLON_Nest_V2.0_Software_Architecture_Draft.md`（模块边界与 Batch A 落地记录）
>
> 原则：
> 1. 本文件只做**架构表达与边界固化**，不新增产品需求。
> 2. 产品手册未冻结的部分（H1–H6），在图上标注「未冻结 / 待核验」，**不猜测、不发明**。
> 3. 所有图均可直接作为 Engineer 的施工图纸：看得到模块归属、调用顺序、以及哪些路**不能走**。
>
> 工程基线：ESP32-S3R8 / ESP-IDF 6.0.2 / LVGL 9.2.2 / 360×360 圆屏 / CST816 / PCF85063 / QMI8658 / 16 MB Flash / 8 MB PSRAM / 纯 C。

---

# 1. 架构总览

PAPILLON Nest V2.0 的软件结构是一条**自上而下的单向依赖链**，中间夹着一条横贯所有页面的**生命响应主线**。

系统分成六层：`L4 APP` 负责开机编排与世界切换，`L3 UI/WORLD` 负责五个世界（BOOT / TIME / COSMOS / NATURE / MUSIC / RHYTHM）的产品语义表达，`L2 SERVICE` 负责语义转换、传输门面、音源仲裁、节拍分析、季节计算、配对编排与持久化，`L1 DOMAIN` 只保存纯状态结构，`L0 HAL` 独占所有硬件驱动。

贯穿全局的核心链路是：

```text
World 语义
   ↓
butterfly_response_t
   ↓
nest_effect   语义 → 当前协议可表达的效果命令 + 节流 + 单蝶/多蝶降级
   ↓
nest_radio    传输门面：单蝶走 BLE unicast，2–9 蝶走 ESP-NOW 群发
   ↓
Butterfly Firmware   执行真实 24-LED 生命响应
```

任何 World 都**不允许**绕过这条链路去直接拼 RGB、直接发 brightness、或直接调用 `esp_now_send()` / `ble_gatt_write()`。音频侧同理：页面只能向 `nest_audio_source` **请求音源**，由它保证 `AUDIO_SD XOR AUDIO_MIC`，页面不得自己启动或停止 I2S。

下面 10 张图分别回答：**系统长什么样、依赖怎么走、开机怎么做、页面怎么切、响应怎么流、音源怎么互斥、Beat 怎么算、NATURE 怎么来、蝴蝶怎么加入、并发怎么排**。

---

# 2. 分层与依赖规则

## 2.1 允许的依赖方向

```text
L4 APP        → L3 UI/WORLD
L3 UI/WORLD   → L2 SERVICE     → L1 DOMAIN     → L0 HAL
```

实线箭头：允许的直接 `#include` 与调用方向。**只允许向下调用，不允许向上回调 UI。**

## 2.2 允许/禁止依赖表

| 序号 | 依赖路径 | 结论 | 依据 |
|---|---|---|---|
| R1 | `World / UI` → `nest_effect` → `nest_radio` | **允许（唯一推荐链路）** | 手册 §9.7 |
| R2 | `World` → `L1 DOMAIN` 读写状态 | 允许 | 手册 §11.1 |
| R3 | `SERVICE` → `L0 HAL` | 允许 | 手册 §11.1 |
| R4 | World 直接 `nest_ble_central_send_current_*` / `nest_espnow_send_*` | **禁止** | 手册 §15 |
| R5 | 页面直接操作 I2S / Codec 启停 | **禁止** | 手册 §11.2、§12.1 |
| R6 | World 直接下发无语义 RGB / brightness 命令 | **禁止** | 手册 §9.3 |
| R7 | BLE / ESP-NOW callback 直接调用 LVGL 或改 UI 状态 | **禁止** | 手册 §9.7、AGENTS.md |
| R8 | `L0 HAL` → `L3 UI` / `L2 SERVICE` 反向包含 | **禁止** | 手册 §11.2 |
| R9 | HAL 回调 → `nest_device_store`（只写快照）→ UI 定时自取 | **受限允许** | AGENTS.md 明确许可 |
| R10 | `app_main` 直接调用 BLE / ESP-NOW 发送灯效 | **禁止**（Batch A 已改造） | 架构草稿 §10 Batch A |
| R11 | 引入 C++、修改 `components/lvgl/` | **禁止** | AGENTS.md |

> **R9 是本架构唯一被接受的依赖不对称**：为了让事件不丢，HAL 回调可以把结果写进 `nest_device_store` 这类纯状态容器，但**不允许**顺手调用 UI 刷新函数。UI 必须用自己的定时器来读。当前代码恰好在这一点上违规，见第 6 节 G03。

---

# 3. 流程图集

---

## 图 1 — 主架构总览流程图

**这张图表达什么**：整个固件的模块地图。自上而下是六层，中间那条加粗主线就是 `五个世界 → butterfly_response_t → nest_effect → nest_radio → BLE/ESP-NOW → 电子蝴蝶`。右侧硬件块标出每层的物理落点。

**关键约束**：

1. 五个世界是**并列**的语义源，不是层级；它们彼此不互相调用，只各自向下产出 `butterfly_response_t`。
2. `nest_radio` 是**唯一**允许接触 BLE 与 ESP-NOW 发送 API 的业务侧模块。
3. TIME 只能通过 `nest_rtc / nest_time` 取时间，**不允许**读设备数量或连接状态； Butterfly 的一切属于 RHYTHM。
4. `nest_season`、`nest_beat`、`nest_audio_source`、`nest_pair`、`nest_saver` 当前**均不存在**，是待新建模块（虚线标注见模块清单）。

```mermaid
flowchart TB
    subgraph L4["L4 APP"]
        APPMAIN["app_main 系统编排与主循环"]
        PAGEMGR["nest_page_manager 世界切换与转场 待新建"]
    end

    subgraph L3["L3 UI / WORLD"]
        BOOT["BOOT 开机动画"]
        TIME["TIME 只负责时间"]
        COSMOS["COSMOS 空间与身份"]
        NATURE["NATURE 季节生命"]
        MUSIC["MUSIC Nest 播放音乐"]
        RHYTHM["RHYTHM 外界声音 连接 编号 Beat"]
    end

    subgraph L2["L2 SERVICE"]
        EFFECT["nest_effect 语义转效果 节流 降级"]
        RADIO["nest_radio 传输门面"]
        AUDSRC["nest_audio_source 音源互斥 待新建"]
        BEAT["nest_beat 节拍引擎 待硬件核验"]
        SEASON["nest_season 24节气 72候 待新建"]
        PAIR["nest_pair 配对编排 待新建"]
        SAVER["nest_saver NVS 持久化 待新建"]
    end

    subgraph L1["L1 DOMAIN"]
        RESP["butterfly_response_t 语义响应"]
        DEVST["device state slot 01-09"]
        PGST["page state 与 transition context"]
        SNDST["audio source state"]
        BST["beat state 与 season state"]
    end

    subgraph L0["L0 HAL"]
        LCDH["nest_lcd ST77916"]
        TCHH["nest_touch CST816"]
        AUDH["nest_audio I2S TX RX"]
        SDH["nest_sd SDMMC"]
        RTCH["nest_rtc PCF85063"]
        WIFH["nest_wifi SNTP"]
        BLEH["nest_ble_central NimBLE"]
        ENWH["nest_espnow ESP-NOW"]
    end

    subgraph HWB["HARDWARE"]
        SCREEN["360x360 圆屏"]
        SPK["ES8311 到 NS4150B 到 Speaker"]
        MIC["ES7210 到 MIC-L MIC-R"]
        BF["电子蝴蝶 24 LED"]
        SDCARD["SD 卡"]
    end

    APPMAIN --> PAGEMGR
    TCHH --> PAGEMGR
    PAGEMGR --> BOOT
    PAGEMGR --> TIME
    PAGEMGR --> COSMOS
    PAGEMGR --> NATURE
    PAGEMGR --> MUSIC
    PAGEMGR --> RHYTHM

    BOOT --> RESP
    TIME --> RESP
    COSMOS --> RESP
    NATURE --> RESP
    MUSIC --> RESP
    RHYTHM --> RESP

    RESP ==> EFFECT
    EFFECT ==> RADIO
    RADIO ==> BLEH
    RADIO ==> ENWH
    BLEH --> BF
    ENWH --> BF

    RTCH --> TIME
    WIFH --> RTCH
    RTCH --> SEASON
    SEASON --> NATURE
    MIC --> AUDH
    AUDH --> BEAT
    BEAT --> RHYTHM
    MUSIC --> AUDSRC
    RHYTHM --> AUDSRC
    AUDSRC --> AUDH
    SDCARD --> SDH
    SDH --> AUDSRC
    AUDH --> SPK

    TIME --> LCDH
    COSMOS --> LCDH
    NATURE --> LCDH
    MUSIC --> LCDH
    RHYTHM --> LCDH
    LCDH --> SCREEN

    PAIR --> DEVST
    BLEH --> DEVST
    DEVST --> COSMOS
    DEVST --> RHYTHM
    SAVER --> DEVST
    PAGEMGR --> PGST
    AUDSRC --> SNDST
    SEASON --> BST
    BEAT --> BST
```

> 加粗箭头（`==>`）为**生命响应主线**。工程师在实现任何新 World 时，起点永远是「我要表达什么语义」，终点永远是「我调用了 `nest_effect`」，中间不得插入传输细节。

---

## 图 2 — 分层依赖与禁令图

**这张图表达什么**：把第 2 节的允许/禁止依赖表画出来。实线是唯一合法的向下调用方向，虚线是明令禁止的路径，点划线是 AGENTS.md 特许的「回调只写 store」例外。

**关键约束**：

1. `L0 HAL` 向 UI / Service 的任何反向 `#include` 都在禁止之列 —— 但**当前代码存在此违规**（`nest_ble_central.c` 包含了 `nest_ui.h`，见迁移差距 G03）。
2. BLE / ESP-NOW 回调 **不得直达 LVGL**。事件落地后由 UI 自持定时器读取，这条路径是单向的。
3. `L1 DOMAIN` 是纯数据结构层，不得包含业务逻辑，也不得 `#include` 任何 UI / LVGL 头。
4. World 与 World 之间不存在横向依赖；跨世界的共享能力必须下沉到 `L2 SERVICE`。

```mermaid
flowchart TB
    subgraph LW["L3 UI / WORLD"]
        W1["五个世界 页面 nest_ui"]
    end
    subgraph LS["L2 SERVICE"]
        S1["nest_effect nest_radio nest_beat nest_season nest_pair nest_saver nest_audio_source"]
    end
    subgraph LD["L1 DOMAIN"]
        D1["page state device state butterfly response beat state season state audio source state"]
    end
    subgraph LH["L0 HAL"]
        H1["nest_lcd nest_touch nest_audio nest_sd nest_rtc nest_i2c nest_wifi nest_ble_central nest_espnow"]
    end
    subgraph LL["第三方"]
        L1["LVGL 与 LVGL 对象"]
    end
    DSN["nest_device_store 设备快照 纯状态"]

    W1 --> S1
    S1 --> D1
    D1 --> H1
    W1 --> L1

    S1 -.->|禁止 R8 反向依赖| W1
    D1 -.->|禁止 R8 反向依赖| S1
    H1 -.->|禁止 R8 反向依赖| W1
    H1 -.->|禁止 R8 反向依赖| S1
    H1 -.->|禁止 R7 回调直连 UI| L1
    W1 -.->|禁止 R4 R6 绕过 effect radio| H1
    D1 -.->|禁止 Domain 反向依赖 UI| L1

    H1 -.->|R9 受限允许 回调只写快照| DSN
    DSN -.->|UI 自持定时器读取 无回调| W1
```

> 唯一的「向上」通道是 `HAL → nest_device_store → UI 轮询`，它是一个**数据通道而不是控制通道**：HAL 写快照，UI 自己去读，双方互不阻塞、互不持有彼此生命周期。

---

## 图 3 — 系统启动与初始化时序图

**这张图表达什么**：`app_main()` 的真实初始化顺序，以及各模块启动过程中谁依赖谁。上半段是「现状已实现」，虚线框标注的是「目标态必须插入」的环节。

**关键约束**：

1. **顺序不可随意调换**：`nest_lcd_init()` 必须先于所有需要 LVGL 锁的模块；`nest_wifi_init()` 必须先于 `nest_espnow_init()`（ESP-NOW 依赖 Wi-Fi netif）；`nest_rtc/nest_time` 必须先于任何显示时间的 UI。
2. **BOOT 动画需要节气数据先备好** —— 手册 §3.3 明确「节气数据必须在 BOOT 动画需要使用之前准备完成」，而 `nest_season` **尚未存在**，这是 Batch D 之前 BOOT 无法完整实现的硬缺口。
3. 音频链路（SD → audio → player → 自动播放第一首）当前在 boot 末尾就启动，**目标态应改为按需**：进入 MUSIC 才请求 `AUDIO_SD`。
4. 每步失败都走「记日志 + 降级继续」，不要 `ESP_ERROR_CHECK` 除 LCD 之外的模块。

```mermaid
sequenceDiagram
    autonumber
    participant M as app_main
    participant DS as nest_device_store
    participant LCD as nest_lcd 与 LVGL
    participant UI as nest_ui
    participant WF as nest_wifi
    participant EN as nest_espnow
    participant TM as nest_rtc 与 nest_time
    participant SE as nest_season 待新建
    participant BL as nest_ble_central
    participant TC as nest_touch
    participant AU as nest_audio 与 nest_sd
    participant PL as nest_player
    participant PM as nest_page_manager 待新建

    M->>DS: nest_device_store_init 清空 slot 与当前选择
    M->>LCD: nest_lcd_init 创建 LVGL 任务 esp_timer tick 2ms
    LCD-->>M: LVGL 可用 提供 lcd_lock unlock
    M->>UI: nest_ui_init 构建页面容器
    M->>WF: nest_wifi_init 建 netif 与 event loop
    Note over WF,EN: ESP-NOW 依赖 Wi-Fi 此顺序不可颠倒
    M->>EN: nest_espnow_init 建 burst 任务
    M->>TM: nest_time_init RTC 与 SNTP 校时
    Note over TM,SE: 目标态 nest_season 必须在此之后 BOOT 之前就绪
    M->>SE: nest_season_init 载入 Solar Term Table 目标态
    M->>UI: nest_ui_show_boot 白蝶进入 节气元素 彩蝶飞出
    M->>BL: nest_ble_central_init 起 NimBLE host 任务
    M->>TC: nest_touch_init CST816 复位与校准
    M->>UI: 创建 touch queue 与 lv_timer 触摸派发 10ms
    M->>AU: nest_audio_init 与 nest_sd_init TX 路径
    M->>PL: nest_player_init 并自动播放第一首 目标态改为按需
    UI->>PM: BOOT 动画结束请求进入 TIME 目标态
    PM->>TM: 读取本地时间 断网仍可运行
    Note over M,PM: 现状缺少 page_manager 由 nest_ui_next_page 直接翻页
    loop 主循环 周期 5ms
        M->>TC: nest_touch_poll 采样触摸
        M->>UI: 投递 touch queue 由 lv_timer 派发
        M->>BL: 周期请求 status 并刷新 device snapshot
        M->>WF: nest_wifi_prov_poll BLE 配网通道
    end
```

> **`loop` 里的 `request_status_if_ready()` 当前无定义** —— 详见迁移差距 G01，这是 Batch A 遗留的编译阻塞点。

---

## 图 4 — 页面与世界切换状态机

**这张图表达什么**：BOOT 到五个世界的切换条件与手势语义，并把 RHYTHM 内部的 `IDLE → LISTENING → BEAT → RESONANCE → EXIT` 技术状态机作为复合状态嵌进去。

**关键约束**：

1. BOOT **不是世界**，不参与左右滑，自动播完进入 TIME；「触摸跳过」不是定版需求，不要实现。
2. 五个世界按 `TIME ↔ COSMOS ↔ NATURE ↔ MUSIC ↔ RHYTHM` 线性左右切换，手势需要 `progress / velocity / interruption / reverse / recovery`，**不能**只是 `next_page()`。
3. `MUSIC ↔ RHYTHM` 是唯一带**音源切换**的边界：一侧 `AUDIO_SD`、另一侧 `AUDIO_MIC`，切换必须先全关再全开。
4. `MUSIC → TIME / COSMOS / NATURE` 音乐**继续播放**；只有进 RHYTHM 才停 SD。
5. RHYTHM 退出有两条：`HOLD 3 秒`返回 MUSIC，`HOLD 5 秒`是独立的结束仪式（视觉时序**未冻结**）。
6. TIME **严格只负责时间**： Butterfly 数量、连接、编号、配对列表一律不在此页面出现。

```mermaid
stateDiagram-v2
    direction LR
    [*] --> BOOT : 上电
    BOOT --> TIME : 白蝶飞入 呼吸 彩蝶飞出 完成
    TIME --> COSMOS : SWIPE 左右
    COSMOS --> TIME : SWIPE 左右
    COSMOS --> NATURE : SWIPE 左右
    NATURE --> COSMOS : SWIPE 左右
    NATURE --> MUSIC : SWIPE 左右
    MUSIC --> NATURE : SWIPE 左右 音乐继续播放
    MUSIC --> RHYTHM : SWIPE AUDIO_SD OFF 后 AUDIO_MIC ON
    RHYTHM --> MUSIC : HOLD 3 秒 MIC OFF Beat OFF 恢复 AUDIO_SD 音乐续播
    RHYTHM --> CEREMONY : HOLD 5 秒 独立结束仪式 视觉未冻结 H4
    CEREMONY --> MUSIC : 仪式结束 回到 MUSIC

    state RHYTHM {
        [*] --> RIDLE : 进入页面 AUDIO_MIC ON
        RIDLE --> RLISTEN : MIC 就绪开始监听
        RLISTEN --> RBEAT : 检出 onset
        RBEAT --> RRESO : confidence 达标
        RRESO --> RLISTEN : 共振回落
        RLISTEN --> RIDLE : 长时间无能量
        RRESO --> [*] : TAP 打断当前共振并重新聚焦
    }
```

> **语义提示**：图中 `TAP` 在 RHYTHM 内代表「打断共振」，**不是**执行某个设备命令；这是手册 §8.7 明确的产品语义。

---

## 图 5 — Butterfly Response 数据流

**这张图表达什么**：一次完整生命响应的调用顺序，从 World 产生意图，到电子蝴蝶执行，再到状态回传 Nest。这是全局最重要的一张图。

**关键约束**：

1. World 只输出**语义**（`butterfly_response_t`），不输出 RGB、亮度、命令字。
2. `nest_effect` 负责三件事：**语义 → 协议命令**、**连续响应节流去抖**、**单蝶/多蝶降级**。它不持有任何 LVGL 对象。
3. `nest_radio` **不理解任何产品语义**，只做称重选路、序列化、去抖、群发。
4. 状态回传走 BLE Notify → `nest_device_store`（写快照）→ UI 定时自读，**禁止**回调里碰 LVGL。
5. 跨页面切换时 `nest_effect` 必须做**连续过渡**，不允许突变切换。

```mermaid
sequenceDiagram
    autonumber
    participant W as World 五个世界之一
    participant R as butterfly_response_t
    participant E as nest_effect
    participant F as nest_radio
    participant PR as nest_papillon_protocol
    participant B as nest_ble_central
    participant N as nest_espnow
    participant DS as nest_device_store
    participant U as nest_ui
    participant BF as 电子蝴蝶固件

    W->>R: 按本世界语义填充响应参数
    Note over R: 例如 TIME 极低振幅呼吸 NATURE 季节生命 RHYTHM 共同律动
    R->>E: nest_effect_apply_response
    E->>E: 节流 去抖 跨世界连续过渡
    E->>E: 单蝶或双蝶或九蝶降级策略
    E->>F: 请求发送已编码命令
    alt 在线蝶数 N 等于 1
        F->>B: nest_radio_send_current 走 BLE unicast
    else 在线蝶数 N 在 2 到 9
        F->>N: nest_radio_broadcast 走 ESP-NOW 群发
    end
    F->>PR: 序列化命令字节 与目标 MAC 或 addr
    B->>BF: BLE GATT Write command
    N->>BF: ESP-NOW broadcast frame
    BF-->>B: BLE Notify status 上行
    B->>DS: 回调只写设备快照
    Note over B,U: 此处禁止回调直接调用 LVGL 违反手册 9.7
    U->>DS: UI 自持定时器读取快照
    DS-->>U: 返回最新设备状态
    U->>U: 在自己的 lv_timer 内刷新 LVGL
```

> 第 12 步与第 16 步之间的隔离是**硬性架构要求**，也是当前代码中唯一被实测到违规的地方（`nest_ble_central.c:130/326/389`）。

---

## 图 6 — 音频链路与音源互斥状态机

**这张图表达什么**：`nest_audio_source` 如何仲裁 SD 与 MIC。硬约束是 `AUDIO_SD XOR AUDIO_MIC`，二者永不同时 active。

**关键约束**：

1. 页面只**请求**音源，不直接 `nest_audio_start()` / `nest_audio_stop()` / 操作 I2S。
2. `AUDIO_SD → AUDIO_MIC` 与 `AUDIO_MIC → AUDIO_SD` 必须是**两段式**：先全 OFF，再 ON 目标，不允许热切换。
3. `MUSIC → TIME / COSMOS / NATURE` 时 SD **继续**；只有跨到 RHYTHM 才释放 SD。
4. TX 链路 `I2S TX → ES8311 → NS4150B → Speaker` 已实现；RX 链路 `ES7210 → I2S RX → PCM` **尚未接线**，被 H1 / H2 阻塞，RX 侧任何实现都必须先拿到原理图。
5. `nest_audio_source` 当前**不存在**，是 Batch E 的交付物；在它存在之前，互斥约束没有代码守卫。

```mermaid
stateDiagram-v2
    direction LR
    [*] --> AUDIO_OFF : 上电默认

    AUDIO_OFF --> AUDIO_SD : MUSIC 请求 SD 音源
    AUDIO_OFF --> AUDIO_MIC : RHYTHM 请求 MIC 音源

    AUDIO_SD --> AUDIO_MIC : 两段式 先 I2S TX OFF 再 I2S RX ON
    AUDIO_MIC --> AUDIO_SD : 两段式 先 MIC OFF 再 AUDIO_SD restore

    AUDIO_SD --> AUDIO_OFF : 停止播放或离开 MUSIC 并释放
    AUDIO_MIC --> AUDIO_OFF : RHYTHM EXIT HOLD 3 秒 或 HOLD 5 秒仪式

    AUDIO_SD --> AUDIO_SD : 拒绝在 SD active 时开启 MIC
    AUDIO_MIC --> AUDIO_MIC : 拒绝在 MIC active 时开启 SD

    note right of AUDIO_SD
        TX 链路
        SD 卡 到 nest_sd 到 nest_player
        到 I2S TX 到 ES8311 到 NS4150B 到 Speaker
        已实现
         MUSIC 世界请求
    end note

    note right of AUDIO_MIC
        RX 链路
        MIC-L MIC-R 到 ES7210 到 I2S RX 到 PCM
        未接线
        受 H1 DOUT GPIO 与 H2 I2S 模式阻塞
        必须核验原理图后才可 Coding
    end note

    note right of AUDIO_OFF
        互斥守卫 nest_audio_source 待新建
        硬约束 AUDIO_SD XOR AUDIO_MIC
    end note
```

> 这张图上所有跨 `AUDIO_SD ↔ AUDIO_MIC` 的转移，代码里必须落成同一个内部函数 `switch_source(from, to)`，并且函数体一定是 `stop → delay → start`，不允许两个 start 同时生效。

---

## 图 7 — RHYTHM / Beat Engine 数据流

**这张图表达什么**：外界声音从麦克风到 Butterfly 的完整数据管道，以及手册 §14 冻结的 Beat Engine 十段数据边界。

**关键约束**：

1. Beat Engine 的数据边界顺序是**冻结的**：`PCM → Energy → Noise Floor → Smoothing → Onset → Interval History → BPM → Confidence → Phase → BeatFrame`，不要重排、不要合并。
2. **不引入第三方 Beat 算法库**；算法参数必须靠真实设备实测确定。
3. UI 层**不直接读 I2S / Codec**，只消费 `nest_beat_frame_t`。
4. RHYTHM UI 的帧率与 Beat 分析频率**解耦**，Beat 侧快跑，UI 侧按自己的节奏采样最新帧。
5. 整条链路被 **H1（ES7210 DOUT GPIO）** 与 **H2（I2S Standard / TDM）** 卡住，未核验前不得 Coding；能量到视觉的曲线属于 **H4 未冻结**。

```mermaid
flowchart LR
    MICL["MIC-L 与 MIC-R"] --> ES["ES7210 ADC"]
    ES --> RX["I2S RX Standard 或 TDM 待核验 H2"]
    RX --> PCM["PCM 16bit 帧"]

    subgraph BE["Beat Engine 数据边界 手册 14 冻结"]
        direction TB
        PCM --> EN["Energy"]
        EN --> NF["Noise Floor"]
        NF --> SM["Smoothing"]
        SM --> ON["Onset"]
        ON --> IH["Interval History"]
        IH --> BPM["BPM"]
        BPM --> CF["Confidence"]
        CF --> PH["Phase"]
    end

    PH --> FRAME["nest_beat_frame_t 输出"]
    FRAME --> UIW["nest_world_rhythm 本地渲染"]
    FRAME --> MAPP["映射到 butterfly_response_t"]
    UIW -.->|H4 视觉参数未冻结| VIS["energy 到视觉曲线 onset 视觉 BPM 与 phase 映射 均未冻结"]
    MAPP --> EF["nest_effect 过渡与降级"]
    EF --> RD["nest_radio"]
    RD --> SEL{"在线蝴蝶数量"}
    SEL -->|1 只| BLE["BLE unicast"]
    SEL -->|2 到 9 只| ENW["ESP-NOW broadcast"]
    BLE --> BF["电子蝴蝶共同律动"]
    ENW --> BF

    ES -.->|H1 DOUT GPIO 待核验| BLK["阻塞点 未确认前禁止 Coding"]
```

> Beat Engine 的输入频率（例如 10–20 ms 一帧）与 UI 渲染（约 30 fps）与 Radio 下发（去抖后十几 Hz）应当是**三个互不相同**的周期，见第 3 节图 10。

---

## 图 8 — NATURE 季节数据流

**这张图表达什么**：从 RTC 时间到 Continuous Nature State，再转成 Nest 屏幕表现与 Butterfly 响应的全过程。

**关键约束**：

1. **24 节气只做季节锚点，不是 24 档灯效**。相邻节气必须做**连续插值**，首要目标是不出现「9 月 7 日瞬间切到白露主题」。
2. **72 候只做生命事件，不做列表、不做点击菜单**。每候只是「静止 → 微弱变化 → 被偶然发现 → 回到自然状态」的一个短促事件。
3. 第一版事件类型收敛为 8 类：`Wake / Bud / Bloom / Rain / Fullness / Clear / Falling / Dormant`。**禁止**把自然现象画成科普图标（不能画虫、画雨、画水滴）。
4. `nest_season` 第一版必须是**纯数据 / 算法模块**，不依赖 UI、不 `#include "lvgl.h"`。
5. Layer D 信息提示（节气名 / 候名）**默认隐藏**，只在 Attention、每日首次进入或微事件完成后短暂浮现。
6. 已知资源缺口：**72 候显示缺 20 个字**，需要先补字库。

```mermaid
flowchart TB
    RTC["PCF85063 RTC"] --> RTCH["nest_rtc"]
    SNTP["Wi-Fi 与 SNTP 校时"] --> TM["nest_time"]
    RTCH --> TM
    TM --> TBL["Solar Term Table 运行期查表 主机侧 Meeus 生成 1900-2200 边界年份公式兜底"]
    TBL --> SEG["当前节气区间"]
    SEG --> MS["当前候 72 候 字库缺 20 字"]
    SEG --> ANCH["节气锚点参数 warmth clarity growth activity stillness density breath_period spread"]
    MS --> EV["候事件参数 Wake Bud Bloom Rain Fullness Clear Falling Dormant"]
    ANCH --> INTERP["相邻节气之间连续插值"]
    EV --> INTERP
    INTERP --> STATE["Continuous Nature State 连续自然状态"]

    STATE --> LA["Layer A Nature Field 光 色温 Breath 粒子密度 清澈度 湿润感 生命密度 静止感"]
    STATE --> LB["Layer B Life Motion seed sprout growth bloom fade return"]
    STATE --> LC["Layer C Microseason Event 静止 微变 被偶然发现 回归"]
    STATE --> LD["Layer D Information Hint 节气名 候名 默认隐藏"]

    LA --> UI["nest_world_nature 屏幕是自然场不是播放器"]
    LB --> UI
    LC --> UI
    LD --> UI

    LA --> RESP["butterfly_response_t"]
    LB --> RESP
    LC --> RESP
    RESP --> EF["nest_effect 季节高原素不靠亮度表达"]
    EF --> RD["nest_radio"]
    RD --> BF["电子蝴蝶 春夏秋冬四季生命节奏"]

    UI -.->|禁止| BAD["节气列表 72 候菜单 节气详情页 春绿夏红秋黄冬蓝 科普图标"]
```

> 产品红线：夏至 **不等于**亮度拉满，而是「生命密度高 + 呼吸幅度大 + 空间范围广 + 群体相位更一致」；冬至 **不等于**最暗，而是「深呼吸 + 周期拉长 + 明显停顿」。这两条决定了 `nest_effect` 里绝不能出现 brightness 与能量的线性映射。

---

## 图 9 — 设备配对状态机与 1→9 蝶加入流程

**这张图表达什么**：一个 slot 从 `EMPTY` 到 `READY` 的完整生命周期，以及在线数量如何决定 SOC 走 BLE 单播还是 ESP-NOW 群发。

**关键约束**：

1. slot 编号 `01–09` 是**系统身份**，由 `nest_device_store` 分配最小空闲 slot；`MAX_SLOTS = 9` 是目标，**当前默认是 3 且 range 限制在 1–6**。
2. 设备状态机枚举 `EMPTY → DISCOVERED → CONNECTING → CONNECTED → READY → DISCONNECTED` **已存在于 `nest_device_store.h`**，是可以直接复用的资产。
3. **同时只允许一路连接流程**（`s_connecting` 单飞），这点在当前 BLE central 里已经成立，要保留。
4. `N == 1` 走 BLE unicast，`N` 在 2 到 9 走 ESP-NOW broadcast；选路由 `nest_radio` 决定，**World 不感知**。
5. 断连**不要**立刻抹掉 slot：先 `DISCONNECTED`（星先失回应，行星远离），超时才释放回 `EMPTY`。这与 COSMOS「星星离开而不是删除设备」一致。
6. **H3 未冻结**：新蝶出现位置、编号显示位置、连接成功反馈、加入动画、断开动画、9 只满位视觉状态 —— 全部**不允许**在架构阶段自行定义。

```mermaid
flowchart TB
    SCAN["BLE Scan 发现 PAPILLON 前缀设备"] --> UPS["nest_device_store_upsert"]
    UPS --> SLOC["分配最小空闲 slot 编号 01 到 09"]
    SLOC --> E1["EMPTY"]
    E1 --> DISC["DISCOVERED"]
    DISC --> CONN["CONNECTING 全局同时只允许一路"]
    CONN --> CON2["CONNECTED GATT 服务与特征发现"]
    CON2 --> SUB["订阅 status CCC"]
    SUB --> RDY["READY 允许下发命令"]

    RDY --> CNT["统计在线 READY 数量 N"]
    CNT --> FULL{"N 是否达到上限"}
    FULL -->|达到 9| STOP["停止分配新 slot 满位视觉未冻结 H3"]
    FULL -->|未达上限| WAIT["等待更多蝴蝶加入"]

    WA["世界产生 butterfly_response_t"] --> EF["nest_effect 节流 与 降级"]
    EF --> RD["nest_radio 选路"]
    RD --> SEL{"当前在线蝴蝶数量 N"}
    SEL -->|N 等于 1| BLEP["nest_radio_send_current 走 BLE unicast"]
    SEL -->|N 等于 2 到 9| ENWP["nest_radio_broadcast 走 ESP-NOW 群发"]
    BLEP --> BFJ["电子蝴蝶执行 24 LED 生命响应"]
    ENWP --> BFJ

    RDY --> DISQ["DISCONNECTED 先失去回应 行星远离"]
    DISQ --> RESCAN["重新扫见后回到 DISCOVERED"]
    DISQ --> REL["超时未恢复 释放 slot 回到 EMPTY"]

    STOP -.->|迁移差距 G05 当前 MAX_DEVICES 默认 3 range 1-6| CFG["Kconfig 需改为 默认 9 range 1-9"]
    SLOC -.->|H3 加入流程视觉未冻结| H3N["出现位置 编号位置 成功反馈 加入动画 断开动画 满位状态 均未冻结"]
```

> 目标态建议新增 `nest_pair`（L2 SERVICE）承担连接编排，把现在散落在 `nest_ble_central.c` 里的「发现 → 自动连第一个 → 维护连接数」逻辑收拢，**不要**在 Batch 阶段顺手重写 BLE 底层。

---

## 图 10 — 任务 / 定时器 / 并发模型

**这张图表达什么**：当前固件里真实存在的 FreeRTOS 任务与定时器，以及目标态要求实现的「三个频率解耦」。

**关键约束**：

1. **硬施加 decoupling**：Audio processing ≠ UI frame rate ≠ Radio update rate。三者各自走自己的节拍，通过共享状态快照 / 队列衔接，**禁止**在音频处理回调里直接写 LVGL 或直接调用 radio。
2. 周期任务优先 `esp_timer`；只有严格实时场景才考虑 GPTimer。
3. LVGL 相关的一切必须在持有 `nest_lcd_lock()` 的前提下执行；触摸路径已经用「采样在 app task、派发在 LVGL lv_timer」的方式解决，这个模式要沿用。
4. 现有节拍事实：主循环 5 ms 轮询触摸、LVGL tick 2 ms、`lv_timer` 触摸派发 10 ms、`nest_music_sync` 80 ms、ESP-NOW burst 18 次 × 110 ms、`nest_player` 固定在 core 1。
5. 新增的 `nest_beat` 应当自建一个独立的周期性采样任务（建议 `esp_timer` + 专用 task），**不要**挂在 `nest_player` 的 music_sync 任务上。

```mermaid
flowchart TB
    subgraph PROD["数据产生侧 各自独立周期"]
        APPT["app_main task 周期 5ms 触摸轮询"]
        TICK["esp_timer 周期 2ms LVGL tick"]
        SYNC["nest_music_sync task core0 prio3 周期 80ms RMS energy"]
        BRST["nest_espnow burst task prio4 间隔 110ms 重复 18 次"]
        PLAT["nest_player task core1 prio4 SD 解码与写 I2S"]
        BEAT["nest_beat 采样任务 目标态待新建"]
    end

    subgraph BRIDGE["解耦边界 只允许数据穿越"]
        TQ["touch queue 长度 8 满则丢最旧"]
        CMDQ["player command queue 长度 8"]
        SNAP["共享状态快照 energy beat response device state"]
    end

    subgraph CONS["消费侧 各自独立周期"]
        LVT["LVGL task prio2 stack 6KB"]
        DISP["lv_timer 触摸派发 10ms 持锁渲染"]
        PGT["lv_timer 页面刷新 现状 500ms"]
        UIT["UI 目标帧率 约 30fps"]
        RADT["Radio 更新率 由 nest_radio 去抖与节流"]
    end

    APPT --> TQ
    TQ --> DISP
    DISP --> LVT
    TICK --> LVT
    LVT --> PGT
    PGT --> UIT
    PLAT --> CMDQ
    SYNC --> SNAP
    BEAT --> SNAP
    SNAP --> UIT
    SNAP --> RADT
    BRST --> RADT
    CMDQ --> BRST

    UIT -.->|禁止直连| RADT
    UIT -.->|禁止直连| SNAP
    RADT -.->|禁止直连| UIT
```

> 两条往返虚线是这张图最值钱的部分：**UI 与 Radio 之间没有直接调用**，它们共享的是「快照」。谁也不许越过快照去直接叫对方做事。

---

# 4. 模块清单表

| 模块 | 层级 | 职责 | 现状 | 主要 API |
|---|---|---|---|---|
| `app_main` | L4 | 系统编排、触摸采样、主循环、状态轮询 | **已有 / 待修复** | `app_main()` |
| `nest_page_manager` | L4 | 统一页面枚举、世界切换、转场上下文、音源协调 | **待新建** | `nest_page_manager_enter/exit/switch(dir)`、`transition_context_t` |
| `nest_ui` | L3 | LVGL 页面容器、命中测试、Toast、设备快照刷新 | **已有 / 待迁移**（旧页面枚举） | `nest_ui_init()`、`nest_ui_get_page()`、`nest_ui_next_page()`、`nest_ui_on_device_updated()` |
| `nest_world_time` | L3 | TIME 世界 | **待新建** | （待冻结） |
| `nest_world_cosmos` | L3 | COSMOS 空间 / Planet↔Butterfly 映射 / Focus / Circular Drag | **待新建** | （轨道布局与 Focus 阈值未冻结） |
| `nest_world_nature` | L3 | NATURE 自然场、四层内容结构 | **待新建**（Batch D） | （待冻结） |
| `nest_music` | L3 | MUSIC 世界 UI + 播放控制 | **已有 / 待升级** | `nest_music_create()`、`nest_music_control_at()`、`nest_music_handle_control()` |
| `nest_world_rhythm` | L3 | RHYTHM 世界：连接、数量、编号、Beat 呈现 | **待新建**（被 H1/H2/H4 阻塞） | （待冻结） |
| `nest_effect` | L2 | 语义 → 效果命令、节流、去抖、连续过渡、降级 | **已有**（Batch A） | `nest_effect_apply_simple/color/brightness/music_active/music_energy()` |
| `nest_radio` | L2 | 传输门面、单蝶 / 多蝶选路、群发 | **已有**（Batch A） | `nest_radio_send_current_*()`、`nest_radio_broadcast_*()`、`nest_radio_group_ready()` |
| `nest_audio_source` | L2 | SD / MIC 音源互斥仲裁 | **待新建** | `nest_audio_source_request(AUDIO_SD/MIC/OFF)` |
| `nest_beat` | L2 | Beat Engine：十条数据边界 | **待新建 / 待硬件核验** | `nest_beat_feed_pcm()`、`nest_beat_get_frame()` |
| `nest_season` | L2 | 24 节气 / 72 候查表插值，纯算法无 UI | **待新建**（Batch D） | `nest_season_update()`、`nest_season_get_state()` |
| `nest_pair` | L2 | 配对与连接编排、slot 分配 | **待新建**（现逻辑在 `nest_ble_central.c` 内） | （待冻结） |
| `nest_saver` | L2 | NVS 持久化：identity / slot / pairing / user config | **待新建** | （待冻结） |
| `nest_weather` | L2 | 天气数据源 | **未定，不实现**（H6） | — |
| `nest_device_store` | L1 | 设备 slot 与状态快照 | **已有 / 待迁移**（3 → 9） | `nest_device_store_upsert()`、`nest_device_store_mark_ready/disconnected()`、`nest_device_store_get_slot()` |
| `nest_papillon_protocol` | L1 | BLE / ESP-NOW 共用命令与状态编解码 | **已有 / 待扩展** | `nest_papillon_encode_*()`、`nest_papillon_decode_status()` |
| `butterfly_response` | L1 | 跨世界语义响应结构 | **待新建** | `butterfly_response_t` |
| `nest_player` | L2 | SD 解码、播放状态、RMS energy | **已有 / 待迁移**（不应直接驱动 effect） | `nest_player_play_index()`、`nest_player_toggle()`、`nest_player_get_music_energy()` |
| `nest_audio` | L0 | I2S TX → ES8311；RX 待补 | **已有 / 待扩展**（缺 RX） | `nest_audio_init/start/write/stop/set_volume()` |
| `nest_sd` | L0 | SDMMC 挂载与曲目扫描 | **已有** | `nest_sd_init()`、`nest_sd_track_count/path()` |
| `nest_lcd` | L0 | ST77916 + LVGL + 共享 I2C 总线 + LVGL 锁 | **已有** | `nest_lcd_init()`、`nest_lcd_lock/unlock()`、`nest_lcd_i2c_read/write_reg()` |
| `nest_touch` | L0 | CST816 采样与手势识别 | **已有** | `nest_touch_init()`、`nest_touch_poll()` |
| `nest_rtc` | L0 | PCF85063 读写 | **已有** | `nest_rtc_get/set_time()` |
| `nest_time` | L0 | RTC + SNTP 合成本地时间 | **已有** | `nest_time_get_local()`、`nest_time_is_synced()` |
| `nest_i2c` | L0 | 共享 I2C 总线抽象 | **待抽取**（现由 `nest_lcd` 独占暴露） | `nest_i2c_read/write_reg()` |
| `nest_ble_central` | L0 | NimBLE central：扫描、连接、命令、Notify | **已有 / 待收敛**（含 UI 反向依赖） | `nest_ble_central_init()`、`nest_ble_central_send_current_*()` |
| `nest_espnow` | L0 | ESP-NOW 广播 + burst 任务 | **已有** | `nest_espnow_send_simple/brightness/color/music_energy()` |
| `nest_wifi` / `_prov` / `_ui` | L0 / L3 | Wi-Fi STA、BLE 配网、配网 UI | **已有**（H5 视觉待冻结） | `nest_wifi_init()`、`nest_wifi_prov_poll()` |

---

# 5. 关键数据结构

以下结构目标归属 **L1 DOMAIN**，不得包含 LVGL 或 HAL 头。

```c
/* ---------- 页面与世界 ---------- */
typedef enum {
    NEST_PAGE_TIME = 0,
    NEST_PAGE_COSMOS,
    NEST_PAGE_NATURE,
    NEST_PAGE_MUSIC,
    NEST_PAGE_RHYTHM,
    NEST_PAGE_COUNT,
} nest_page_t;

/* 转场上下文：手势需要 progress / velocity / interruption / reverse / recovery，
 * 因此不能再退化成 next_page()。 see 手册 §10.3 */
typedef struct {
    nest_page_t from;
    nest_page_t to;
    int16_t     progress_permille;   /* -1000..1000 */
    int16_t     velocity_px_s;
    bool        interrupted;
    bool        reversed;
} transition_context_t;

/* ---------- Butterfly Response Contract ---------- */
typedef enum {
    BUTTERFLY_RESPONSE_SOURCE_TIME = 0,
    BUTTERFLY_RESPONSE_SOURCE_COSMOS,
    BUTTERFLY_RESPONSE_SOURCE_NATURE,
    BUTTERFLY_RESPONSE_SOURCE_MUSIC,
    BUTTERFLY_RESPONSE_SOURCE_RHYTHM,
} butterfly_response_source_t;

typedef enum {
    BUTTERFLY_GROUP_MODE_SOLO = 0,   /* 1 只：走 BLE unicast */
    BUTTERFLY_GROUP_MODE_DUET,       /* 2 只：走 ESP-NOW broadcast */
    BUTTERFLY_GROUP_MODE_SWARM,      /* 3–9 只：走 ESP-NOW broadcast */
} butterfly_group_mode_t;

typedef struct {
    butterfly_response_source_t source;
    butterfly_group_mode_t      group_mode;
    uint16_t duration_ms;      /* 0..65535 */
    uint16_t transition_ms;    /* 跨世界切换的过渡时长，禁止突变 */
    uint16_t breath_period_ms;
    uint8_t  breath_amplitude;
    uint8_t  wing_spread;
    uint8_t  body_core;
    uint8_t  edge_light;
    uint8_t  color_temperature;
    uint8_t  clarity;
    uint8_t  density;
    uint8_t  activity;
    uint8_t  stillness;
    int8_t   flow_direction;   /* -127..127 */
    uint8_t  group_sync;       /* 多蝶相位一致性 */
} butterfly_response_t;

/* 除 duration_ms / transition_ms / breath_period_ms 为毫秒、
 * flow_direction 为 -127..127 外，其余字段默认取值 0..255。 */

/* ---------- 音源 ---------- */
typedef enum {
    NEST_AUDIO_SOURCE_OFF = 0,
    NEST_AUDIO_SOURCE_SD,     /* MUSIC */
    NEST_AUDIO_SOURCE_MIC,    /* RHYTHM */
} nest_audio_source_t;

/* 硬约束：AUDIO_SD XOR AUDIO_MIC，二者永不同时 active。 */

/* ---------- Beat ---------- */
typedef struct {
    uint32_t seq;
    uint32_t timestamp_ms;
    float    energy;
    bool     onset;
    float    bpm;
    float    confidence;
    float    phase;
} nest_beat_frame_t;   /* 手册 §8.3 定版输出 */

/* ---------- 设备状态（已存在，直接复用） ---------- */
typedef enum {
    NEST_DEVICE_STATE_EMPTY = 0,
    NEST_DEVICE_STATE_DISCOVERED,
    NEST_DEVICE_STATE_CONNECTING,
    NEST_DEVICE_STATE_CONNECTED,
    NEST_DEVICE_STATE_READY,
    NEST_DEVICE_STATE_DISCONNECTED,
} nest_device_state_t;

#define NEST_DEVICE_MAX_SLOTS 9   /* 目标；当前 Kconfig 默认 3，range 1–6 */
```

> **D1 待冻结冲突**：`nest_beat_state_t`（架构草稿 §7，`uint8_t energy / uint16_t bpm_x10` 等整型）与 `nest_beat_frame_t`（手册 §8.3，浮点）**两份定义不一致**。手册优先级更高，建议以 `nest_beat_frame_t` 为唯一输出结构，在 STEP 06 Service API 冻结时删除草稿版本。

> **D2 待补齐字段**：手册 §6.3 的自然感知基础参数包含 `warmth / moisture / growth / coherence`，当前 `butterfly_response_t` 未包含 `warmth`、`moisture`、`growth`。在 NATURE 映射冻结前需要确认是复用 `color_temperature / clarity / activity` 还是显式增补字段。

---

# 6. 迁移差距清单（现状 → 目标）

| ID | 现状 | 目标 | 影响图 | 优先级 |
|---|---|---|---|---|
| **G01** | `app_main.c` 有 4 处调用 `request_status_if_ready()`，但当前源码**无声明、无定义** | 补齐实现（见下方 G01 详述），或改为 `nest_radio_request_current_status()` 的守卫 wrapper | 图 3 | **P0 阻塞编译** |
| **G02** | Batch A 已完成 `app_main` / `nest_player` 改走 `nest_effect` → `nest_radio` | 在非沙箱环境复跑 `scripts/build_v6_0_2.sh` 复核 | 图 1、图 5 | P0 |
| **G03** | `nest_ble_central.c` `#include "nest_ui.h"`，并在 NimBLE GAP / GATT 回调里（第 130 / 326 / 389 行）直接调用 `nest_ui_on_device_updated()`，该函数内部会操作 LVGL 调色板 | 回调只写 `nest_device_store`；UI 用自己的定时器读取。删除 HAL 对 UI 的包含 | 图 2、图 5 | **P0 违反 R7/R8** |
| **G04** | `nest_ui_page_t` 仍是 `ENV / EFFECT / COLOR / MUSIC` | 迁移到 `NEST_PAGE_TIME / COSMOS / NATURE / MUSIC / RHYTHM`；COLOR 不再作为独立页面 | 图 4 | P0 |
| **G05** | `CONFIG_PAPILLON_NEST_MAX_DEVICES` 默认 3，`range 1 6` | 默认 9，`range 1 9`；同时评估 9 路连接对 heap / NimBLE 配置的影响 | 图 9 | P1 |
| **G06** | 无 `nest_page_manager`；SWIPE 只是 `nest_ui_next_page(±1)` | 引入 Page Manager + `transition_context_t`，支持 progress / velocity / interruption / reverse | 图 4 | P1 |
| **G07** | `nest_player.c` 直接调用 `nest_effect_apply_music_active/energy`（第 596–611 行） | 由 MUSIC World 产出 `butterfly_response_t` 再交给 `nest_effect`；`nest_player` 只做解码与 energy | 图 1、图 5 | P1 |
| **G08** | 无 `nest_audio_source`，SD / MIC 互斥无代码守卫 | 新建仲裁器，页面只发起请求 | 图 6 | P1 |
| **G09** | `nest_audio` 只有 I2S TX；ES7210 record path 未接线 | 补 RX 并被 H1 / H2 阻塞 | 图 6、图 7 | P1（前置硬件） |
| **G10** | 无 `nest_season`，BOOT 的节气视觉没有数据源 | 新建纯算法模块 + Solar Term Table | 图 3、图 8 | P1 |
| **G11** | I2C 由 `nest_lcd` 独占并以 `nest_lcd_i2c_*_reg()` 暴露 | 抽取独立 `nest_i2c`，降低 ES7210 / 未来设备的接入摩擦 | 图 1 | P2 |
| **G12** | 无 `nest_saver`；配对 slot 未持久化 | 按手册 §17 候选清单做 NVS 持久化（未确认的数据不写） | 图 9 | P2 |
| **G13** | MUSIC 只有 RMS energy，无 Song Profile / Sound Field | Batch C 建立歌曲指纹与聆听态映射 | 图 1、图 7 | P2 |
| **G14** | 72 候显示缺 20 个字 | 补字库，否则 NATURE Layer D 信息提示不可完整实现 | 图 8 | P2 |
| **G15** | `nest_papillon_protocol` 只有 fixed command id，无承载 `butterfly_response_t` 的命令 | 扩展协议或定义语义映射规则，两端固件同步更新 | 图 5 | P1 |

### G01 详述（已取证，非推测）

这一条不是静态审查的怀疑，而是有编译产物证据的确证：

1. `build/papillon_nest.map`（生成于 2026-09-09，早于 Batch A）中存在符号
   `.text.request_status_if_ready`，归属 **`.text.request_status_if_ready → esp-idf/main/libmain.a(app_main.c.obj)`**。
   说明它原本是 `app_main.c` 里的一个 **static 辅助函数**。
2. `app_main.c` 的最后修改时间是 2026-09-17 22:28（Batch A），而该函数中已不存在；
   但 4 个调用点（第 185 / 194 / 237 / 368 行）被保留了下来。
3. 结论：**Batch A 把 app_main 改走 nest_effect 时，连带删除了这个 static helper，没有同步清理调用点。当前源码必然编译失败。**

顺带一提，旧目标文件的未定义符号表也验证了 Batch A 确实修对了问题：改造前 `app_main.c.obj` 直接依赖
`nest_ble_central_send_current_simple`、`nest_ble_central_set_current_brightness/color`、
`nest_ble_central_request_current_status` 以及 `nest_espnow_send_simple/brightness/color`
—— 正是架构草稿 §2 记录的偏差，现在已经改由 `nest_radio` 独家承担。方向是对的，只是漏了清理。

根据旧目标文件反汇编（`xtensa-esp32s3-elf-objdump`）还原出的原始语义，**建议的恢复实现**如下：
它先调用一个返回 `esp_err_t` 的函数，跳过 `ESP_OK(0)` 与 `ESP_ERR_INVALID_STATE(0x103)`，其余情况记 warning。

```c
/* app_main.c —— 建议在 Batch A+ 中恢复（语义按 Batch A 后的链路调整） */
static void request_status_if_ready(void)
{
    esp_err_t ret = nest_radio_request_current_status();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "request status failed: %s", esp_err_to_name(ret));
    }
}
```

> 注意：以上为**依据反汇编还原的语义等价实现**，不保证与原始代码逐字节一致。落地时有两点要求：
>
> 1. 传输调用必须从 `nest_ble_central_*` 换成 `nest_radio_*`（并补 `#include "nest_radio.h"`），不能为了图省事把旧的 BLE 直连重新引回来，否则 Batch A 等于白做。
> 2. Batch A+ 只做最小修复、恢复可编译即可；**这段轮询的长期归属应该是 `nest_page_manager` 或 RHYTHM 世界**，因为按分层表 `app_main`（L4）直接调 `nest_radio`（L2）属于跨过 UI/WORLD 层，Batch B 引入 Page Manager 时应把它挪走。

---

# 7. 风险与未决项

## 7.1 产品手册已标注的未决项 H1–H6

| ID | 未决内容 | 影响哪张图 / 哪个环节 | 阻塞对象 |
|---|---|---|---|
| **H1** | ES7210 DOUT → ESP32-S3 的实际 GPIO 未从原理图确认 | 图 6 的 `AUDIO_MIC` 状态、图 7 的 `ES7210 → I2S RX` 入口 | RX 全部实现、`nest_audio` 扩展 |
| **H2** | ES7210 的 I2S 模式未定（Standard / TDM）、采样率与 slot 未定 | 图 7 的 `I2S RX` 节点配置、图 10 的 Beat 采样任务周期 | `nest_beat` 的输入假设 |
| **H3** | 1→9 Butterfly 加入流程的 UI 细节未冻结（出现位置、编号位置、成功反馈、加入动画、断开动画、9 只满位视觉） | 图 9 的 `SLOC`、`STOP` 分支与 UI 表现层 | `nest_world_rhythm` 加入流程 UI |
| **H4** | RHYTHM 视觉参数未冻结（energy→视觉曲线、onset 视觉、BPM/phase 映射、1/2/9 蝶空间分布、resonance 动画参数） | 图 7 的 `H4` 虚线节点、图 4 的 RHYTHM 复合状态呈现 | RHYTHM 页面渲染层 |
| **H5** | TIME 的 Wi-Fi 配网视觉动线未冻结（底层 BLE 配网已存在） | 图 4 的 TIME TAP Wi-Fi 分支 | `nest_wifi_ui` 动线 |
| **H6** | 天气数据源、城市来源、最终显示方式均未确认 | 图 1 中未出现天气分支（有意缺失） | `nest_weather`（当前**不实现**） |

## 7.2 架构阶段新发现的未决项

| ID | 内容 | 建议 |
|---|---|---|
| **D1** | `nest_beat_state_t`（草稿）与 `nest_beat_frame_t`（手册）两套 Beat 输出结构冲突 | STEP 06 冻结前以手册的 `nest_beat_frame_t` 为准，删除草稿版 |
| **D2** | `butterfly_response_t` 缺 `warmth / moisture / growth` | NATURE 映射冻结时一次性补齐，避免后续打补丁 |
| **D3** | 9 蝶全连时的 NimBLE 并发连接数与 heap 占用未实测 | 在 Batch E 前做一次 `MAX_DEVICES=9` 的连接压力测量 |
| **D4** | Batch A 至今**未经真实编译验证**（沙箱 `PermissionError` 拦截 component manager） | 所有 Batch 的第一个动作必须是 build；G01 说明静态审查代替不了编译 |

---

# 8. Coding 批次建议

架构草稿已给出 Batch A–E，本文件承接并做两处修正：**新增 Batch A+ 作为强制前置**，并把 C / D 的交付边界收窄。

## Batch A+ — 修复 Batch A 遗留问题（**必须先于 Batch B**）

- 修复 **G01**：为 `request_status_if_ready()` 补实现，或直接改写为 `nest_radio_request_current_status()` 的守卫版本。这是当前唯一的编译阻塞。
- 修复 **G03**：删除 `nest_ble_central.c` 对 `nest_ui.h` 的包含；回调改为只写 `nest_device_store`；`nest_ui` 用既有 `page_timer` 拉取快照。
- 完成 **G02**：在非沙箱环境跑通 `scripts/build_v6_0_2.sh`，确认 Batch A 结构改造真的可编译。
- **不做**：不新增产品功能，不改 UI 页面。

## Batch B — 页面枚举与 Page Manager（承接草稿 Batch B）

- 新建 `nest_page_manager`（L4）与 `transition_context_t`（L1）。
- **G04**：`nest_ui_page_t` 迁移为 `NEST_PAGE_TIME / COSMOS / NATURE / MUSIC / RHYTHM`。
- COLOR 降级：不再作为独立世界入口。
- SWIPE 接入 progress / velocity，**但先保留兜底的简单翻页**，避免旧手势回归。
- 依赖：Batch A+。

## Batch C — MUSIC Response（承接草稿 Batch C）

- 保留 SD 播放能力，不做频谱 Dashboard。
- **G07**：把 `nest_player` 内部的 effect 调用迁出，改为 MUSIC World 产出 `butterfly_response_t`。
- 建立 Song Profile 的最小可用版本（tempo / energy / brightness / density / dynamic / section），参数全部驱动 response 与屏幕，**不显示给用户**。
- 建议此时冻结 `butterfly_response_t` 的最终字段（含 **D2** 的增补决定）。
- 依赖：Batch B。

## Batch D — NATURE Skeleton（承接草稿 Batch D）

- **G10**：新建纯算法 `nest_season`，先保证「查询节气 / 查询候 / 相邻插值」三件事可用并有单元测试钩子。
- 新建 `nest_world_nature`，只做 Layer A Nature Field 与连续插值的可视化，**先不做** Layer C 微事件与 Layer D 信息提示（等待 **G14** 字库补齐）。
- 输入源：`nest_time` 提供的时间；不上真实气象。
- 依赖：Batch B。可与 Batch C 并行，但两者共享 `butterfly_response_t` 冻结结论。

## Batch E — RHYTHM Hardware Gate（承接草稿 Batch E）

- **前置门槛**：**H1** 与 **H2** 必须先由原理图确认。未确认前，本 Batch 不进入 Coding。
- **G08**：新建 `nest_audio_source`，落地 `AUDIO_SD XOR AUDIO_MIC` 的两段式切换。
- **G09**：扩展 `nest_audio` 支持 I2S RX。
- 新建 `nest_beat` 骨架，严格按手册 §14 的十条边界留接口，**先不做**算法调参。
- **G05**：`MAX_DEVICES` 提到 9 之前先完成 **D3** 的连接压力测量。
- `nest_world_rhythm` 只实现到技术状态 `IDLE / LISTENING / BEAT / RESONANCE / EXIT` 可观测；视觉参数属于 **H4**，另行验收。
- 依赖：Batch A+，且硬件核验通过。

## 全局纪律

每个 Batch 都必须走完：`修改 → Build → Flash → 串口检查 → 实际设备验证 → 记录结果 → Freeze`。

在任何 Batch 中，如果发现自己正在写「让 World 直接调 transport」或「让回调直接改 UI」的代码，**停下来回到图 2 和图 5**。

---

# 9. 本文件未做的事

- 没有确定任何产品未冻结的参数（H1–H6 全部保持为开放状态）。
- 没有引入任何新的第三方依赖（`esp-dsp` / `esp-adf` / `esp_codec_dev` 均列为「暂不引入」）。
- 没有编写业务代码；本文件只产出架构表达、数据结构草案与施工顺序。
- 没有对沙箱执行 build；所有 build 相关结论均标注为「待非沙箱环境复核」。
