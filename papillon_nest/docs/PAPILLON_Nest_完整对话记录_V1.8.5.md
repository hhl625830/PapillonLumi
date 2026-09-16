# PAPILLON Nest 完整对话记录 / Product Design Conversation Archive

> 归档版本：V1.8.5  
> 用途：保存本阶段 PAPILLON Nest 产品设计讨论、设计决策、工程约束与已形成的产品语言。  
> 说明：本文件是“对话归档版”，尽可能保留已经形成的设计内容、原始术语、决策与上下文，而不是只保存最终结论。

---

# 0. 对话核心目标

本阶段围绕 PAPILLON / NEST 电子蝴蝶产品进行持续产品设计。

用户希望形成：

> **产品世界观 → 视觉语言 → 9蝶空间编舞 → 灯效系统 → 页面 → 交互 → 通信 → 固件 → 实体结构**

最终目标不是做一个“功能很多的灯”，而是形成一个完整的、简单、漂亮、具有生命感的空间交互产品。

核心产品灵魂：

> **我不知道它是怎么做到的，但我知道怎么和它相处。**

English:

> **The user should feel the life, not learn the system.**

产品最终希望用户产生的感受：

> **“它们好像真的活着。”**

---

# 1. PAPILLON 产品世界观

PAPILLON 被定义为：

> **Interactive Spatial Organism / 互动空间生命体**

核心映射：

- Nest = consciousness / 意识
- 9 Butterflies = body / 身体
- Sound = sensing / 感知
- ESP-NOW = nervous system / 神经系统
- LED = emotion / 情绪
- Suspension = 3D space / 三维空间

产品不是传统意义上的：

- 灯具控制器
- LED 控制器
- 音乐播放器
- 智能家居 Dashboard
- 设备管理器

而是一个：

> **会与用户共同存在、感知、回应、变化和共振的空间生命体。**

---

# 2. 产品灵魂

## 2.1 核心原则

1. Complexity hidden inside
2. User expresses intent; system understands context
3. Touch / light / sound / spatial response form a living behavior
4. 0 / 1 / 2 / 3–8 / 9 butterflies represent different life relationships
5. Screen is consciousness window
6. Experience happens in the physical space
7. Extreme simplicity means reducing what the user must understand
8. Every animation / sound / status should help the user understand how to coexist with PAPILLON

## 2.2 产品语言

> **Tap = Attention / Respond**

> **Swipe = Move / Transition**

> **Hold = Ritual / Commit**

> **Recovery = 回到生命状态**

用户不需要学习系统状态。

复杂性由系统内部吸收。

---

# 3. 数量不是设备数量，而是生命关系

LifeMode：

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

对应：

| 数量 | LifeMode | 生命关系 |
|---|---|---|
| 0 | EMPTY | 静默 |
| 1 | SOLO | 自我回应 |
| 2 | DUET | 关系 |
| 3 | TRIAD | 三点空间场 |
| 4–8 | SWARM | 影响场 |
| 9 | UNITY | 共振 |

核心原则：

> **数量改变的是生命关系。**

以及：

> **同一个触摸动作，在不同数量下产生不同的“社会行为”。**

用户不直接看到 LifeMode。

---

# 4. 9 Butterfly 实体空间结构

产品使用 9 只电子蝴蝶。

单只蝴蝶：

- 65 × 60 × 1 mm
- 单点顶部中心悬挂
- 自然垂直悬挂

9 蝶采用：

> **3层三角错位空间分布**

## INNER

- 3只
- R45mm
- 角度：0° / 120° / 240°
- 吊线净长：70mm

## MIDDLE

- 3只
- R85mm
- 角度：60° / 180° / 300°
- 吊线净长：90mm

## OUTER

- 3只
- R125mm
- 角度：0° / 120° / 240°
- 吊线净长：110mm

整体：

- 内圈高
- 中圈中
- 外圈低
- 层间约20mm

总高度：

- INNER：135mm
- MIDDLE：155mm
- OUTER：175mm

圆盘：

- 推荐最小外径 φ260mm

空间角色：

### INNER = CORE

关键词：

- focus
- heart
- memory
- calm

动作：

- slow
- stable
- deep
- heartbeat
- resonance

### MIDDLE = BODY

关键词：

- movement
- relation
- follow
- flow

动作：

- follow
- chase
- wave
- rotate

### OUTER = AURA

关键词：

- exploration
- space
- reach
- energy

动作：

- scatter
- glide
- expand
- pulse

核心：

> **Butterfly 是节点，空间关系才是主体。**

---

# 5. Spatial Intelligence

空间关系模型：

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

Influence：

```cpp
influence =
    source_energy
    * exp(-distance / spatial_radius)
    * heightFalloff;

influence = smoothstep(0, 1, influence);
```

SpatialBehavior：

```cpp
enum SpatialBehavior {
    SPATIAL_NOTICE,
    SPATIAL_RESPOND,
    SPATIAL_FOLLOW,
    SPATIAL_CALL,
    SPATIAL_CHASE,
    SPATIAL_MIRROR,
    SPATIAL_GATHER,
    SPATIAL_SCATTER,
    SPATIAL_SYNC,
    SPATIAL_RESONATE,
    SPATIAL_RETURN
};
```

SpatialIntent：

```cpp
struct SpatialIntent {
    SpatialBehavior behavior;
    uint8_t source_slot;
    float energy;
    float radius;
    float duration_ms;
    bool directional;
    bool ring_aware;
};
```

SpatialResponse：

```cpp
struct SpatialResponse {
    uint8_t target_slot;
    float influence;
    float phase_offset;
    float delay_ms;
    WingPhase wing_phase;
    float intensity;
};
```

架构：

```text
Interaction
    ↓
Intent Engine
    ↓
LifeMode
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

关键原则：

> **Effect Engine 不决定“谁亮”。**

> **Spatial Director 决定“谁回应”。**

英文：

> **PAPILLON does not sequence butterflies. It lets them respond to one another through space.**

---

# 6. 24 LED 空间映射

单蝶：

- 左翼 12 LED
- 右翼 12 LED

软件空间命名：

```text
L1 ~ L12
R1 ~ R12
```

注意：

> L/R 是空间位置 ID，不等于 WS2812 DIN→DOUT 的物理串行编号。

实际 DIN→DOUT 必须根据：

- PCB Routing
- Netlist
- 原理图
- 实际硬件连接

确认，不能猜。

## 功能区域

### BODY_ROOT

```text
L1 / R1
```

### INNER

```text
L2 / L3 / L12
R2 / R3 / R12
```

### LOWER

```text
L4 / L5 / L6
R4 / R5 / R6
```

### OUTER

```text
L7 / L8 / L9
R7 / R8 / R9
```

### UPPER_INNER

```text
L10 / L11 / L12
R10 / R11 / R12
```

### TIP

```text
L9 / R9
```

---

# 7. 单蝶动作语言

## Open Wing

左翼：

```text
L1
→ L12
→ L11
→ L10
→ L8
→ L9
```

右翼镜像。

## Lower Wing

左翼：

```text
L1
→ L2
→ L3
→ L4
→ L5
→ L6
```

右翼镜像。

## Flutter

- 左右翼交替
- 相位差约180°
- 180–280ms

## Hi-hat

推荐：

```text
L8/L9/R8/R9
```

或者：

```text
L7/L8/L9/R7/R8/R9
```

时间：

- 40–80ms
- 低强度

## Kick

```text
HEARTBEAT + OPEN_WING
```

身体 → 翼尖约180ms。

Fade：

约300ms。

## Snare

```text
TIP SNAP
→ OUTER
```

## Glide

上下轨迹连续移动。

左右可以有：

- 40–80ms
- 小幅时间差

---

# 8. Wing Phase

```text
W0:
Left = Right = 0°
Breath

W1:
0° / 0°
Heartbeat

W2:
0° / 0°
Open

W3:
0° / 180°
Flutter

W4:
0ms / +60ms
Glide

W5:
0ms / +90ms
Swarm
```

LED rendering：

```text
LED(t)
=
Scene
× RingPhase
× WingPhase
× LEDPath
× BeatEnvelope
```

9蝶不应该完全复制。

应该加入：

- butterfly-specific phase offset
- spatial variation
- deterministic variation

---

# 9. 产品五个核心世界

页面世界观：

| 页面 | 世界 | 核心 | Emotion |
|---|---|---|---|
| HOME | Presence | Breath | CALM |
| COSMOS | Wonder | Drift | CURIOUS |
| NATURE | Change | Grow | NATURE |
| MUSIC | Listening | Listen | JOY |
| RHYTHM | Resonance | Together | ECSTASY |

完整旅程：

> **陪伴 → 探索 → 变化 → 聆听 → 共振 → 回到陪伴**

---

# 10. V1.8.1 · NEST HOME

核心：

> **Home = PAPILLON 和你一起存在。**

关键词：

- Quiet
- Alive
- Present

Home 不是：

- Dashboard
- 设备状态页
- Butterfly 管理页

Home 的主要信息：

> **时间**

默认：

- 显示小时与分钟
- 不显示秒

视觉：

```text
                  ·

              13:42

                  ·
```

Time morph：

- 180–240ms

Life Breath：

- 周期约4200ms
- gain：0.015–0.045
- SINE_IN_OUT

原则：

> Life Breath 应该被感觉到，而不是被看到。

Home 状态：

```cpp
enum HomePresenceState {
    HOME_STILL,
    HOME_BREATHING,
    HOME_ATTENTION
};
```

Butterfly 不常驻显示。

只有 Attention 时进入屏幕。

Home → Cosmos：

> DRIFT

约：

- 350–450ms

时间在过渡中成为一颗星，而不是突然消失。

Saver：

> Deep Breath

低亮度、低频率，不产生“死亡感”。

Home 文案：

> **Home 不要求用户做任何事情。它只是安静地陪着用户。**

---

# 11. V1.8.2 · NEST COSMOS

核心：

> **COSMOS = Exploration / Wonder**

关键词：

- Quiet
- Vast
- Curious
- Infinite

目的：

> 从“身边” → “远方”

让用户有：

> “抬头”的感觉。

原则：

> **Space first, stars second.**

星星不是 UI 控件。

而是空间实体。

```cpp
struct CosmosStar {
    float x;
    float y;
    float z;
    float brightness;
    float phase;
    float drift;
};
```

特点：

- 稀疏
- 不规则
- 低亮度
- 非网格
- 无固定中心对象

主要运动：

> DRIFT

不是：

> blink

Transition：

- 420ms
- 18–32px
- easeOutCubic

Tap：

> Attention

触摸星星：

1. 星星注意用户
2. 周围场响应
3. 必要时 Butterfly 弱响应

不要每次 Tap 都让全体蝴蝶响应。

Cosmos 中：

- INNER / MIDDLE / OUTER 不直接显示为圆环
- 转化为空间深度和星星性格

颜色：

- 近黑
- 低饱和白/灰
- family color 仅用于 attention

不做：

- 流星雨
- 爆炸
- 银河旋转
- 高密度粒子秀
- Beat Sync

时间尺度：

- star response：100–250ms
- drift：2–12s
- deep breath：5–10s
- rare event：30–90s
- page transition：350–450ms

seed：

```cpp
cosmos_seed =
    date_seed
    ^ device_seed
    ^ session_seed;
```

Saver：

- 降速
- 降亮度

恢复：

- 从一颗星 / 一个小区域开始唤醒

Cosmos → Nature：

> GROW

Cosmos 文案：

> **这里还有更大的世界。**

---

# 12. V1.8.3 · NEST NATURE

核心：

> **NATURE = Change / Season / Living Time**

关键词：

- Change
- Rhythm
- Continuity

三个时间维度：

- Page 1 = human / clock time
- Page 2 = cosmic time
- Page 3 = natural / living time

自然不是日历。

节气不是按钮。

原则：

> **Show, don't tell.**

NaturePhase：

```cpp
enum NaturePhase {
    NATURE_SPRING,
    NATURE_SUMMER,
    NATURE_AUTUMN,
    NATURE_WINTER
};
```

Nature 的核心运动：

> GROW

定义：

```text
seed
→ sprout
→ growth
→ bloom
→ fade
→ return
```

Cosmos 与 Nature 的区别：

| Cosmos | Nature |
|---|---|
| Infinite | Cyclic |
| Drift | Grow |
| Far | Change |
| Unknown | Return |

24节气分成三层：

### Layer A · Climate Character

- 光
- 色温
- breath
- particle
- density

### Layer B · Life Rhythm

- Butterfly idle breath
- group breath
- spatial movement
- energy baseline

### Layer C · Information

- 节气名称
- 日期

默认隐藏。

季节不是：

> 春=绿色  
> 夏=红色  
> 秋=黄色  
> 冬=蓝色

而是抽象成：

- Early Spring = subtle light / awakening
- Spring = soft / growth
- Early Summer = bright / expansion
- Summer = abundant / active
- Early Autumn = clear / gathering
- Autumn = warm / descending
- Early Winter = calm / slow
- Winter = deep / still

Nature 的 Butterfly：

> Living Indicator

继承自然的慢节奏，但保持空间独立。

内→中→外：

- 8–20s
- 慢速场呼吸

不是音乐节奏。

Tap：

> Touch Nature

逻辑：

```text
touch
→ disturbance
→ field response
→ return
```

SOLO：

```text
touch
→ Nature ripple
→ butterfly opens wing
→ breath
```

DUET：

```text
touch
→ A notices
→ B notices A
→ A ↔ B
→ quiet
```

UNITY：

```text
touch
→ Nature field
→ INNER
→ MIDDLE
→ OUTER
→ whole space
→ resonance
→ breath
```

Seasonal Awakening：

- 3–8s
- 每日/每次进入最多一次
- 不做 seasonal effect player

Nature → Music：

> FLOW

自然运动开始出现节奏，然后进入声音世界。

Nature 文案：

> **世界正在变化。**

概念：

> **Natural Time = life time.**

---

# 13. V1.8.4 · NEST MUSIC

核心：

> **MUSIC = Listening**

页面 4 的语义：

> **What I am listening to**

不是：

> “音乐播放器 UI”

Page 4 应该回答：

> 用户如何“看见”声音？

答案：

> **不是看 waveform，而是感受一个 Listening Field。**

不把页面做成：

- waveform
- spectrum
- EQ
- 播放进度条 Dashboard
- 标准音乐播放器

核心：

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
```

MusicState 可以表达：

- energy
- smooth_energy
- low
- mid
- high
- transient
- confidence
- warmth
- motion

Page 4：

> **Butterfly = Listener**

不同数量下：

### SOLO

Nest ↔ Butterfly

### DUET

- Mirror
- Call / Response
- Chase

### SWARM

Influence Field

### UNITY

Resonance

Page 4 与 Page 5 的区别：

### Page 4

> **What I am listening to**

### Page 5

> **We move together**

因此 Page 4 是：

> Listening

Page 5 是：

> Resonance

Music → Rhythm：

> RESONATE

Music 文案：

> **声音来到这里，成为一个世界。**

---

# 14. V1.8.5 · NEST RHYTHM

核心：

> **RHYTHM = Spatial Resonance**

Page 5 不是：

> 音乐灯效页面

而是：

> **Nest 与 Butterfly 建立共同节奏后的空间生命状态。**

核心链路：

```text
MIC
↓
Audio Analyzer
↓
Beat Engine
↓
BeatFrame
↓
Resonance Engine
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

时间尺度必须分离：

### Audio Analysis

10–30ms

### UI

30–60FPS

### Wireless

不能每30ms广播。

建议：

- onset 立即发送
- state frame 周期发送
- Butterfly 本地插值

不能把：

> UI frame rate

直接等同：

> wireless broadcast rate

核心：

```text
resonance
=
energy
× confidence
× phase_coherence
× spatial_coherence
```

因此：

> **高潮不是最高亮度，而是最高空间 / 相位一致性。**

---

# 15. RHYTHM 的生命行为

## SOLO

Nest 与单蝶共同：

- 呼吸
- Heartbeat
- 节奏

## DUET

可以：

- Mirror
- Call / Response
- Chase

## TRIAD

形成：

> 三点空间场

## SWARM

不是全部同时亮。

而是：

> 局部影响 + 渐进同步

## UNITY

核心路径：

```text
INNER
→ MIDDLE
→ OUTER
→ RESONANCE
→ BREATH
```

不是：

> 全部100%亮度

---

# 16. V1.5 Interaction Language

## TAP / ATTENTION

时间结构：

```text
0–100ms
Touched object responds

100–500ms
Relationship

500ms–2s
Spatial

2–4s
Settle

→ Breath
```

规则：

1. Tap = Attention，不是 Command
2. Immediate response <100ms
3. Relationship before spectacle
4. No fixed choreography by device count
5. No fixed effect by gesture
6. Spatial relationship drives propagation
7. Variation contextual, not pure random
8. Every Tap returns to life
9. No user-visible system states
10. Complexity hidden inside

### Life Matrix

EMPTY：

- Nest subtle response
- no communication

SOLO：

- self response

DUET：

- relationship A↔B

TRIAD：

- spatial field

SWARM：

- influence field

UNITY：

- resonance

---

# 17. SWIPE / MOVE

核心：

> **Swipe = Move**

页面是意识状态：

### Page 1

Time

> companionship / CALM

### Page 2

Stars

> exploration / CURIOUS

### Page 3

Solar Terms

> nature / NATURE

### Page 4

Music

> listening / JOY

### Page 5

Rhythm

> resonance / ECSTASY

页面过渡：

```text
1 → 2
DRIFT

2 → 3
GROW

3 → 4
FLOW

4 → 5
RESONATE

5 → 4
CONTRACT

4 → 3
FADE

3 → 2
DRIFT

2 → 1
SETTLE
```

设计：

- Screen
- Butterfly
- Atmosphere

三层同时参与。

Transition 改变：

> State

而不是：

> Card

特点：

- continuous
- interactive
- interruptible
- fast swipe commits quickly
- slow drag shows progress
- reversal uses current progress

工程：

```cpp
enum TransitionType {
    TRANSITION_DRIFT,
    TRANSITION_GROW,
    TRANSITION_FLOW,
    TRANSITION_RESONATE,
    TRANSITION_CONTRACT,
    TRANSITION_FADE,
    TRANSITION_SETTLE
};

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

核心：

> **Swipe 不是翻页，而是移动意识。**

---

# 18. HOLD / RITUAL

传统：

```text
Hold
→ Timer
→ Execute
```

PAPILLON：

```text
Touch
→ Notice
→ Confirm continued intent
→ Understand
→ Commit
```

HoldStage：

```cpp
enum HoldStage {
    HOLD_IDLE,
    HOLD_NOTICE,
    HOLD_INTENT,
    HOLD_EXIT_ARMED,
    HOLD_DESTRUCTIVE_ARMED,
    HOLD_COMMIT
};
```

阶段：

- 0–1s = NOTICE
- 1–3s = INTENT
- 3s = EXIT_ARMED
- 3–5s = stronger intent
- 5s = DESTRUCTIVE_INTENT

规则：

> 3秒不直接执行。

3秒：

> “release to exit”

如果：

### 3–<5s release

退出 Page 5 → Page 4

- MIC off
- SD restore

如果继续到：

### 5s

进入：

> DISSOLVE_ARMED

Dissolve 不能一次误触完成。

需要：

> 第二次 Intent

最终：

```text
OUTER
→ MIDDLE
→ INNER
→ NEST
→ Breath
```

原则：

> **用户不是等待系统，而是在和系统共同完成动作。**

---

# 19. INTERRUPTION / RECOVERY

核心：

> **Recovery = 回到生命状态**

架构：

```text
Interaction
→ Intent
→ Behavior
→ Interruption
→ Recovery
→ Life State
```

规则：

- 所有动画可中断
- 中断不是错误
- 中断后重新判断 intent
- swipe reversal 从当前 progress 反向
- hold release 按阶段处理
- offline 不制造强错误感
- audio lost 淡出
- audio return 唤醒
- resonance 被 tap 打断时重新聚焦
- repeated tap 可以积累 attention

RecoveryReason：

```cpp
enum RecoveryReason {
    RECOVERY_RELEASE,
    RECOVERY_REVERSE,
    RECOVERY_REATTENTION,
    RECOVERY_DEVICE_OFFLINE,
    RECOVERY_DEVICE_RETURN,
    RECOVERY_AUDIO_LOST,
    RECOVERY_AUDIO_RETURN,
    RECOVERY_TIMEOUT,
    RECOVERY_INTERRUPTED
};
```

RecoveryContext：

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

接口：

```cpp
void interruptExperience(RecoveryReason reason);
void recoverExperience(const RecoveryContext& context);
```

---

# 20. 通信架构

原则：

> BLE 负责指定对象。

> ESP-NOW 负责群体。

## BLE Unicast

用于：

- Identify
- 单蝶控制
- 指定单蝶

不能使用单一BLE连接模式长期连接9只蝶。

## ESP-NOW Broadcast

用于：

- BEAT
- MUSIC
- GROUP EFFECT
- SET_COLOR
- WAVE
- TEST_BEACON

## ESP-NOW Unicast

用于：

- 单目标可靠控制
- 在线检查
- 特定 Butterfly 控制

---

# 21. Pairing

推荐：

```text
Invite
↓
Discover
↓
Accept
↓
Commit
↓
Persist
↓
Welcome
```

Invite：

- NEST_ID
- protocol_version
- nonce
- pairing_window

Discover：

- Butterfly MAC
- device_id
- capability
- nonce_echo

Accept：

- slot
- family_color
- session_nonce

Commit：

- Butterfly ACK

Persist：

NVS

必须防止：

- replay
- 两个Nest冲突
- 同一Butterfly被两个Nest抢占
- NVS中断导致状态不一致

---

# 22. Slot Allocator

规则：

1. 已配对设备保留 slot
2. 新设备使用 lowest free slot
3. MAC hash 只能作为 candidate
4. MAC hash 不能作为最终 slot
5. Offline 保留 slot
6. reconnect 回原 slot
7. 删除释放 slot
8. 9/9 时拒绝新配对

---

# 23. Audio Source Manager

核心：

> Audio Source Manager 是音源生命周期唯一所有者。

状态：

```text
AUDIO_OFF
AUDIO_SD
AUDIO_MIC
AUDIO_PAIRING
AUDIO_SCREEN_SAVER
AUDIO_ERROR
```

Page 4：

```text
AUDIO_SD
```

Page 5：

```text
AUDIO_MIC
```

重要：

> SD + MIC 永不同时 active。

Page 4 → Page 5：

- SD off
- MIC on

Page 5 → Page 4：

- MIC off
- SD restore

---

# 24. Global Saver

默认：

> 5分钟无触摸 → Saver

Saver：

- 停止高频动画
- MIC停止/降低
- BEAT停止
- 低亮度
- 保留 page
- 保留 pairing
- 保留 device state

恢复：

> 从一个微小生命响应开始。

而不是：

> 突然全部点亮。

---

# 25. Error / Status Language

避免大量红色导致产品“报警化”。

### Info

- white / family color
- minimal sound

### Warning

- gray
- small indication
- usually no sound

### Error

- limited red flash
- optional sound

### Critical

- stronger red
- confirmation

红色是：

> 异常语义

不是：

> 普通情绪颜色

---

# 26. 旧版 V1.1 评审结论

曾经识别出的 P0：

1. 3s exit 与5s dissolve 长按冲突
2. D-45 BLE unicast 与9蝶单连接模型冲突
3. ESP-NOW pairing 缺少 secure handshake / identity / nonce / ACK / replay protection
4. 9 slot 分配不能只靠 MAC hash
5. MIC / SD 缺少统一 Audio Source State Manager
6. “30ms UI update”不能等同 wireless broadcast frequency

P1：

- Global Saver lifecycle 不一致
- 红色错误提示过多
- Page 4 / Page 5 语义重叠
- 无 Butterfly 时邀请UX不一致
- 30ms 应分层

---

# 27. 建议的模块化架构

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

数据模型：

```cpp
struct DeviceRecord {
    device_id;
    mac;
    name;
    slot;
    family_color;
    state;
    last_seen;
    capabilities;
    protocol_version;
};
```

```cpp
struct PairSession {
    nest_id;
    nonce;
    start_ms;
    timeout_ms;
    candidate_mac;
    candidate_id;
    assigned_slot;
};
```

```cpp
struct BeatFrame {
    seq;
    timestamp_ms;
    energy;
    onset;
    bpm;
    confidence;
    phase;
};
```

```cpp
struct PageState {
    page_id;
    entered_ms;
    saver_state;
    audio_source;
    interaction_lock;
};
```

```cpp
struct EffectCommand {
    effect_id;
    intensity;
    color;
    duration_ms;
    target;
    seq;
};
```

---

# 28. 研发冻结顺序

必须：

> Design → Review → Prototype → Challenge → Freeze

冻结顺序：

1. Page navigation + long press state machine
2. 9 Butterfly slot / NVS / device state
3. BLE / ESP-NOW responsibilities and protocol
4. Audio Source Manager
5. BEAT data model and timing
6. UI geometry / animation curves
7. Visual micro-polish

原则：

> **先架构，后体验微调。**

不要让 Coding Agent 自行解释未冻结的产品语义。

---

# 29. 验收标准

重点：

- Tap response 80–250ms
- Page transition 300–450ms
- 1 / 2 / 3–8 / 9 Butterfly 有明显不同生命关系
- 9 Butterfly 不只是复制同一动画
- MUSIC 不依赖 waveform / spectrum
- RHYTHM 以 phase / spatial resonance 为主体
- 约10% packet loss 时仍保持连续运动
- Offline 是缺席，不是报警
- Return 是重新加入
- 3s / 5s 长按无误触
- Dissolve 必须第二次确认
- SD / MIC 不同时 active
- wireless frequency 与 UI frame rate 分离

---

# 30. 产品设计语言

颜色：

> Color = Emotion

亮度：

> Brightness = Energy

相位：

> Phase = Action

位置：

> Position = Narrative

运动：

> Motion = Relationship

空间：

> Space = Meaning

时间：

> Time = Interaction

---

# 31. 产品灯效系统

基础行为：

| Effect | 语义 |
|---|---|
| BREATH | 存在 / 陪伴 |
| HEARTBEAT | 生命 / 关注 |
| OPEN_WING | 回应 / 展开 |
| FLUTTER | 交流 |
| GLIDE | 移动 / 探索 |
| SWARM | 群体影响 |
| FOCUS | 注意某个生命 |
| RESONATE | 整体共振 |
| DISSOLVE | 结束仪式 / 回归 |

---

# 32. 产品五页之间的完整叙事

## HOME

> 我和你一起存在。

## COSMOS

> 这里还有更大的世界。

## NATURE

> 世界正在变化。

## MUSIC

> 声音来到这里，成为一个世界。

## RHYTHM

> 我们正在一起。

最后：

> 回到 HOME。

形成完整闭环：

```text
Presence
↓
Wonder
↓
Change
↓
Listening
↓
Resonance
↓
Presence
```

---

# 33. 产品极简哲学

用户不应该知道：

- slot
- NVS
- BLE
- ESP-NOW
- LifeMode
- Spatial Director
- Audio Source Manager
- Beat Engine
- Packet loss
- phase coherence

用户只应该感觉到：

- 它在
- 它注意到了我
- 它在回应
- 它们彼此有关系
- 它们一起移动
- 它们会恢复
- 它们好像真的活着

所以：

> **极简不是把系统做简单。**

而是：

> **把系统的复杂性藏起来。**

---

# 34. 产品最终定义

PAPILLON 的最终目标不是：

> 做一个漂亮的LED灯。

也不是：

> 做一个音乐可视化设备。

而是：

> **创造一个用户可以自然相处的互动空间生命体。**

最终映射：

```text
Time
→ Breath

Nature
→ Change

Music
→ Energy

Touch
→ Attention

Pairing
→ Belonging

9 Butterflies
→ Collective Life

Suspension
→ Spatial Dimension
```

最终产品感受：

> **“它们好像真的活着。”**

最终产品灵魂：

> **我不知道它是怎么做到的，但我知道怎么和它相处。**

英文：

> **The user should feel the life, not learn the system.**

---

# 35. 当前版本状态

产品设计主线已经形成：

```text
V1.3
Master Product Architecture
        ↓
V1.5
Interaction Language
        ↓
V1.6
Spatial Intelligence
        ↓
V1.8.1
NEST HOME
        ↓
V1.8.2
NEST COSMOS
        ↓
V1.8.3
NEST NATURE
        ↓
V1.8.4
NEST MUSIC
        ↓
V1.8.5
NEST RHYTHM
```

当前 Master 基线：

> **PAPILLON Nest Product Design Master V1.8.5**

---

# 36. 归档说明

本 Markdown 文件用于：

- 保存产品设计对话成果
- 作为后续产品设计上下文
- 作为 WorkBuddy / Codex Coding Task 的产品语义来源
- 作为 UI / UX / LED / Firmware / Communication / Mechanical 的共同设计基线
- 作为后续 V1.9 及更高版本设计的历史依据

后续如果出现设计冲突，应优先检查：

1. 产品灵魂
2. LifeMode
3. Spatial Intelligence
4. 五页面语义
5. Interaction Language
6. Recovery
7. 通信 / Audio 架构
8. 工程冻结顺序

而不是单独优化某一个页面或某一个灯效。

---

# END

**PAPILLON NEST**

> **我不知道它是怎么做到的，但我知道怎么和它相处。**

> **The user should feel the life, not learn the system.**
