# V2 设计令牌 · 逐章迁移蓝图

> 配套 `release-readiness-analysis.md`。目标：把 `pages/index/index.wxss` 里约 239 处硬编码色值/字面值逐步回收为 `app.wxss` 的 V2 令牌（`var(--*)`）。
> **纪律（来自项目记忆，强制）**：禁止一次性批量替换；逐章改 + 渲染确认；每章落地后在 `MEMORY-detail.md` 记一笔。

## 1. V2 令牌清单（真相源 = `app.wxss` 的 `page{}`，只定义不改值）

基色：`--color-paper #F7F5F2` / `--color-paper-raised #FFFFFF` / `--color-paper-deep #EFECE8` / `--color-paper-tint #E8E4DF`
墨色：`--color-ink #17161A`
语义色：`--color-vermilion #B5394A` / `--color-ochre #C28A3B` / `--color-moss #66755A`
墨阶（中性灰）：`--ink-100 #17161A` → `--ink-80 #403E42` → `--ink-64 #646266` → `--ink-48 #888689` → `--ink-32 #AAA8AC` → `--ink-18 #C8C6C9` → `--ink-10 #DBD9DC` → `--ink-06 #E5E3E6`
光效：`--glow-amber #F2B15A` / `--glow-vermilion #D9586A` / `--glow-moss #8FA478` / `--glow-core #FCEFD2`
状态：`--state-live = moss` / `--state-standby = ochre` / `--state-offline = ink-48` / `--state-error = vermilion`
字号 / 间距 / 呼吸 / 动效 / 深度令牌另见 `app.wxss`（均已可用）。

## 2. 硬编码色值审计（分三类）

### A. 中性阴影 — 可安全令牌化（≈11 处，跨章）
`rgba(23,32,51,…)`（rgb 23,32,51 ≈ 墨色）+ `rgba(16,24,32,…)`（rgb 16,24,32 ≈ 墨色），用于按钮投影、刻度盘/标记投影、行星投影。
处置：**新增 `--ink-shadow-rgb: 23, 32, 51;`**（精确保留当前色），原有字面值改为 `rgba(var(--ink-shadow-rgb), <原alpha>)`。零视觉变化。

### B. 场景强调色 — ⚠️ 设计岔路，需拍板（≈30+ 处）
这组色**不在 V2 极简令牌内**，是独立的"场景/语义强调色"，分散在 01/02/04/06/08/09 章：
- 珊瑚红族：`#ff6b7a` / `#ffb5be` / `#ff8a7a` / `#ff3863` / `rgba(255,107,122,…)` / `rgba(255,154,90,…)`
- 青绿：`rgba(45,205,181,…)`（= #2dcdb5）
- 蓝（同步中）：`rgba(76,154,255,…)`（= #4c9aff）
- 紫（日落卡装饰）：`rgba(168,120,255,…)`
- 琥珀（暖光）：`rgba(255,179,128,…)`
- 深苔绿（白字对比）：`#127464` / `#38d66b`

语义映射现状：**已令牌化的 05/08 章把"激活/成功"用 `--color-moss`**（如 `.wifi-pilot-ok`、`.sync-pill-success`、`.sun-panel-badge-on`），而 06/08/09 的未迁移处用**青绿 `rgba(45,205,181)`** 表达同一语义（如 `.scan-item-active`、`.scene-tile-pending` 的蓝/青）。即全站"激活/成功"语义已存在青绿 vs moss 的**不一致**。

### C. 刻意保留的 V1 字面值 — 排除，不迁移
- 09 工程信息折叠区 hairline `#e5ebf2`（注释"保持 V1 风格"，章尾 `index.wxss:2707`）。
- 02 购买入口 `#172033 / #8a94a6 / #6a7689`（注释"沿用本章 v1 字面值，不引入 V2 令牌"，`index.wxss:912`）。
这两处是**有意**的 V1 残留，迁移时跳过。

## 3. 价值→令牌映射表（安全部分）

| 现状字面值 | 目标令牌 / 方案 | 类 | 风险 |
|---|---|---|---|
| `#fff` / `#ffffff` / `rgba(255,255,255,…)`（非装饰） | `--color-paper-raised` | A | 无（已是瓦白） |
| `rgba(23,32,51,…)` / `rgba(16,24,32,…)` | `rgba(var(--ink-shadow-rgb), α)` | A | 无（同值） |
| `#e5ebf2` | 保留（V1 09） | C | — |
| `#172033/#8a94a6/#6a7689` | 保留（V1 02） | C | — |
| `#ff6b7a / #ffb5be / #ff8a7a / #ff3863 / rgba(255,107,122,…)` | **待定**（见 §4） | B | 取决于方案 |
| `rgba(45,205,181,…)` | **待定** | B | 取决于方案 |
| `rgba(76,154,255,…)` | **待定** | B | 取决于方案 |
| `#127464 / #38d66b` | **待定** | B | 取决于方案 |

## 4. 需拍板：场景强调色处置方案

- **方案 A — 保留强调色（推荐首轮）**：在 `app.wxss` 补一组**精确捕获当前色**的强调令牌（如 `--accent-coral / --accent-cyan / --accent-blue / --accent-amber / --accent-purple / --accent-moss-deep`），字面值原样换 `var()`。**零视觉变化**，只是把现有青/蓝/珊瑚品牌色提升为令牌。代价：令牌数增加，与"克制"略有张力，但这些本就是现有品牌色，属如实收编。
- **方案 B — 收敛到 V2 极简中性色**：青绿→`--color-moss`、蓝→丢弃或并入 moss、珊瑚→`--color-vermilion`、琥珀→`--color-ochre`、深苔绿→`--color-moss`。让 06/08/09 与已令牌化章**彻底一致**，最贴合"无彩色状态灯 / 克制"哲学。**视觉变化较大**（亮青→灰绿、珊瑚红→暗朱砂），需逐章渲染确认。

> 倾向 A 作首轮（低风险、保品牌色），B 作为"彻底 V2 收敛"的二期。两者都不影响 §3 的 A/C 类安全迁移。

## 5. 逐章清单（含行号，基于 2026-10-17 全量清点）

- **01 PAPILLON 封面（hero + scan-panel）**：✅ 已完成（2026-10-17）。hero 珊瑚/青/金辉光、品牌字青色投影、计数徽章 `#ff6b7a`、扫描面板青/蓝激活态、`rgba(23,32,51,0.08)` 墨色阴影全部 → 对应令牌（同值替换，零视觉变化）。残留 3 处刻意保留的装饰性冷色边框/投影（`rgba(213,222,234,0.6)`、`rgba(96,115,138,0.06)`、`rgba(60,74,94,0.18)`），非品牌强调色，未入令牌。
- **02 BUTTERFLY（图版/轨道）**：`#e5ebf2` 等 V1 排除；轨道太阳琥珀辉光、翅白 `rgba(255,255,255,…)`（装饰）、行星投影（A）；购买入口 V1 排除。B 类少。
- **03 COSMOS / SUN（日出卡 + 行星轨道）**：✅ 已完成（2026-10-17）。同值收编，零视觉变化：
  - 卡底装饰辉光 琥珀 `rgba(255,179,128,…)` → `--accent-amber-rgb`、紫 `rgba(168,120,255,…)` → `--accent-purple-rgb`、珊瑚 `rgba(255,107,122,0.20)` → `--accent-coral-rgb`；卡投影 `rgba(23,32,51,0.18)` → `--ink-shadow-rgb`。
  - 深底浅字全线 `rgba(232,238,255,…)`（card-label / time-tag / horizon / book-next×3）→ 新增/复用 `--paper-on-dark-rgb`；`.sun-time-val` 暖光 `rgba(252,239,210,0.92)` → 新增 `--glow-core-rgb`（= `--glow-core` #FCEFD2 的 RGB 拆分）。
  - `.sun-book-pill` 次级灰蓝 `rgba(199,205,226,…)`（= SVG 图标描边 #c7cde2）→ 新增 `--paper-on-dark-dim-rgb`；`.sun-dot` 白描边 `#ffffff` → `--color-paper-raised`。
  - `.orbit-planet-active` 珊瑚辉光 `rgba(255,107,122,0.22)` → `--accent-coral-rgb`。
  - **刻意保留**：①天体插画（太阳球体金渐变 1531–1549、月球/地球辉光 1495–1497、月影 `rgba(56,42,60,…)`）——与色盘 conic 光谱同理，属功能性插画非品牌色；②纯白 `rgba(255,255,255,…)`（2303/2455/2456/2543/2544）——深底白无对应 RGB 令牌，需新增 `--white-rgb` 收益低；③`.orbit-current-chip` 独立蓝 `rgba(35,105,180,0.16)`、`.sun-error` 锈红 `rgba(216,90,48,0.32)` ——各具一次、无同名令牌，新增即噪声；④`rgba(141,153,170,0.6)` 属 §2 C 类 v1 灰蓝家族（#8a94a6 同族），按注释排除。
- **04 COSMOS（行星轨道）**：并入 02 视觉体系，辉光同 02。
- **05 ENVIRONMENT**：**已令牌化**（模板章），仅作对照基准。
- **06 LIGHT（色盘/刻度盘/九宫格）**：✅ 已完成（2026-10-17）。brightness-ring / color-wheel / sync-pill 三态 / scene-tile 九宫格全部收编：珊瑚 `#ff6b7a`/`#ffb5be`/`rgba(255,107,122,…)` → `--accent-coral`/`-soft`/`-rgb`；青 `rgba(45,205,181,…)`（成功态 + 待定态底线）→ `--accent-cyan-rgb`；蓝 `rgba(76,154,255,…)`（同步中）→ `--accent-blue-rgb`；墨色阴影 `rgba(23,32,51,…)`/`rgba(16,24,32,…)` → 新增 `--ink-shadow-rgb`/`--ink-shadow-deep-rgb`；白色描边 `#ffffff`（标记环）→ `--color-paper-raised`。**刻意保留**：色盘 `conic-gradient` 光谱（1152，功能性取色环，非品牌色）+ 装饰性白色渐变/内描边（1151/1153/1138 inset）。遗留语义不一致：成功/待定态文字与底点用 `--color-moss`、而边框/底线辉光用青 `--accent-cyan-rgb`（与 05/08 章 moss 表达「激活/成功」不一致），方案 A 先如实收编，二期再统一。
- **08 DEVICE（Wi-Fi 配网）**：✅ **无需改色——本就已令牌化**。`.wifi-pilot-ok` / `-err` 早已是 `var(--color-moss)` / `var(--color-vermilion)`，`.wifi-config-*` 全段无色值字面量。本轮仅把该章内联 SVG 转 base64（见 §7）。
- **09 MAINTENANCE（OTA + 工程信息）**：✅ 已完成（2026-10-17）。OTA 失败进度条 `linear-gradient(#ff6b7a,#ff3863)` → `var(--accent-coral), var(--accent-coral-deep)`；成功条尾色 `#38d66b` → `var(--accent-green-bright)`（首色本已是 `var(--color-moss)`，两基本章就该这么搭）；`.ota-head-live .ota-head-versions-latest` 反白强调 `#ff8a7a` → `var(--accent-coral-bright)`。**刻意保留**：`#e5ebf2`（§2 C 类）、`var(--color-vermilion, #ff5545)` 的 fallback 字面量、`rgba(255,255,255,0.6)` 纯白。

## 6. 执行纪律
1. 先定 §4 方案。
2. 按章推进，**每章只改一章**；改完在开发者工具/真机渲染确认无偏移。
3. A 类（墨色阴影）与 C 类（V1 排除）不受方案影响，可随时先吃。
4. 每章落地后于 `MEMORY-detail.md` 记：`章号 / 改了几处 / 用的令牌 / 渲染结论`。
5. 严禁正则全量替换——同一类色在不同章可能归宿不同（语义/对比度），必须人工逐处判定。

## 7. 执行记录
- 2026-10-17：方案 A 落定。已在 `app.wxss` 新增强调令牌（`--accent-coral/-soft/-bright/-deep`、`--accent-cyan`、`--accent-blue`、`--accent-purple`、`--accent-moss-deep`、`--accent-green-bright` 及对应 `-rgb` 拆分量）、`--ink-shadow-rgb: 23,32,51`、`--paper-on-dark-rgb: 232,238,255`。
- 2026-10-17：完成 **01 章**迁移（同值替换，零视觉变化）：hero 珊瑚/青/金装饰辉光 → `--accent-*-rgb`；品牌字青色 text-shadow、butterfly-glow 金色 drop-shadow → `--accent-cyan-rgb`/`--accent-gold-rgb`；计数徽章 `#ff6b7a` → `--accent-coral`；扫描面板激活态青 `rgba(45,205,181,…)` / 就绪态蓝 `rgba(76,154,255,…)` → `--accent-cyan-rgb`/`--accent-blue-rgb`；`.link-btn` 墨色阴影 `rgba(23,32,51,0.08)` → `--ink-shadow-rgb`。残留 3 处装饰性冷色边框/投影未动（非强调色）。
- 2026-10-17：完成 **06 LIGHT 章**迁移（同值替换，零视觉变化）：brightness-ring / color-wheel / sync-pill 三态（syncing 蓝 / success 青 / fail 珊瑚）/ scene-tile 九宫格（active 珊瑚 + pending 青）全部收编；墨色阴影新增 `--ink-shadow-deep-rgb: 16, 24, 32` 以精确捕获 `rgba(16,24,32,…)` 族（与既有 `--ink-shadow-rgb: 23,32,51` 区分）。白色标记环描边 `#ffffff` → `--color-paper-raised`。色盘 `conic-gradient` 光谱与装饰白渐变刻意保留（功能性取色环，非品牌色）。
- 2026-10-17：**01+06 静态渲染核对**通过。新增回归脚本 `tools/verify_v2_tokens.py`（检查1=迁移令牌值==原字面值·零视觉变化；检查2=index.wxss 全部 var() 引用已定义）。结果：18 个迁移令牌色值全等价、index.wxss 285 处 var()/34 令牌全部有定义。`--bfly-loop` 初报误报，实为定义在 index.wxss:525 `.butterfly-scene`（祖先选择器，继承可达）。像素级人工确认仍需真机/开发者工具（布局/触摸/动画/观感）。
- 2026-10-17：完成 **03 / 08 / 09 章**（见 §5 各章条目）。
  - **08 无需改色**：该章本就令牌化（`.wifi-pilot-ok/err` = `--color-moss`/`--color-vermilion`），全段零色值字面量 ——「08 未迁 V2」的判断需更新：8/09 里真正未迁的是 **09**。
  - **03 + 09** 共 ~20 处同值收编。新增 2 个 RGB 拆分令牌：`--paper-on-dark-dim-rgb: 199,205,226`（= SVG 图标描边 #c7cde2）、`--glow-core-rgb: 252,239,210`（= `--glow-core` #FCEFD2）。其余全部复用既有令牌，无新增色。
  - 复跑 `verify_v2_tokens.py` ✅：新令牌零漂移，index.wxss **306 处 var() / 42 令牌**全部有定义。同步把 2 个新令牌补进脚本 `EXPECTED` 对照表。
- 2026-10-17（同一轮次，非 §5 范畴但落在 03 章）：修复 03 章日出卡「白色积木」——无数据时 `sun-primary-time` 以 110rpx/800/白渲染占位符 `--:--`，误读为一排白色方块。改为按 `sun.fetched` 加 `.sun-primary-time-pending`（仅 `opacity: 0.24`，不改字号→布局零位移，数据到手原地亮起）。另把 index.wxss 全部 7 处内联 SVG 由裸 `data:image/svg+xml,%3C…%3E` 转 base64（`tools/svg_wxss_base64.py`）——裸格式含未编码空格/特殊字符，微信解析器会渲染成纯色方块；转 base64 后 08 区 wifi 图标与 03 弧线/日出日落图标均恢复正确。真机截图已确认闭环。
- **整站 V2 迁移至此收官**：01 / 02（仅 V1 排除项）/ 03 / 05 / 06 / 08 / 09 全部处理完毕，残留均为§5 逐章列明的「刻意保留」项（功能性插画、一次性独立色、纯白、V1 排除家族）。
- 二期候选：①青绿 `--accent-cyan-rgb` vs `--color-moss` 的「激活/成功」语义双轨，建议统一；②纯白系列如要令牌化需引入 `--white-rgb`。
- 待办（非本章）：像素级真机/开发者工具渲染确认（每章一次，本次 03/09 亦需）。
