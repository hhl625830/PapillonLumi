# PAPILLON Nest V2.0 产品开发手册
## 页面功能、交互与技术架构冻结版

> 状态：**FROZEN / 定版基线**
>
> 用途：本文件作为 PAPILLON Nest 后续产品设计、UI、软件架构、Firmware Coding、测试验收的**唯一产品开发手册**。
>
> 原则：**已确认内容固定；未确认内容明确标记，不允许自行推断。**
>
> 工程基线：ESP32-S3R8 / ESP-IDF 6.0.2 / LVGL 9.2.2 / 360×360 圆形 QSPI LCD / CST816 Touch / PCF85063 RTC / QMI8658 IMU / 16 MB Flash / 8 MB PSRAM / 纯 C。

---

# 1. 文档治理规则

## 1.1 唯一依据

后续开发只允许以本文件及本文件明确引用的**技术事实源**为依据。

优先级：

1. 本文件中已经确认的产品功能
2. 本文件中已经确认的交互
3. 本文件中已经冻结的技术架构
4. 对应硬件原理图 / PCB / 代码真实实现
5. Espressif 官方文档
6. Espressif 官方 GitHub / 官方组件
7. 其他可靠网络资料

任何旧文档与本文件冲突时：

> **本文件优先，旧文档不得作为产品决策依据。**

## 1.2 严禁事项

- 不从旧文档恢复已经废弃的功能。
- 不因为代码当前已经存在，就把旧功能自动视为产品需求。
- 不因为某个技术方案“看起来合理”，就自动写入产品定版。
- 未验证的 GPIO、Codec 数据线、协议字段、时序不得猜测。
- 多蝶交互未确认前，不设计 COSMOS 的 2/3/9 蝶空间编排。
- 不把 Screen 1 的 TIME 与 RHYTHM 的连接/编号/聆听功能混在一起。

---

# 2. 产品世界结构

## 2.1 固定页面

| 编号 | 页面 | 类型 | 核心功能 |
|---|---|---|---|
| 0 | BOOT | 开机流程 | 白蝶进入、节气元素、彩蝶飞出 |
| 1 | TIME | 世界 | **只负责时间** |
| 2 | COSMOS | 世界 | 星空 / 行星灯效选择，当前只控制 1 只 Butterfly |
| 3 | NATURE | 世界 | 24 节气 / 72 候 / 自然生命状态 | 
| 4 | MUSIC | 世界 | Nest 播放音乐 |
| 5 | RHYTHM | 世界 | 外界声音监听 + Beat + Butterfly 连接/数量/编号/共同律动 |


## 2.2 世界顺序

```text
BOOT
  ↓
TIME
  ↔
COSMOS
  ↔
NATURE
  ↔
MUSIC
  ↔
RHYTHM
```
---

# 3. Screen 0 — BOOT

## 3.1 功能

固定：

1. 白色蝴蝶飞入
2. 中央停留 / 呼吸
3. 彩色蝴蝶飞出
4. 当前节气可作为开机视觉元素
5. 结束进入 TIME

BOOT 不是世界页面。

## 3.2 交互

- 自动播放
- 默认不接受主动页面交互
- 不参与左右滑世界切换

“触摸跳过”当前不是定版需求。

## 3.3 技术

依赖：

- LCD / LVGL
- RTC / Time
- Solar Term 数据模块
- Butterfly 静态/动画资源

节气数据必须在 BOOT 动画需要使用之前准备完成。

---

# 4. Screen 1 — TIME

## 4.1 产品功能【严格冻结】

> **TIME 只负责时间。**

主信息：

- 当前时间

状态信息：

- Wi-Fi 状态图标

生命感：

- 极低振幅 Life Breath

## 4.2 交互

### TAP

- Wi-Fi 区域：进入 Wi-Fi / 配网流程
- 其他区域：不产生新的产品功能

### SWIPE

- 左右滑：世界页面移动
- TIME 本身不增加其他垂直功能

### HOLD

全局 HOLD 状态机由交互层统一实现。

TIME 不定义独立的设备管理 HOLD 行为。

## 4.3 时间技术链路

```text
PCF85063 RTC
     ↓
nest_rtc
     ↓
nest_time
     ↓
TIME World
     ↑
SNTP / Wi-Fi 校时
```

原则：

- RTC 是本地显示主源
- Wi-Fi / SNTP 用于校时
- 断网情况下 TIME 仍然可运行

---

# 5. Screen 2 — COSMOS

## 5.1 产品功能【当前定版范围】

当前只做：

> **星空 + 单 Butterfly + 行星对应灯效。**

用户选择行星：

```text
行星
 ↓
Effect ID
 ↓
Nest
 ↓
指定 Butterfly
 ↓
24 LED 灯效
```

当前只控制 **1 只 Butterfly**。

## 5.2 明确不做

暂不定义：

- 2 Butterfly 的空间关系
- 3 Butterfly 的空间关系
- 9 Butterfly 的空间关系
- 多蝶 Attention 传播
- 多蝶空间编排

这些必须等产品交互定义完成后再进入开发。

## 5.3 交互

### TAP

点击行星：

```text
TAP
 ↓
选择 Effect
 ↓
发送 Effect Command
 ↓
Butterfly 显示对应灯效
```

### SWIPE

- 左右：世界移动
- 上下：当前 Effect 选择

具体视觉过渡由统一 Transition Engine 处理。

## 5.4 技术

```text
COSMOS UI
   ↓
Effect Domain
   ↓
nest_effect
   ↓
nest_radio
   ├── BLE
   └── ESP-NOW
   ↓
Butterfly
```

COSMOS 不直接操作 BLE / ESP-NOW。

---

# 6. Screen 3 — NATURE

## 6.1 产品功能【已确认】

NATURE 以：

- 24 节气
- 72 候
- 自然生命状态

作为核心内容。

不是“节气按钮”。

## 6.2 内容结构

### Layer A

环境生命氛围：

- 光
- 色温
- Breath
- 粒子密度

### Layer B

自然生命运动：

```text
seed
 ↓
sprout
 ↓
growth
 ↓
bloom
 ↓
fade
 ↓
return
```

### Layer C

信息：

- 节气
- 第几候
- 候名

默认隐藏。

例：

```text
惊蛰三候 · 鹰化为鸠
```

## 6.3 节气技术

当前研究已经形成：

```text
运行期
  ↓
Solar Term Table
  ↓
当前节气
  ↓
当前候
  ↓
Nature State
  ↓
Visual Parameters
```

研究文档明确建议：

- 运行期查表
- 主机侧用 Meeus 公式生成数据
- 1900–2200 表
- 边界年份使用公式兜底

这些是**技术研究结论**，不是凭空假设。详见 `nature_screen_research.md`。

24 节气名字符已覆盖；72 候目前已确认缺 20 个字，需要补字库。fileciteturn22file0

## 6.4 交互

### TAP

Touch Nature：

```text
Touch
 ↓
Disturbance
 ↓
Field Response
 ↓
Return
```

### SWIPE

左右移动世界。

### 不做

- 固定节气按钮
- 传统“春绿夏红秋黄冬蓝”的直接 UI
- 把 NATURE 做成季节播放器

---

# 7. Screen 4 — MUSIC

## 7.1 产品功能【固定】

Screen 4 是：

> **Nest 自己播放音乐。**

不是外界声音监听。

音源：

```text
AUDIO_SD
```

## 7.2 当前产品范围

当前保持已经存在的播放器能力：

- 播放
- 暂停
- 上一首
- 下一首
- 曲目
- 播放状态
- 当前播放器视觉

Listening Field 的进一步产品重构不进入本次冻结范围。

## 7.3 交互

- TAP：播放控制
- 上下滑：切换歌曲
- 左右滑：世界移动

## 7.4 最重要的跨页规则

### MUSIC → TIME / COSMOS / NATURE

**音乐继续播放。**

### MUSIC → RHYTHM

发生音源切换：

```text
AUDIO_SD
   ↓ OFF
MIC
   ↓ ON
AUDIO_MIC
```

因此：

> **SD 与 MIC 永不同时 active。**

### RHYTHM → MUSIC

退出 RHYTHM 后：

```text
MIC OFF
Beat OFF
Radio Rhythm OFF
AUDIO_SD restore
Music resume
```

## 7.5 技术链路

```text
SD Card
  ↓
nest_sd
  ↓
nest_player
  ↓
nest_audio_source
  ↓
I2S TX
  ↓
ES8311
  ↓
NS4150B
  ↓
Speaker
```

---

# 8. Screen 5 — RHYTHM

## 8.1 产品功能【本次最重要冻结】

RHYTHM 是唯一负责：

1. 外界声音监听
2. Beat 分析
3. Butterfly 连接
4. Butterfly 数量管理
5. Butterfly 编号 01–09
6. 连接状态确认
7. Butterfly 随外界声音共同律动
8. 1 → 2 → 多蝶 → 最终 9 蝶的加入过程

因此：

> **连接 / 数量 / 编号 / 监听 / Beat 全部属于 Screen 5。**

Screen 1 不拥有这些功能。

## 8.2 Audio Source

```text
MIC-L
MIC-R
   ↓
ES7210
   ↓
I2S RX
   ↓
nest_audio
   ↓
nest_audio_source
   ↓
nest_beat
```

## 8.3 Beat 数据

统一输出：

```c
typedef struct {
    uint32_t seq;
    uint32_t timestamp_ms;
    float    energy;
    bool     onset;
    float    bpm;
    float    confidence;
    float    phase;
} nest_beat_frame_t;
```

RHYTHM UI 不直接访问 I2S / Codec。

## 8.4 Butterfly 连接

### 1 只 Butterfly

```text
Nest
 ↓
BLE Unicast
 ↓
Butterfly
```

### 2～9 只

```text
Nest
 ↓
ESP-NOW Broadcast
 ↓
Butterfly Group
```

ESP-NOW 官方能力支持 broadcast、one-to-many 等通信模式；因此该方向具备技术基础。citeturn0search9turn0search10

## 8.5 编号

连接的 Butterfly 使用：

```text
01
02
03
...
09
```

编号属于 RHYTHM 的连接管理状态。

具体“编号如何在视觉上呈现”尚未独立冻结，不在本文件中自行发明。

## 8.6 RHYTHM 页面状态

先冻结技术状态，不扩展产品语义：

```text
IDLE
 ↓
LISTENING
 ↓
BEAT
 ↓
RESONANCE
 ↓
EXIT
```

状态的视觉表现后续逐项验收。

## 8.7 TAP

RHYTHM 内：

```text
TAP
 ↓
当前共振被打断
 ↓
重新聚焦
```

不把 TAP 设计成“执行某个设备命令”。

## 8.8 HOLD

### HOLD 3 秒

中央彩蝶：

```text
HOLD
 ↓
呼吸
 ↓
3 秒
 ↓
退出 RHYTHM
 ↓
Screen 4 MUSIC
```

执行：

```text
MIC OFF
Beat OFF
Rhythm Radio OFF
AUDIO_SD restore
Music resume
```

### HOLD 5 秒

不是普通退出。

进入：

```text
急呼吸
 ↓
Butterfly 散去
 ↓
彩蝶逐渐变成
白色透明 Butterfly
```

这是独立的结束仪式。

**本流程具体动画时序尚未进入 UI 参数冻结。**

## 8.9 音频技术前提【必须先验证】

现有工程文档已经明确：

> 当前 ES7210 record path 尚未接线。

因此在 Coding 前：

**必须根据实际原理图确认 ES7210 → ESP32-S3 的数据线。**

不能使用未经原理图确认的 GPIO。

---

# 9. COLOR — 跨屏浮层

COLOR 不再是世界页面。

职责：

- 色相
- 亮度

入口：

- 由统一 Overlay Manager 管理

COLOR 不参与：

- 世界数量
- 世界左右滑序列
- RHYTHM
- TIME

---

# 10. 全局交互架构

## 10.1 Gesture

统一：

```text
TAP
SWIPE
HOLD
DRAG
```

页面不得各自重新解释底层触摸事件。

## 10.2 TAP

基础原则：

```text
TAP
 ↓
Attention
 ↓
Local Response
```

目标本地响应优先。

## 10.3 SWIPE

不能继续使用简单的：

```text
SWIPE
 ↓
next_page()
```

目标技术能力：

- progress
- velocity
- interruption
- reverse
- recovery

因此需要：

```c
transition_context_t
```

统一管理页面转场。

## 10.4 HOLD

统一状态机：

```text
NOTICE
 ↓
INTENT
 ↓
EXIT_ARMED
 ↓
DESTRUCTIVE_ARMED
 ↓
COMMIT
```

具体阈值：

```text
≈1s
≈3s
≈5s
```

RHYTHM 使用其中的 3 秒 / 5 秒语义。

---

# 11. 技术架构

## 11.1 分层

```text
L4 APP
│
├── app_main
├── nest_page_manager
└── global orchestration
│
▼
L3 UI / WORLD
│
├── nest_world_time
├── nest_world_cosmos
├── nest_world_nature
├── nest_music
├── nest_world_rhythm
└── nest_overlay_color
│
▼
L2 SERVICE
│
├── nest_audio_source
├── nest_beat
├── nest_radio
├── nest_pair
├── nest_effect
├── nest_saver
├── nest_weather
└── nest_season
│
▼
L1 DOMAIN
│
├── page state
├── device state
├── butterfly slot
├── audio state
├── beat state
├── season state
└── transition state
│
▼
L0 HAL
│
├── nest_lcd
├── nest_touch
├── nest_audio
├── nest_sd
├── nest_rtc
├── nest_i2c
├── nest_wifi
├── nest_espnow
└── nest_ble_central
```

## 11.2 单向依赖

```text
UI
 ↓
Service
 ↓
Domain
 ↓
HAL
```

禁止：

```text
BLE callback
   ↓
LVGL
```

禁止：

```text
HAL
   ↓
UI
```

禁止：

```text
nest_world_rhythm
   ↓
直接操作 I2S
```

---

# 12. Audio 架构

## 12.1 Audio Source Manager

唯一负责：

```text
AUDIO_OFF
AUDIO_SD
AUDIO_MIC
```

页面只请求音频源。

页面不直接启动/停止 I2S。

## 12.2 MUSIC

```text
AUDIO_SD
```

## 12.3 RHYTHM

```text
AUDIO_MIC
```

## 12.4 Mutual Exclusion

硬约束：

```text
AUDIO_SD XOR AUDIO_MIC
```

不能：

```text
AUDIO_SD + AUDIO_MIC
```

---

# 13. RHYTHM 音频技术架构

ESP32-S3 官方 I2S 支持 Standard / TDM，并支持 TX/RX 全双工；官方示例包含 ES7210 TDM 录音示例。citeturn0search1turn0search2

因此技术方向：

```text
ES7210
 ↓
I2S RX
 ↓
Audio Frame
 ↓
Beat Engine
 ↓
BeatFrame
 ↓
RHYTHM
```

ES8311：

```text
I2S TX
 ↓
ES8311
 ↓
NS4150B
 ↓
Speaker
```

Espressif 当前 `esp_codec_dev` 组件同时提供 ES8311 playback 与 ES7210 record 的统一 Codec Device API；官方 BSP 也存在 ESP32-S3 + ES7210 + ES8311 的实际组合。citeturn2search7turn2search0turn2search1

**但是：Codec API 可行 ≠ 本项目硬件 GPIO 已确认。**

因此 ES7210 数据 GPIO 仍必须以本项目原理图为最终依据。

---

# 14. Beat Engine

第一版只定义数据边界：

```text
PCM
 ↓
Energy
 ↓
Noise Floor
 ↓
Smoothing
 ↓
Onset
 ↓
Interval History
 ↓
BPM
 ↓
Confidence
 ↓
Phase
 ↓
BeatFrame
```

不在本次产品手册中提前锁死第三方 Beat 算法库。

原因：

- 当前需要先确认实际 PCM 输入链路
- 需要真实音频数据测试
- 算法参数必须通过设备实测确定

---

# 15. Butterfly Radio 架构

```text
nest_world_cosmos
        │
nest_world_rhythm
        │
        ▼
   nest_radio
      /    \
    BLE   ESP-NOW
```

页面不能直接：

```text
esp_now_send()
ble_gatt_write()
```

Radio Service 负责：

- transport selection
- connection state
- command serialization
- retry / debounce
- group broadcast

---

# 16. Pair / Device Domain

设备模型支持：

```text
MAX_SLOTS = 9
```

设备状态：

```text
EMPTY
DISCOVERED
CONNECTING
CONNECTED
READY
DISCONNECTED
```

Slot：

```text
01 ... 09
```

但：

> **COSMOS 的多蝶空间交互不因此自动解锁。**

RHYTHM 的 1–9 连接与律动是本期明确需求。

---

# 17. Persistence

需要持久化的内容由 Domain 明确定义，再交给 Storage。

ESP-IDF NVS 适合 key-value 类型的小型持久化数据，并具有 flash wear-leveling 能力。citeturn1search1turn1search3

候选数据：

- Butterfly identity
- Slot
- pairing state
- Wi-Fi configuration
- user configuration
- page state（如产品需求确认）

未确认的数据不写入 NVS。

---

# 18. Timer / Scheduling

一般页面周期任务优先使用：

```text
esp_timer
```

其支持微秒级时间基准、一次性与周期 timer。对于更严格的实时场景再考虑 GPTimer。citeturn1search0

RHYTHM：

```text
Audio processing
    ≠
UI frame rate
    ≠
Radio update rate
```

三者必须解耦。

---

# 19. 技术上已经确认 / 尚未确认

## 19.1 已确认

- 5 世界 + BOOT
- TIME 只负责时间
- COSMOS 当前单蝶
- NATURE 24 节气 + 72 候
- MUSIC = Nest 播放
- RHYTHM = 外界 MIC
- MUSIC / RHYTHM 音源互斥
- RHYTHM 1 蝶 BLE
- RHYTHM 2–9 蝶 ESP-NOW
- Butterfly 编号 01–09
- 3 秒返回 MUSIC
- 5 秒结束仪式
- COLOR 为跨屏 Overlay
- UI / Service / Domain / HAL 分层
- ESP32-S3 I2S 可支持本项目所需的 Codec 音频架构
- ES7210 / ES8311 可通过 Espressif `esp_codec_dev` 体系管理

## 19.2 必须继续验证，禁止想当然

### H1 — ES7210 实际数据 GPIO

必须从本项目原理图确认：

```text
ES7210 DOUT
     ↓
ESP32-S3 GPIO ?
```

禁止沿用旧代码中的未经验证定义。

### H2 — ES7210 实际 I2S 模式

需要根据：

- 原理图
- Codec 配置
- MCLK/BCLK/WS/DOUT
- 实际采样率
- channel / slot

最终确定 Standard 或 TDM。

### H3 — 1→9 Butterfly 加入流程

产品功能已经确认。

但以下 UI 细节还没有冻结：

- 新 Butterfly 出现位置
- 编号显示位置
- 连接成功反馈
- 加入动画
- 断开动画
- 9 只满位后的视觉状态

这些必须逐项确认，不允许架构阶段自行定义。

### H4 — RHYTHM 视觉参数

已经确定“随外界声音律动”。

但：

- energy → visual 的曲线
- onset 的视觉响应
- BPM / phase 的视觉映射
- 1/2/9 Butterfly 空间分布
- resonance 的具体动画参数

需要原型实测后冻结。

### H5 — TIME 的 Wi-Fi 配网视觉

底层 BLE 配网已经存在。

但最终 UI 动线仍需单独冻结。

### H6 — 天气

TIME 已经确定不显示 Butterfly 温湿度。

天气数据源、城市来源、最终显示方式仍需单独确认。

---

# 20. Coding 前置冻结顺序

严格按照：

```text
1. 产品页面功能
        ↓
2. 页面交互
        ↓
3. 数据模型
        ↓
4. Service API
        ↓
5. HAL / Hardware verification
        ↓
6. Coding
        ↓
7. On-device test
        ↓
8. Freeze
```

禁止反过来：

```text
先写代码
 ↓
再猜产品需求
```

---

# 21. 本阶段开发顺序

## STEP 01 — 页面功能冻结

冻结：

- BOOT
- TIME
- COSMOS
- NATURE
- MUSIC
- RHYTHM
- COLOR Overlay

## STEP 02 — 逐屏交互冻结

逐项确认：

- TAP
- SWIPE
- HOLD
- 页面进入
- 页面退出
- 页面之间的音频关系

## STEP 03 — RHYTHM 专项硬件核验

优先：

```text
ES7210
 ↓
I2S
 ↓
ESP32-S3
```

没有这一步，不进入 RHYTHM Coding。

## STEP 04 — Service / Domain API 冻结

尤其：

```text
nest_audio_source
nest_beat
nest_radio
nest_pair
nest_effect
nest_page_manager
```

## STEP 05 — Coding

每个 Batch：

```text
修改
 ↓
Build
 ↓
Flash
 ↓
串口检查
 ↓
实际设备验证
 ↓
记录结果
 ↓
Freeze
```

---

# 22. 本文件的版本纪律

本文件后续如有修改：

```text
V2.0-FROZEN
   ↓
V2.0.x-REVIEW
   ↓
确认
   ↓
重新生成 FROZEN
```

未经过确认的讨论内容：

> **不得写入 FROZEN。**

---

# 23. 当前最终原则

PAPILLON Nest 当前不继续扩展功能。

先完成：

> **页面功能确认 → 交互确认 → 技术架构确认 → 硬件事实确认 → Coding。**

核心产品关系固定为：

```text
TIME
  = 时间

COSMOS
  = 星空 / 单蝶灯效

NATURE
  = 节气 / 自然

MUSIC
  = Nest 播放音乐

RHYTHM
  = 聆听外界声音
  + Butterfly 连接
  + 01–09 编号
  + Beat
  + 共同律动
```

尤其固定：

> **TIME 不管理 Butterfly。**
>
> **RHYTHM 管理 Butterfly 的连接、数量、编号、聆听与律动。**
>
> **MUSIC 是 Nest 的声音。**
>
> **RHYTHM 是外界的声音。**
>
> **SD 与 MIC 不同时工作。**
