# PAPILLON Nest V2.0.1
## Experience Architecture Review — 固定成果

**版本：V2.0.1**  
**状态：FROZEN / 固定成果**  
**用途：作为 V2.0.2 Interaction Architecture、UI / Spatial / Firmware Specification 的上游基线**

---

## 0. 核心体验原则

> **「我不知道它是怎么做到的，但我知道怎么和它相处。」**

这是 PAPILLON V2.0 的核心体验原则。

用户不需要理解 ESP-NOW、BLE、LifeMode、Spatial Director、Beat Engine、NVS 等内部技术机制。

用户需要通过 PAPILLON 的行为，逐渐理解：

- 它会注意我；
- 它会回应我；
- 它会与其他 Butterfly 建立关系；
- 它会形成空间；
- 它会与我一起运动。

**原则固定：隐藏系统复杂度，暴露关系与行为。**

---

# 1. Experience Architecture 总览

PAPILLON 的第一次完整体验不是功能教程，而是一条关系形成路径：

```text
第一次看到 Nest
        ↓
第一次接触 Nest
        ↓
发现 NEST SEED
        ↓
进入 PAPILLON
        ↓
第一次触摸
        ↓
第一次看到 Butterfly 回应
        ↓
第一次连接第二只 Butterfly
        ↓
第一次形成两只 Butterfly 的关系
        ↓
第一次形成三点空间
        ↓
逐渐形成 4～8 只空间群体
        ↓
第一次形成完整 9 蝶空间
        ↓
进入 RHYTHM
        ↓
人与空间共同共振
```

这条路径定义为：

> **Discovery → Attention → Response → Relation → Field → Unity → Resonance**

---

# 2. Nest 的第一次接触

## 2.1 产品角色

Nest 不定义为：

- 智能控制器
- 蓝牙 Hub
- LED 控制器
- 音乐播放器
- 设备管理器

Nest 定义为：

> **World Portal / 世界入口**

它负责让用户：

- 发现；
- 进入；
- 感知；
- 触摸；
- 建立关系；
- 进入空间体验。

## 2.2 第一次看到 Nest

第一眼不要求用户理解产品功能。

体验目标：

> **Curiosity / 好奇**

避免首次接触时出现大量：

- 功能说明；
- 连接状态；
- 设备数量；
- 技术参数；
- 设置入口。

Nest 的第一视觉任务是让用户产生：

> **“这是什么？”**

## 2.3 拿起 Nest

Nest 不采用明显的“Power ON”式反馈。

体验节奏：

```text
静止 / 黑
   ↓
极弱光
   ↓
轻微呼吸
   ↓
屏幕逐渐醒来
```

体验含义：

> **它注意到你了。**

---

# 3. NEST SEED

NEST SEED 是进入 PAPILLON 世界的重要入口。

核心定义：

> **The QR code is not a label. It is a door.**

QR 不应该被设计成普通产品标签或“下载小程序”按钮。

用户旅程：

```text
发现 Nest
   ↓
拿起 Nest
   ↓
翻转 / 探索
   ↓
发现 NEST SEED
   ↓
扫码
   ↓
进入 PAPILLON
```

这一步定义为：

> **Discovery / 发现**

而不是 Setup / 设置。

---

# 4. 第一次进入 PAPILLON

进入以后不立即向用户解释系统。

用户首先接触的是一个世界，而不是一个控制面板。

五个世界保持：

| 世界 | 语义 | 用户感受 |
|---|---|---|
| TIME | Presence | 我存在 |
| COSMOS | Explore | 我探索 |
| NATURE | Living | 我感知 |
| MUSIC | Listen | 我聆听 |
| RHYTHM | Resonance | 我们共振 |

完整路径：

```text
TIME → COSMOS → NATURE → MUSIC → RHYTHM
```

五个页面不是传统功能菜单。

定义为：

> **Five Worlds / 五个世界**

---

# 5. 第一次触摸

## 5.1 TAP = ATTENTION

V2.0 固定：

> **Tap = Attention / Respond**

Tap 不是传统意义上的“执行命令”。

它表示：

> **我注意到了你。**

系统首先回应用户，而不是首先执行某个功能。

## 5.2 第一触摸时间结构

固定时间语言：

```text
0–100ms
Local Response
立即回应

100–500ms
Relationship
建立关系

500ms–2s
Spatial Response
空间传播

2–4s
Return to Life
回归生命状态
```

核心原则：

> **Relationship before spectacle**

先产生关系，再产生视觉规模。

---

# 6. 第一次看到 Butterfly 回应

这是 PAPILLON 的第一个核心 Magic Moment。

用户动作：

```text
Nest
 ↓
Touch
 ↓
Butterfly Response
```

目标不是：

> “灯亮了。”

而是：

> **“它在回应我。”**

## 6.1 SOLO

第一只 Butterfly 定义为：

```text
LifeMode = SOLO
```

但 LifeMode 不向用户显示。

用户看到的不是系统状态，而是：

> **我和它。**

## 6.2 第一只 Butterfly 的回应

基础结构：

```text
User Attention
      ↓
Butterfly Notice
      ↓
Butterfly Respond
      ↓
Space settles
      ↓
Return to Breath
```

不固定为单一灯效，但必须遵守：

- 立即回应；
- 有关系；
- 可理解；
- 最终回到生命状态。

---

# 7. 第一次 Swipe

固定：

> **Swipe = Move**

Swipe 不是 Page 1 → Page 2。

而是：

> **移动意识 / Move through worlds**

例如：

```text
TIME
 ↓
空间气氛改变
 ↓
星点出现
 ↓
Butterfly 行为改变
 ↓
COSMOS
```

## 7.1 页面移动原则

- 过渡连续；
- 快速 Swipe 快速提交；
- 慢速拖动可以观察进度；
- 可中断；
- 可反向；
- 屏幕、Butterfly、Atmosphere 三层共同变化。

用户无需知道当前是第几页。

---

# 8. 第一次 Hold

固定：

> **Hold = Ritual**

Hold 不是：

```text
Hold → Timer → Execute
```

而是：

```text
Touch
 ↓
Notice
 ↓
Confirm continued intent
 ↓
Understand
 ↓
Commit
```

## 8.1 Hold 时间语言

```text
0–1s
NOTICE

1–3s
INTENT

3s
EXIT_ARMED

3–5s
STRONGER INTENT

5s
DESTRUCTIVE INTENT
```

3 秒不是立即执行，而是：

> **Intent Recognized**

释放：

```text
<1s
取消 / 回归生命

1–3s
取消 / 回归生命

3–5s
提交 Page 5 → Page 4

≥5s
进入 DISSOLVE_ARMED
```

破坏性动作必须再次确认意图。

---

# 9. 第一次连接第二只 Butterfly

这是第二个核心 Magic Moment。

第一只：

```text
我
```

第二只加入：

```text
我 + 它
```

不能简单表现为两只同时亮灯。

必须表现为：

> **Relationship Formation / 关系形成**

## 9.1 第二只 Butterfly 的加入

固定体验结构：

```text
新 Butterfly 出现
       ↓
第一只注意到
       ↓
第二只回应
       ↓
Call / Response
       ↓
共同呼吸
```

用户感受到：

> **“它们认识了彼此。”**

---

# 10. DUET

两只 Butterfly：

```text
LifeMode = DUET
```

用户不看到 DUET 字样。

系统内部从：

```text
Individual
```

转向：

```text
Relationship
```

基础关系行为：

- MIRROR
- CALL / RESPONSE
- CHASE

但这些不是固定 UI 选项，由空间关系与上下文决定。

---

# 11. 第一次形成三点空间

三只 Butterfly 是体验分界点。

从：

```text
A ↔ B
```

进入：

```text
      A
     /     B---C
```

定义：

> **3 = FIELD / 空间场**

行为开始由距离、角度、高度、影响范围、方向性共同决定。

三只 Butterfly 不采用固定顺序播放。

---

# 12. TRIAD

```text
LifeMode = TRIAD
```

核心不是三个设备同时工作。

而是：

> **Three-point Spatial Field**

---

# 13. 4～8 只 Butterfly

定义：

```text
4–8 = SWARM
```

重点从 Device 转向：

> **Influence Field**

典型结构：

```text
Touch
 ↓
Local Response
 ↓
Nearby Influence
 ↓
Spatial Ripple
 ↓
Group settles
```

空间关系成为主要体验。

---

# 14. 第一次形成 9 蝶空间

9 只 Butterfly 是第三个核心 Magic Moment。

定义：

```text
9 = UNITY
```

9 不是最大连接数量，而是：

> **完整生命空间。**

## 14.1 9 蝶形成过程

```text
INNER
  ↓
MIDDLE
  ↓
OUTER
  ↓
整个空间开始呼吸
  ↓
统一
  ↓
保留个体差异
```

## 14.2 UNITY 原则

> **UNITY ≠ IDENTICAL**

9 只 Butterfly 可以拥有共同节奏，但不能完全复制。

应该表现为：

```text
共同节奏
+
不同相位
+
不同微动作
+
空间关系
```

结果：

> **一个生命体，而不是九盏灯。**

---

# 15. 9 蝶空间结构

空间结构固定为三层。

### INNER / CORE

- R45
- 3 只
- 高层
- Focus / Heart / Memory

### MIDDLE / BODY

- R85
- 3 只
- 中层
- Movement / Relation / Flow

### OUTER / AURA

- R125
- 3 只
- 低层
- Exploration / Reach / Energy

---

# 16. RHYTHM

9 蝶空间形成后，进入：

> **RHYTHM / Resonance**

这是产品 Hero Experience。

系统链路：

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

核心不是音乐可视化，而是：

> **我们正在一起。**

固定原则：

> **高潮不是最高亮度，而是最高空间 / 相位一致性。**

---

# 17. 完整用户成长曲线

| 阶段 | 用户体验 | 系统语义 |
|---|---|---|
| 01 | 好奇 | Discovery |
| 02 | 注意到我 | Attention |
| 03 | 它回应我 | Response |
| 04 | 我开始探索 | Move |
| 05 | 它和另一只产生关系 | Relation |
| 06 | 空间开始产生关系 | Field |
| 07 | 群体形成 | Swarm |
| 08 | 世界完整 | Unity |
| 09 | 我们一起运动 | Resonance |
| 10 | 我知道怎么和它相处 | Familiarity |

最终目标不是让用户学会操作 PAPILLON，而是：

> **逐渐熟悉 PAPILLON 的行为语言。**

---

# 18. V2.0.1 五个 Magic Moments

正式冻结：

### M01 — Nest Awakening
第一次拿起 Nest，它醒来。

### M02 — First Response
第一次触摸，它回应。

### M03 — First Relationship
第二只 Butterfly 出现，它们彼此认识。

### M04 — Unity
第 9 只 Butterfly 加入，空间形成完整生命体。

### M05 — Resonance
进入 RHYTHM，整个空间与用户一起运动。

---

# 19. Experience Architecture 原则冻结

**P01** 用户不学习技术。  
**P02** 用户学习的是 PAPILLON 的行为。  
**P03** Tap = Attention。  
**P04** Swipe = Move。  
**P05** Hold = Ritual。  
**P06** Recovery = Return to Life。  
**P07** 设备数量改变的是生命关系，而不是 UI 数字。  
**P08** Butterfly 是节点，空间关系才是主体。  
**P09** UNITY 不等于完全同步。  
**P10** 复杂度隐藏在系统内部。  
**P11** 用户体验中不暴露工程状态机。  
**P12** 所有体验最终必须回到生命状态，而不是停留在“执行完成”。

---

# 20. V2.0.1 输出边界

本版本只冻结：

> **Experience Architecture**

本版本不继续扩展：

- UI 视觉细节；
- LED 具体灯效参数；
- BLE 协议；
- ESP-NOW 数据包；
- Firmware 类结构；
- PCB；
- 小程序具体页面；
- 动画曲线；
- Beat 算法。

以上内容留给后续规格文档。

---

# 21. 后续版本输入

```text
V2.0.1 Experience Architecture
              ↓
V2.0.2 Interaction Architecture
              ↓
V2.0.3 UI / Visual Specification
              ↓
V2.0.4 Spatial Experience Specification
              ↓
V2.0.5 Lighting / Effect Specification
              ↓
V2.0.6 Communication Specification
              ↓
V2.0.7 Firmware Architecture
              ↓
V2.1 Implementation
```

---

# 22. 最终产品定义

PAPILLON 不是：

> 九只可以联网控制的 LED Butterfly。

PAPILLON 是：

> **一个由 Nest、Butterfly、光、声音和空间关系共同构成的互动生命体。**

V2.0 的体验目标：

> **「我不知道它是怎么做到的，但我知道怎么和它相处。」**

---

## STATUS

**PAPILLON Nest V2.0.1 Experience Architecture**  
**FROZEN / 固定成果**

本版本作为后续 Interaction / UI / Spatial / Lighting / Communication / Firmware Specification 的唯一体验架构基线。
