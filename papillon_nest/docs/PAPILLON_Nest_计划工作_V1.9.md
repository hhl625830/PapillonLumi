# PAPILLON Nest｜计划工作文档
## V1.9 Engineering Architecture Freeze
**记录日期：2026-09-11**  
**当前产品设计基线：V1.8.5**

---

# 1. 今日工作总结

今天完成了 PAPILLON Nest 从“功能集合”向“完整产品系统”的一次重要收敛。

产品主线正式确定为：

> **产品世界观 → 视觉语言 → 9 蝶空间编舞 → 灯效系统 → 页面 → 交互 → 通信 → 固件 → 实体结构**

产品定位：

> **PAPILLON = Interactive Spatial Organism（互动空间生命体）**

核心系统映射：

| 系统 | 产品角色 |
|---|---|
| Nest | 意识 / Consciousness |
| 9只 Butterfly | 身体 / Body |
| 声音 | 感知 / Sensing |
| ESP-NOW | 神经系统 / Nervous System |
| LED | 情绪 / Emotion |
| 悬挂结构 | 三维空间 / Space |

产品最终目标：

> **“它们好像真的活着。”**

---

# 2. 9 Butterfly 空间体系

9只 Butterfly 正式建立三层三维空间模型。

## INNER / CORE
- R45
- 3只
- 高层
- 核心、心跳、记忆、稳定

## MIDDLE / BODY
- R85
- 3只
- 中层
- 关系、跟随、流动

## OUTER / AURA
- R125
- 3只
- 低层
- 探索、扩散、空间感

软件空间模型：

```text
R + Angle + Height
```

---

# 3. LifeMode

数量不再只是设备数量，而是“生命关系”。

```cpp
enum LifeMode {
    EMPTY,
    SOLO,
    DUET,
    TRIAD,
    SWARM,
    UNITY
};
```

核心原则：

> **数量改变的是生命关系。**

- EMPTY：Nest 自身响应
- SOLO：自我回应
- DUET：彼此回应
- TRIAD：三点空间关系
- SWARM：局部影响场
- UNITY：整体共振

---

# 4. V1.5 Interaction Language

三个核心用户动作：

```text
TAP   = Attention / Respond
SWIPE = Move
HOLD  = Ritual
```

## 4.1 TAP

Tap = Attention / Respond。

时间结构：

```text
0–100ms    Immediate Response
100–500ms  Relationship
500ms–2s   Spatial Response
2–4s       Settle / Return to Life
```

原则：
1. Tap = Attention
2. 立即响应目标对象
3. 先建立关系，再产生空间效果
4. 不根据设备数量固定灯效
5. 不根据手势固定单一灯效
6. 空间关系决定传播
7. 变化来自上下文
8. 最终回到生命状态
9. 不向用户暴露系统状态机
10. 复杂性隐藏在系统内部

## 4.2 SWIPE

> **Swipe 不是翻页，而是移动意识。**

| Page | 世界 | 意识 |
|---|---|---|
| 1 | TIME | CALM |
| 2 | COSMOS | CURIOUS |
| 3 | NATURE | NATURE |
| 4 | MUSIC | JOY |
| 5 | RHYTHM | ECSTASY |

主要转场：

```text
TIME → COSMOS       DRIFT
COSMOS → NATURE     GROW
NATURE → MUSIC      FLOW
MUSIC → RHYTHM      RESONATE

RHYTHM → MUSIC      CONTRACT
MUSIC → NATURE      FADE
NATURE → COSMOS     DRIFT
COSMOS → TIME       SETTLE
```

```cpp
struct TransitionContext {
    PageId from_page;
    PageId to_page;
    SwipeDirection direction;
    float progress;
    float velocity;
    TransitionType type;
    LifeMode life_mode;
    bool interactive;
    bool interruptible;
};
```

## 4.3 HOLD

> **Hold = Ritual**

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

时间语义：
- 0–1s：NOTICE
- 1–3s：INTENT
- 3s：EXIT_ARMED
- 3–5s：更强意图确认
- 5s：DESTRUCTIVE_INTENT

安全逻辑：
- 3秒不自动执行
- 3秒进入 EXIT_ARMED
- 3–5秒释放：Page 5 → Page 4
- 持续到5秒：DISSOLVE_ARMED
- 真正 Dissolve 使用第二次明确意图确认

---

# 5. Recovery

核心：

> **Recovery = 回到生命状态**

覆盖：
- 提前松手
- Swipe 反向
- 动画中断
- Butterfly 离线/返回
- Audio Lost / Return
- Resonance 被 Tap 打断
- Timeout
- Interruption

```cpp
struct RecoveryContext {
    RecoveryReason reason;
    LifeMode life_mode;
    float current_progress;
    float current_energy;
    uint8_t focus_slot;
    bool audio_active;
    bool communication_active;
    uint32_t timestamp_ms;
};
```

```cpp
void interruptExperience(RecoveryReason reason);
void recoverExperience(const RecoveryContext& context);
```

原则：

> **Interruption ≠ Error**

---

# 6. V1.8 MUSIC / RHYTHM

## Page 4 — MUSIC

定位：

> **Listening Field**

产品语义：

> **声音来到这里，成为一个世界。**

数据：

```text
energy
smooth_energy
low
mid
high
transient
confidence
warmth
motion
```

系统链：

```text
Audio
 ↓
Audio Source Manager
 ↓
AUDIO_SD
 ↓
MusicState
 ↓
Listening Field
 ↓
Spatial Atmosphere
```

## Page 5 — RHYTHM

定位：

> **Spatial Resonance**

产品语义：

> **我们正在一起。**

系统链：

```text
MIC
 ↓
Audio Analyzer
 ↓
Beat Engine
 ↓
BeatFrame
 ↓
Resonance
 ↓
Spatial Director
 ↓
Effect Engine
 ↓
Butterfly Renderer
 ↓
24 LED
```

BeatFrame：

```cpp
struct BeatFrame {
    uint32_t seq;
    uint32_t timestamp_ms;
    float energy;
    bool onset;
    float bpm;
    float confidence;
    float phase;
};
```

核心判断：

> **高潮不是最高亮度，而是最高空间 / 相位一致性。**

---

# 7. 24 LED 空间语言

软件采用：

```text
L1 ~ L12
R1 ~ R12
```

作为空间语义编号。

注意：

> **L/R 空间编号不等于 PCB 上实际 DIN→DOUT 串行索引；实际顺序必须以 PCB Routing / Netlist 为准。**

功能区域：

```text
BODY_ROOT
INNER
LOWER
OUTER
UPPER_INNER
TIP
```

基础动作：

```text
BREATH
HEARTBEAT
OPEN_WING
CLOSE_WING
FLUTTER
GLIDE
CALL
RESPONSE
RESONATE
DISSOLVE
```

Open Wing：

```text
L1 → L12 → L11 → L10 → L8 → L9
R1 → R12 → R11 → R10 → R8 → R9
```

Flutter：

```text
Left  = 0°
Right = 180°
```

Glide：

```text
Right ≈ Left + 40~80ms
```

原则：

> **先建立 Renderer，再建立大量灯效。**

---

# 8. Spatial Intelligence

核心：

> **Butterfly 是节点，空间关系才是主体。**

```cpp
struct SpatialNode {
    uint8_t slot;
    float x, y, z;
    Ring ring;
    float angle;
    SpatialRole role;
    float energy;
    float attention;
    float influence;
};
```

```cpp
struct SpatialRelation {
    uint8_t source;
    uint8_t target;
    float distance;
    float angle;
    float height_delta;
    float influence;
    float directionality;
};
```

行为：

```text
NOTICE
RESPOND
FOLLOW
CALL
CHASE
MIRROR
GATHER
SCATTER
SYNC
RESONATE
RETURN
```

架构：

```text
Interaction
 ↓
Intent Engine
 ↓
Life Mode
 ↓
Spatial Director
 ↓
Influence / Relation / Choreography
 ↓
Effect Engine
 ↓
Butterfly Renderer
 ↓
24 LED
```

职责边界：

> **Effect Engine 不决定“谁亮”；Spatial Director 决定“谁响应谁”。**

---

# 9. Communication Architecture

## ESP-NOW Broadcast
群体控制：
- BEAT
- MUSIC
- PLANET
- SET_COLOR
- GROUP EFFECT
- TEST_BEACON

## ESP-NOW Unicast
单蝶控制：
- Identify
- 特定 Butterfly 控制
- 在线检查
- 单节点可靠控制

## BLE
主要用于：
- 初始配对
- 配置
- 必要的可靠通信

不采用 Nest 长期维持9个 Butterfly 的 BLE 长连接。

---

# 10. Firmware Architecture

核心模块：

```text
Page Manager
Gesture Manager
Global Saver
Audio Source Manager
Nest Audio
Beat Engine
Radio Manager
Pair Manager
Device Store
BLE Manager
Effect Manager
Telemetry / Diagnostics
```

核心数据：

```text
LifeMode
SpatialNode
SpatialRelation
SpatialIntent
SpatialResponse
TransitionContext
RecoveryContext
MusicState
BeatFrame
EffectCommand
DeviceRecord
PairSession
PageState
```

---

# 11. 下一阶段：V1.9 Engineering Architecture Freeze

从现在开始，不再无边界扩展产品概念。

正式进入：

> **Product Design → Engineering Freeze**

## V1.9.0 — Interaction + Spatial + Effect Core

首先把已经确定的产品语言转换为真正可编译、可测试的 C/C++ 数据结构和接口。

重点：

```text
LifeMode
Interaction
Spatial Intelligence
Transition
Recovery
24 LED
9 Butterfly
Effect
```

目标：

> **把 PAPILLON 的产品语言正式写进软件架构。**

---

# 12. V1.9 研发路线

## V1.9.0
### Interaction + Spatial + Effect Core

- 数据结构
- 状态接口
- Intent
- LifeMode
- Spatial Director
- Effect Command
- Recovery
- Transition

## V1.9.1
### Butterfly LED Renderer

- 24 LED abstraction
- L1~L12 / R1~R12
- Wing Renderer
- Spatial Path
- Breath
- Heartbeat
- Open Wing
- Close Wing
- Flutter
- Glide
- Dissolve

## V1.9.2
### 9 Butterfly Spatial Director

- INNER / MIDDLE / OUTER
- R45 / R85 / R125
- Angle
- Height
- Distance
- Influence
- Phase
- Notice / Respond / Follow / Call
- Chase / Mirror
- Gather / Scatter
- Sync / Resonate / Return

## V1.9.3
### Interaction Engine

```text
TAP
SWIPE
HOLD
INTERRUPTION
RECOVERY
```

重点：
- <100ms Tap Response
- Interactive Swipe
- Interruptible Transition
- 3s Exit Armed
- 5s Destructive Armed
- 二次确认 Dissolve

## V1.9.4
### MUSIC

```text
SD
 ↓
Audio Source Manager
 ↓
MusicState
 ↓
Listening Field
```

目标：

> **让音乐成为空间，而不是播放器。**

## V1.9.5
### RHYTHM

```text
MIC
 ↓
Beat Engine
 ↓
BeatFrame
 ↓
Spatial Resonance
 ↓
9 Butterfly
```

重点：
- Energy
- Onset
- BPM
- Confidence
- Phase
- Packet Loss
- Latency
- Spatial Coherence

---

# 13. V2.0 实机联调

```text
1 Butterfly
      ↓
2 Butterfly
      ↓
3 Butterfly
      ↓
9 Butterfly
```

验证：
- ESP-NOW
- Pairing
- Slot
- MAC
- NVS
- Reconnect
- Offline
- Packet Loss
- Synchronization
- Spatial Choreography
- Audio
- MUSIC
- RHYTHM
- Recovery
- Saver

---

# 14. Freeze Order

严格按照：

```text
1. Page Navigation
2. Long Press State Machine
3. 9 Butterfly Slot / NVS / Device State
4. BLE / ESP-NOW Responsibilities
5. Audio Source Manager
6. Beat Data Model / Timing
7. Spatial Director
8. 24 LED Renderer
9. UI Geometry / Animation
10. Visual Micro-Polish
```

原则：

> **先冻结架构，再增加表现力。**

---

# 15. 当前状态

**产品设计：V1.8.5 Product Design Master**

状态：

> **产品世界观 / 交互语言 / 空间模型 / 页面语义 / 灯效语言 / 通信架构已经形成完整基线。**

下一阶段：

> **V1.9.0 Engineering Architecture Freeze**

工作性质已经从：

> “我们还要设计什么？”

转变为：

> **“我们如何把已经确定的东西正确实现出来？”**

---

# 16. 下一实际任务

## PAPILLON V1.9.0
### Interaction + Spatial + Effect Core

Coding Task 必须包含：

1. 建立 core/domain 数据模型
2. 建立 LifeMode
3. 建立 Interaction Intent
4. 建立 SpatialNode / SpatialRelation
5. 建立 SpatialIntent / SpatialResponse
6. 建立 EffectCommand
7. 建立 TransitionContext
8. 建立 RecoveryContext
9. 建立模块接口
10. 保证依赖方向单向
11. 保证旧功能可编译
12. 不实现新的视觉灯效
13. 不修改 PCB / GPIO
14. 不改变现有硬件接口
15. 编译 + 回归测试

最终工程链：

```text
Product Definition
        ↓
Domain Model
        ↓
Core Interfaces
        ↓
Renderer
        ↓
Spatial Director
        ↓
Interaction
        ↓
Music
        ↓
Rhythm
        ↓
9 Butterfly
```

---

# 17. 产品最终定义

> **PAPILLON 不是一组 LED。**
>
> **它是一群存在于空间中的生命节点。**
>
> Nest 是意识。
>
> Butterfly 是身体。
>
> 声音是感知。
>
> 光是情绪。
>
> 空间关系是行为。
>
> 用户不是在控制它们。
>
> **用户是在与它们建立关系。**

最终目标：

> **不是让用户说“这个灯效很多”。**
>
> 而是让用户说：
>
> **“它们好像真的活着。”**

---

# 工作状态

**当前版本：V1.8.5 Product Design Master**

**下一版本：V1.9.0 Engineering Architecture Freeze**

**下一实际动作：开始 V1.9.0 Coding Task Specification。**
