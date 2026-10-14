# T30 — RHYTHM V3.1 / 生命轨道 / Butterfly Flight Language V1.0 / Animation State Machine V1.0 架构影响评估

> 作者：高见远（架构师） · 2026-10-14 · **Rev.5**
> 性质：**只读核查 + 架构影响评估**。本文不修改任何代码、不改手册、不动 `docs/PLAN/` 下其他文件。
>
> **前提演进**
> - Rev.1：中央 = 「大白蝶常驻 + 独立彩蝶」。
> - **Rev.2（team-lead 下发）**：中央**默认是「大彩蝶」**；大白蝶是**大彩蝶飞出后的占位者**，不是常驻本体。
> - **Rev.3**：纳入 **Animation State Machine V1.0**（四套状态机 + 音乐两层），追加模块划分映射、完整频谱方案定论。
> - **Rev.4**：产品经理（T29）已答复我提的 4 处缺口并给出 4 项裁定，本文同步回写；并回答 T29 §6.1 抛给架构侧的 **W-3（`group_sync` 通道是否更名）**。
> - **Rev.5（本轮）**：team-lead 拍板 **§10-M（白蝶也要「复入继续」）** 并确认其余三项；**§10-B 用参数扫描实证求解**（新增 §4.5：校准过的包络模型 + 具体建议值）。
>
> **协作状态**：software-product-manager 已 aborted，T29 主文档与交互章节由 team-lead 接管。本文后续缺口直接对 team-lead。
>
> 事实源优先级按 AGENTS.md §2：**真机实测 > 原理图/BOM > 手册 > 决策记录 T*.md > AGENTS.md > 代码 > README > 归档**。
> 本文所有行号均为**本次亲读**所得（2026-10-14）。行号会漂移，复用前请复核。
>
> 相关文档：`docs/PLAN/T29_rhythm_experience_map_v2.2_2026-10-14.md`（产品条款级附录，含 M-A1…M-A13 补丁包与开放项 Q-1…Q-13）、
> `docs/PLAN/T29_RHYTHM_开发规格_V3.1_2026-10-14.md`、`ARCHIVE/T29_experience_map_draft_absorbed_2026-10-14.md`（V3.1 叙述主文档，含 §7 音频智能边界 / §8 软件架构）。

---

## 0.0 Rev.5 —— 裁定回写与待拍板状态

> **协作状态变更**：software-product-manager 已 aborted（T29 主文档与交互章节由 team-lead 接管）。本文后续缺口直接对 team-lead。
> Rev.5 变更：① team-lead 拍板 **§10-M 白蝶也要「复入继续」**；② 确认 W-3 / `MIC_HEALTH` 归 L2 / 其余三项；③ **§10-B 用参数扫描实证求解**（新增 §4.5）。

| 项 | 状态 | 裁定内容 | 本文同步位置 |
| --- | --- | --- | --- |
| **§10-A** 长期轨道变化 | ✅ **已关闭**（team-lead 确认） | **按槽错相位**（不整群同向）。理由：贴合「像星空开始苏醒」意象 + 零手册冲突 + 不用改造相干性测试。**径向份额见 §10-B 的联合求解** | §4.1b 改写为已定案；§4.5 给出径向预算 |
| **§10-M** 白蝶是否也「复入继续」 | ✅ **已关闭**（team-lead 拍板） | **要**。连带：`s_layout_origin_ms` 改为首次进入设定一次、跨页保持；白蝶走快照/恢复（与彩蝶同源）；AGC / `s_noise_floor` / `s_breath_phase` 跨页保持；不加「房间变更重置」触发；`s_ritual_active` 随 HOLD 取消清理 | §6.1 |
| **§10-B** 行程 / 扇区 | ✅ **已给出建议值**（team-lead 给方向，本文实证求解） | 见 §4.5：**A=6° 不动 / R_short=±8px 不动 / L_season=±3px 新增 / Rtot=11**；扇区升级为「每槽扇区盒」。**零手册改动、47,233 条断言一条不用改** | §4.5（新增整节） |
| **§10-E** 群体同步增强 | ✅ **已关闭** | **走呼吸 / 亮度维度**；**位移维度 `k_sync = 0`**（不改手册 §8.5.2 ⑧，不改相干性测试）。验收写**幅度**（行程 ≤40 px、留在自身扇区）而非相干性 | §4.1 改用 T29 的 `φ_i` 公式并给出两维度拆分 |
| **§10-I** 旧 `EXIT` | ✅ **已关闭** | **`EXIT` 单独保留**，不并入 `RETURN_HOME`。离页**不触发归位**，改为**冻结**彩蝶当前位置与速度；复入时：立即有音乐 ⇒ 从冻结态继续；静默 ≥ `T_quiet` ⇒ 走 `RETURN` 自然收敛。由 SM-0，`EXIT` 期间禁止三套下层状态机各自判断归位 | §6.2 改写 |
| **§10-J** `MIC_UNAVAILABLE` | ✅ **已关闭**（主档） | 采纳**正交位** `MIC_HEALTH`；**先做 OK / UNAVAILABLE 两档**。`DEGRADED` 为 PM 新增建议档（Q-13），**不阻塞开工** | §6.2 改写 |
| **§10-K** `REST` vs `BREATH` | ✅ **已关闭** | 采纳本文提案；**`T_quiet = 30 s`**（UNVERIFIED）；呼吸幅度**必须缓降不得跳变**；**`REST` 不得表现为关机/死屏**（须仍有可辨的最低呼吸） | §6.3 改写 |
| **§10-C** 飞行高度 | ⏳ **仍开放** | PM 列为 **Q-5**，指向本文 §10.3 建议；阻塞 T30-03 的输出定义 | §10.3 保留 |
| **§10-G** 大白蝶资产 | ⏳ **仍开放** | PM 列为 **Q-1**，待产品负责人拍板 | §10.1 保留 |
| **§10-H** 拖尾 | ⏳ **仍开放** | PM 列为 **Q-11** | §10.1 保留 |
| **§10-Q-13** `DEGRADED` 档 | ⏳ **新增开放项** | 是否采纳中间档，影响异常呈现策略 | §6.2 记录 |
| **W-3** `group_sync` 通道 | ✅ **本文答复** | **不更名**，语义改为承载 `k_sync`；且 **255 映射 `k_sync_max` 而非 1.0**（由编码保证「永不到完全对齐」） | **§4.2 新增** |

**⚠️ 口径冲突已消解**：PM 指出本文若引用了早前的 `k_pull·wrap(φ_beat − φ_i)` 写法需改为 T29 的 `φ_i = φ_base(t) + (1 − k_sync)·θ_i`。
核实：本文 Rev.3 用的是 **κ 定量模型**（`coherence(κ) = sqrt(κ² + (1−κ)²/9)`），**未使用** `k_pull·wrap(...)` 写法。为使两份文档口径完全一致，§4.1 已改用 T29 的 `φ_i` 公式，并把 κ 模型作为**该公式的相干性后果推导**保留（两者等价：`k_sync` 即 κ）。

---

## 0. 结论速览

| 项 | 结论 |
| --- | --- |
| **中央蝶现状** | `nest_world_rhythm.c:837-844` 已经是**大彩蝶**（`butterfly_color`，`lv_obj_center()` 定 180,180，scale 154 / 120px，从不旋转）。注释 `:45` 原文 `One colour butterfly in the centre - the room, the thing that is listening`。**与产品最新定版一致** |
| **改造性质** | 不是「换掉中央蝶」，而是「让中央彩蝶**能飞出**」+「新增 1 只大白蝶占位对象」 |
| **大白蝶对象** | **当前不存在**（`rhythm_ui_t` 只有 `center_butterfly` + `slots[9]`）。**推荐新增独立对象，不推荐换图**——「飞出」是连续过程，两只必须同时可见 |
| **灰→白两态** | **已支持**：`SLOT_IDLE_OPA 82`（`:143`，≈0.32）+ 去饱和（`:679`） |
| **⑤ 飞入动效** | **不存在**。全 `main/` grep `飞入|900 ms` 零命中；`create()` 直接 `place_butterfly(img, i, 0U)`（`:861`） |
| **⭐ MIC_UNAVAILABLE** | **不是新缺口，是历史欠账**：全 `main/` grep `MIC_UNAVAILABLE|mic_unavailable|mic_available` **零命中**，FROZEN §8.6 里的这个态**在固件里从未实现过** |
| **⭐ 五套状态机** | 建议 **1 个仲裁者 + 4 个执行者**：全局 RHYTHM_STATE 是**唯一仲裁者**，彩蝶/大白蝶/白蝶群三套是**纯执行者**（只读全局态 + 自己的输入）。**不要做成平级各自跑**（会不一致） |
| **⭐ BREATH vs REST** | 定义缺口成立。建议 REST = **从未检测到能量**（死寂），BREATH = **有过能量但当前低于唤醒阈**（安静但有生命）。见 §6.3 |
| **⭐ 完整 FFT** | **一句话：不做完整 FFT；用「3 频带 IIR + 频谱质心（Goertzel 或短点 FFT）」的混合方案即可满足产品需求，成本 <1% CPU、零新依赖、不改帧契约。** 见 §8.1 |
| **Q5 / A1 相干性** | **Natural Phase Offset 不击穿 0.27**（它是反同步机制）；**「高潮相位向 0 收敛」会击穿**。收敛系数 κ ≤ 0.25 是硬上限（相干性 0.36 < 测试阈值 0.5，但破 0.27） |
| **最严重冲突** | 「轨道长期变化受日期/季节影响」的**整群径向呼吸**，且现有相干性测试对它**完全盲**（§4.1） |
| **共享模型** | **不存在**。COSMOS **没有** `nest_world_cosmos.*`，九行星是 `nest_ui.c` 私有实现（`:229` + `:1265-1268` 创建时定位一次）。**建议 V1 不打通三页** |
| **季节输入** | **已有现成能力**：`nest_season.h:77` `nest_season_state_at()`，`:64` 有 **`spread`**（0..255）。但它是 L2，L1 不能调 → **由 L3 注入** |
| **⭐ W-3（`group_sync` 通道）** | **不更名**（AGENTS §9 禁止改 `butterfly_response_t` 字段契约；`group_sync` 本就是这个语义）。但 **255 必须映射 `k_sync_max`（0.3~0.5）而非 1.0** —— 把「永不到完全对齐」写进编码而非留给调用方自律（§4.2） |
| **⭐ §10-I 冻结引出的冲突** | PM 裁定「复入继续当前空间」，但 `nest_world_rhythm.c:892` 的 `s_layout_origin_ms` 与 `:880-889` 的 H4 运行时**现在每次进页都重置**（`:890-891` 注释明示「每次进房从手册画的位置开始」）→ **直接冲突**，已新增 §10-M 并计入 T30-01/03（§6.1） |

---

## 1. 代码侧事实核查

### 1.1 中央蝶：已是大彩蝶 ✓

```c
// nest_world_rhythm.c:837-844
s_ui.center_butterfly = lv_image_create(parent);
lv_image_set_src(s_ui.center_butterfly, &butterfly_color);   // 彩色
lv_image_set_scale(s_ui.center_butterfly, CENTER_ZOOM);      // 154 (:65)
lv_obj_set_size(s_ui.center_butterfly, CENTER_SIZE_PX, CENTER_SIZE_PX);  // 120 (:66)
/* Rotation is a pivot problem on an image, so the tilt is left at zero ... */
lv_obj_center(s_ui.center_butterfly);                        // => (180,180)
lv_obj_set_style_img_opa(s_ui.center_butterfly, LV_OPA_COVER, 0);
```

- 注释 `:45`：`One colour butterfly in the centre - the room, the thing that is listening`。
- **从不旋转**（`:841-842`）；每帧只 `lv_image_set_scale()`（`:641`）—— **位置从不改变**。
- `CENTER_ZOOM 154` / `CENTER_SIZE_PX 120`（`:65-66`）；`SLOT_ZOOM 64` / `SLOT_SIZE_PX 32`（`:69-70`）。
- `SLOT_IDLE_OPA 82`（`:143`）= 82/255 ≈ 0.32，对应 FROZEN §8.5.2 ⑥ 的 0.28；去饱和在 `:679`。

### 1.2 ⚠️ 对 team-lead 事实的一处**修正**：「已非九宫格」不成立

team-lead 引用 `nest_world_rhythm.c:57` 注释 `no even ring, no grid, no nine fixed slots` 推断「已非九宫格」。行号属实（`:57-59`），但**结论要修正**：

- 该注释引用 **§5.3**，语境是「**不采用九宫格 / 圆形菜单 / 九个固定按钮**这种 **UI 控件语言**」，不是说位置不固定。
- **代码实际就是九个固定基准位**：`nest_rhythm_layout.c:16-33` 的 `s_slots[9]` 是编译期常量表（角度 -93°…228°、半径 110.0…130.0），其上只叠加 ±6°/±8px 小漂移。
- FROZEN §8.5.2 ②（`手册:1442-1454`）**明确列出了这 9 组基准坐标**。

→ 这处注释**滞后**（与同文件 `:103-108` 的 Row ⑧ 注释、与手册 §8.5.2 ② 都不一致），在 §10 登记为文档待同步项。
→ **影响**：V2.2 的「无固定位置 / 动态生命轨道」是**真改动**（要拆掉固定基准表），不是顺应现状。按「已非九宫格」理解会**低估 T30-01 代价**。

### 1.3 白蝶与节拍路径

- `:849-864` 创建 9 只 `butterfly_white`（scale 64 / 32px），`lv_img_set_angle(s_roost_tilt[i])`（`:91-101`）**创建时定一次**。
- 位置在 `render()` 的 `:586-591` 用 `drift_ms = now - s_layout_origin_ms` 调 `nest_rhythm_layout_at()` 后 `place_butterfly()`（`:113-136`）。`s_layout_origin_ms` 每次进页重置（`:892`）。
- `tick_cb`（`:764-780`）= `pull_beat() → consume_frame() → update_beat_stats() → advance_states() → render() → push_response() → note_rhythm_diag()`。
- `pull_beat()`（`:720-732`）用 `nest_beat_pop()` 排空队列，取最新帧；`nest_world_rhythm_set_frame()`（`:1052`）保持公开（供手机侧注入，`:710-712`）。
- PCM 入口：`nest_audio_source.c:72` `nest_beat_push_pcm(mono, frames)`。

### 1.4 帧契约（Beat）

`nest_beat.h:67-75` = `{seq(68), timestamp_ms(69), energy(70), onset(71), bpm(72), confidence(73), phase(74)}` —— **7 个字段**。
`nest_beat_stats_t`（`:198-208`）9 个字段，含 **`tempo_locked`(204)**。
**Frequency 不存在**（全模块 grep `freq|spectrum|band|fft` 只命中 `nest_beat.c:21,23` 的否定式描述）。

### 1.5 ⭐ `MIC_UNAVAILABLE`：历史欠账，不是新缺口

```
grep -rn "MIC_UNAVAILABLE|mic_unavailable|mic_available" main/*.c main/*.h   →  零命中
grep -n  "s_state = NEST_RHYTHM_STATE" main/nest_world_rhythm.c              →  仅 :275 一处初始化
```

- FROZEN §8.6（`手册:1491`）写了 `MIC_UNAVAILABLE` 态（麦克风失败 → 关闭采集 + 显示「麦克风不可用」+ 提供重试）。
- **`nest_world_rhythm.h:70-76` 的枚举只有 5 个值，不含它**；代码里也没有任何等价实现。

→ **这个态在固件里从未实现过。** 产品新状态机里没有它，严格说**不是回归**，而是「新旧两边都没实现」。
→ 但它**必须补**，因为 T26 之后麦克风链路已经实测通（`AGENTS.md:69-74`），RHYTHM 是唯一消费它的页面，失败路径缺失会直接表现为「进 RHYTHM 后一片死寂且无任何提示」。详见 §6.2。

### 1.6 COSMOS / NATURE 的真实实现

| 页 | 实现 |
| --- | --- |
| **COSMOS** | **没有 `nest_world_cosmos.c/.h`**（已 `ls` 核实）。在 **`nest_ui.c`** 里直接构建：`pages[NEST_PAGE_COSMOS]`（`:1111`）、轨道环（`:1250`）、太阳（`:1253`）、九行星（`:1265-1271`）。布局 = `nest_ui.c:229` 私有表 `s_planet_radii[] = {54,68,82,96,112,126,140,138,140}` + 角度 `i/9·2π - π/2`（`:1949`、`:1265-1266` 同一公式）。**创建时 `lv_obj_align` 定位一次**（`:1268`），之后只改 zoom/alpha（`:1018-1026`）→ **完全静态** |
| **NATURE** | 有 `nest_world_nature.c/.h`（AGENTS.md §9 称其为「世界层范本，照它写新世界」） |
| **页面枚举** | `nest_page_state.h:22-27`：TIME=0 / COSMOS / NATURE / MUSIC / RHYTHM / COUNT |

### 1.7 季节输入：已有现成纯算法

`main/nest_season.h`：
- `:77` `bool nest_season_state_at(time_t utc_seconds, nest_season_state_t *out);` —— **纯函数**，只 include C 标准库（`:19-21`），可宿主单测（`scripts/test_nest_season.c`）。
- `nest_season_state_t`（`:51-68`）含 **`spread`(64)**、`density`(62)、`stillness`(63)、`activity`(61)、`growth`(60)，以及 `bool valid`(67)。
- **`spread` 正好是「展开 / 收拢」语义** → 直接驱动「春季展开、冬季收拢」。
- ⚠️ AGENTS.md §3 把 `nest_season` 归 **L2 SERVICE**；`nest_rhythm_layout` 是 **L1** → **L1 不得调用 L2**，须由 **L3 注入**。

### 1.8 最接近「共享模型」的既有东西

`main/nest_device_store.h`（**L1 DOMAIN**）：
- `nest_device_t`（`:52-71`）含 `slot`(54)、`addr`(55)、`mac_suffix`(57)、`nest_device_state_t state`(59)、`nest_papillon_status_t status`(69)。
- `nest_device_state_t`（`:43-50`）：EMPTY / DISCOVERED / CONNECTING / CONNECTED / READY / DISCONNECTED。

→ **已有 Butterfly ID + slot + Connection State**；**缺 Position / Orbit / Life Phase**。

### 1.9 会冲突的宿主测试断言

scripts 下与 rhythm 相关的只有 `test_nest_rhythm_layout.c`（`run_host_tests.sh:33`）：

| 行 | 断言 | 冲突 |
| --- | --- | --- |
| `:40-50` + `:67-107` | 9 组**固定坐标**，包络中心必须落在其 ±5 px 内 | **冲突（最硬）** |
| `:124-126` | 每槽 x 行程 **≥8 且 ≤40 px** | **冲突** |
| `:162` | 相干性 **< 0.5**（FROZEN 记的 0.27 是实测记录，非测试阈值） | **冲突** |
| `:226-240` | 间距 ≥32（且要求 ≥40 留余量）、最远角 ≤168、距心 ≥95 | **冲突** |
| `:246-310` | 24 h 后仍在包络内、40 ms 跳变 ≤4 px | **冲突** |

**没有任何测试断言「中央是彩蝶」** —— `main/` 下不存在对 `nest_world_rhythm.c` 的宿主测试（依赖 LVGL+IDF 编译不了）。中央相关改动**只能靠真机目视**验收。

---

## 2. 修正前提后的重估（Q6 / Q4）

### 2.1 Q6 重估：中央蝶改造的**真实代价**

**现状已经对的部分（不用改）**

| 产品要求 | 现状 | 代价 |
| --- | --- | --- |
| 中央是大彩蝶 | `:837-844` 已是 | **0** |
| 周围九只小灰蝶（未连接） | `:849-864` + `SLOT_IDLE_OPA 82`(`:143`) + 去饱和(`:679`) | **0** |
| 灰蝶 → 小白蝶 | render 已有连接态分支（`:679` 附近） | **0** |
| 彩蝶在中央安静呼吸 | `:635-641` scale 呼吸 | **0** |

**要新增的部分**

| # | 新增项 | 代价 |
| --- | --- | --- |
| 1 | 中央彩蝶**可位移**（现只改 scale，要也改 `translate_x/y`） | 低（复用 `place_butterfly()` / `nest_ui.c:665-672`） |
| 2 | 中央彩蝶**飞行轨迹** | 中（L1 `nest_rhythm_flight`） |
| 3 | **新增 1 只大白蝶对象**占位 | 低（1 个 `lv_image`） |
| 4 | ⑤ **900 ms 飞入动效** | 中（**当前完全不存在**，纯新增） |
| 5 | 大白蝶 ↔ 彩蝶**让位/归位**衔接 | 低 |

**「复用同一对象换图」vs「新增独立对象」—— 推荐新增独立对象**

| | 换图（`lv_image_set_src`） | **新增独立对象（推荐）** |
| --- | --- | --- |
| 「飞出」过程 | **做不到**：飞出是连续过程，中央不能空着，两只必须**同时可见** | 支持 |
| self-size 副作用 | `:72-80` 明示 `lv_image` 的 self-size 回调报**源尺寸**；换源后必须重新 `lv_obj_set_size()`，且换源瞬间一次全量 invalidate | 无 |
| 稳态开销 | 1 个对象 | 2 个对象，不用的那个用 `LV_OBJ_FLAG_HIDDEN` 关掉 |

**大白蝶可见性 = 一条二值派生，不需要独立状态机**：`大白蝶可见 ⇔ 彩蝶不在 HOME 位`

**帧重绘面积重估**

| 状态 | 对象 | 每帧动作 | 面积 |
| --- | --- | --- | --- |
| **无音乐（默认，最常见）** | 彩蝶 120² 静态 + 9 白蝶 32² | scale / translate | 14,400 + 9,216 = **23,600 px** |
| | 大白蝶 HIDDEN | — | 0 |
| **有音乐（彩蝶飞行中）** | 大白蝶 96~112² 静态 | scale（原位） | ≈ 10,000~12,500 px |
| | 彩蝶 96² 飞行 | translate（旧位+新位） | 2 × 9,216 = 18,432 px |
| | 9 白蝶 | 同现状 | 9,216 px |
| | **合计** | | **≈ 37,600~40,100 px（+59%~70%）** |

对比 Rev.1 的 +78% → **降到 +59%~70%**（大白蝶是静止的，只原位重绘，不像飞行对象要 invalidate 两块区域）。

**仍然击穿 T28 AC-10 的「≤基线 +15%」**（`T28:175`）。四条缓解措施（必须）：
1. **飞行彩蝶禁止每帧改角度**（旋转重采样是软件渲染最贵的一项；与 `:841-842` 一致）；
2. **缩小到 64~80 px**：72² × 2 = 10,368 → 总量 ≈ 32,200 px（**+36%**）；
3. **必须 `lv_obj_set_size()` pin 尺寸**（`:72-80`：不 pin 实测掉到 7.5 fps）；
4. **80 ms tick 下飞行必卡顿** → **tick 拆分**：保留 80 ms 语义 tick（消费 beat 帧、推进状态机、算目标点），新增 ~33 ms 插值 tick **只对彩蝶做位置插值**。[UNVERIFIED；`:242-248` 已证明 40 ms 全量 tick 会饿死 BLE]

**拖尾**：推荐 **12 个 6 px 淡出圆点**（每帧只改最老 1 个 → 72 px 重绘、~1.2 KB）。**禁止 `lv_line`（整条线包围盒 invalidate，可能覆盖半屏）与 `lv_canvas`（360×360 ARGB8888 = 518 KB + 每帧 blend）**。

### 2.2 Q4 重估：HOME 态彩蝶**在中央**

（本轮已被 Animation State Machine V1.0 取代，见 §6；此处保留 Rev.2 结论备查。）

| §8.6 页面态 | 彩蝶 | 大白蝶 | 触发 |
| --- | --- | --- | --- |
| `IDLE`/`LISTENING`（无音乐） | **`HOME`（在中央）** | HIDDEN | 默认 |
| `LISTENING → BEAT` 首次确认 | `AWAKE`（2~5 s） | **显现占位** | `confidence ≥ 阈值` + energy 越过 AGC 门限（`:183-186` 已有 `K_LISTEN 3.0`） |
| `BEAT` | `EXPLORE` | 显示 | — |
| `RESONANCE` | `RESONANCE` | 显示 | 同名不同对象，代码强制加前缀 |
| 静默 / `EXIT` | `RETURN → HOME` | 归位后 HIDDEN | 静默 N 秒 [UNVERIFIED] |
| `MIC_UNAVAILABLE` | 保持 `HOME` | HIDDEN | **当前未实现**，见 §1.5 |

---

## 3. Flight Language V1.0

### 3.1 Q1 — Frequency（按已拍板：V1 用方案 c，只用 Energy + Beat）

**落地代价**：取消 T30-02（L2 分频带）整个任务；`nest_rhythm_flight_input_t` 保留 `band_*` 字段恒填 -1，将来接入不改签名。四类轨迹中 **C 星轨的「频率变化→方向」在 V1 无法驱动**，「低频厚重/高频轻盈」整条映射落空 —— 已反馈产品。

**完整频谱方案的真实代价见 §8.1（本轮新定论）。**

### 3.2 Q2 — 基于 `energy` + `bpm` + `confidence` 的可测判定规则

**可用**：`energy`(70)、`bpm`(72)、`confidence`(73)、`onset`(71)、`phase`(74)、`tempo_locked`(204)。
**不可用**：`band_*`（V1 恒不可用）。

| 目标轨迹 | 判定规则 | UNVERIFIED |
| --- | --- | --- |
| **A 环绕 Orbit** | `tempo_locked` **且** `confidence ≥ C_hi` **且** `energy01 ∈ [E_lo, E_mid)` | `C_hi`（建议 0.6）、`E_lo/E_mid` |
| **C 星轨 Orbit Path** | `tempo_locked` **且** `confidence ≥ C_hi` **且** `bpm ∈ [B_slow_lo, B_slow_hi]` | `B_slow_lo/hi`（建议 40~90 BPM） |
| **B 漂浮 Drift** | `!tempo_locked` **或** `confidence < C_lo` | `C_lo`（建议 0.4） |
| **D 螺旋 Spiral**（仅高潮） | `energy01 ≥ E_peak` **且** `confidence ≥ C_hi`，持续 `T_sustain` | `E_peak`（建议 0.75）、`T_sustain` |

**三条必须写进验收口径的工程约束（产品定义里没有，缺了会不成立）**
1. **滞回**：A/C 与 B 的进出用**不同**阈值（`C_hi` 进 / `C_lo` 出）。
2. **最小驻留时间 8~15 s** [UNVERIFIED]。否则 A/B/C 秒级抖动 → "抽搐"。
3. **优先级仲裁**：D 最高优先级，可打断 A/B/C；但 D 结束**必须走 RETURN**。

### 3.3 Q3 — 轨迹算法归属 L1（签名设计）

**归属 L1 `nest_rhythm_flight`**。理由：AGENTS.md §9 明确 L1 是纯算法层；`nest_rhythm_layout.h:6-10` 的教训注释已写死「一份几何规则存在两个文件 = 只在其中一个被遵守」；轨迹是**最需要反复调参**的部分，必须能宿主单测扫参数空间。

```c
/* main/nest_rhythm_flight.h — L1 纯算法，只依赖 C 标准库 */

typedef enum {
    NEST_RHYTHM_FLIGHT_HOME = 0,   /* 在中央主位，安静呼吸 */
    NEST_RHYTHM_FLIGHT_WAKE,       /* 展翼、离开主位，2~5 s */
    NEST_RHYTHM_FLIGHT_EXPLORE,    /* 按选定轨迹飞行 */
    NEST_RHYTHM_FLIGHT_DANCE,      /* Rhythm Flight（不是舞蹈）：轨迹变化/翅膀响应/空间穿越 */
    NEST_RHYTHM_FLIGHT_PEAK,       /* 最大范围；禁止高频闪烁、快速乱飞 */
    NEST_RHYTHM_FLIGHT_RETURN,     /* 轨迹缩小 -> 速度下降 -> 回主位 */
} nest_rhythm_flight_state_t;

typedef enum {
    NEST_RHYTHM_PATH_ORBIT = 0,      /* Calm   -> Orbit */
    NEST_RHYTHM_PATH_DRIFT,          /* Flow   -> Drift */
    NEST_RHYTHM_PATH_STAR_PATH,      /* Active -> Star Path */
    NEST_RHYTHM_PATH_SPIRAL,         /* Peak   -> Spiral */
} nest_rhythm_path_kind_t;

typedef struct {
    float    energy01;
    bool     onset;
    float    bpm;
    float    confidence;
    float    phase;
    float    band_low01;   /* V1 恒填 -1 = 不可用（方案 c） */
    float    band_mid01;
    float    band_high01;
    uint32_t dt_ms;
} nest_rhythm_flight_input_t;

typedef struct {
    int16_t x, y;
    int16_t angle_tenths;          /* LVGL 角度单位（十分之一度） */
    uint16_t zoom;                 /* 256 = 1x */
    uint8_t  opa;
    nest_rhythm_flight_state_t state;
    nest_rhythm_path_kind_t   path;
    uint16_t resonance_permille;   /* 0..1000；供大白蝶呼吸与白蝶群体相位共用 */
} nest_rhythm_flight_pose_t;

void nest_rhythm_flight_reset(void);
bool nest_rhythm_flight_step(const nest_rhythm_flight_input_t *in,
                             nest_rhythm_flight_pose_t *out);
nest_rhythm_flight_state_t nest_rhythm_flight_state(void);
bool nest_rhythm_flight_selfcheck(void);
```

**设计取舍**：模块级单例状态（`static` 在 `.c`），与 `nest_beat` 风格一致；符合 AGENTS.md §10.2。彩蝶是全局唯一对象。

**宿主单测（`scripts/test_nest_rhythm_flight.c`）应断言**
1. 六态迁移全覆盖（含 PEAK 只能从 DANCE 进入、RETURN 必收敛 HOME）；
2. **包络**：永不越 168；**彩蝶需自己的一套常量**（要能靠近大白蝶、能飞到边缘），**不得复用** `MIN_CENTRE_PX 95`；
3. **速度上限**：每 tick 位移 ≤ N px（落实「禁止快速乱飞」）；
4. **禁止闪烁**：PEAK 期间 `opa` 每 tick 变化率 ≤ M；
5. 无 NaN/Inf（含 `band_* < 0` 降级路径）；
6. **24 h 数值稳定**：相位折叠必须整数取余（沿用 `nest_rhythm_layout.c:46-51` 教训）；
7. `selfcheck()` 返回 true。

---

## 4. 白蝶群体生命规则 V1.0

### 4.1 ⭐ A1 — Natural Phase Offset 与 ≤0.27 的关系

**两个数先钉死**
- FROZEN `手册:1440`/`:1468`：整群位移相干性**实测最高 0.27**，同向运动会趋近 1.0。
- 宿主测试 `test_nest_rhythm_layout.c:162` 硬阈值是 **`< 0.5`**（不是 0.27）；`:133-134` 注释记随机游走理论值 ≈ `sqrt(9)/9 = 0.33`。

**采用 T29 §6.1 的相位公式（口径统一）**

```
φ_i  = φ_base(t) + (1 − k_sync) · θ_i
k_sync ∈ [0, k_sync_max]，k_sync_max < 1     ← 永不到完全对齐
```

- `θ_i`：每只白蝶的**固定自然相位偏移**（Natural Phase Offset）；
- `φ_base(t)`：由 **Music Emotion 驱动的共同参考相位**，**不含节拍相位**（白蝶不跟 Beat）；
- 「永不对齐」由**固定的 `θ_i` 结构保证**，而不是靠把 `k_sync` 限制得很小的侥幸。

**该公式的相干性后果**（本文补充，用于把它映射到已冻结的 0.27 约束）：

```
coherence(k_sync) = sqrt(k_sync² + (1-k_sync)²/9)
```

| `k_sync` | 相干性 | vs 0.27 | vs 测试阈值 0.5 |
| --- | --- | --- | --- |
| **0（无音乐，现状）** | 0.333（理论）/ **0.27（实测）** | 基线 | 通过 |
| 0.20 | 0.333 | 破 | 通过 |
| **0.25** | **0.36** | 破 | 通过 |
| **0.50** | **0.527** | 破 | **红** |
| 1.00（被 `k_sync_max < 1` 禁止） | 1.000 | 破 | 红 |

`k_sync = 0` 时理论下限就是 0.333，实测 0.27 **低于**随机游走期望 —— 当前系统已在相干性地板上，**任何**新增同步分量都会把它抬起来。

**结论：两个维度要分开判（PM 已按此裁定）**

| 维度 | `k_sync` 取值 | 是否击穿 0.27 | 说明 |
| --- | --- | --- | --- |
| **位移相位**（`nest_rhythm_layout` 的 `φ_i`） | **恒为 0**（`φ_i = φ_base(t) + θ_i`） | **不击穿 ✅** | `θ_i` 是**反同步**机制：相位错开 → 各蝶在不同时刻到达极值 → 方向各异 → **降低**相干性。与 0.27 完全同向。产品写「禁止齐亮齐灭」正是这条 |
| **呼吸 / 亮度 / 生命强度相位** | `0 → k_sync_max`（建议 **0.3~0.5**，T29 建议值） | **不击穿 ✅** | 相干性度量（`test_nest_rhythm_layout.c:139-165`）测的是**位移方向**，亮度/缩放**不产生位移**，完全不进入这个度量 |

→ **这就是「群体同步增强」的落地方式**：视觉上高潮时整群一起亮起来/振幅加大，而位移相干性纹丝不动。

**为什么这个拆分是安全的（三条依据）**
1. 相干性度量只测位移方向（`:139-165`），亮度维度不进入；
2. 现有代码**已实现一半**：`nest_world_rhythm.c:645-651` 九只白蝶**共享同一个 `slot_bump`**（onset + phase cohesion，已按 `confidence` 加权，`:631-633`），视觉上已是「整群一起微微呼吸」；
3. `k_sync_max < 1` 由**公式结构**保证永不对齐，不是靠调用方自律（T29 §6.1 原话）。

**若将来要让位移相位也收敛**：`k_sync ≤ 0.25` 是硬上限（相干性 0.36 < 测试阈值 0.5，测试不红），但**必须在手册 §8.5.2 ⑧ 写显式例外 + 理由 + 到期条件**（AGENTS.md §3.3 写法；§11 要求决策类变更经 team-lead / 用户确认才进代码），并更新 `手册:1440`/`:1468` 数值描述，同时把测试改造成**分频测量**。**当前 PM 已裁定不这么做。**

**「位置承担身份识别」会不会破？不会** —— 只要行程仍压在 30~40 px。破坏身份的是**幅度**（跑到别人扇区），不是同步性。→ **真正的边界是幅度，不是相干性。**

### ⭐ 4.1b — 最严重冲突：长期轨道变化的**测试盲区**

「轨道长期变化受日期/季节影响」在产品定义上就是**整群共享的径向调制** —— 九只半径同时增减 = 整群同向移动，直接违反 §5.9「整群同向运动 = 退化成屏保」。

**注意：这跟 RTC 没关系。即使完全不接 RTC，只要做昼夜/季节展开收拢，冲突就成立。RTC 只是给它加了个慢时钟。**

**更隐蔽的问题**：`test_nest_rhythm_layout.c:139-165` 在 `t-40 / t+40 ms` 窗口取位移差（`:146-147`），**小时级的长期项在这个窗口里位移差 ≈ 0，测不出来**。
→ 它会**通过测试却在小时尺度上违反 §5.9** —— **绿灯撒谎，比变红更糟**。
→ **必须新增一条小时级步长的长周期相干性断言**，否则「测试通过」不能作为「没违反 §5.9」的证据。

**✅ 已裁定（PM，§10-A）：采用方案 A —— 按槽错相位 + 错增益，不整群同向。**

PM 理由：贴合「像星空开始苏醒」的意象 + 零手册冲突 + 不用改造相干性测试。

**实现口径（本文补充）**：设长期调制项为

```
r_i(t) = r_base_i · (1 + A_i · f(t − φ_i))       φ_i = (i / N) · T_day  ≈ 每槽错开 2.7 h（N=9, T_day=24h）
A_i 略有差异（避免九只幅度完全一致）
```

- 长期项**只加在半径上会撞上「整群同向」**；错相位后任意 80 ms 窗口内九只的径向位移有正有负 → 相干性被压回低值；
- **仍需配合测试改造**：新增**小时级步长**的长周期相干性断言（现有测试盲区见上），否则没人能证明它真的不违反 §5.9；
- **视觉代价（已与 PM 确认接受）**：「早晨展开」会呈现为「**早晨期间陆续展开**」，不是九只同时展开。

### 4.2 ⭐ W-3 答复：`group_sync` 通道**不更名**（T29 §6.1 抛给架构侧）

**T29 的 W-3**：「下发的通道：沿用现有 `group_sync` 通道（T28 §6.2 已把 0/255 升级为连续 0..255），语义改为承载 `k_sync`；**是否更名由架构侧定**」。

**答复：不更名。** 三条理由：

1. **AGENTS.md §9 明确 `butterfly_response_t` 是「与手册 §9.2 一致，不要加字段」的跨世界语义契约**（`main/nest_response.h:41-65`，`group_sync` 在 `:57`）。更名虽不改字段数，但会破坏手册 §9.2 的**字段命名契约**——那是与 Butterfly 端共用的线格式语义，不是固件内部命名。
2. **语义本来就是这个**：`group_sync` 字面即「群体同步程度」，`k_sync` 是它的**实现方式**而非新概念。这属于**语义澄清**，不需要新名字。
3. **成本**：更名要同步改协议编解码（`nest_papillon_protocol`）、固件、以及 Butterfly 端固件，收益为零。

**⚠️ 但必须补一条编码约束（本文新增）**

```
k_sync = (group_sync / 255.0f) × k_sync_max        // 而不是 group_sync / 255.0f
```

即 **`group_sync = 255` 应映射 `k_sync_max`（0.3~0.5），而不是 1.0**。理由：把「永不到完全对齐」写进**编码**而不是留给调用方自律——否则任何一个调用方直接把 255 当 1.0 用，就会在真机上出现九只完全对齐，而宿主单测（用 `k_sync_max` 调用）却测不出来。这是本项目反复踩过的「规则写在注释里 = 规则不被遵守」的同一个坑。

**同源要求**：屏幕上的九只白蝶与下发到物理蝴蝶的 `k_sync` 必须读**同一份 L1 常量**（`NEST_RHYTHM_ORBIT_K_SYNC_MAX_PERMILLE`），不得两处各写一个数。

### 4.3 A2 — Form A / B / C 如何落到 `nest_rhythm_layout`

**建议：连续插值，不是三套预设切换。**

三个触发条件（低能量/夜晚、常态、高潮）**全是连续量**，硬切换会在边界产生**跳变**，而产品明确要求「速度极慢，用户当下感觉不到在动」。

**落地**：连续量 `form_permille`（0..1000），Form A ≈ 0（收拢）/ B ≈ 500（常态）/ C ≈ 1000（展开）。

```c
typedef struct {
    uint16_t form_permille;       /* 0..1000: Form A -> B -> C */
    uint16_t day_phase_permille;  /* 0..999 日内相位，L3 注入；0xFFFF = 不可用 */
    uint8_t  season_spread;       /* 0..255，来自 nest_season_state_t.spread */
    uint8_t  butterfly_count;     /* 1..9 */
    uint8_t  life_intensity;      /* 0..255，由 energy 折算 */
} nest_rhythm_orbit_input_t;

bool nest_rhythm_layout_at_ext(uint8_t slot, uint32_t drift_ms,
                               const nest_rhythm_orbit_input_t *in,
                               nest_rhythm_point_t *out);
```

- **保留**原 3 参数 `nest_rhythm_layout_at()`，作为「无扩展输入」的退化路径（内部填默认 input）—— 既有调用与测试**不必一次性全改**，可分阶段迁移。
- **速率限制**：`form_permille` 变化必须有速率上限，否则轨道会跟着 energy 抖。[UNVERIFIED，需写进验收]

### 4.4 A3 — 季节影响：谁提供、谁注入

**已有现成能力**：`nest_season.h:77` `nest_season_state_at()`（纯函数、只依赖 C 标准库、可宿主单测），`nest_season_state_t.spread`（`:64`）语义正好是「展开 / 收拢」。

**分层问题**：`nest_season` 是 **L2**，`nest_rhythm_layout` 是 **L1** → **L1 不得调用 L2**。

**结论：由 L3（`nest_world_rhythm.c`）注入**

```
L3: nest_time_get_local(&tm) / nest_rtc_get_time(&utc)   // L0，既有先例 nest_ui.c:927,976
  -> nest_season_state_at(utc, &st)                       // L2 纯函数
  -> in.season_spread = st.spread                         // uint8 0..255
  -> nest_rhythm_layout_at_ext(slot, drift_ms, &in, &pt)  // L1 纯函数
```

- **不要让 L1 自己 `#include <time.h>` 调 `time()`**：引入隐式输入、破坏纯函数可测性，违反与 `nest_beat.c:14`（`it does not read a clock`）同源的原则。
- **日内相位**同理：L3 把 `tm_hour/tm_min` 折成 `day_phase_permille`（0..999）注入。
- **降级**：`st.valid == false`（`:67`）时，建议 `season_spread` 取中值 128、`day_phase` 填 `0xFFFF`，日志标 `UNVERIFIED`。**[需拍板]**
- **不推荐**自己造季节曲线：`nest_season` 已是冻结的、有生成表 + `_Static_assert` 自校验的现成能力，重复造轮子会重演「两份几何规则」的教训。

---

### 4.5 §10-B 的具体建议值（参数扫描实证，非估算）

**方法**：用 `nest_rhythm_layout.c:16-33` 的真实基准表建模，扫「角度半幅 A × 径向半幅 Rtot」参数空间，对每一组计算包络最坏值。**模型先用真实测试输出校准**：

| 量 | 宿主测试实测 | 我的模型 | 偏差 |
| --- | --- | --- | --- |
| minimum spacing | **42.0 px**（08-09） | 42.0 | 0 |
| farthest corner | **161.2 px** | 160.6 | 模型偏乐观 0.6 |
| closest to centre | **99.6 px** | 100.2 | 模型偏乐观 0.6 |

（实测值取自 `/tmp/ht_rhythm_layout`，即 `bash scripts/run_host_tests.sh rhythm_layout` 的产物。）→ **后续所有建议值均已扣除这 0.6 px 的模型乐观偏差。**

#### 发现 1：⚠️ 「间距 ≥32 不被击穿」**不是瓶颈**

径向放宽**几乎不动间距**（Rtot 8→13，间距仅 42.0→40.3）。真正会击穿间距的是**角度漂移 A**：

| A（角度半幅） | 6°（现状） | 7° | 8° | 9° |
| --- | --- | --- | --- | --- |
| min spacing | **42.0** | 36.6 | 32.6（贴线） | **28.1（击穿 32）** |

而真正的硬瓶颈是另外两条，余量都极小：

| 约束 | 实测 | 限值 | **余量** |
| --- | --- | --- | --- |
| closest to centre | 99.6 | ≥95 | **4.6 px** ← 最紧 |
| farthest corner | 161.2 | ≤168 | **6.8 px** |
| minimum spacing | 42.0 | ≥32 | 10.0 px（最松） |

→ **只盯间距会漏掉真正的崩溃点**：径向一放宽先撞的是「距心 ≥95」，不是间距。

#### 发现 2：⚠️ §10-A 的长期径向项 **装不进剩余预算**（与 §10-B 是同一个额度）

把长期项 L 直接叠加在现有基准半径上，立刻失败：

| A / R_short / L | minsp | corner | centre | 判定 |
| --- | --- | --- | --- | --- |
| 6 / 8 / 0（现状） | 42.0 | 161.2 | 99.6 | OK |
| 6 / 8 / **4** | 40.7 | 164.6 | 96.2 | OK（余量已很紧） |
| 6 / 8 / **8** | 39.3 | **168.6** | **92.2** | **FAIL（corner + centre 双破）** |

→ **§10-A 与 §10-B 必须合并求解，不能分开裁定。** 径向总预算公式：

```
Rtot_max = min( base_r_min − 95 ,  145.37 − base_r_max )      145.37 = 168 − sqrt(2)·16
```

| 基准半径表 | centre 上限 | corner 上限 | **Rtot_max** |
| --- | --- | --- | --- |
| 现有 [108.25, 130]（跨度 21.75） | 13.25 | 15.37 | **13.25** |
| 压缩到 [112, 128]（跨度 16） | 17.00 | 17.37 | **17.00** |
| 压缩到 [114, 126]（跨度 12） | 19.00 | 19.37 | **19.00** |

→ **每压缩 4 px 的基准半径跨度，换回约 2 px 的径向预算。** 这是唯一杠杆，但它要改手册 §8.5.2 ② 的 9 个基准坐标（需 M-A 补丁 + team-lead / 用户确认）。

（附带排除一个看似诱人的选项：**中心禁区动态化**——彩蝶飞出后中央只剩 96~112 px 大白蝶，95 似乎可降到 87。实测不可行：放宽中心后 **corner 立刻成为天花板**（Rtot=21 → corner 173.6 > 168），且彩蝶可在 ~2 s 内 RETURN，动态放宽必须额外保证回归轨迹避开白蝶。**不推荐。**）

#### ✅ 建议值（零手册改动版，推荐）

| 参数 | 现状 | **建议** | 说明 |
| --- | --- | --- | --- |
| 角度半幅 A | ±6° | **±6°（不动）** | 保住 minsp ≥40 的唯一开关；也是 FROZEN ⑧ 的冻结值 |
| 短周期径向 R_short | ±8 px | **±8 px（不动）** | FROZEN ⑧ 的冻结值不动，手册上无需「修改」只需「新增」 |
| 季节/昼夜长期项 L_season | 0 | **±3 px（新增）** | 按槽错相位（§10-A），周期小时级 |
| **径向合计 Rtot** | 8 | **11** | 低于上限 13.25，留 2.25 px |

**结果（已扣模型偏差）**：min spacing ≈ **41.0**（≥32 ✓，≥40 软阈值 ✓）；corner ≈ **164.2**（≤168 ✓，余量 3.8）；centre ≈ **96.6**（≥95 ✓，余量 1.6）；**x 行程 ≈ 34.9 px**（现状 30.8，+13%）。

#### ✅ 建议的约束表达方式：把「行程 ≤30px」升级为「每槽扇区盒」

**「扇区」与「行程」是同一个量的两种表述，不是两个独立参数** —— 「每只留在自己扇区」就是「每只的活动范围不与他人重叠」，而「行程 ≤30px」是它的旧量化写法。所以「扇区变硬约束」和「行程放宽」是同一件事的两个方向，必须一起定。

推荐把约束从「一个全局数字」升级为「9 个盒子」，并**从抽样检查升级为静态检查**：

```
每槽扇区盒:  [θ_i − A, θ_i + A] × [r_i − Rtot, r_i + Rtot]
硬断言（宿主单测，静态的 O(9²) 而非扫时间的 O(9²×4801)）:
  ① 任意两槽扇区盒的最近距离 ≥ 32     ← 保证「任意时刻」不重叠，比抽样更严格
  ② 扇区盒最远角 ≤ 168
  ③ 扇区盒最近心距 ≥ 95
「行程」不再是全局常量，而是扇区盒的对角线（自然导出，不再是拍脑袋的 30px）
```

好处：① 更严格（保证任意时刻而非抽样时刻）；② **断言数从 47,233 降到几百条**（盒子是静态的，不必扫 4801 个时间步）；③ 「不重叠」从**结果**变成**前提**。

#### 回答「会不会动到那 4.7 万条断言」

**47,233 是实测值**（`bash scripts/run_host_tests.sh rhythm_layout` → `47233 checks, 0 failures`）。构成：`test_envelope_sweep` 的 `:185` 可读性检查占 **4,801 × 9 = 43,209 条（91.5%）**，其余约 4,024 条。

**按上面「零手册改动版」的建议值（A=6 / R_short=8 / L_season=3）：**

| 断言 | 位置 | 结果 |
| --- | --- | --- |
| `max_x−min_x ≤ 40`（行程上限） | `:124-126` | x 行程 34.9 → **仍通过，不用改** |
| 包络中心 ±5 px（9 槽固定坐标） | `:99-104` | 基准表不动 → **仍通过，不用改** |
| 间距 / 最远角 / 距心 三条 | `:226-240` | 41.0 / 164.2 / 96.6 → **全部通过，不用改** |
| 相干性 < 0.5 | `:162` | 位移 `k_sync=0` → **不用改** |

→ **结论：按建议值，47,233 条断言一条都不用改，条数也不变**（扫描步长与范围是常量，`SELFCHECK_STEP_MS`/`SPAN_MS` 未动）。

→ 若采用「扇区盒」改法，断言数会从 47,233 **降到几百条**（净收益），但那是一次测试重构，建议单独排期，不与 T30-01 混在一起。

#### 若产品想要更明显的「展开 / 收拢」

唯一杠杆是**压缩基准半径跨度**（改手册 §8.5.2 ② 的 9 个坐标）：跨度 21.75 → 16 可把 Rtot 上限从 13.25 提到 17，多出约 4 px 给季节项（L 可到 7，行程约 39 px）。**代价：需 M-A 补丁 + team-lead / 用户确认。** 登记为 §10-N。

---

## 5. Butterfly Universe Model（跨页共享）

### 5.1 现状：不存在

| 侧 | 实现 |
| --- | --- |
| **COSMOS** | 无独立世界文件；`nest_ui.c:229` 私有 `s_planet_radii[]` + `:1265-1268` 创建时定位一次 → **完全静态** |
| **RHYTHM** | `nest_rhythm_layout.c:16-33` 独立表 + 每帧重定位 → **动态** |
| **两者角度规则都不同** | COSMOS 均匀 40°（`nest_ui.c:1949`）；RHYTHM 不均匀 -93°…228° |

→ 正是 `nest_rhythm_layout.h:6-10` 那句教训注释的现实版。
→ 最接近的既有东西是 `nest_device_store.h`（L1），**已有 ID + slot + Connection State，缺 Position / Orbit / Life Phase**。

### 5.2 归属与 ⚠️ 关键设计约束

**归属：L1**（与 `nest_device_store` 同层，纯数据 + 纯算法）。

**⚠️ 关键约束：共享的必须是「查询函数」，不是「可变状态对象」。**

- 若三个世界共享同一个可写状态对象 → COSMOS 改了位置会影响 RHYTHM 渲染，形成**隐式跨页耦合**，且跨页时序不可控（COSMOS 与 RHYTHM 不会同屏）。
- **推荐**：L1 暴露纯查询函数 `nest_butterfly_universe_at(slot, time, in, out)`，三个世界**各自调用、各自渲染**，谁也不写共享状态 → **零耦合**。

**分层禁令检查**：L1 内部互相引用合法（同层）；L3→L1 合法。**不违反 R1 / R2 / R4 / R5**（无传输符号、LVGL 不入回调、音源所有权不旁落、L2 不反向调 L3）。

### 5.3 真实代价与建议

| 项 | 代价 |
| --- | --- |
| L1 新增查询接口 | 低 |
| **让 COSMOS 用上** | **高**：要改 `nest_ui.c:1250-1271` + `:1018-1026`，把静态 `lv_obj_align` 改成每帧定位 → **给 COSMOS 增加每帧重绘成本**。COSMOS 现在是性能上最省的一页（完全静态），这是一笔**不在 RHYTHM 预算内**的开销 |
| 语义风险 | COSMOS 现在读的是「行星」语义（§5.4 的 Butterfly NN ↔ Planet NN 对应）。引入动态位置会改变 COSMOS 的既有视觉语言 —— 那是**另一个产品决策**，不是技术决策 |

**建议：V1 不打通三页。**
- 只在 L1 建立查询接口并让 **RHYTHM 先用**；
- COSMOS 保持现状（静态行星），NATURE 保持现状；
- 等 RHYTHM 稳定 + 有明确产品需求（COSMOS 要显示 Life Phase）再接，并**单独评估 COSMOS 的帧率预算**。

---

## 6. ⭐【本轮新增】Animation State Machine V1.0 — 五套状态机

### 6.1 与现有 §8.6 的逐状态映射

**现有（已核实）**：`nest_world_rhythm.h:70-76` = `IDLE / LISTENING / BEAT / RESONANCE / EXIT`；FROZEN `手册:1477-1487` 同；另有 `MIC_UNAVAILABLE`（`手册:1491`，**代码未实现**）。

| 旧（§8.6，在跑） | 新（RHYTHM_STATE） | 说明 |
| --- | --- | --- |
| `IDLE` | **`IDLE`** | 直接对应 |
| — | **`CONNECTING`** | **新增**。旧体系里连接态由 `nest_device_store` 的 `nest_device_state_t`（`:43-50`）表达，不作为页面态 |
| `LISTENING` | **`AWAKENING`** | 语义收窄：旧 = 「在听」，新 = 「听到东西、正在唤醒」 |
| `BEAT` | **`FLOW`** | 旧 = 有拍，新 = 流动中 |
| `RESONANCE` | **`RESONANCE`** | 直接对应 |
| — | **`FADE_OUT`** | **新增**。旧体系无「退潮」态 |
| `EXIT` | **`EXIT` 单独保留**（✅ PM 已裁定 §10-I） | ⚠️ 旧 `EXIT` 是**离页过渡**（`:68-69` 注释 `EXIT is a transition, not a resting place`），新 `RETURN_HOME` 是**彩蝶归位**（音乐停止）。**触发源不同，不合并**。离页时**冻结**彩蝶位置与速度，**不归位** |
| `MIC_UNAVAILABLE` | **❌ 新体系里没有** | 见 §6.2 |

**是否改代码枚举？建议改，但分两步**

| 步骤 | 内容 | 风险 |
| --- | --- | --- |
| **第一步（建议先做）** | **新增** `MIC_UNAVAILABLE` 到现有枚举 + 实现失败路径 | 低。补历史欠账，不动现有 5 态 |
| **第二步** | 把 5 态重命名/扩展为 7 态 | **中高**。影响面：`nest_world_rhythm.c` 的 `advance_states()`、`render()`、`:757` 的 `diag state=%d` 日志、T28 的 AC-1~10（AC-4「进入 RESONANCE」、AC-6 仪式、AC-8 复位全部按旧状态名写）、以及任何按 `state=%d` 判红绿的串口脚本 |

**改动面清单（第二步）**：`main/nest_world_rhythm.h:70-76`（枚举）、`main/nest_world_rhythm.c:275`（初值）、`advance_states()`、`render()` 中各状态的分支、`:757` 诊断日志、T28 验收文档的状态名引用。

**建议**：**先不改枚举名**，而是在 L3 内部维护新旧两套枚举的映射（旧枚举继续驱动渲染与日志，新枚举作为对外/日志语义层）。这样 T28 的 AC 口径与串口判据**不破**。等 T28 全部验收完再统一切换。

**✅ `EXIT` 已裁定单独保留（PM §10-I）—— 由此引出的新工作量**

| # | 裁定 |
| --- | --- |
| 1 | **`EXIT` 单独保留**，不得并入 `RETURN_HOME`。触发源不同（离页 vs 音乐停止） |
| 2 | 用户滑走时**不走 `RETURN_HOME`**，改为**冻结**彩蝶当前位置与速度 |
| 3 | 复入：立即有音乐 ⇒ 从冻结态继续；静默 ≥ `T_quiet` ⇒ 按 `RETURN` 自然收敛回主位 |
| 4 | 由 SM-0：**`EXIT` 期间禁止**三套下层状态机各自判断归位 |

**架构侧实现要点（⚠️ 与现状冲突）**：「冻结」要求 `nest_rhythm_flight` 的位置/速度/相位**能在离页时快照、复入时恢复**。但现状是 `nest_world_rhythm_enter()`（`:874-902`）**每次进页都重置**——`s_agc_init`/`s_agc_running_peak`/`s_agc_gain`（`:880-882`）、`s_breath_phase`（`:888`）、以及 `s_layout_origin_ms`（`:892`，注释原文 `Restart the drift rather than letting it run from power-on: each visit to the room begins with the butterflies where the manual draws them`）。

→ 这条注释与 PM 的「复入继续当前空间」**直接冲突**。T30-03 必须新增 `nest_rhythm_flight` 的 `snapshot()` / `restore()`（或把冻结态挂在模块级 `static` 上并在 `enter()` 时不重置），**并且 `s_layout_origin_ms` 的重置语义也要一并改**（白蝶轨道同样要「继续当前空间」）。**这是 PM 裁定直接引出的新工作量，已计入 T30-01 与 T30-03。**

### 6.2 ⭐ `MIC_UNAVAILABLE` 缺口（点名）

**发现**：全 `main/` grep `MIC_UNAVAILABLE|mic_unavailable|mic_available` **零命中**（§1.5）。

- 这是**历史欠账**，不是新体系引入的回归 —— 旧实现也没有。
- 但它**必须补**：T26（`AGENTS.md:69-74`）之后麦克风链路已实测通，RHYTHM 是唯一消费它的页面。失败路径缺失会表现为「进 RHYTHM 后一片死寂，且**没有任何提示**」。
- 新状态机 7 态里**没有一个态能表达它**：`IDLE` 可以表示「没在听」，但区分不出「麦克风坏了」和「房间安静」。而 FROZEN `手册:1491` 明确要求「清楚显示『麦克风不可用』并提供主动重试；重试前不得呈现正在聆听」。

**✅ 已裁定（PM，§10-J）：采纳正交位 `MIC_HEALTH`。**

```
RHYTHM_STATE（7 态链）  ×  MIC_HEALTH（OK / DEGRADED / UNAVAILABLE）  ← 正交
```

理由：麦克风故障可以发生在**任何**状态下（FLOW 中失败、AWAKENING 中失败）。做成链上一个态会导致「从 FLOW 到 UNAVAILABLE 再回 FLOW」的额外迁移路径，状态数爆炸。

**实现口径**

| `MIC_HEALTH` | 行为 | 状态 |
| --- | --- | --- |
| `OK` | 正常 | **V1 必做** |
| `UNAVAILABLE` | 所有蝴蝶回 `REST` / `HOME`；显示「麦克风不可用」+ 主动重试；重试前**不得**呈现正在聆听 | **V1 必做** |
| `DEGRADED` | **PM 新增建议档**：暂时性异常（偶发读失败）。保留现有视觉，但**不得**呈现虚假的聆听响应（与 AGENTS.md §7 第 4 条「ACK 要连续 3 次稳定」同源） | ⏳ **Q-13，不阻塞开工**。V1 先只做 OK / UNAVAILABLE 两档 |

**架构侧补充**：`MIC_HEALTH` 三档的枚举应放在 **`nest_rhythm_phase.h`（L2）**（它和 `RHYTHM_STATE` 是同一层的仲裁输出），**不要**放 L0（`nest_mic` 只应报告「读失败」，不应知道「这意味着什么产品语义」——否则违反 AGENTS.md §3「L0 不得知道任何上层概念」）。

### 6.3 ⭐ BREATH vs REST 的定义缺口 —— ✅ 已裁定（PM §10-K）

**缺口曾成立**：产品原文 `REST`「无音乐」与 `BREATH`「正常状态（音乐未播放）」字面都是「没有音乐在播」。

**PM 裁定（采纳本文提案）**

| 态 | 判据 | 语义 |
| --- | --- | --- |
| `REST` | 自进页以来 `energy` **从未**越过唤醒阈 | **真·死寂**：房间真的没声音，世界「睡着」 |
| `BREATH` | **有过**能量事件，当前低于阈且在静默窗 `T_quiet` 内 | **安静但有生命**：刚安静下来，还在"醒着" |
| 回落到 `REST` | 静默 > **`T_quiet` = 30 s**（UNVERIFIED，需真机目视后可调整） | 慢慢睡着 |

**实现口径（含 PM 补充的两条硬约束）**

1. **呼吸幅度必须缓降，不得跳变**：回落 `REST` 时，幅度要在数秒内插值到 REST 档。→ `nest_world_rhythm.c:602` 已有 `s_breath_period_ms += (target - cur) * BREATH_EASE_PER_TICK` 的缓动写法，**`breath_amplitude` 必须套用同一模式**，不能直接赋值。
2. ⚠️ **`REST` 不得表现为关机 / 死屏**（PM 补充）：必须仍有可辨的最低呼吸，否则用户会判定设备卡死。→ 这是一个**下限约束**，建议写成常量 `NEST_RHYTHM_CORE_REST_AMPLITUDE_MIN` 并在宿主单测里断言「任何时刻幅度 ≥ 该值」。
3. 视觉差异建议值：`REST` ≈ **0.02**；`BREATH` ≈ **0.04 + 0.18 × activity**（与 `:613` 现有 `depth = 0.04f + 0.18f * act01` 一致）。[UNVERIFIED，需目视]
4. 代码复用：`nest_world_rhythm.c:880` 的 `s_agc_init` 与 `:881` `s_agc_running_peak` 已经能区分「从未校准」与「校准过但当前安静」，可直接复用。

### 6.4 ⭐ 五套状态机的所有权划分（核心结论）

```
                    ┌─────────────────────────────────────────┐
                    │  【唯一仲裁者】全局 RHYTHM_STATE (7 态)   │
                    │  IDLE/CONNECTING/AWAKENING/FLOW/         │
                    │  RESONANCE/FADE_OUT/RETURN_HOME          │
                    │  输入：AUDIO_STATE 底层 5 态              │
                    │        SILENCE/DETECT/PLAYING/PEAK/FADE   │
                    │  宿主：nest_rhythm_state.c（L2 或 L3）    │
                    └───────────────┬─────────────────────────┘
                                    │ 单向广播 phase/energy01/resonance_permille
              ┌─────────────────────┼─────────────────────┐
              ▼                     ▼                     ▼
   ┌──────────────────┐  ┌──────────────────┐  ┌──────────────────┐
   │ 彩蝶 6 态         │  │ 大白蝶 5 态       │  │ 白蝶群 5 态       │
   │ HOME/WAKE/       │  │ REST/BREATH/     │  │ ORBIT/AWAKE/     │
   │ EXPLORE/DANCE/   │  │ LISTEN/          │  │ FLOW/EXPAND/     │
   │ PEAK/RETURN      │  │ RESONANCE/RECOVER│  │ RESTORE          │
   │                  │  │                  │  │                  │
   │ L1 flight        │  │ L3（纯派生）      │  │ L1 orbit         │
   └──────────────────┘  └──────────────────┘  └──────────────────┘
        ↑ 三者是【平行的执行者】，互不通信；都只从全局态 + 自己的输入推进
```

**★ 结论 1：1 个仲裁者 + 3 个执行者。不要做成平级各自跑。**

- **平级各自跑必然不一致**：三套都从 `energy` 推导「是不是高潮」，但各自的滞回/驻留时间不同 → 会出现「全局 RESONANCE 但彩蝶还在 EXPLORE」。
- **嵌套（全局驱动局部）**：全局态是**唯一**判定「现在是不是高潮」的地方，把结果（`resonance_permille` + 目标态）**单向广播**给三套执行者。执行者**不得**自行判定全局语义。

**★ 结论 2：仲裁者是谁？**

- 底层 `AUDIO_STATE`（`SILENCE/DETECT/PLAYING/PEAK/FADE`）→ 由 **`nest_beat` 的输出 + 一个 L2 仲裁器**产出。建议新模块 **`nest_rhythm_phase`（L2）**，输入 `nest_beat_frame_t` + `nest_beat_stats_t`，输出 `AUDIO_STATE` + `resonance_permille`。
- 上层 `RHYTHM_STATE`（7 态）→ 由 **`nest_rhythm_phase`（L2）** 持有。
- 情绪状态（`Calm/Flow/Active/Peak/Fade`）→ 同样由 **`nest_rhythm_phase`（L2）** 产出，**只喂给彩蝶**做轨迹选择。
- 理由：判定逻辑是**产品语义**不是渲染，放 L2 可以宿主单测（不需要 LVGL）；放 L3 就只能真机测。

**★ 结论 3：会不会状态不一致？会，但有兜底。**

| 风险 | 兜底 |
| --- | --- |
| 全局 RESONANCE 但彩蝶还在 EXPLORE | 彩蝶的 `WAKE→EXPLORE→DANCE→PEAK` 迁移**由全局态强制加速**：全局进 PEAK 时，彩蝶若不在 PEAK 则在 `T_catchup` 内追上（而不是瞬切，避免跳变）[UNVERIFIED] |
| 全局 FADE_OUT 但彩蝶在 PEAK | 全局态**优先级更高**：`FADE_OUT` 直接把彩蝶推入 `RETURN` |
| 白蝶群 EXPAND 但彩蝶已 RETURN | 白蝶群的 `RESTORE` 由**全局态**触发，不依赖彩蝶 |

**★ 结论 4：每套状态机的宿主文件**

| 状态机 | 态数 | 宿主文件 | 层 | 可宿主单测 |
| --- | --- | --- | --- | --- |
| `AUDIO_STATE` + `RHYTHM_STATE` + 情绪态 | 5 + 7 + 5 | **`nest_rhythm_phase`（新）** | **L2** | **是** |
| 彩蝶 6 态 | 6 | **`nest_rhythm_flight`（新）** | **L1** | **是** |
| 白蝶群 5 态 | 5 | **`nest_rhythm_orbit`（新，或并入 `nest_rhythm_layout`）** | **L1** | **是** |
| 大白蝶 5 态 | 5 | **不新建** —— 纯派生，见下 | L3（`nest_world_rhythm.c`） | 否 |
| `MIC_HEALTH` | 3 | `nest_world_rhythm.c` + L0 失败位 | L3/L0 | 否 |

**★ 结论 5：大白蝶不需要独立状态机模块。**

它的 5 态**完全可以从全局态 + 彩蝶态派生**，不需要自己的迁移逻辑：

| 大白蝶态 | 派生条件 |
| --- | --- |
| `REST` | 全局 `IDLE` **且** 从未有过能量（见 §6.3） |
| `BREATH` | 全局 `IDLE`（有过能量但在静默窗内） |
| `LISTEN` | 全局 `AWAKENING` / `FLOW` **且** 彩蝶已离开 HOME |
| `RESONANCE` | 全局 `RESONANCE` |
| `RECOVER` | 全局 `FADE_OUT` / `RETURN_HOME` |

→ 做成独立状态机会引入「两套状态机需要同步」的新问题，那是自找麻烦。**在 L3 用一个 `derive_core_state()` 纯函数搞定。**

**★ 结论 6：命名必须强制加前缀。** 三套都有 `RESONANCE`、两套有 `AWAKE/WAKE`、`RETURN`/`RESTORE`/`RECOVER` 语义相近。建议：
- `NEST_RHYTHM_STATE_*`（全局）
- `NEST_RHYTHM_FLIGHT_*`（彩蝶）
- `NEST_RHYTHM_ORBIT_*`（白蝶群）
- `NEST_RHYTHM_CORE_*`（大白蝶，仅枚举用于日志）

---

## 7. ⭐【本轮新增】模块划分落地：`app/...` → `nest_*` / L1-L2-L3

产品给的划分：
```
app/rhythm/{rhythm_state_machine, butterfly_engine, trajectory_engine, constellation_engine, audio_mapper}
app/cosmos/   app/nature/
```

本仓库是 **ESP-IDF 扁平 `main/` 目录 + 纯 C11**（AGENTS.md §1：`禁止 C++`；§10.1：文件 `nest_<模块>.c/.h`；§10.8：不得引入新第三方依赖）。

### 7.1 映射表

| 产品模块 | 建议的 `nest_*` 文件 | 层 | 职责 | 可宿主单测 |
| --- | --- | --- | --- | --- |
| `rhythm_state_machine` | **`nest_rhythm_phase`（新）** | **L2** | `AUDIO_STATE` 5 态 + `RHYTHM_STATE` 7 态 + 情绪 5 态的**唯一仲裁者** | **是** |
| `butterfly_engine` | **不新建模块** —— 拆成两半：状态与轨迹进 `nest_rhythm_flight`（L1），LVGL 对象与渲染留在 `nest_world_rhythm.c`（L3） | L1 + L3 | 见下 | 部分 |
| `trajectory_engine` | **`nest_rhythm_flight`（新）** | **L1** | 彩蝶六态 + 四类轨迹（Orbit/Drift/Star Path/Spiral）+ 位姿输出 | **是** |
| `constellation_engine` | **`nest_rhythm_orbit`（新）** 或并入 `nest_rhythm_layout` | **L1** | 白蝶群五态 + Form A/B/C + Natural Phase Offset + 季节/日内调制 | **是** |
| `audio_mapper` | **`nest_rhythm_phase`（合并）** | **L2** | beat 帧 → `energy01` / `resonance_permille` / 情绪态。不单独建文件（它和状态机的输入是同一份数据，分开会导致两处各算一次） | **是** |
| `app/cosmos/` | **不动**。`nest_ui.c` 现状保留（§5.3） | L3 | — | 否 |
| `app/nature/` | **不动**。`nest_world_nature.c/.h` 已存在 | L3 | — | 否 |

### 7.2 为什么 `butterfly_engine` 要拆开

产品把「蝴蝶引擎」当成一个模块，但它**横跨两层**：
- 状态迁移与轨迹计算 = **纯算法**（可宿主单测，必须能扫参数空间）；
- LVGL 对象创建 / 每帧写 scale/translate/angle/opa = **渲染**（依赖 LVGL，不可宿主编译）。

合在一个文件 → 要么整个模块不能在 `scripts/` 下测，要么把 LVGL 拖进 L1（**违反 AGENTS.md §3：L1 头文件只允许包含 C 标准库**）。

**必须拆**：`nest_rhythm_flight`（L1 纯算法） + `nest_world_rhythm.c`（L3 渲染消费）。这正是 `nest_rhythm_layout` 已经采用的正确范式（几何在 L1，绘制在 L3）。

### 7.3 分层禁令核对

| 禁令 | 检查 | 结论 |
| --- | --- | --- |
| **R1**（世界层不碰传输） | 新模块全部是纯算法或渲染，无 `nest_radio_*` / `esp_now_send` / `ble_gatt*` | ✅ |
| **R2**（传输回调禁调 LVGL） | 新模块不在传输路径上 | ✅ |
| **R3**（HAL 之间不反向借用） | 新模块不碰 I2C / I2S | ✅ |
| **R4**（音源所有权唯一） | `audio_mapper` 合并进 L2 `nest_rhythm_phase`，**只消费** `nest_beat` 输出，不自行判断音源（音源请求仍在 `nest_world_rhythm.c:900`） | ✅ |
| **R5**（L2 不得反向调用 L3） | `nest_rhythm_phase`(L2) 只被 L3 调用，不回调 L3；跨层同步由 L3 push 下去 | ✅ |
| **R6**（硬件副作用不在 LVGL 锁内） | 新模块全为纯计算 | ✅ |
| **L1 只允许 C 标准库** | `nest_rhythm_flight` / `nest_rhythm_orbit` 只 include `<math.h>/<stdint.h>/<stdbool.h>` | ✅ |
| **L1 不得调 L2** | 季节 `spread` 由 L3 注入（§4.3），`nest_rhythm_orbit` 不得直接调 `nest_season` | ⚠️ **必须在评审时盯住** |
| **AGENTS.md §4 三条 grep** | 新增/重命名 `.c` 文件后**必须加进对应列表**，否则自检失效（§4 注释明示） | ⚠️ **必须登记** |

---

## 8. ⭐【本轮新增】完整频谱方案定论 + 帧契约

### 8.1 完整 FFT vs 三频带 —— 一句话结论

> **一句话：不做完整 FFT；用「3 频带 IIR 分频（双二阶 biquad）+ 频谱质心（16~32 点 Goertzel 或短点 FFT）」的混合方案即可完全满足产品需求——成本 <1% 单核 CPU、内存 <1 KB、零新第三方依赖、不改动已冻结的 `nest_beat_frame_t`，且能给出产品要的「频谱质心」。**

**完整方案代价（真实数字）**

| 项 | 完整 FFT（如 esp-dsp 的 1024 点） | **推荐混合方案** |
| --- | --- | --- |
| 新依赖 | **需 `esp-dsp`** —— AGENTS.md §10.8 明令「不得引入新第三方依赖…先写清为什么现有能力不够并走 team-lead 确认」 | **无** |
| 代码量 | 集成 + Kconfig + 链接配置，数百行 | **~80 行纯 C11**（2 biquad + 16~32 点 Goertzel） |
| CPU（16 kHz mono） | 1024 点实 FFT + 窗函数 + 幅度谱 ≈ 数十 kCycle/帧 × 62.5 帧/s → **数 % 单核**；512 点约减半 | **<1% 单核**（160 kMAC/s + 少量 Goertzel） |
| 内存 | 旋转因子表 + 复数缓冲，数 KB | **<1 KB**（2×4 float biquad 状态 + 少量 Goertzel 状态） |
| 频谱质心 | ✅（真实质心） | ✅（**用 16~32 点粗分辨率即可**——质心是**加权平均量**，不需要高分辨率；分辨率从 1024 降到 32 对「轻重」判定几乎无影响） |
| 宿主单测 | 需把库拉进 host 编译 | **是**，纯 TU |
| 对采集管线 | 不改 | **不改**（16 kHz / 16-bit / mono 全不动） |
| BLE / 音频并发 | 纯计算不冲突 | 纯计算不冲突 |

**为什么完整 FFT 的收益不抵代价**：产品要的「频率」输出只有三个用途 —— ① 低频/中频/高频三档定性；② 频谱质心（轻/重）；③ 星轨的方向变化。这三者都是**粗粒度**量，32 点分辨率足够。上 1024 点 FFT 换来的是**分辨率过剩 + 一个需要审批的新依赖 + 数 % CPU**，而 RHYTHM 同时还要跑 LVGL 渲染（§2.1 已经算出预算紧张）。

**若产品坚持要完整 FFT**：需先按 AGENTS.md §10.8 在 `docs/PLAN/` 写明「为什么现有能力不够」并经 team-lead 确认，再评估引入 `esp-dsp`。**在此之前不得引入。**

### 8.2 帧契约 —— 定论：`nest_beat_spectrum_t` 独立新增

**已确认采纳「新增独立结构体 + 独立查询函数，不塞进 `stats_t`」。**

理由（写入定论）：
- `nest_beat.h:64` 注释：`field names and types are not ours`（手册 §8.3 冻结）；
- AGENTS.md §9：`nest_beat` **已通过宿主单测 63 checks / 0 fail，不要改字段**；
- `nest_beat_stats_t`（`:193-197`）语义是「中间阶段快照」，塞频谱进去会让它的语义膨胀，且有波及既有测试的风险。

**建议字段清单（定论）**

```c
/* main/nest_beat.h —— 新增，不动 nest_beat_frame_t */

typedef struct {
    /* 三段频带能量占比，0..1，三段之和 ≈ 1.0；全为负值时表示本功能不可用 */
    float band_low01;     /* 低分界以下（建议 ~250 Hz）[UNVERIFIED] */
    float band_mid01;     /* 两分界之间 */
    float band_high01;    /* 高分界以上（建议 ~2 kHz）[UNVERIFIED] */

    /* 频谱质心，归一化到 0..1（0 = 最低频，1 = Nyquist） */
    float centroid01;

    /* 由质心导出的「轻重」量：-1 = 偏低频（厚重），+1 = 偏高频（轻盈） */
    float spectral_balance;

    /* 各段绝对电平（RMS，与 energy 同量纲），供诊断与真机标定 */
    float band_low_rms;
    float band_mid_rms;
    float band_high_rms;

    bool  valid;          /* 配置完成且已积累足够样本后为 true */
} nest_beat_spectrum_t;

bool nest_beat_spectrum(nest_beat_spectrum_t *out);   /* false 仅表示 out == NULL */
```

**约束（写入定论）**
- **不修改** `nest_beat_frame_t`（7 字段）；
- **不修改** `nest_beat_stats_t`（9 字段）；
- 实现落在 `nest_beat.c` 的**新 stage**（`nest_beat.c:26-28` 已预留：`arrives as a new stage ... not as a change to the frame contract`）；
- 所有分界频率、映射曲线标 `UNVERIFIED` + `TODO(门禁)`（AGENTS.md §2 派生规则 3）；
- 验收门槛：① 宿主扫频单测（100 Hz→6 kHz，三段占比单调切换、交叉点 ±10%）；② 真机两段素材实测 `spectral_balance` 符号正确且**不随 energy 翻转**。两项都过才允许驱动轨迹。

---

## 9. 落地任务分解（有序 · 含依赖 · 含验收口径）

| ID | 任务 | 涉及文件 | 依赖 | 验收口径 |
| --- | --- | --- | --- | --- |
| **T30-01** | L1 白蝶轨道几何（Form A/B/C + **按槽错相位长期项** + 季节/日内注入 + 数量 + **扇区盒约束** + **`k_sync` 相位公式** + **白蝶冻结/恢复**） | `nest_rhythm_layout.h/.c`、`nest_rhythm_orbit.h/.c`（新）、`scripts/test_nest_rhythm_orbit.c`（新）、`scripts/run_host_tests.sh` | **前置全部解除**（§10-A/§10-B/§10-M 均已定；§10-N 不阻塞） | ① 参数取 §4.5 建议值：**A=±6°、R_short=±8px、L_season=±3px、Rtot=11**；② 扇区盒三断言（间距 ≥32 / 最远角 ≤168 / 距心 ≥95）；③ **新增长周期相干性断言**（小时级步长，worst < 0.5）；④ **位移 `k_sync` 恒为 0 的断言**；⑤ **白蝶 `snapshot()`→改状态→`restore()` 后位姿逐字段相等**（§10-M）；⑥ 既有 `:226-240` 包络断言仍全绿、**47,233 条断言条数不得减少** |
| **T30-02** | L2 相位仲裁器（`AUDIO_STATE` + `RHYTHM_STATE` 7 态 + 情绪 5 态 + `audio_mapper` 合并） | `nest_rhythm_phase.h/.c`（新）、`scripts/test_nest_rhythm_phase.c`（新）、`main/CMakeLists.txt`、`scripts/run_host_tests.sh` | 无（可立即开工） | 五套状态迁移全覆盖；滞回 + 最小驻留生效；`resonance_permille` 单调性；与 §8.6 旧枚举的映射表全覆盖；**不得出现传输符号** |
| **T30-03** | L1 彩蝶飞行轨迹（六态 + 四类轨迹 + 位姿输出 + **`snapshot()`/`restore()` 冻结**） | `nest_rhythm_flight.h/.c`（新）、`scripts/test_nest_rhythm_flight.c`（新）、`main/CMakeLists.txt`、`scripts/run_host_tests.sh` | T30-02（确定 `resonance_permille` 接口；`band_*` 恒 -1，可先按不可用开工）。**§10-C（高度）阻塞输出定义，其余可先做** | 六态迁移全覆盖；包络 ≤168；速度上限（禁快速乱飞）；PEAK 期 opa 变化率上限（禁闪烁）；RETURN 必收敛 HOME；无 NaN；24 h 数值稳定；**`snapshot()` → 改状态 → `restore()` 后位姿逐字段相等**（§10-I 冻结语义） |
| **T30-04** | L3 接线（大白蝶占位 + 彩蝶飞出 + ⑤ 飞入动效 + 拖尾 + 性能） | `nest_world_rhythm.c/.h`、`nest_gesture.h`（视 §10-D）、`main/CMakeLists.txt` | T30-01 + T30-02 + T30-03 | 分层三条 grep（AGENTS.md §4）**输出为空**；`bash scripts/build_v6_0_2.sh` 通过；**T28 AC-10（LVGL 占用 ≤基线 +15%、帧率 ≥10 fps）**；真机目视：大白蝶占位/让位连续、飞入动效 900 ms、飞行无跳变、无闪烁 |
| **T30-05** | 真机标定与文档收口 | `docs/PLAN/T30_*`、手册例外登记（**需 team-lead / 用户确认**）、`nest_world_rhythm.c`/`nest_rhythm_flight.c`/`nest_rhythm_phase.c` 调参 | T30-04 | 每项有「红灯/绿灯可判」的串口日志行（AGENTS.md §12）；手册改动有书面确认；`docs/PLAN/` 登记决策/理由/修改文件/验证方式/待办（AGENTS.md §11） |
| **T30-06**（建议延后） | Butterfly Universe Model 跨页共享 | `nest_butterfly_universe.h/.c`（新，L1）、`nest_ui.c`（COSMOS） | T30-01 稳定后 | **V1 不打通**（§5.3）。仅建立 L1 查询接口让 RHYTHM 先用；COSMOS/NATURE 不动。若将来要接，**单独评估 COSMOS 帧率预算** |

**依赖图**

```
产品拍板 §10-A/§10-B ──► T30-01 ──┐
                                   ├──► T30-04 ──► T30-05
              T30-02 ──► T30-03 ───┘
                                        T30-06（延后，建议 V1 不做）
```

**全局硬门槛**（每个任务都要过）
1. AGENTS.md §4 三条 grep 输出为空；
2. `bash scripts/build_v6_0_2.sh` 通过；
3. **新增/重命名 `.c` 文件后必须加进 §4 的扫描列表**（§4 注释明示，否则自检失效）；
4. `scripts/run_host_tests.sh` 全绿，`beat` 既有 63 checks **不得减少或变红**；
5. 所有新常量标 `UNVERIFIED` + `TODO(门禁)`，不得把未实测值当冻结值写死。

---

## 10. 风险与待确认

### 10.1 拍板台账（10.1a 已关闭 / 10.1b 仍开放）

### 10.1a 已关闭（PM 于 T29 答复，见 §0.0）

~~§10-A~~ ✅ 按槽错相位 ｜ ~~§10-E~~ ✅ 呼吸/亮度维度、位移 `k_sync=0` ｜ ~~§10-I~~ ✅ `EXIT` 单独保留 + 离页冻结 ｜ ~~§10-J~~ ✅ 正交位 `MIC_HEALTH`（先做两档）｜ ~~§10-K~~ ✅ `T_quiet = 30 s`

### 10.1b 仍开放

| 编号 | 待确认项 | 阻塞 | T29 对应 |
| --- | --- | --- | --- |
| ~~**§10-B**~~ | ~~白蝶行程 / 扇区~~ → **已给出建议值**（见 §4.5）：A=6° 不动、R_short=±8px 不动、**L_season=±3px 新增**、Rtot=11；扇区升级为「每槽扇区盒」。**零手册改动、47,233 条断言一条不用改** | 不阻塞（按 §4.5 执行即可） | — |
| **§10-N**（本文新增） | 是否要**压缩基准半径跨度**（21.75→16）以换取 4px 径向预算给季节项？代价是改手册 §8.5.2 ② 的 9 个坐标 | T30-01（仅影响「展开/收拢」的明显程度，不阻塞开工） | — |
| **§10-C** | 彩蝶「**高度**」在 2D 圆屏上如何表达？ | **T30-03（阻塞 `trajectory_engine` 输出定义）** | **Q-5** |
| **§10-D** | Stage 07「SWIPE 离开、取消 HOLD」——RHYTHM 的 HOLD 3 s（去 MUSIC）与 5 s（仪式）是**全部取消**还是只取消 3 s？（`nest_gesture.h:78-79` 现绑死） | T30-04 | — |
| **§10-F** | Frequency：V1 已拍板不用；将来若要，接受**混合方案（3 频带 IIR + 质心）**还是坚持**完整 FFT**（需 AGENTS §10.8 审批引入 esp-dsp）？ | 未来任务 | — |
| **§10-G** | 大白蝶用现有 `butterfly_white`（128 px 源，放大到 96~112 px，**细节会变粗**）还是新出资产？ | T30-04（可降级为纯视觉调参，不阻塞开工） | **Q-1** |
| **§10-H** | 「轨迹形成完整图形」是否**必须**有拖尾？能否接受「12 个淡出小圆点组成的点串」？ | T30-04 | **Q-11** |
| **§10-L** | 是否接受「V1 不打通 COSMOS / NATURE 的跨页共享」（§5.3）？ | T30-06 | — |
| **§10-Q-13** | 是否采纳 PM 新增的 `MIC_HEALTH = DEGRADED` 中间档？（PM 已明示**不阻塞开工**） | 不阻塞 | **Q-13** |
| **§10-M**（本文新增） | `EXIT` 冻结语义要求复入「继续当前空间」，但 `nest_world_rhythm.c:892` 的 `s_layout_origin_ms` 与 `:880-889` 的 H4 运行时**目前每次进页都重置**。白蝶轨道是否也要一并改为「继续」？（彩蝶已由 PM 裁定必须继续） | T30-01 | — |

### 10.2 需真机实测（不可靠估算替代）

| 项 | 现状 | 依据 |
| --- | --- | --- |
| 帧率基线 | 世界 tick 12.5 fps；40 ms tick 时实测 11 fps 且饿死 BLE | `nest_world_rhythm.c:242-249` |
| 新增飞行彩蝶开销 | **估算 +59%~70% 重绘面积** | §2.1 推算，**未经实测** |
| 长期轨道变化的周期与幅度 | 无 | 完全未定 |
| 昼夜 / 季节半径映射曲线 | 无 | 完全未定 |
| 频带分界（250 Hz / 2 kHz）与三档映射 | 设计值 | 未实测（V1 不用） |
| 轨迹判定阈值（0.6 / 0.4 / 0.75 / 8~15 s） | 建议值 | 未实测 |
| 大白蝶 96~112 px 清晰度 | 建议值 | 需目视 |
| 拖尾圆点数量（12）与尺寸（6 px） | 建议值 | 需目视 |
| 大白蝶 REST / BREATH 呼吸幅度（0.02 / 0.04+） | 建议值 | 需目视 |

### 10.3 §10-C「飞行高度」方案建议（= T29 开放项 **Q-5**，仍开放，阻塞 T30-03）

2D 圆屏表达「高度」是固有难点。三候选，**推荐 ②**：

| # | 方案 | 优点 | 缺点 |
| --- | --- | --- | --- |
| ① | 透视缩放（高→大，低→小） | 直觉、零成本 | **与「能量大小」语义撞车**——能量大也该变大 |
| **②（推荐）** | **高度 = 亮度（`img_recolor`）+ 屏幕 Y 偏移** | 不占 zoom 通道，zoom 留给 Energy；与摄影「景深」直觉一致 | 需与 opa 通道仲裁 |
| ③ | 阴影/投影 | 物理直觉最强 | 多一个对象 + 多一块重绘区，性能预算已很紧 |

**推荐 ②**，并明确：
- **zoom 通道独占给 Energy**（Flight Language 明确 `Audio Energy → Flight Radius`，且「能量大→大」最直觉）；
- 高度走**亮度 + Y 偏移**：高 → 偏上且亮，低 → 偏下且略暗；
- opa 通道冲突时：**用 `img_recolor_opa` 兼作高度，纯 `opa` 留给生命周期淡入淡出**，两者不冲突；
- 三档偏移量（例如 ±12 px）**UNVERIFIED，需目视**。

### 10.4 登记：文档待同步项（非代码缺陷）

| 位置 | 问题 |
| --- | --- |
| `nest_world_rhythm.c:57-59` | 注释 `no even ring, no grid, no nine fixed slots` 与 `nest_rhythm_layout.c:16-33` 的九个固定基准位、与手册 §8.5.2 ② 不一致。注释滞后，需同步（§1.2） |
| `nest_world_rhythm.h:26-33` | 仍写「H4 未冻结」，但 T28 已落地 H4-1~4（`:145-163`）。注释滞后 |
| FROZEN `手册:1491` `MIC_UNAVAILABLE` | 固件从未实现（§1.5），属历史欠账 |

---

## 11. 附：引用文件与行号索引

| 文件 | 引用行 |
| --- | --- |
| `AGENTS.md` | §1（纯 C11）、§2（事实源优先级、派生规则 3）、§3（分层、L1 只允许 C 标准库）、§3.1（R1–R6）、§3.3（存量例外）、§4（三条 grep）、§9（模块清单、`nest_beat` 不要改字段）、§10.1/§10.2/§10.8、§11（文档纪律）、§12 |
| `main/nest_rhythm_layout.h` | 6-10, 45-51, 57, 60-61, 63-66, 70, 77, 80 |
| `main/nest_rhythm_layout.c` | 16-33, 37-45, 46-51, 53-79, 97-98, 100-138, 119-130 |
| `main/nest_world_rhythm.h` | 26-33, 68-76, 79, 87-90 |
| `main/nest_world_rhythm.c` | 36, 40, 45, 57-59, 65-66, 69-70, 72-80, 91-101, 103-108, 113-136, 143, 145-163, 167-177, 183-211, 216-226, 231, 236, 242-249, 255-267, 275, 280-285, 309, 317, 586-591, 596-651, 631-633, 635-641, 645-651, 679, 692-699, 700-732, 720-732, 745-762, 764-780, 826-872（837-844, 849-864）, 874-902（880-892, 900）, 969-1036, 1039-1050, 1052-1059 |
| `main/nest_beat.h` | 19-23, 26-28, 64, 67-75, 84-85, 90, 193-197, 198-208 |
| `main/nest_beat.c` | 14, 19-28, 97-131, 350, 363, 484 |
| `main/nest_audio_source.c` | 72, 115 |
| `main/nest_mic.h` | 59-62, 65 |
| `main/nest_time.h` | 13, 14, 15 |
| `main/nest_rtc.h` | 13-15 |
| `main/nest_season.h` | 19-21, 51-68（64 spread, 67 valid）, 77 |
| `main/nest_device_store.h` | 43-50, 52-71 |
| `main/nest_gesture.h` | 78-79, 99-101 |
| `main/nest_page_state.h` | 22-27 |
| `main/nest_ui.c` | 229, 1018-1026, 1111, 1250-1271, 1265-1268, 1946-1960, 665-672, 674-683, 927, 976, 1508-1509 |
| `main/assets/butterfly_color.c` | 200×200 / ARGB8888 / stride 800 |
| `main/assets/butterfly_white.c` | 128×128 / ARGB8888 / stride 512 |
| `scripts/test_nest_rhythm_layout.c` | 40-50, 67-107, 109-127, 124-126, 129-167, 133-134, 139-165, 146-147, 162, 170-241, 226-240, 246-310, 321 |
| `scripts/run_host_tests.sh` | 33 |
| FROZEN 手册 | 1417-1471（§8.5.2：1433/1434/1440/1442-1454/1463-1468）、1473-1493（§8.6：1477-1487, 1491） |
| `docs/PLAN/T28_rhythm_h4_visual_deepening_2026-10-13.md` | 155, 166-175（AC-10 在 175） |

---

*本文件为只读评估产物。文中所有 `[UNVERIFIED]` 项在真机实测前**不得**以常量形式写入固件（AGENTS.md §2 派生规则 3）。*
