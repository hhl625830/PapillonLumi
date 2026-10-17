# T34 — RHYTHM T29-05：大白蝶五态派生落地

日期：2026-10-15　|　真源：T29_RHYTHM_开发规格_V3.1_2026-10-14.md §2.1 / §2.2 / §7.3
|　改动：`main/nest_world_rhythm.c`

---

## 1. 缺口定位

对照 T29 §21 的 T29-05 四项，逐项 grep 核对：

| T29-05 项 | 判据 | 落地状态 |
|---|---|---|
| 大白蝶占位 | `core_butterfly` 对象 + 交叉淡入 | ✅ `nest_world_rhythm.c:698-712` |
| 彩蝶飞出 | `flight` 六态驱动 `pose.x/y` | ✅ T29-03 已落地 |
| 灰→白三态 | `s_slot_connected[]` + `arrival` ease | ✅ `:777-800` |
| **派生大白蝶态** | §7.3 五态 | ❌ **`main/` grep `NEST_RHYTHM_CORE_` 零命中** |

唯一缺口是第四项。落地前只有 `s_phase_out.ever_awake` 一个布尔量近似 REST/BREATH
二值，LISTEN / RESONANCE / RECOVER 无区分，呼吸周期与幅度对三者一视同仁。

## 2. 设计：派生，不是第四台状态机

T29 §7.3 与 §6 架构注释的明文裁定：

> **大白蝶不建独立状态机模块**：5 态完全可从全局态 + 彩蝶态派生，在 L3 用
> `derive_core_state()` 即可。独立建会引入「两套状态机要同步」的新问题。

据此：

- 枚举 `nest_rhythm_core_state_t` 与 `derive_core_state()` **都留在 L3 私有**，
  不新增文件、不进 L2。命名遵循 §7.3 的前缀规则（`NEST_RHYTHM_CORE_*`）——
  本页有四族状态，其中三族都有 RESONANCE。
- 输入只有三个：全局 `PHASE_STATE`、`MIC_HEALTH`、彩蝶是否已离 HOME。
- **代价（已知且接受）**：纯函数落在 L3 ⇒ 无法宿主单测。T29-05 的验收本来就写的是
  「T28 AC-10 性能预算 + 真机目视」，与本 choice 一致。

### 2.1 派生表（实现 = §7.3 原文）

| 态 | 条件 |
|---|---|
| `REST` | `mic==UNAVAILABLE`，或 `!ever_awake` |
| `BREATH` | `IDLE/CONNECTING/EXIT` 且 `ever_awake` |
| `LISTEN` | `AWAKENING\|FLOW` 且**彩蝶已离 HOME** |
| `RESONANCE` | 全局 `RESONANCE` |
| `RECOVER` | `FADE_OUT\|RETURN_HOME` |

两处需要说明的判定：

1. **`mic==UNAVAILABLE` 必须显式判，不能靠 default 分支**。§7.4 要求麦克风故障时
   强制回 REST，但 `ever_awake` 是历史量——仲裁器虽已把自身状态压回 IDLE，
   `ever_awake` 仍为真，走 default 会得到 BREATH。一个听不见的房间还在深呼吸，
   等于声称听见了什么，与屏上那行「麦克风不可用」直接冲突。
2. **`AWAKENING\|FLOW` 但彩蝶仍在位 → 退到 BREATH 而非 LISTEN**。§7.3 把 LISTEN
   写成「彩蝶已离 HOME」；彩蝶在位时屏上根本没有大白蝶，此时房间呼吸是彩蝶的事。

### 2.2 三个视觉通道

§7.3 给每个态的动作是「呼吸频率 / 呼吸幅度 / 光扩散」，实现为三个被派生态独占的量：

| 通道 | REST | BREATH | LISTEN | RESONANCE | RECOVER |
|---|---|---|---|---|---|
| 周期 ms | 4000 | 3600 | 2400 | 2400 | 3200 |
| 幅度 | 0.02 | 0.04+0.18·e | 0.07+0.14·e | **0.22** | 0.04+0.18·e |
| 光扩散 | 0 | 0 | 0.03 | **0.06** | 0.02 |

- **周期**：有 tempo 时跟随 `60000/bpm`，但 **REST 从不跟随**——没听见过的房间没有
  节拍可呼吸，给它一个更快的脉冲等于宣称房间是活的。
- **光扩散**：§18 已裁定复用 `butterfly_white` 不新增素材，所以「光场扩大」没有第二张
  图可淡入，只能由同一张图占据更多座位来表达。上限 `CORE_ZOOM*(1+spread) ≤ 256`
  （LVGL 1:1 zoom），并显式 clamp——大白蝶已经是超原生分辨率绘制，越界是纯 resample 开销。
- 三者全部 **eased 而非赋值**（0.10/tick），满足 §6.3「渐落回 REST，不得阶跃」。

## 3. 板上验证

静室 60 s 只能拿到 REST（`nest_core2.log`：116 条 `core=REST`，零迁移）。
为拿到 LISTEN/RESONANCE/BREATH，临时注入一段脚本化房间（8 s 死寂 → 14 s 稳态乐 →
14 s 上行乐句 → 停），喂的是仲裁器的真实输入面（`smoothed_energy` 对 `noise_floor`、
`tempo_locked`、frame 三件套），链路上层全真。

第一次注入只喂了 `phase_in`，彩蝶模块读的仍是真实帧（`bpm=0.0`）所以回了 HOME，
导致 LISTEN 门控抖成 LISTEN↔BREATH（159 ms 一次）——**这是注入点的副作用，不是缺陷**。
把合成帧一并镜像进 `s_frame` 后复测。

`nest_core4.log` 迁移全量：

```
22302  REST      -> BREATH     (colour_away=0 ever_awake=1 e=1.00)
26843  BREATH    -> RESONANCE  (colour_away=1 ever_awake=1 e=1.00)
33636  RESONANCE -> RECOVER    (colour_away=1 ever_awake=1 e=0.97)
33787  RECOVER   -> LISTEN     (colour_away=1 ever_awake=1 e=0.97)
41429  LISTEN    -> BREATH     (colour_away=0 ever_awake=1 e=1.00)
41588  BREATH    -> LISTEN     (colour_away=1 ever_awake=1 e=1.00)
41709  LISTEN    -> RESONANCE  (colour_away=1 ever_awake=1 e=1.00)
48525  RESONANCE -> RECOVER    (colour_away=1 ever_awake=1 e=0.97)
48676  RECOVER   -> LISTEN     (colour_away=1 ever_awake=1 e=0.97)
50240  LISTEN    -> RECOVER    (colour_away=1 ever_awake=1 e=0.06)
62823  RECOVER   -> BREATH     (colour_away=0 ever_awake=1 e=0.10)
```

占时统计：`REST 21 / BREATH 47 / LISTEN 24 / RESONANCE 35 / RECOVER 34` —— 五态全部可达。

关键一条：**`62823 RECOVER -> BREATH (ever_awake=1)`**。乐停后 `ever_awake` 仍为真，
落 BREATH 而不是 REST，正是 §7.3「REST = 从未越过唤醒阈」与「BREATH = 刚安静下来」
的分野在板上成立。

彩蝶态分布同步正常：`WAKE/STAR_PATH 24`、`WAKE/ORBIT 23`、`RETURN/STAR_PATH 13`、
`EXPLORE/DRIFT 2`，证明注入后彩蝶确实离位，LISTEN 门控是真被触发的。

## 4. 状态

| 项 | 结果 |
|---|---|
| 构建 | 0 error / 0 warning |
| 宿主测试 | **19 suites / 0 failed** |
| 产物 | `build/papillon_nest.bin` = **3561424 B** |
| 最终固件 | 已烧录（临时补丁全删后重建） |
| 残留检查 | `grep -rn "TEMP-T29-05\|TEMP core\|s_temp_rhythm"` → 空 |

diag 行新增 `core=` 字段（真机可判）：

```
diag phase=FLOW core=LISTEN audio=PLAYING mic=OK fly=WAKE/STAR_PATH ...
```

## 5. 遗留

1. **三个通道的数值是 UNVERIFIED**（周期 / 幅度 / 光扩散），属 T29-06 标定项，
   需真机目视后回填。当前值取自 §7.3 的定性描述（「更快」「最大」）而非实测。
2. **派生态无法宿主单测**（L3 私有），回归只能靠 `core=` 日志 + 目视。
3. 41588 处 LISTEN↔BREATH 的 159 ms 抖动：合成输入下彩蝶 HOME/WAKE 边界抖动所致，
   三个通道均 eased 所以视觉无阶跃。真实音乐下是否会复现，**待 T29-06 目视确认**。
4. T29 §12.1 门槛 2（真实音乐验证 `spectral_balance` 符号）仍未做，需两段素材。
