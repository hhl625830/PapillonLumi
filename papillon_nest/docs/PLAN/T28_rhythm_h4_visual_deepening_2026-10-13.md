T28 — RHYTHM H4 视觉参数深化规格

日期：2026-10-13
状态：**设计稿（待原型实测验收 + team-lead 冻结回写）**。本文件不修改 V3.0 FROZEN 手册，
仅给出 H4 开放项的深化设计、初值与验收口径；冻结动作归 team-lead。

关联：
- T26（2026-10-12）麦克风监听链路打通，真机 PCM 已进入 `nest_beat`。
- T23（2026-10-12）D2/D3 裁定：HOLD 5 s 结束仪式为纯视觉，留 RHYTHM、白蝶归零。
- **T29（2026-10-14）RHYTHM Experience Map V2.2 —— 本文的「中央彩蝶 / 9 白蝶」角色命名已被
  T29 §2 的三角色定义（中央大白蝶 / 白蝶 / 彩蝶）取代，本文角色名需按 T29 重新对位。**
- 代码事实源：`main/nest_world_rhythm.c` 的 `H4` 区块（占位，注释自承 "legible not correct"）、
  `main/nest_beat.h` 帧契约 `{energy, onset, bpm, confidence, phase}` 与 `nest_beat_stats_t`。

---

## 1. 背景：H4 为什么还开着

手册 §19.2 H4 明确把四项列为「待原型实测后冻结」：

> energy → visual 的曲线 / onset 的视觉响应 / BPM、phase 的视觉映射 / resonance 的具体动画参数

`nest_world_rhythm.c` 当前的 H4 区块是**占位而非规格**（文件原话：*"They are NOT a specification
and must not be quoted as one. Re-tune on a real room, then delete this banner."*）。
现状兑现度：

| H4 项 | 当前代码状态 | 问题 |
|---|---|---|
| energy→visual 曲线 | `activity_from_energy()` = `sqrt(energy/0.02)*255`，满量程写死 0.02 | 房间响度跨会话差 ~10×，固定满量程要么饱和要么消失 |
| onset 视觉响应 | `nest_beat` 已算 `onset`，但 `render()` **完全没消费** | onset 链路断在「算了不用」 |
| BPM/phase 映射 | 仅发 `breath_period_ms=60000/bpm`；中央蝶呼吸写死 4000ms；`phase` **算了没用**；`group_sync` 只有 0/255 | 本地呼吸与远处蝴蝶不同拍；没有「合拍」视觉 |
| resonance 动画参数 | H4 区块原为占位（自承 "legible not correct"）：中央蝶呼吸写死 4000 ms，9 白蝶只有一次性的缩放 bump | 缺 §4–§6 定义的仪式 / 合拍语义；由 H4-2 / H4-3 / H4-4 分别补齐 |

> ⚠️ 本表描述的是 **2026-10-13 写代码时的状态**。其后 H4-1~H4-4 已落入 `nest_world_rhythm.c`
> （未提交），本表尚未回填兑现结果，**阅读时勿按现状理解**。

### 1.1 已实测的真值分布（作为初值依据，非终值）

来自 `nest_world_rhythm.c` 注释记录的 2026-10-13 真机测量（ICS-43434，energy 已按 int16 满量程归一）：

- 静室本底：~0.0002
- 会话级音乐：0.005 – 0.019（安静的歌仅 0.0015 – 0.004）
- T26 拍手瞬态峰值：更高（瞬态，非常态）

**关键结论**：真实音乐能量落在 **0.0015 – 0.019** 的窄带，且跨曲/跨房差近一个数量级。
固定满量程 0.02 把常态音乐压在曲线中段、瞬态才接近满格——这正是「蝴蝶看着没反应」的根因，
也正是 H4 第一项要解的「自适应归一」问题。

---

## 2. 设计原则（四条，贯穿 H4-1~H4-4）

1. **感知压缩，不线性**：响度感知近似对数，曲线一律过 √ 或 soft-knee，不裸比例。
2. **自适应归一（AGC）而非固定满量程**：以「本房近期峰值」为满格，跨会话/跨曲自动归位到可用动态范围。
3. **节拍锁定相位**：`phase`（0..1，当前拍内位置）驱动「合拍」视觉——整群在同一拍点微脉动，这是「众蝶合律」的本体。

---

## 3. H4-1：energy → visual 曲线（核心改造）

### 3.1 方案：噪声地板 + 自适应峰值两段归一

把「有没有声音」和「有多响」拆成两件事：

- **听感门限（相对本底）**：离开 LISTENING 的条件是 `energy >= K_LISTEN * noise_floor`，
  `K_LISTEN` 初值 **3.0**（而非写死的绝对 0.003）。这样无论房间本底是 0.0002 还是 0.002，
  判定都相对本房。
- **动态范围（相对近期峰值）**：维护一个慢跟踪的 `running_peak`（对 `smoothed_energy`
  取约 95 分位、窗口 ~15s），`gain = clamp(TARGET_PEAK / running_peak, GAIN_MIN, GAIN_MAX)`，
  攻击 ~3s、释放 ~8s（听感不突跳）。归一值 `nx = clamp(energy * gain, 0, 1)`。
- **感知曲线**：`activity = 255 * perceptual(nx)`，初用 `sqrt(nx)`（轻量、够用），
  预留 soft-knee 替换位。

落点替换现有 `H4_ACTIVITY_FULL_SCALE` 与 `activity_from_energy()`：

```
nx        = clamp(energy * gain, 0, 1)
activity  = (uint8_t)(sqrtf(nx) * 255)          // 感知压缩
floor_ok  = (energy >= K_LISTEN * noise_floor)  // 相对本底门限
```

### 3.2 候选初值表（实测回填前使用）

| 常量 | 初值 | 含义 | 来源 |
|---|---|---|---|
| `K_LISTEN` | 3.0 | 听感门限相对本底倍数 | 门限 3× 本底，避开呼吸/底噪误判 |
| `RUN_PEAK_WINDOW_MS` | 15000 | 自适应峰值跟踪窗口 | 一首歌约 3–4min，15s 够跟起承转合 |
| `GAIN_ATTACK_MS` | 3000 | gain 上升时间 | 进歌不暴冲 |
| `GAIN_RELEASE_MS` | 8000 | gain 下降时间 | 歌停不立刻塌 |
| `GAIN_MIN` | 0.5 | 最小增益（防过放大底噪） | — |
| `GAIN_MAX` | 8.0 | 最大增益（防极静房爆格） | 8× ≈ 18dB 头 |
| `TARGET_PEAK` | 0.6 | 期望归一峰值（留 40% 余量给瞬态） | 常态音乐 0.019×8≈0.15，瞬态可触 1.0 |

> 注：`nest_beat_stats_t` 已暴露 `noise_floor` 与 `smoothed_energy`，`render()` 需每 tick
> 多调一次 `nest_beat_stats()`（廉价）来喂 AGC，无新增传输/架构代价。

---

## 4. H4-4：resonance 动画

### 4.1 仪式语义（沿用 T23，纯视觉）

- （总时长 ~2.4s，分两段并行）

| 阶段 | 时长 | 中央彩蝶 | 9 白蝶 |
|---|---|---|---|
| A 升空 | 0 – 1.8s | 缩放 154→96、去饱和至白 `0xF1FAEE`、opacity 1→0.0（缓出） | 各自离栖、沿半径向外螺旋（半径 ×1.0→×1.8）、opacity 1→0.0 |
| B 复位 | 1.8 – 2.4s | 重置为静息（缩放 154、满色、opacity 1） | 复位回 §8.5.2 行星螺旋栖位（用 `nest_rhythm_layout_at(slot,0)`），opacity 回连接态 |

B 段把世界**还原到可立即重配对的静息 RHYTHM**（LISTENING），不留「已结束」死态——契合 T23「允许重新配对」。

### 5. H4-2：onset 视觉响应

`nest_beat` 已产出 `onset`（且引擎有 `MIN_ONSET_INTERVAL_MS=250` 防抖），当前**断在没消费**。
设计：把每个真 onset 变成一个短促「脉冲」。

### 5.1 脉冲定义

- 触发：消费到 `frame.onset == true`（已是去抖后）。
- 形状：攻击 ≤ 80ms 到峰值、指数衰减 ~300ms（τ≈120ms）。
- 载体：
  - **中央彩蝶**：在呼吸缩放上叠加 `×1.0→×1.12→×1.0` 的瞬态缩放（不超安全圆，154 下 +12% ≈ 17px，仍 < 85px 最远角）。
  - **9 白蝶**：沿径向向外「微震」+ opacity 闪 0.85→1.0，相位对齐（同一 onset 全群同刻），即「整群被拍点推一下」。

### 5.2 候选初值

| 常量 | 初值 | 含义 |
|---|---|---|
| `ONSET_ATTACK_MS` | 80 | 脉冲起跳 |
| `ONSET_TAU_MS` | 120 | 衰减时间常数（总可见 ~300ms） |
| `ONSET_CENTER_GAIN` | 0.12 | 中央蝶瞬态缩放幅度 |
| `ONSET_SLOT_GAIN_PX` | 6 | 白蝶径向微震像素 |

> onset 脉冲与 §6 的相位合拍脉动可叠加：onset 是「事件级」瞬态，phase 是「周期级」节律，二者相乘不冲突。

---

## 6. H4-3：BPM / phase 视觉映射

### 6.1 中央蝶呼吸跟拍

- **BEAT 态**：呼吸周期从写死 4000ms 改为向 `60000/bpm` **缓动过渡**（每 tick 周期向目标插值 10%），
  未锁拍时用 4000ms 兜底——解决「本地呼吸与远处蝴蝶不同拍」。
- **RESONANCE 态**：呼吸周期 = `60000/bpm`，与下发的 `breath_period_ms` 完全一致。

### 6.2 phase 驱动「合拍」脉动（众蝶合律的本体）

`phase`（0..1，当前拍内位置）在每拍起点（phase 回绕）产生一次**同步微脉动**：

- 整群（中央 + 9 白蝶）在同一帧获得一个 `cohesion` 系数驱动的统一缩放/亮度微增（幅度随 `confidence`）；
- `cohesion = confidence`（0..1），RESONANCE 时接近 1 → 合拍明显；BEAT 时随置信度淡入。
- 这把现有 `group_sync` 的 0/255 二值升级为连续 `cohesion`，下发字段名沿用 `group_sync`、
  值域扩为 0..255。

### 6.3 候选初值

| 常量 | 初值 | 含义 |
|---|---|---|
| `BREATH_EASE_PER_TICK` | 0.10 | 呼吸周期向 bpm 目标插值比例 |
| `BREATH_FALLBACK_MS` | 4000 | 未锁拍兜底周期 |
| `PHASE_PULSE_GAIN` | 0.08 | 合拍脉动缩放幅度（×confidence） |
| `PHASE_PULSE_MS` | 90 | 合拍脉动可见时长 |

---

## 7. 验收口径（可测试 AC）

| 编号 | 项 | 验收标准（Given/When/Then 可测） |
|---|---|---|
| AC-1 | AGC 自适应 | G：静室本底 0.0002 房 与 本底 0.002 房；W：播同一首歌；T：离开 LISTENING 的 energy 门限都相对各自本底 3× 触发，且 activity 落在 [120,240] 占比 ≥ 80% 采样（不再整段 <30 或钉 255） |
| AC-2 | 感知曲线 | G：稳态音乐 energy 扫 0.0015→0.019；W：映射 activity；T：activity 覆盖 ≥ 60% 的 0..255 范围（线性对照仅 ~25%） |
| AC-3 | onset 消费 | G：节拍器 120BPM 输入；W：看 render；T：每拍出现一次 ≤80ms 攻击的中央蝶瞬态缩放，且相邻脉冲间隔 ≥ 250ms（与引擎防抖一致） |
| AC-4 | phase 合拍 | G：稳定 133BPM；W：进入 RESONANCE；T：整群每 (60000/133)ms 出现一次同步微脉动，脉动相位差 < 1 tick |
| AC-5 | 呼吸跟拍 | G：bpm 由 0 升到 197；W：观察中央蝶呼吸；T：呼吸周期在 ≤ 3s 内跟随到 60000/bpm 的 ±10% 内 |
| AC-6 | 仪式触发 | G：HOLD 满 5s；W：松手；T：蝶群散去 + 中央蝶归白，总时长 2.0–2.6s，且**不返回 MUSIC**（仍在 RHYTHM） |
| AC-7 | 仪式可逆 | G：仪式 A 段起 1.0s 内 TAP；W：松开；T：仪式取消，回到 RESONANCE，连接态恢复 |
| AC-8 | 仪式复位 | G：仪式结束；W：静置；T：白蝶回到 §8.5.2 栖位、中央蝶满色满尺寸，可立即重配对（不需要重进页） |
| AC-9 | 无新增传输 | W：实施 H4-1~4；T：L3 `nest_world_rhythm.c` 不出现 `nest_radio_*`/`esp_now_send`/`ble_gatt*`（R1 不变） |
| AC-10 | 性能 | W：RESONANCE + 9 蝶 + 仪式；T：LVGL 任务占用 ≤ 实施前基线 +15%，BLE 不饥饿（帧率 ≥ 10fps） |

---

## 8. 依赖与风险

| 项 | 说明 | 等级 | 缓解 |
|---|---|---|---|
| 需读 `nest_beat_stats()` | AGC 要 `noise_floor`/`smoothed_energy`，render 当前只读帧 | 低 | 每 tick 多一次廉价 stats 调用，无架构改动 |
| 实测样本少 | 现仅 1 房 1 次测量（2026-10-13） | 中 | 初值标「候选」，AC-1/2 要求跨房验证后再冻结 |
| 相位对齐精度 | phase 来自 sample count，与 LVGL tick 有 jitter | 低 | AC-4 容忍 <1 tick 偏差 |
|
| 冻结权限 | 本文是设计稿，冻结回写手册 §19.2 H4 归 team-lead | — | 待验收后由 team-lead 回写 |

---

## 9. 变更与落地建议

1. 本稿不改动 `PAPILLON_Nest_V3.0_产品开发手册_FROZEN_2026-10-05.md`；待 AC-1~10 在真机跑通后，
   由 team-lead 将 §19.2 H4 四项标记为已冻结，并把 §3.2/§5.2/§6.2 的初值表作为附录收口。
2. 实施落在 `nest_world_rhythm.c` 的 H4 区块：删除 "legible not correct" 横幅、替换
   `activity_from_energy()` 为 AGC 版本、新增 `onset_pulse` / `phase_cohesion` 渲染分支、
   在 `nest_world_rhythm_hold()` 补 5s 仪式分支。
3. `nest_beat` 与 `nest_beat_stats` 契约已满足，无需改 L2。


---

> **2026-10-14 修订**：本文件原第 202–821 行为误粘贴进来的旧版 RHYTHM 产品定义全文
>（V2.1，§5.1–§5.14），与本文的 H4 视觉参数主题无关且已被产品侧的 V2.2 取代。
> 该段已抽出并归档到 `ARCHIVE/RHYTHM_experience_map_v2.1_superseded_2026-10-13.md`，
> 归档记录见 `ARCHIVE_LOG_2026-10-14.md`。
>
> **RHYTHM 现行产品定义与开发规格以 `T29_RHYTHM_开发规格_V3.1_2026-10-14.md` 为准**；
> 本文只保留 H4 四项视觉参数的设计与初值，其角色命名仍需按 T29 §2 的三角色定义重新对位。

## 10. 附录：H4 候选常量总表（实施前回填用）

| 符号 | 初值 | 归属项 |
|---|---|---|
| `K_LISTEN` | 3.0 | H4-1 听感门限 |
| `RUN_PEAK_WINDOW_MS` | 15000 | H4-1 AGC 窗口 |
| `GAIN_ATTACK_MS` / `GAIN_RELEASE_MS` | 3000 / 8000 | H4-1 AGC 时间 |
| `GAIN_MIN` / `GAIN_MAX` | 0.5 / 8.0 | H4-1 AGC 限幅 |
| `TARGET_PEAK` | 0.6 | H4-1 AGC 目标 |
| `ONSET_ATTACK_MS` / `ONSET_TAU_MS` | 80 / 120 | H4-2 |
| `ONSET_CENTER_GAIN` / `ONSET_SLOT_GAIN_PX` | 0.12 / 6 | H4-2 |
| `BREATH_EASE_PER_TICK` | 0.10 | H4-3 |
| `BREATH_FALLBACK_MS` | 4000 | H4-3 |
| `PHASE_PULSE_GAIN` / `PHASE_PULSE_MS` | 0.08 / 90 | H4-3 |
| 仪式总时长 | ~2.4s（A 1.8s + B 0.6s） | H4-4 |
| 仪式可逆窗 | A 段前 1.0s | H4-4 |
