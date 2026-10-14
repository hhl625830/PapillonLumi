# RHYTHM 产品定义 V3.1

> 状态：**现行产品定义（2026-10-14 定版）**
>
> **本文是 RHYTHM 的现行产品定义真源。** RHYTHM 的产品语义以本文为准；
> 与 `PAPILLON_Nest_V3.0_产品开发手册_FROZEN_2026-10-05.md` §8 冲突之处，以本文为准，
> 手册回写动作由 team-lead 执行。
>
> 版本关系：**产品版本 V3.1 = V3.0 FROZEN + 本次 RHYTHM 重新定版**。
> Experience Map 版本 **V2.2**，配套四份 V1.0 子规格（飞行语言 / 白蝶群体规则 /
> 动画状态机 / 音频智能边界）+ 软件架构 V1.0。
>
> 事实源优先级按 `AGENTS.md` §2：**真机实测 > 原理图/BOM > FROZEN 手册 > 决策记录 T*.md >
> AGENTS.md > 代码 > README > 归档**。
>
> 关联：`T28`（H4 视觉参数）· `T30`（架构影响评估）· `T26`（麦克风链路）·
> `RHYTHM_doc_line_audit_2026-10-14.md`（文档线审计）·
> `ARCHIVE/RHYTHM_experience_map_v2.1_superseded_2026-10-13.md`（旧版，已废止）

---

## 1. 三角色定义（全文档强制，禁止混用）

RHYTHM 里有三类蝴蝶，语义严格区分。旧文档里的「中央彩蝶」是已被废止的含混说法，
自本文起不再使用。

| 角色 | 身份 | 是否常驻 | 归谁驱动 | 一句话 |
|---|---|---|---|---|
| **大白蝶**（Core White Butterfly） | Rhythm Core / 空间心跳 / Home Position 的守护者 | 中央（彩蝶离位期间显现） | Energy、Music State | 大白蝶守护空间心跳 |
| **白蝶**（White Butterfly，1–9 只） | 生命星系 / 音乐空间中的生命背景 | 常驻轨道 | Energy、Music State、Tempo、长时间平均能量 | 白蝶群组成一个缓慢变化的生命星系 |
| **彩蝶**（Color Butterfly） | 音乐被看见的动态表现 / Rhythm Messenger | **不常驻**，音乐出现时被唤醒、飞行，音乐结束回归主位 | Beat、Energy、Frequency、Tempo | 彩蝶追随音乐寻找轨迹 |

**术语禁令**：RHYTHM 语境下不得再出现「中央彩蝶」「九个灯位」「九个固定位置」。
白蝶不是节奏灯，不得作频谱显示，不得九只同时闪烁。

**最终产品语言（定版原文）**

> 彩蝶追随音乐寻找轨迹，大白蝶守护空间心跳，白蝶群组成一个缓慢变化的生命星系。
> 音乐不会控制蝴蝶，音乐只是让蝴蝶找到自己的飞行方式。
> RHYTHM 不是播放音乐。RHYTHM 是让音乐拥有生命。

---

## 2. 空间结构

### 2.1 中央位置 = 一个位子、两种占用者（产品负责人定案原话）

> 进入界面：中间一只**大彩蝶**，和螺旋排布的**九只小灰蝶**。
> 当有蝴蝶连接成功：**飞入**，**落在小灰蝶上**，小灰蝶**变小白蝶**。
> 当**聆听到音乐**时：中间**大彩蝶飞出**，大彩蝶**空位**为**一只大白蝶**。

| 场景 | 中央显示 | 周围九位 |
|---|---|---|
| 进入 RHYTHM（无音乐） | **大彩蝶** | 九只**小灰蝶**（未连接态） |
| 蝴蝶连接成功 | 大彩蝶（不变） | 蝴蝶从屏外**飞入、落在**对应灰蝶上 → 该位**变小白蝶** |
| **聆听到音乐** | 大彩蝶**飞出** → 中央**换成大白蝶**（占住空位） | 小白蝶按生命轨道运行 |
| 音乐停止 | 大彩蝶**飞回主位** → 大白蝶让位 | 白蝶恢复安静轨道 |

**大白蝶不是常驻本体**，它是大彩蝶飞走后留在位子上的那只——"主人不在家"时的守护者。

### 2.2 九只小蝶的三态

```
小灰蝶（未连接）──飞入落位──> 小白蝶（已连接）
```

不是两态。飞入动效沿用 FROZEN §8.5.2 ⑤ 已冻结的 **900 ms 缓动**（不另造数值）。

### 2.3 无音乐态示意

```
              ○

       ○            ○

            🦋彩

       ○            ○

              ○
```

中央为大彩蝶，周围为白蝶（未连接者呈灰）。此示意仅表达相对关系，**位置不是固定的**。

### 2.4 三页统一语言

| 页面 | 回答 | 蝴蝶 = |
|---|---|---|
| **COSMOS** | Where（在空间里） | 行星生命 |
| **NATURE** | When（在时间中） | 季节生命 |
| **RHYTHM** | How（如何回应声音） | 音乐生命 |

---

## 3. Experience Map V2.2 — Stage 01–07

RHYTHM 不是一个音乐播放器，也不是「中间一只蝴蝶 + 九个灯位」，
而是一个**微型音乐宇宙**。

### Stage 01 — Quiet Universe（无音乐）

空间保持安静，但**不是静止页面**。

- **中央大白蝶/彩蝶**：微微呼吸、轻微亮度变化、保持生命感。**不是静态图片**，
  它代表"等待声音到来的生命核心"。
- **白蝶**：参考 COSMOS 缓慢漂移、轨道变化、距离变化，**速度极慢**——
  用户当下感觉不到它在动，而是"过了一段时间发现空间已经不同"。
- 无固定位置、无空位格。

### Stage 02 — Awakening（音乐进入）

不是白蝶跳动，而是**中心蝶感知声音**：

```
音乐进入 → 大白蝶呼吸增强 → 彩蝶出现 → 彩蝶开始律动飞行
```

### Stage 03 — 彩蝶音乐轨迹飞行（RHYTHM 的核心）

彩蝶根据音乐生成轨迹（详见 §4 Flight Language）。

- **弱音乐**：靠近中心、小范围飞行、轻微绕行 → 感觉"靠近生命核心"
- **中等音乐**：扩大轨迹、穿过白蝶之间 → 感觉"音乐开始填满空间"
- **强音乐/高潮**：最大轨迹范围、展翼增强、轨迹形成完整图形；**不要高速**，
  保持优雅、连续、有生命感

### Stage 04 — 白蝶响应

白蝶**不追随彩蝶**，保持自己的宇宙节奏。音乐只影响：呼吸增强、亮度变化、微小相位同步。

```
音乐 → 彩蝶飞行 → 空间感染 → 白蝶呼吸变化
```

### Stage 05 — Rhythm Resonance（音乐高潮）

高潮**不是所有灯亮**，而是三个条件同时成立：

1. 彩蝶达到最大轨迹范围
2. 大白蝶呼吸达到最大幅度
3. 白蝶群进入弱同步（相位收敛，不是齐闪）

```
        ○

   ○        ○

       🦋彩
          ↘
       大白蝶

   ○        ○

        ○
```

### Stage 06 — Return Home（音乐停止）

彩蝶**不会消失**：

```
音乐停止 → 轨迹减弱 → 速度降低 → 返回主位 → 恢复安静
```

彩蝶回到主位，重新成为中间大白蝶旁边的生命。

### Stage 07 — 离开 RHYTHM

- **取消 HOLD**，页面切换用 **SWIPE**
- 离开时保持：当前蝴蝶连接状态、当前生命状态
- 下一次进入：继续当前空间

---

## 4. 彩蝶飞行语言 Butterfly Flight Language V1.0

### 4.1 角色定义

彩蝶 = 音乐的可视化生命。**不是**粒子、光点、音频频谱、游戏角色。
它**拥有**：起点、飞行方向、情绪、回归路径。

### 4.2 四类基础轨迹（不采用无限随机）

| 类型 | 使用场景 | 视觉与特点 | 参数 |
|---|---|---|---|
| **A 环绕 Orbit** | 轻音乐：Ambient / Piano / Slow / Nature | 围绕大白蝶缓慢飞行；安静、稳定、有陪伴感 | 能量低→半径小；能量增→半径扩大 |
| **B 漂浮 Drift** | 无明显节奏的音乐 | 像被空气托起；不规则、不重复、轻微偏移，类真实蝴蝶 | 频率变化→漂浮方向；能量→移动范围 |
| **C 星轨 Star Path** | 空间音乐：电子 / 氛围 / 长音；**与 COSMOS 建立联系** | 沿隐藏轨迹运动；有宇宙感、有方向、有空间层次。意义：音乐让生命进入自己的轨道 | — |
| **D 螺旋 Spiral** | **仅音乐高潮**，不是一直使用 | 中心 → 展开 → 扩大 → 形成完整轨迹；从大白蝶附近展开 | 能量达高点才触发 |

轨迹与音乐状态的对应：

```
Calm   → Orbit
Flow   → Drift
Active → Star Path
Peak   → Spiral
```

> **触发依据（已拍板）**：固件没有曲目流派识别，一律用 **energy + bpm + confidence 组合**判定。
> 具体阈值标 **UNVERIFIED / 待实测标定**。

### 4.3 音乐参数 → 飞行参数（生命映射，不是音量直接控速）

| 输入 | 输出 | 规则 |
|---|---|---|
| **Audio Energy** | Flight Radius | 低=靠近大白蝶；中=进入白蝶区域；高=探索整个空间 |
| **Beat** | Wing Response | **不是每拍飞一次**；只影响展翼幅度与呼吸变化 |
| **Frequency** | Flight Character | 低频=轨迹厚重（大范围、缓慢）；中频=自然飞行；高频=轻盈（快速调整、小幅） |
| **Tempo** | 生命节奏 | 慢=呼吸长、飞行舒缓；快=活跃 |

### 4.4 彩蝶五态状态机

```
HOME → WAKE → EXPLORE → DANCE → PEAK → RETURN → HOME
```

| 状态 | 触发 | 行为 |
|---|---|---|
| **HOME** | 无音乐 | 停留大白蝶附近，微呼吸 |
| **WAKE** | 音乐开始（Energy > 门限） | 翅膀打开、第一次离开主位，**约 2~5 秒**。目的：让用户感觉"它听到了" |
| **EXPLORE** | 音乐稳定 | 产生轨迹、穿过空间 |
| **DANCE** | 音乐互动阶段 | **不是舞蹈**，是 Rhythm Flight：轨迹变化 / 翅膀响应 / 空间穿越 |
| **PEAK** | 高潮（Energy + Beat Stability + Duration 满足） | 最大空间、最大表达。**禁止**高速乱飞、**禁止**闪烁 |
| **RETURN** | 音乐停止 | 轨迹减小 → 速度降低 → 回到大白蝶 → 恢复呼吸 |

### 4.5 高潮 = Life Resonance

不是最大亮度，而是三个条件同时成立（见 §3 Stage 05）。

### 4.6 轨迹不记录、不复现（V1 决策）

**第一版不记录轨迹。** 原因：记录会产生音乐播放器感、重复动画感、数据管理复杂。
RHYTHM 的核心是**当下**。

未来方向（**V1 不实现**）：不记录轨迹，而记录 **Rhythm Memory**
（某首音乐曾让蝴蝶进入春日 / 深夜 / 高潮状态），可生成"回忆中的律动"。

### 4.7 最终冻结规则表

| 状态 | 轨迹 |
|---|---|
| 无音乐 | 主位呼吸 |
| 弱音乐 | Orbit / Drift |
| 普通音乐 | Star Path（Orbit Path） |
| 高潮 | Spiral Resonance |
| 停止 | Return Home |

---

## 5. 白蝶群体生命规则 White Butterfly Life Rule V1.0

### 5.1 角色

白蝶**不是**音乐响应主体，它代表**音乐空间中的生命背景**。
任务：建立空间尺度、提供生命存在感、响应音乐感染、形成群体呼吸。

**禁止**：跟随节拍跳动、作为频谱显示、九只同时闪烁——否则退化为普通音乐灯。

### 5.2 白蝶不跟 Beat，采用 Slow Life Phase（慢生命相位）

```
Beat          → 彩蝶轨迹
Energy        → 白蝶生命强度
Music Emotion → 白蝶群体相位
```

**Beat 影响彩蝶，不是白蝶。**

- 无音乐：独立呼吸、缓慢漂移、保持宇宙轨道
- 有音乐：**不跳动**，而是呼吸周期变化、亮度轻微变化、轨道速度变化
  - 例：音乐进入后白蝶呼吸由约 5 秒一次变为约 3 秒一次（**UNVERIFIED，待实测标定**）
  - 用户感受应是"空间被音乐唤醒"，**不是**"它在跟拍"

### 5.3 群体相位 = Natural Phase Offset

白蝶之间**不完全同步**，各带固定相位偏移（如 0° / +20° / -15° / +35°）。
**禁止**全部同亮同灭。（数值 **UNVERIFIED**）

### 5.4 Living Constellation（活星系）三种形态

轨道在**分钟级 / 小时级**长期变化：半径、角度、相对距离。

| 形态 | 适用 | 特点 | 寓意 |
|---|---|---|---|
| **A Cluster 聚合星系** | 安静音乐 / 夜晚 / 低能量 | 白蝶靠近中心 | 生命靠近 |
| **B Orbit 轨道星系** | 正常状态 | 白蝶围绕大白蝶运行 | 生命循环 |
| **C Expansion 扩散星系** | 音乐高潮 | 白蝶距离扩大 | 生命展开 |

### 5.5 单蝶 / 双蝶 / 九蝶视觉语言

| 数量 | 状态 | 特点 | 体验 |
|---|---|---|---|
| **单蝶** | 一个生命 | 关系最简单，彩蝶与大白蝶互动明显，白蝶变化幅度最大 | 一个生命正在学习回应声音 |
| **双蝶** | 两个生命关系 | 不再只是中心，两个轨迹产生关系，出现追随 / 停留，空间开始有交流感 | 两个生命共同感受音乐 |
| **九蝶** | 完整生命群落 | 形成星系、群体呼吸、空间生命感 | 一个小型宇宙开始运行 |

### 5.6 与 COSMOS 的关系

两页共享 **Life Position System**，但表达不同：

- **COSMOS** 表达 `Where`（在哪里）：蝴蝶 = 行星生命，重点位置 / 轨道 / 宇宙关系
- **RHYTHM** 表达 `How`（如何响应）：蝴蝶 = 音乐生命，重点呼吸 / 相位 / 共鸣

### 5.7 白蝶状态机

```
ORBIT → AWAKE → FLOW → EXPAND → RESTORE
```

| 状态 | 场景 | 行为 |
|---|---|---|
| **ORBIT** | 无音乐 | 轨道缓慢变化、星系漂移（参考 COSMOS） |
| **AWAKE** | 音乐进入 | 呼吸增强、轨道轻微调整 |
| **FLOW** | 音乐持续 | 群体相位变化、星系缓慢旋转 |
| **EXPAND** | 高潮 | 星系展开、距离增加、群体生命增强 |
| **RESTORE** | 音乐结束 | 恢复自然轨道 |

---

## 6. 动画状态机 Animation State Machine V1.0

### 6.1 全局 RHYTHM_STATE（7 态）

```
IDLE, CONNECTING, AWAKENING, FLOW, RESONANCE, FADE_OUT, RETURN_HOME
```

```
CONNECTING
     ↓
IDLE → AWAKENING → FLOW → RESONANCE
                     ↓
                 FADE_OUT → RETURN_HOME
```

### 6.2 四套状态机并存

| 对象 | 状态机 |
|---|---|
| 全局 | `IDLE / CONNECTING / AWAKENING / FLOW / RESONANCE / FADE_OUT / RETURN_HOME` |
| 彩蝶 | `HOME / WAKE / EXPLORE / DANCE / PEAK / RETURN` |
| 大白蝶 | `REST / BREATH / LISTEN / RESONANCE / RECOVER` |
| 白蝶群 | `ORBIT / AWAKE / FLOW / EXPAND / RESTORE` |

**大白蝶状态语义**

| 状态 | 场景 | 行为 |
|---|---|---|
| **REST** | 无音乐 | 最低呼吸、保持中心 |
| **BREATH** | 正常状态（音乐未播放） | 周期呼吸 |
| **LISTEN** | 音乐进入 | **不会飞**，只增强感知：呼吸频率提高、光扩散增加 |
| **RESONANCE** | 高潮 | 呼吸最大、光场扩大。**它是彩蝶轨迹的中心** |
| **RECOVER** | 音乐结束 | 恢复自然呼吸 |

> **待拍板 P1**：`REST` 与 `BREATH` 都是"无音乐"，区分条件未定义；
> 且按 §2.1，无音乐时中央是大彩蝶、大白蝶不显现——**大白蝶在无音乐期间的存在形式需明确**。

### 6.3 音乐状态：两层共存（不要混用）

| 层 | 取值 | 回答什么 | 用途 |
|---|---|---|---|
| **底层 AUDIO_STATE** | `SILENCE / DETECT / PLAYING / PEAK / FADE` | 有没有音乐、音乐处在什么阶段 | 驱动全局状态机迁移 |
| **上层 Layer 2 情绪状态** | `Calm / Flow / Active / Peak / Fade` | 音乐是什么情绪 | **只用于彩蝶轨迹选择** |

映射：`SILENCE→IDLE` / `DETECT→AWAKENING` / `PLAYING→FLOW` / `PEAK→RESONANCE` / `FADE→RETURN_HOME`

`DETECT` 与 `Calm` 不是同一个东西：前者是"检测到有声"，后者是"音乐的情绪是平静"。

### 6.4 跨页共享 Butterfly Universe

```c
ButterflyLife {
  id; connection_state; orbit_position; life_phase; season_state; rhythm_state;
}
```

| 页面 | 读取 | 回答 |
|---|---|---|
| COSMOS | `orbit_position` | 蝴蝶在哪里 |
| NATURE | `season_state` / `life_phase` | 蝴蝶经历什么 |
| RHYTHM | `rhythm_state` | 蝴蝶如何回应声音 |

**数据流向 RHYTHM**：COSMOS 输出 `Butterfly Position / Orbit`；
NATURE 输出 `Season Color / Life Energy`；MUSIC 输出 `Rhythm Features`。

---

## 7. 音频智能边界 Audio Intelligence Boundary V1.0

### 7.1 核心原则：音频算法不是动画控制器

**禁止**：`Bass↑→LED↑` / `Treble↑→颜色变化↑` / `Beat↑→蝴蝶跳动↑`。
这会退化为普通音乐氛围灯，缺少生命感，长时间观看疲劳。

```
Audio Input
   ↓
Audio Analysis Layer        ← 算法：理解音乐
   ↓
Rhythm Understanding Layer
   ↓
Butterfly Life Engine       ← 设计：决定生命如何表达
   ↓
Visual Expression
```

**最终原则：FFT 是耳朵，不是身体。算法告诉蝴蝶听到了什么，设计决定蝴蝶如何回应。**

### 7.2 三层数据

| 层 | 内容 | 谁产出 |
|---|---|---|
| **Layer 1 即时音乐信息** | Beat / Energy / Frequency / Tempo | 算法直接计算，短时间响应 |
| **Layer 2 音乐状态** | Calm / Flow / Active / Peak / Fade | 算法综合判断，中时间尺度 |
| **Layer 3 生命表达参数** | Music State → Butterfly Emotion → Flight Behavior | **不能由算法直接生成**，由 RHYTHM Engine 决定 |

### 7.3 彩蝶行为映射表

| 音乐参数 | 彩蝶行为 |
|---|---|
| Energy | 飞行范围 |
| Beat | 翅膀响应（**不是一次 Beat 一次动作**，只作呼吸节奏参考） |
| Tempo | 活动速度 |
| Bass | 轨迹重量 |
| Mid | 主运动 |
| High | 细节光效 |

### 7.4 白蝶行为映射表

| 音乐参数 | 白蝶行为 |
|---|---|
| Energy | 呼吸幅度 |
| Music State | 星系形态（Calm 收拢 / Flow 正常 / Peak 扩张） |
| Tempo | 群体相位速度 |
| 长时间平均能量 | 空间生命密度 |

### 7.5 白蝶禁止使用的数据

| 禁止项 | 原因 |
|---|---|
| **Beat** | 会变成九只灯一起跳 |
| **高频 FFT** | 导致高频闪烁、视觉疲劳 |

> **边界澄清**：§7.6 的 Peak Score 含 **Beat Stability**，那是**判断高潮的输入**，
> **不是驱动白蝶动作的信号**。两者不矛盾。

### 7.6 高潮判断：不能只用音量

```
Peak Score = Energy + Beat Stability + Frequency Balance + Duration
```

达到 Peak 才进入 Rhythm Resonance。

### 7.7 结束判断：不能只用阈值

需 **Fade Detection**：

```
Energy 下降 → 持续时间判断 → 进入 Fade → 彩蝶 Return Home → 白蝶恢复自然轨道
```

### 7.8 算法输出 vs 设计控制（不可越界）

| 对象 | 算法提供 | **设计决定** |
|---|---|---|
| 彩蝶 | Energy / Beat / Tempo / Frequency | 轨迹类型、飞行速度范围、最大距离、回归方式 |
| 白蝶 | Energy / Music State | 呼吸周期、相位偏移、轨道变化、同步程度 |

---

## 8. 软件架构 Software Architecture V1.0

### 8.1 总体架构（产品规则 → 状态 → 数据 → 渲染）

```
                  Audio System
                       ↓
              Audio Analysis Layer
                       ↓
              Rhythm Feature Layer
                       ↓
             Butterfly Life Engine
                 ┌────┴────┐
                 ↓         ↓
    Animation State Machine   Universe Model
                 ↓                ↓
           LVGL Renderer     COSMOS / NATURE
```

**核心原则**：音频负责感知，状态机负责理解，生命引擎负责表达，LVGL 负责呈现。
**不直接** `Audio FFT → LVGL → Image`。

### 8.2 任务架构（FreeRTOS）

| Task | 优先级 | 职责 | 输出 |
|---|---|---|---|
| **Audio Task** | High | I2S 采集 → Buffer → FFT → Feature Extract | `rhythm_audio_feature_t` |
| **Rhythm Engine Task** | Medium-High | 核心生命逻辑（Audio Feature + Butterfly Universe） | Animation State |
| **Animation Task** | Medium | 生成动画帧 | `butterfly_frame_t` |
| **LVGL Task** | — | **只负责显示**，不计算 FFT / 轨迹 / 状态判断 | 渲染 |

> ⚠️ 帧率：产品要求 60 FPS，但架构评估（T30）实测新增飞行彩蝶后重绘面积 **+78%**，
> 可能击穿 T28 AC-10 的「≤ 基线 +15%、帧率 ≥ 10fps」预算。**60 FPS 标 UNVERIFIED，待实测。**

### 8.3 核心数据结构

```c
typedef struct {
  float energy; float beat_strength; float tempo;
  float bass; float mid; float high;
  rhythm_audio_state_t state;
} rhythm_audio_feature_t;

typedef enum { COLOR_BUTTERFLY, CORE_WHITE_BUTTERFLY, WHITE_BUTTERFLY } butterfly_type_t;

typedef struct {
  uint8_t id; butterfly_type_t type;
  vector2 position; float orbit_radius; float phase; life_state_t life;
} butterfly_t;

typedef struct { float x; float y; float rotation; float wing_scale; } trajectory_point_t;

typedef struct { float orbit_angle; float radius; float phase_offset; } constellation_node_t;
```

### 8.4 模块划分 → 落到本仓库

产品给的模块是 `components/{rhythm,audio,universe,ui}/`，但本仓库是 **ESP-IDF 扁平结构**
（`main/` 下 `nest_*.c`，纯 C11，无 `app/` 目录）。映射关系由架构师在 T30 给出，
原则如下：

| 产品模块 | 本仓库归属 | 说明 |
|---|---|---|
| `audio_mapper` / FFT / Beat | **L2** `nest_beat`（现有） | 频带能力另开结构体，不改现有帧契约 |
| `trajectory_engine` / `constellation_engine` | **L1 纯算法**（新增） | 仅依赖 C 标准库，可在 `scripts/` 宿主单测 |
| `butterfly_engine` / `rhythm_state` | **L2/L3 之间**，按状态归属 | 需遵守 R1/R5 分层禁令 |
| `rhythm_renderer` / `screen_rhythm` | **L3** `nest_world_rhythm.c`（现有） | LVGL 只允许接收渲染数据 |
| `universe / butterfly_model` | **L1 或 L2**，待架构师定 | 需评估三页耦合风险 |

### 8.5 内存规划

- **内部 SRAM**：状态机、实时参数
- **PSRAM**：动画资源、图片、大数组

### 8.6 开发阶段拆分

| Phase | 内容 |
|---|---|
| **1** | 无音乐：白蝶轨道、大白蝶呼吸、彩蝶 HOME |
| **2** | 加入 Audio Feature Mock（不接真实音频），模拟 Energy/Beat/Tempo，验证动画语言 |
| **3** | 接入真实 I2S / FFT / Beat Detection |
| **4** | 连接真实蝴蝶（ESP-NOW），同步 Butterfly Universe |

---

## 9. 交互语言（待补）

**本章待补。** 已知约束（来自 FROZEN 已冻结项，不得推翻）：

| 项 | 已冻结内容 |
|---|---|
| TAP | 打断共振并重新聚焦，**不是**执行设备命令（FROZEN §8.7） |
| HOLD | **Stage 07 已取消**，页面切换用 SWIPE |
| SWIPE 左右 | N5：线性不循环，RHYTHM 为右端 |
| SWIPE 上下 | N2：RHYTHM 上下滑**不绑定任何操作** |
| 屏保 | S1/S2：RHYTHM **不屏保、不计时**（需保持"正在聆听"可见） |
| 隐私边界 | 原始音频仅本地 RAM 分析，不录音、不外传 |

对照：COSMOS 已有完整四层交互（TAP 呼应 → Focus → Circular Drag → Vertical Swipe），
RHYTHM 的交互哲学与手势矩阵尚需补齐。

---

## 10. 代码事实对照（2026-10-14 实测，供实现参照）

| 事实 | 出处 |
|---|---|
| 中央是**彩蝶** `butterfly_color`，`CENTER_ZOOM 154` / `CENTER_SIZE_PX 120` | `nest_world_rhythm.c:65-66, 837-844` |
| 九只白蝶 `SLOT_ZOOM 64` / `SLOT_SIZE_PX 32`，未连接态 `SLOT_IDLE_OPA 82`(≈0.32) | `nest_world_rhythm.c:69-70, 143` |
| **当前只有 2 类对象**：`center_butterfly` + `slots[9]`，**没有大白蝶对象** | `nest_world_rhythm.c:258-267` |
| 布局接口 `nest_rhythm_layout_at(slot, time_ms, out)`，`time_ms` 是 **elapsed，非墙钟** | `nest_rhythm_layout.h:70-77` |
| 九个 slot 是**固定基准表**（角 -93°…228°，半径 108–130，周期 47–84s） | `nest_rhythm_layout.c:16-33` |
| 帧契约 **7 字段** `{seq, timestamp_ms, energy, onset, bpm, confidence, phase}` | `nest_beat.h:67-75` |
| stats **9 字段**，含 `samples_seen` / `tempo_locked`；**无 frequency / 频谱** | `nest_beat.h:198-208` |
| 页面状态机 `IDLE→LISTENING→BEAT→RESONANCE→EXIT`（+`MIC_UNAVAILABLE`）**在跑** | `nest_world_rhythm.h:70-76`；FROZEN §8.6 |
| 九只白蝶**共享同一个** `slot_bump`（由 onset 统一驱动） | `nest_world_rhythm.c:643-651` |
| 白蝶几何宿主测试 **47233 checks / 0 fail**，含 9 组固定坐标、行程 8–40px、相干性 <0.5 | `scripts/test_nest_rhythm_layout.c` |
| 蝶素材只有 2 张：`butterfly_color` 200² / `butterfly_white` 128² | `main/assets/` |

---

## 11. 冲突与待拍板

### 11.1 已拍板（不再讨论）

| # | 事项 | 结论 |
|---|---|---|
| 1 | 中央无音乐时是谁 | **大彩蝶**；音乐时飞出，中央换**大白蝶**（大白蝶非常驻） |
| 2 | Frequency | **要用**（含频谱质心等）；最终方案待架构师代价评估后定 |
| 3 | 轨迹触发依据 | **energy + bpm + confidence 组合**（无流派识别） |
| 4 | 手册升 V3.1 | **就地改，保留文件名**（18 处引用不断裂） |
| 5 | 帧契约 | 频带能力**另开结构体**，不改现有 7 字段 |
| 6 | 音乐状态命名 | **两层共存**：AUDIO_STATE（底层）+ Layer 2 情绪（上层，只用于轨迹选择） |
| 7 | 状态机命名 | 以 Animation SM V1.0 为准，早期命名作废 |

### 11.2 待拍板（阻塞实现）

| # | 事项 | 说明 |
|---|---|---|
| **P1** | 大白蝶 `REST` / `BREATH` 的区分，以及无音乐期间是否显现 | 与 §2.1「无音乐时中央是彩蝶」存在张力 |
| **P2** | 大白蝶与彩蝶的素材来源 | 现有只有 2 张素材，是否新增第三张 |
| **P3** | 昼夜展开/收拢的几何余量 | 当前包络向内余量约 5px、向外约 7px，缩放系数只能在 k∈[0.95,1.06]，**视觉上几乎看不出差异**。三选一：缩小漂移腾余量 / 重推基准半径 / 改走角向构型 |
| **P4** | 完整 FFT 的真实代价 | 架构师评估中，需确认是否击穿 T28 AC-10 性能预算 |
| **P5** | HOLD 是否彻底取消 | 代码中 `hold API`、`T23` 仪式裁定、`T28` AC-6~8 仍存在，需登记 |
| **P6** | 白蝶「位置是否仍承担身份识别」 | FROZEN ⑦ 不印数字、位置即身份；V2.2 删除固定位置 |
| **P7** | N<9 时的选位规则 | 现有按 device slot 顺序占前 N 位，导致 3 只挤在同一扇区 |
| **P8** | 未连接空位是否仍常驻 | 现有始终画 9 只，未连接者以灰常驻 |
| **P9** | 60 FPS 是否可达 | 与性能预算冲突 |
| **P10** | RHYTHM 交互哲学与手势矩阵 | §9 待补 |

### 11.3 已识别的关键技术风险（来自 T30 架构评估）

1. **扇区约束在代码里不存在** —— `nest_rhythm_layout.c:16-33` 无 `sector_min/max`，
   "每只留在自己扇区"是事后实测描述而非代码约束。要成为真约束需**新增数据结构**。
2. **现有相干性测试对小时级变化完全盲** —— 只在 `t±40ms` 窗口取样，
   小时级的昼夜项测不出来，会**通过测试却在小时尺度上违反约束**（绿灯撒谎）。
   必须新增小时级步长的断言。
3. **弱同步建议走亮度维度** —— 相干性度量的是位移方向，亮度/缩放不进入该度量，
   可在不触碰 FROZEN §8.5.2 ⑧ 的前提下实现"群体呼吸同步"。
4. **白蝶当前被 onset 驱动** —— `nest_world_rhythm.c:643-651` 九只共享 `slot_bump`，
   属逐拍脉冲，**违反**白蝶不跟 Beat 的定版规则，必须改。

---

## 12. 归置：哪些文档被本文取代

| 文档 | 处置 | 说明 |
|---|---|---|
| `ARCHIVE/RHYTHM_experience_map_v2.1_superseded_2026-10-13.md` | **已废止** | 旧版 V2.1（中央彩蝶 + 九个固定位置），只读，不得据以恢复功能 |
| FROZEN 手册 §8.5.2 ①「中央彩蝶」 | **待回写** | 无音乐态仍成立，需**增补**音乐态（大白蝶占位） |
| FROZEN 手册 §8.5.2 ②⑧「固定基准 + 微漂移」 | **待回写** | 需升级为动态生命轨道（长周期 + 短周期两层） |
| FROZEN 手册 §8.6 五态 | **保留** | 技术状态机，与本文产品层状态机**嵌套共存**，不替换 |
| `T28_rhythm_h4_visual_deepening_2026-10-13.md` | **保留**（参数有效） | H4 四项参数为实测推导；若确认取消 HOLD，其 AC-6~8 作废 |
| `RHYTHM_butterfly_layout_drift_2026-10-05.md` | **保留** | 是 §8.5.2 ②⑧ 的唯一推导出处，删了手册无依据 |
| 早期彩蝶 5 态命名 `HOME/AWAKE/EXPLORE/RESONANCE/RETURN` | **作废** | 改为本文 §4.4 的 6 态 |
| 早期白蝶 5 态命名 `REST/AWAKE/BREATH/RESONANCE/RETURN` | **作废** | 改为本文 §5.7 的 `ORBIT/AWAKE/FLOW/EXPAND/RESTORE` |
