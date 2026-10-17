# RHYTHM 开发规格 V3.1

> 状态：**现行开发规格（2026-10-14）**　·　产品版本 **V3.1**　·　Experience Map **V2.2**
>
> 本文是 RHYTHM 的**唯一开发真源**，涵盖产品定义、状态机、数据结构、模块划分、
> 任务分解与验收标准。
>
> **配套卷**：`T29B_RHYTHM_条款证据卷_2026-10-14.md`（1067 行）——
> 条款级证据：V3.1 手册回写补丁包 M-A1…M-A13、冲突矩阵 C1–C18、开放项与裁定台账。
> **本文定"是什么"，证据卷定"依据哪条、改哪行"。两者不重复，改产品语义改本文。**
>
> 历史归档：`ARCHIVE/RHYTHM_experience_map_v2.1_superseded_2026-10-13.md`（已废止，只读）。
>
> **本文取代此前所有 RHYTHM 产品/视觉文档。** 与
> `PAPILLON_Nest_V3.0_产品开发手册_FROZEN_2026-10-05.md` §8 冲突之处以本文为准。
>
> 事实源优先级按 `AGENTS.md` §2：**真机实测 > 原理图/BOM > FROZEN 手册 > 决策记录 > AGENTS.md > 代码 > README > 归档**。
> 所有未实测的数值一律标 **UNVERIFIED**，禁止写成常量进固件（`AGENTS.md` §2）。
>
> 关联：`T30`（架构影响评估，本文技术判断的依据）· `T28`（H4 视觉参数）·
> `T26`（麦克风链路）· `RHYTHM_doc_line_audit_2026-10-14.md`（文档线审计）

---

# 第一部分　产品定义

## 1. 三角色

| 角色 | 身份 | 常驻 | 驱动输入 | 一句话 |
|---|---|---|---|---|
| **大白蝶** Core White | Rhythm Core / 空间心跳 / Home 守护者 | 中央（彩蝶离位期间显现） | Energy、Music State | 守护空间心跳 |
| **白蝶** White（1–9） | 生命星系 / 音乐空间的生命背景 | 常驻轨道 | Energy、Music State、Tempo、长时均能量 | 缓慢变化的生命星系 |
| **彩蝶** Color | 音乐被看见的动态表现 / Rhythm Messenger | **不常驻**，乐起飞行、乐停回归 | Beat、Energy、Frequency、Tempo | 追随音乐寻找轨迹 |

**术语禁令**：不得再出现「中央彩蝶」「九个灯位」「九个固定位置」。
白蝶不是节奏灯：禁止跟拍跳动、禁止作频谱显示、禁止九只同时闪烁。

> 彩蝶追随音乐寻找轨迹，大白蝶守护空间心跳，白蝶群组成一个缓慢变化的生命星系。
> 音乐不会控制蝴蝶，音乐只是让蝴蝶找到自己的飞行方式。
> RHYTHM 不是播放音乐。RHYTHM 是让音乐拥有生命。

## 2. 空间结构

### 2.1 中央位置 = 一个位子、两种占用者

| 场景 | 中央 | 周围九位 |
|---|---|---|
| 进入 RHYTHM（无音乐） | **大彩蝶** | 九只**小灰蝶**（未连接） |
| 蝴蝶连接成功 | 大彩蝶 | 蝴蝶飞入、落在对应灰蝶上 → 该位**变小白蝶** |
| **聆听到音乐** | 大彩蝶**飞出** → 中央换**大白蝶**占住空位 | 小白蝶按生命轨道运行 |
| 音乐停止 | 大彩蝶飞回主位，大白蝶让位 | 白蝶恢复安静轨道 |

大白蝶**不是常驻本体**，是彩蝶飞走后留在位子上的守护者。

### 2.2 九只小蝶三态

```
小灰蝶（未连接）──飞入落位──> 小白蝶（已连接）
```

飞入动效沿用 FROZEN §8.5.2 ⑤ 的 **900 ms 缓动**（不另造数值）。

### 2.3 三页统一语言

| 页面 | 回答 | 蝴蝶 = |
|---|---|---|
| COSMOS | Where | 行星生命 |
| NATURE | When | 季节生命 |
| RHYTHM | How | 音乐生命 |

## 3. Experience Map V2.2 — Stage 01–07

RHYTHM 不是一个音乐播放器，也不是「中间一只蝴蝶 + 九个灯位」，而是一个**微型音乐宇宙**。

| Stage | 名称 | 内容 |
|---|---|---|
| **01** | Quiet Universe | 无音乐但**非静止**。中央蝶微呼吸、轻微亮度变化（**不是静态图片**）。白蝶参考 COSMOS 缓慢漂移，速度极慢——用户当下感觉不到在动，隔一段时间才发现空间已不同 |
| **02** | Awakening | 不是白蝶跳动，而是中心蝶感知声音：音乐进入 → 呼吸增强 → 彩蝶出现 → 开始律动飞行 |
| **03** | 彩蝶轨迹飞行 | 弱音乐：靠近中心、小范围；中等：扩大轨迹、穿过白蝶之间；强：最大范围、展翼增强。**不要高速**，保持优雅连续 |
| **04** | 白蝶响应 | 白蝶**不追随彩蝶**，保持自己的宇宙节奏。只影响呼吸增强、亮度变化、微小相位同步 |
| **05** | Rhythm Resonance | **不是所有灯亮**。三条件同时成立：①彩蝶最大轨迹 ②大白蝶呼吸最大 ③白蝶群弱同步（相位收敛，不是齐闪） |
| **06** | Return Home | 彩蝶**不消失**：轨迹减弱 → 速度降低 → 返回主位 → 恢复安静 |
| **07** | 离开 | **取消 HOLD**，页面切换用 **SWIPE**；离开保持连接与生命状态，下次进入继续 |

---

# 第二部分　行为规格

## 4. 彩蝶飞行语言 Flight Language V1.0

彩蝶 = 音乐的可视化生命。**不是**粒子 / 光点 / 频谱 / 游戏角色。它拥有起点、飞行方向、情绪、回归路径。

### 4.1 四类基础轨迹（非无限随机）

| 类型 | 场景 | 特点 | 参数 |
|---|---|---|---|
| **A Orbit 环绕** | 轻音乐（Ambient / Piano / Slow / Nature） | 围绕大白蝶缓慢飞行，安静稳定有陪伴感 | 能量低→半径小，能量增→半径扩大 |
| **B Drift 漂浮** | 无明显节奏的音乐 | 像被空气托起，不规则、不重复、轻微偏移 | 频率→漂浮方向，能量→移动范围 |
| **C Star Path 星轨** | 空间音乐（电子 / 氛围 / 长音），**与 COSMOS 呼应** | 沿隐藏轨迹，有宇宙感与空间层次 | — |
| **D Spiral 螺旋** | **仅高潮** | 中心→展开→扩大→完整轨迹，从大白蝶附近展开 | 能量达高点才触发 |

**触发依据（拍板）**：固件无曲目流派识别，一律用 **energy + bpm + confidence 组合**判定，
且必须加**滞回 + 最小驻留 8~15 s**（UNVERIFIED），否则轨迹会秒级抖动变成"抽搐"。

### 4.2 音乐参数 → 飞行参数

| 输入 | 输出 | 规则 |
|---|---|---|
| Energy | Flight Radius | 低=靠近大白蝶；中=进入白蝶区域；高=探索整个空间 |
| Beat | Wing Response | **不是每拍飞一次**，只影响展翼幅度与呼吸 |
| Frequency | Flight Character | 低频厚重（大范围缓慢）/ 中频自然 / 高频轻盈（快速小幅） |
| Tempo | 生命节奏 | 慢=呼吸长、飞行舒缓；快=活跃 |

### 4.3 彩蝶六态状态机

```
HOME → WAKE → EXPLORE → DANCE → PEAK → RETURN → HOME
```

| 状态 | 触发 | 行为 |
|---|---|---|
| **HOME** | 无音乐 | 停留大白蝶附近，微呼吸 |
| **WAKE** | Energy > 门限 | 翅膀打开、第一次离开主位，**2~5 s**。让用户感觉"它听到了" |
| **EXPLORE** | 音乐稳定 | 产生轨迹、穿过空间 |
| **DANCE** | 互动阶段 | **不是舞蹈**，是 Rhythm Flight：轨迹变化 / 翅膀响应 / 空间穿越 |
| **PEAK** | Energy + Beat Stability + Duration 满足 | 最大空间、最大表达。**禁止**高速乱飞、**禁止**闪烁 |
| **RETURN** | 音乐停止 | 轨迹减小 → 速度降低 → 回到大白蝶 → 恢复呼吸 |

### 4.4 冻结规则表

| 状态 | 轨迹 |
|---|---|
| 无音乐 | 主位呼吸 |
| 弱音乐 | Orbit / Drift |
| 普通音乐 | Star Path |
| 高潮 | Spiral Resonance |
| 停止 | Return Home |

### 4.5 轨迹不记录（V1 决策）

**第一版不记录轨迹**——记录会产生播放器感、重复动画感、数据管理复杂；RHYTHM 的核心是当下。
未来方向（**V1 不实现**）：记录 **Rhythm Memory**（某首音乐曾让蝴蝶进入春日/深夜/高潮状态）。

## 5. 白蝶群体生命规则 V1.0

### 5.1 不跟 Beat，采用 Slow Life Phase

```
Beat          → 彩蝶轨迹
Energy        → 白蝶生命强度
Music Emotion → 白蝶群体相位
```

有音乐时白蝶**不跳动**，而是呼吸周期变化、亮度轻微变化、轨道速度变化。
用户感受应是"空间被音乐唤醒"，**不是**"它在跟拍"。
（例：呼吸由约 5 s 一次变为约 3 s 一次 —— **UNVERIFIED**）

### 5.2 群体相位 = Natural Phase Offset

各带固定相位偏移（如 0° / +20° / -15° / +35°，UNVERIFIED），**禁止齐亮齐灭**。
高潮时"群体同步增强" = 相位**向 0 收敛但仍非零**，不是全部对齐。

### 5.3 Living Constellation 三种形态

| 形态 | 适用 | 特点 | 寓意 |
|---|---|---|---|
| **A Cluster** | 安静音乐 / 夜晚 / 低能量 | 白蝶靠近中心 | 生命靠近 |
| **B Orbit** | 正常状态 | 围绕大白蝶运行 | 生命循环 |
| **C Expansion** | 高潮 | 距离扩大 | 生命展开 |

### 5.4 轨道长期变化（拍板）

**走角向构型 + 呼吸幅度，不靠半径缩放。**
理由：当前几何包络向内余量约 5px、向外约 7px，共同心缩放只能落在 k∈[0.95, 1.06]，
视觉上几乎看不出昼夜差异；改基准半径会牵动 4.7 万条宿主断言。

昼夜/季节差异通过：① 各槽角向错相位 ② 呼吸幅度 ③ Form A/B/C 形态切换 表达。
（各槽错相位约 1/9 日周期 ≈ 2.7h，UNVERIFIED）

### 5.5 数量视觉语言

| 数量 | 特点 | 体验 |
|---|---|---|
| 单蝶 | 关系最简单，彩蝶与大白蝶互动明显，白蝶变化幅度最大 | 一个生命正在学习回应声音 |
| 双蝶 | 两个轨迹产生关系，出现追随/停留 | 两个生命共同感受音乐 |
| 九蝶 | 形成星系、群体呼吸 | 一个小型宇宙开始运行 |

**N<9 选位（拍板）**：按角度**近似均匀抽稀**，不做 slot 顺序填充
（现有顺序填充会让 3 只挤在同一 73° 扇区内）。

### 5.6 白蝶状态机

```
ORBIT → AWAKE → FLOW → EXPAND → RESTORE
```

| 状态 | 场景 | 行为 |
|---|---|---|
| ORBIT | 无音乐 | 轨道缓慢变化、星系漂移 |
| AWAKE | 音乐进入 | 呼吸增强、轨道轻微调整 |
| FLOW | 音乐持续 | 群体相位变化、星系缓慢旋转 |
| EXPAND | 高潮 | 星系展开、距离增加 |
| RESTORE | 音乐结束 | 恢复自然轨道 |

---

# 第三部分　状态机架构

## 6. 五套状态机的所有权（拍板：1 仲裁者 + 3 执行者）

**不做平级各自跑**——三套各自从 energy 推"是不是高潮"，滞回/驻留不同，
必然出现「全局 RESONANCE 但彩蝶还在 EXPLORE」。

```
      【唯一仲裁者】全局 RHYTHM_STATE（7 态）
      输入：AUDIO_STATE 底层 5 态
      宿主：nest_rhythm_phase（新，L2，可宿主单测）
                   │ 单向广播 resonance_permille + 目标态
      ┌────────────┼────────────┐
      ▼            ▼            ▼
  彩蝶 6 态     大白蝶 5 态    白蝶群 5 态
  L1 flight     L3 派生        L1 orbit
      └─ 三者平行、互不通信，只从全局态 + 自己的输入推进
```

- **仲裁者** `nest_rhythm_phase`（**L2**）：持有 AUDIO_STATE 5 态 + RHYTHM_STATE 7 态 +
  情绪 5 态 + audio_mapper（**合并，不单独建文件**——分开会两处各算一次）。
  放 L2 而非 L3：判定是产品语义不是渲染，L2 能宿主单测。
- **兜底**：全局态优先级更高。`FADE_OUT` 直接把彩蝶推入 `RETURN`；全局进 PEAK 时彩蝶
  在 `T_catchup` 内追上（不是瞬切）。白蝶群 `RESTORE` 由全局触发，**不依赖彩蝶**。
- **大白蝶不建独立状态机模块**：5 态完全可从全局态 + 彩蝶态派生，在 L3 用
  `derive_core_state()` 即可。独立建会引入"两套状态机要同步"的新问题。
- **命名强制加前缀**（三套都有 RESONANCE，两套有 AWAKE/WAKE）：
  `NEST_RHYTHM_STATE_*` / `_FLIGHT_*` / `_ORBIT_*` / `_CORE_*`

## 7. 状态机定义

### 7.1 全局 RHYTHM_STATE（7 态）

```
IDLE, CONNECTING, AWAKENING, FLOW, RESONANCE, FADE_OUT, RETURN_HOME
```
```
CONNECTING ↓ ; IDLE → AWAKENING → FLOW → RESONANCE
                              ↓
                        FADE_OUT → RETURN_HOME
```

### 7.2 音乐状态两层（不可混用）

| 层 | 取值 | 用途 |
|---|---|---|
| **底层 AUDIO_STATE** | `SILENCE / DETECT / PLAYING / PEAK / FADE` | 驱动全局状态机迁移 |
| **上层 Layer 2 情绪** | `Calm / Flow / Active / Peak / Fade` | **只用于彩蝶轨迹选择** |

映射：`SILENCE→IDLE` `DETECT→AWAKENING` `PLAYING→FLOW` `PEAK→RESONANCE` `FADE→RETURN_HOME`

### 7.3 大白蝶五态（派生）

| 状态 | 派生条件（拍板） |
|---|---|
| **REST** | 自进页以来 energy **从未越过唤醒阈**（死寂） |
| **BREATH** | 有过能量但当前低于阈，且在静默窗 `T_quiet` 内（安静但醒着） |
| **LISTEN** | 全局 AWAKENING\|FLOW 且彩蝶已离 HOME；**不会飞**，只呼吸频率提高、光扩散增加 |
| **RESONANCE** | 全局 RESONANCE；呼吸最大、光场扩大，**是彩蝶轨迹的中心** |
| **RECOVER** | 全局 FADE_OUT\|RETURN_HOME |

> 现有 `nest_world_rhythm.c:880` `s_agc_init` 与 `:881` `s_agc_running_peak` 已能区分
> REST 与 BREATH 两种情况，可直接复用。

### 7.4 MIC_HEALTH 正交位（拍板）

麦克风故障可发生在**任意**状态，做成链上态会导致状态爆炸。采用正交位：

```
RHYTHM_STATE（7 态链） × MIC_HEALTH（OK / DEGRADED / UNAVAILABLE）
```

`UNAVAILABLE` 时：强制所有蝴蝶回 REST/HOME、显示"麦克风不可用"、
**屏蔽"正在聆听"表现**、提供主动重试。

**分层约束**：`MIC_HEALTH` 三档枚举放在 **`nest_rhythm_phase.h`（L2）**，与 `RHYTHM_STATE`
同层（都是仲裁输出）。**不得放 L0**——`nest_mic` 只应报告"读失败"，
不应知道这意味着什么产品语义，否则违反 AGENTS §3「L0 不得知道任何上层概念」。

### 7.5 离页与复入（拍板：冻结不归位，复入继续）

V2.2 Stage 07 原文：离开时保持当前连接状态与生命状态，**下一次进入继续当前空间**。

| 项 | 规则 |
|---|---|
| 旧 `EXIT` | **单独保留**，语义是**离页过渡**（不是静止态） |
| 离页 | **冻结不归位**：彩蝶停在原位、白蝶停在原轨道，不做 Return Home 动画 |
| 复入 | **继续当前空间**，不是重新开始 |

⚠️ **与代码现状正面冲突**：`nest_world_rhythm.c:892` 现在每次进页都执行
`s_layout_origin_ms = now_ms()`，且 `:890-891` 注释明写
*"each visit to the room begins with the butterflies where the manual draws them"*；
`:880-889` 还一并重置 `s_agc_init` / `s_agc_running_peak` / `s_agc_gain` /
`s_breath_phase` / `s_noise_floor` / `s_onset_start_ms` / `s_phase_pulse_start_ms` /
`s_phase_prev` / `s_ritual_active`。

**拍板（白蝶也要继续）**：彩蝶与白蝶**都要**复入继续。理由——若只让彩蝶继续
而白蝶回基准轨道，彩蝶可能停在某个**已经不存在的**白蝶旁边，
两者空间关系对不上，"继续当前空间"只兑现一半。

**实现口径**

| 状态 | 处置 |
|---|---|
| `s_layout_origin_ms` | 改为**首次进入时设定一次、跨页保持**，不再每进页重置 |
| 白蝶轨道 | 一并走快照/恢复（与彩蝶同源） |
| AGC / noise_floor / 呼吸相位 | **跨页保持**（房间未变）；不额外加"房间变更重置"触发，避免过度设计 |
| `s_ritual_active` | 随 HOLD 取消一并清理 |

**验收**：`snapshot()` → 改状态 → `restore()` 后位姿**逐字段相等**；
另加"**位移 `k_sync` 恒为 0**"的断言，防止有人偷偷启用位移同步。

⚠️ **历史欠账**：全 `main/` grep `MIC_UNAVAILABLE` **零命中**，
`nest_world_rhythm.h:70-76` 枚举只有 5 个值不含它——手册 §8.6 写的这个态
**固件从未实现**。T26 后麦克风链路已通，RHYTHM 是唯一消费方，此路径必须补。

---

# 第四部分　音频智能

## 8. 边界原则：算法不是动画控制器

**禁止** `Bass↑→LED↑` / `Beat↑→蝴蝶跳动↑` 这类直接映射（会退化为氛围灯、缺生命感、观看疲劳）。

```
Audio Input → Audio Analysis → Rhythm Understanding → Butterfly Life Engine → Visual Expression
     ↑ 算法：理解音乐              ↑ 设计：决定生命如何表达
```

> **FFT 是耳朵，不是身体。算法告诉蝴蝶听到了什么，设计决定蝴蝶如何回应。**

## 9. 三层数据

| 层 | 内容 | 产出方 |
|---|---|---|
| Layer 1 即时信息 | Beat / Energy / Frequency / Tempo | 算法直接计算 |
| Layer 2 音乐状态 | Calm / Flow / Active / Peak / Fade | 算法综合判断 |
| Layer 3 生命表达 | Music State → Emotion → Flight Behavior | **不能由算法生成**，由 RHYTHM Engine 决定 |

## 10. 映射表

**彩蝶**

| 输入 | 行为 |
|---|---|
| Energy | 飞行范围 |
| Beat | 翅膀响应（**不是一次 Beat 一次动作**，只作呼吸节奏参考） |
| Tempo | 活动速度 |
| Bass | 轨迹重量 |
| Mid | 主运动 |
| High | 细节光效 |

**白蝶**

| 输入 | 行为 |
|---|---|
| Energy | 呼吸幅度 |
| Music State | 星系形态（Calm 收拢 / Flow 正常 / Peak 扩张） |
| Tempo | 群体相位速度 |
| 长时间平均能量 | 空间生命密度 |

**白蝶禁止**：Beat（会变九只灯一起跳）、高频 FFT（高频闪烁、视觉疲劳）。

> 边界澄清：§11 的 Peak Score 含 **Beat Stability**，那是**判断高潮的输入**，
> **不是驱动白蝶动作的信号**，两者不矛盾。

## 11. 高潮与结束判定

```
Peak Score = Energy + Beat Stability + Frequency Balance + Duration
```

结束不能只用阈值，需 **Fade Detection**：
`Energy 下降 → 持续时间判断 → 进入 Fade → 彩蝶 Return Home → 白蝶恢复自然轨道`

## 12. 频谱方案（拍板：不做完整 FFT）

> **采用「3 频带 IIR（双二阶 biquad）+ 频谱质心」混合方案。**

| 项 | 混合方案 | 完整 1024 点 FFT |
|---|---|---|
| CPU | **<1% 单核** | 数 % |
| 内存 | **<1 KB** | 数 KB 表与缓冲 |
| 新依赖 | **零** | 需 esp-dsp（AGENTS §10.8 禁未批引入） |
| 代码量 | ~80 行纯 C11 | 数百行集成 |

**论据**：产品要的"频率"只有三个用途（三档定性 / 频谱质心=轻重 / 星轨方向），
全是**粗粒度量**。频谱质心是加权平均量，**从 1024 点降到 32 点对"轻重"判定几乎无影响**。

### 12.1 帧契约（拍板）

新增**独立** `nest_beat_spectrum_t` + `nest_beat_spectrum()`，
**不动** `nest_beat_frame_t`（7 字段）也**不动** `nest_beat_stats_t`（9 字段）。
实现落在 `nest_beat.c:26-28` 已预留的 "new stage" 位。

```c
typedef struct {
  float band_low01, band_mid01, band_high01;  /* 0..1，负值 = 不可用 */
  float centroid01;                            /* 归一化频谱质心 0..1 */
  float spectral_balance;                      /* -1 厚重 … +1 轻盈 */
  float band_low_rms, band_mid_rms, band_high_rms;  /* 诊断与标定 */
  bool  valid;
} nest_beat_spectrum_t;
```

**验收门槛（两项都过才允许驱动轨迹）**
1. 宿主扫频单测：100 Hz → 6 kHz，三段占比单调切换，交叉点 ±10%
2. 真机两段素材实测：`spectral_balance` 符号正确**且不随 energy 翻转**

---

# 第五部分　软件架构

## 13. 总体架构

```
        Audio System
             ↓
    Audio Analysis Layer        ← 算法：理解音乐
             ↓
    Rhythm Feature Layer
             ↓
    Butterfly Life Engine       ← 设计：决定生命如何表达
         ┌────┴────┐
         ↓         ↓
  Animation SM   Universe Model
         ↓              ↓
    LVGL Renderer   COSMOS/NATURE
```

**核心原则**：音频负责感知，状态机负责理解，生命引擎负责表达，LVGL 负责呈现。
**不直接** `Audio FFT → LVGL → Image`。

## 14. 模块划分 → 落到 `nest_*`（拍板）

产品给的 `components/{rhythm,audio,universe,ui}/` 是前端目录结构；
本仓库是 **ESP-IDF 扁平 `main/` + 纯 C11**（AGENTS §1 禁 C++、§10.1 `nest_<模块>.c/.h`）。

| 产品模块 | → 本仓库 | 层 | 说明 |
|---|---|---|---|
| `rhythm_state_machine` | **`nest_rhythm_phase`（新）** | **L2** | 唯一仲裁者 |
| `audio_mapper` | **合并进 `nest_rhythm_phase`** | L2 | 不单独建文件 |
| `trajectory_engine` | **`nest_rhythm_flight`（新）** | **L1** | 彩蝶六态 + 四类轨迹 |
| `constellation_engine` | **`nest_rhythm_orbit`（新）** | **L1** | 白蝶群五态 + Form A/B/C + 相位偏移 |
| `butterfly_engine` | **必须拆开** | L1+L3 | 见下 |
| `rhythm_renderer` / `screen_rhythm` | **`nest_world_rhythm.c`（现有）** | **L3** | LVGL 只接收渲染数据 |
| `app/cosmos/` | **不动**（`nest_ui.c` 私有） | L3 | — |
| `app/nature/` | **不动**（`nest_world_nature.c`） | L3 | — |

**`butterfly_engine` 必须拆**：它横跨两层——状态迁移/轨迹计算是纯算法（可宿主单测），
LVGL 对象与每帧写 scale/translate/angle/opa 是渲染（不可宿主编译）。
合成一个文件 → 要么整个模块不能在 `scripts/` 下测，要么把 LVGL 拖进 L1
（**违反 AGENTS §3：L1 头文件只允许包含 C 标准库**）。
必须拆成 `nest_rhythm_flight`(L1) + `nest_world_rhythm.c`(L3)——
这正是 `nest_rhythm_layout` 已采用的正确范式。

**分层禁令核对**：R1/R2/R3/R4/R5/R6 全部 ✅
（`audio_mapper` 只消费 `nest_beat` 输出，不自行判断音源——音源请求仍在
`nest_world_rhythm.c:900`）。两条要盯：
① **`nest_rhythm_orbit` 不得直接调 `nest_season`**（L1 不得调 L2，季节必须由 L3 注入）；
② **新增/重命名 `.c` 后必须加进 AGENTS §4 的 grep 扫描列表**，否则自检失效。

## 15. 数据结构

```c
/* 彩蝶轨迹点 —— nest_rhythm_flight 输出 */
typedef struct { float x, y, rotation, wing_scale; } trajectory_point_t;

/* 白蝶星系节点 —— nest_rhythm_orbit 输出 */
typedef struct { float orbit_angle, radius, phase_offset; } constellation_node_t;

/* 动画帧 —— 交给 L3 渲染 */
typedef struct {
  float x, y, angle;
  float wing_phase;
  float brightness;
  uint32_t color;
} butterfly_frame_t;

/* 蝶类型 */
typedef enum { COLOR_BUTTERFLY, CORE_WHITE_BUTTERFLY, WHITE_BUTTERFLY } butterfly_type_t;

/* 跨页共享（V1 不打通，仅保留定义） */
typedef struct {
  uint8_t butterfly_id;
  position_t cosmos_position;
  season_state_t nature_state;
  rhythm_state_t rhythm_state;
} butterfly_universe_t;
```

## 16. 任务架构（FreeRTOS）

| Task | 优先级 | 职责 | 输出 |
|---|---|---|---|
| **Audio Task** | High | I2S 采集 → Buffer → 分频 → Feature Extract | `nest_beat_spectrum_t` |
| **Rhythm Engine Task** | Medium-High | 核心生命逻辑（Audio Feature + 星系状态） | Animation State |
| **Animation Task** | Medium | 生成动画帧 | `butterfly_frame_t` |
| **LVGL Task** | — | **只负责显示**，不计算 FFT / 轨迹 / 状态判断 | 渲染 |

**性能告警（必读）**：新增飞行彩蝶后重绘面积 **+59%~70%**，
**击穿 T28 AC-10 的「≤ 基线 +15%、帧率 ≥ 10fps」预算**。
四条缓解措施：① **禁止每帧改角度**（旋转重采样最贵）② 彩蝶缩到 64~80px
③ **必须 `lv_obj_set_size()` pin 尺寸**（不 pin 实测掉到 7.5 fps）
④ **tick 拆分**（80 ms 语义 tick + ~33 ms 只对彩蝶做位置插值，不做重计算）。

产品要求的 **60 FPS 标 UNVERIFIED**，需实测后定。

## 17. 内存规划

- **内部 SRAM**：状态机、实时参数
- **PSRAM**：动画资源、图片、大数组

## 18. 渲染层选型（拍板）

- **拖尾：V1 不做**。性能预算紧张；若后续要做，用 **12 个 6px 淡出圆点**
  （每帧只改最老一个 → 72px 重绘、1.2 KB）。
  **禁止 `lv_line`**（整条线包围盒 invalidate，可能半屏）与 **`lv_canvas`**（518 KB + 每帧 blend）。
- **"飞行高度"的 2D 表达**：用 **`img_recolor` 亮度 + 屏幕 Y 偏移**，
  **zoom 通道独占给 Energy**（高度也占 zoom 会与"能量大→大"语义撞车）。
  opa 冲突时用 `img_recolor_opa` 兼作高度、纯 `opa` 留给生命周期淡入淡出。
- **大白蝶素材**：复用现有 `butterfly_white`（128²）放大到 120px，
  **不新增素材**（省资源、沿用现有清晰度/位置逻辑）。放大后的清晰度风险需真机目视确认。

## 19. 跨页共享（拍板：V1 不打通）

COSMOS 九行星是 `nest_ui.c` 的**私有静态实现**（`s_planet_radii[]:229` +
创建时 `lv_obj_align` 定位一次，之后只改 zoom/alpha）。
**Butterfly Universe Model 在代码里不存在**；要让 COSMOS 用上就得改成每帧定位，
那是一笔不在 RHYTHM 预算内的开销，且会改变 COSMOS 既有视觉语言。

→ **V1 不打通三页**，保留 `butterfly_universe_t` 定义作为 V2 目标。

---

# 第六部分　现状与实现路径

## 20. 现有代码事实（2026-10-14 实测）

| 事实 | 出处 |
|---|---|
| 中央是**彩蝶** `butterfly_color`，`CENTER_ZOOM 154` / `CENTER_SIZE_PX 120` | `nest_world_rhythm.c:65-66, 837-844` |
| 九只白蝶 `SLOT_ZOOM 64` / `SLOT_SIZE_PX 32`；未连接 `SLOT_IDLE_OPA 120`(≈0.47)+ 去饱和 `0xB8B8C0`；**`count==0` 九只全灰（空座），`count∈[1,8]` 仅 thinned 槽白、其余灰，`count==9` 全白**（B+P1, 2026-10-15） | `nest_world_rhythm.c:69-70, 120, 789, 1057` / `nest_rhythm_orbit.c:126` |
| **只有 2 类对象**：`center_butterfly` + `slots[9]`，**无大白蝶对象** | `nest_world_rhythm.c:258-267` |
| 布局 `nest_rhythm_layout_at(slot, time_ms, out)`，`time_ms` 是 **elapsed 非墙钟** | `nest_rhythm_layout.h:70-77` |
| 九个 slot 是**编译期固定基准表**（角 -93°…228°、半径收敛为 **3 条离散同心轨道 110/122/132 px**、漂移周期 9–19.5 s 每槽抖动非算术、§5.9 群体相干 ~0.45；"80→150px" 原始设想因 95px 中心排除区 + 168px 安全圆 + 32px 蝶宽不可行，P3 仅做 3 带收敛，2026-10-15） | `nest_rhythm_layout.c:30-47` |
| 帧契约 **7 字段** `{seq, timestamp_ms, energy, onset, bpm, confidence, phase}` | `nest_beat.h:67-75` |
| stats **9 字段**（含 `samples_seen` / `tempo_locked`），**无频谱** | `nest_beat.h:198-208` |
| 页面状态机 5 态 `IDLE→LISTENING→BEAT→RESONANCE→EXIT` 在跑 | `nest_world_rhythm.h:70-76` |
| 九只白蝶**共享同一个** `slot_bump`，由 onset 驱动 → **违反"白蝶不跟 Beat"** | `nest_world_rhythm.c:643-651` |
| 几何宿主测试 **47233 checks / 0 fail**（9 组固定坐标、行程 8–40px、相干性 <0.5） | `scripts/test_nest_rhythm_layout.c` |
| 素材只有 2 张：`butterfly_color` 200² / `butterfly_white` 128² | `main/assets/` |
| HOLD API 仍在（`nest_world_rhythm.h:106-117`、`.c:958-1016`） | 待按 §3 Stage 07 清理 |

⚠️ **易误读处**：`nest_world_rhythm.c:57` 注释 `no even ring, no grid, no nine fixed slots`
是 **UI 控件语境**（不采用九宫格/圆形菜单这类控件语言），**不是说位置不固定**——
代码实际就是九个固定基准位。因此 V2.2「无固定位置」是**真改动**。

## 21. 任务分解

| # | 任务 | 文件 | 依赖 | 验收 |
|---|---|---|---|---|
| **T29-01** | L2 相位仲裁器（AUDIO_STATE + RHYTHM_STATE 7 态 + 情绪 5 态 + audio_mapper + MIC_HEALTH） | `nest_rhythm_phase.{c,h}` | **无，可立即开工** | 宿主单测：状态迁移 + 滞回 + 最小驻留 |
| **T29-02** | L2 分频带（3 频带 IIR + 质心 + spectral_balance） | `nest_beat.{c,h}` 新 stage | 无 | §12.1 两项门槛 |
| **T29-03** | L1 彩蝶飞行轨迹（六态 + 四类轨迹） | `nest_rhythm_flight.{c,h}` | T29-01、T29-02 | 宿主单测：六态迁移、包络、速度上限、PEAK 期 opa 变化率上限（禁闪烁）、RETURN 必收敛、无 NaN、24h 数值稳定 |
| **T29-04** | L1 白蝶轨道几何（Form A/B/C + 角向错相位 + 数量 + 扇区） | `nest_rhythm_orbit.{c,h}` | 无 | 宿主单测：间距 ≥32、最远角 ≤168、距心 ≥95、不相撞、不交换序号 |
| **T29-05** | L3 接线（大白蝶占位 + 彩蝶飞出 + 灰→白三态 + 派生大白蝶态 + 性能） | `nest_world_rhythm.c` | T29-01/03/04 | T28 AC-10 性能预算；真机目视 |
| **T29-06** | 真机标定与文档收口 | — | T29-05 | 所有 UNVERIFIED 数值回填 |
| — | 跨页共享模型 | — | — | **V1 不做**（§19） |

**分层自检**：三条 grep（R1/R2/R3 相关符号）在对应层输出为空；
`build_v6_0_2.sh` 通过；既有 63 checks 不得减少或变红。

## 22. 测试盲区（必须补）

现有相干性测试在 `t±40 ms` 窗口取样，**小时级的昼夜项位移差 ≈ 0，测不出来**
→ 会**通过测试却在小时尺度上违反约束**（绿灯撒谎）。
必须新增**小时级步长**的纵向断言：`t = {0s, 5min, 1h, 6h, 24h}`。

---

# 第七部分　交互与附录

## 23. 交互语言 V1.0

### 23.1 交互哲学（一句话）

> **在 RHYTHM 里，触摸不是控制，只是让空间知道你也在听。**

与 COSMOS 形成对称：

| 页面 | 哲学 | 用户能做什么 |
|---|---|---|
| **COSMOS**（Where） | 「TAP 不是选择，而是呼应」 | **操作空间**：选蝴蝶、推宇宙、改生命状态 |
| **RHYTHM**（How） | 「触摸不是控制，只是让空间知道你也在听」 | **不操作空间**——空间由**音乐**推动，不由手推动 |

这条哲学直接来自 Flight Language 的定版原则「音乐不会控制蝴蝶，
音乐只是让蝴蝶找到自己的飞行方式」——既然音乐都不能控制它，手更不能。

### 23.2 手势矩阵

| 手势 | 作用对象 | 行为 | 理由 |
|---|---|---|---|
| **TAP** 中央（无音乐 = 大彩蝶） | 大彩蝶 | 轻颤一下（**呼应**），不改变状态 | 与 COSMOS「TAP 是呼应」同构 |
| **TAP** 中央（音乐时 = 大白蝶） | 大白蝶 | 心跳加速一次（呼吸增强一拍） | 大白蝶是空间心跳，可被打扰 |
| **TAP** 彩蝶（飞行中） | 彩蝶 | **不响应** | 能"抓住"它就变成游戏角色；它只追随音乐 |
| **TAP** 白蝶 | 白蝶 | **不响应** | 白蝶是背景星系不是按钮，可点会破坏定位 |
| **TAP** 空白区 | 空间 | 无操作（可选：极轻微空间涟漪） | 避免误触产生意义 |
| **HOLD 长按** | — | **取消**（Stage 07 已定） | — |
| **SWIPE 左右** | — | 切页；线性不循环，RHYTHM 为右端（N5） | 已冻结 |
| **SWIPE 上下** | — | **不绑定任何操作**（N2） | 已冻结 |
| **Circular Drag** | — | **不提供给 RHYTHM** | 推宇宙是 COSMOS 的语言；RHYTHM 的空间由音乐推动 |

### 23.3 三个衍生结论

1. **音乐进行中，交互天然受限**——不是刻意禁用，而是彩蝶/白蝶都不接受指令。
   这自动保护了"生命过程"不被打断，无需额外的"是否允许打断"开关。
2. **无交互时页面如何保持活着**：白蝶轨道运动 + 大白蝶呼吸 + 中央彩蝶微呼吸
   共同构成生命维持机制，因此 RHYTHM **不屏保、不计时**（S1/S2 已冻结）亦有此层理由。
3. **不做 Circular Drag** 是刻意的不对称。COSMOS 让用户推动空间，
   RHYTHM 让音乐推动空间——用户在这两页的角色分别是"观察者/参与者"与"共听者"。

### 23.4 沿用已确认项（不得推翻）

| 项 | 规则 |
|---|---|
| TAP | 打断共振并重新聚焦，**不是**执行设备命令 |
| HOLD | **取消**，页面切换用 SWIPE |
| 屏保 | RHYTHM **不屏保、不计时**（需保持"正在聆听"可见） |
| 隐私 | 原始音频仅本地 RAM 分析，不录音、不外传、不做唤醒词/语音识别 |

## 24. 拍板记录（2026-10-14）

| # | 事项 | 结论 |
|---|---|---|
| 1 | 中央无音乐时是谁 | **大彩蝶**；音乐时飞出，中央换**大白蝶**（大白蝶非常驻） |
| 2 | 频谱方案 | **3 频带 IIR + 质心，不做完整 FFT** |
| 3 | 轨迹触发 | **energy + bpm + confidence**，带滞回 + 最小驻留 |
| 4 | 手册升版 | **就地改 V3.0 → V3.1，保留文件名**（18 处引用不断裂） |
| 5 | 帧契约 | 频带**另开 `nest_beat_spectrum_t`**，不动现有 7/9 字段 |
| 6 | 状态机架构 | **1 仲裁者（L2）+ 3 执行者**；大白蝶态派生，不建模块 |
| 7 | MIC_UNAVAILABLE | **正交位 MIC_HEALTH**，必须补（历史欠账） |
| 8 | 跨页 Universe | **V1 不打通** |
| 9 | 昼夜展开 | **走角向构型 + 呼吸幅度**，不靠半径缩放 |
| 10 | 白蝶同步 | **走亮度/呼吸维度**，不碰位移（不击穿相干性约束） |
| 11 | N<9 选位 | **角度近似均匀抽稀**，不顺序填充 |
| 12 | 大白蝶素材 | 复用 `butterfly_white` 放大，不新增 |
| 13 | 拖尾 | **V1 不做** |
| 14 | 2D 高度 | `img_recolor` 亮度 + Y 偏移，zoom 独占给 Energy |
| 15 | HOLD | **确认取消**，代码 hold API 待清理 |
| 16 | 60 FPS | **UNVERIFIED**，待实测 |
| 17 | 长期轨道变化 | **按槽错相位**，不整群同向（φ_i 错开 ≈2.7h，UNVERIFIED） |
| 18 | 群体同步增强 | **走呼吸/亮度维度**；**位移 `k_sync` 恒为 0**（写进断言） |
| 19 | 旧 `EXIT` | **单独保留**，语义为离页过渡 |
| 20 | 离页/复入 | **冻结不归位，复入继续**；**彩蝶与白蝶都要继续**（见 §7.5） |
| 21 | `group_sync` 字段 | **不更名**（AGENTS §9 跨世界契约）；编码约束 `k_sync=(group_sync/255)×k_sync_max`，**255 映射 0.3~0.5 而非 1.0** |
| 22 | `MIC_HEALTH` 归属 | 放 **L2 `nest_rhythm_phase.h`**，不放 L0 |
| 23 | **HOLD 存废** | **全部取消**（3 s 去 MUSIC **与** 5 s 结束仪式一起取消）。依据 V2.1 §5.13 已把两者同列废弃、V2.2 Stage 07「取消 HOLD」。连带：**T23 D2/D3 作废、T28 §4 与 AC-6~8 作废**；代码 hold API（`nest_world_rhythm.h:106-117`、`nest_world_rhythm.c:958-1016`）待清理；`AGENTS.md:309,318` 待同步 |
| 24 | 白蝶相位三层 | **L-A 位置层**：音乐**完全不能**影响，只由自身轨道 + 时间/日期/数量决定 ｜ **L-B 呼吸亮度层**：受限，`φ_i = φ_base(t)+(1−k_sync)·θ_i`，`k_sync<1`，由 Music Emotion 驱动而非节拍相位 ｜ **L-C 事件层**：**禁止**消费 onset |

## 26. 剩余开放项（不阻塞开工）

| ID | 问题 | 状态 |
|---|---|---|
| §10-B / Q-15 | 白蝶行程是否放宽出 30/40px、扇区是否变硬约束 | 已给架构师方向（**扇区变真硬约束**，行程可放宽但间距 ≥32px 不许击穿），待其给具体值 |
| §10-C / Q-5 | 2D 屏"飞行高度"表达 | 已定：`img_recolor` 亮度 + Y 偏移，zoom 独占给 Energy |
| §10-H / Q-11 | 拖尾是否必需 | 已定：**V1 不做** |
| §10-G / Q-1 | 大白蝶素材 | 已定：复用 `butterfly_white` 放大，清晰度风险待真机目视 |
| DEGRADED 档 | `MIC_HEALTH` 是否要中间档 | **不阻塞**，可后补 |
| — | C5 那笔未登记的删除 | **需在 `docs/PLAN/` 补一笔决策记录**（team-lead 责任） |

## 25. 归置：被本文取代的文档

| 文档 / 说法 | 处置 |
|---|---|
| `ARCHIVE/RHYTHM_experience_map_v2.1_superseded_2026-10-13.md` | **已废止**，只读，不得据以恢复功能 |
| 旧彩蝶 5 态 `HOME/AWAKE/EXPLORE/RESONANCE/RETURN` | **作废** → §4.3 六态 |
| 旧白蝶 5 态 `REST/AWAKE/BREATH/RESONANCE/RETURN` | **作废** → §5.6 `ORBIT/AWAKE/FLOW/EXPAND/RESTORE` |
| 手册 §8.5.2 ①「中央彩蝶」 | 无音乐态仍成立，需**增补**音乐态（大白蝶占位） |
| 手册 §8.5.2 ②⑧「固定基准 + 微漂移」 | 需升级为动态生命轨道 |
| 手册 §8.6 五态技术状态机 | **保留**，与本文产品态**嵌套共存**，重命名分两步走 |
| `T28` H4 四项参数 | **保留**（实测推导）；取消 HOLD 后其 AC-6~8 作废 |
| `RHYTHM_butterfly_layout_drift_2026-10-05.md` | **保留**（§8.5.2 ②⑧ 唯一推导出处） |
| 手册中 `MSM261S4030H0R` | **错误**，T26 已闭环为 **ICS-43434**，需回写 |
