# PAPILLON Nest · 逐屏契约 + 需求池（PRD）

> 角色：产品经理（许清楚）｜团队：software-papillon-nest｜主理人：齐活林
> 产出定位：**上游客商契约**。下游架构师（高见远）据此做架构分析与 Coding 规划，故本文按「可直接施工」粒度编写。
> 语言：中文｜技术表达：纯 C（`nest_*` 模块、`_t` 后缀、指针传参）、ESP-IDF v6.0.2、LVGL 9
> 屏：ST77916 360×360 **圆形** QSPI｜触摸 CST816｜RTC PCF85063｜IMU QMI8658｜ESP32-S3R8 / 16 MB Flash / 8 MB PSRAM

## 0. 输入基线与读取清单

| 类别 | 文件 | 使用方式 |
|---|---|---|
| 产品基线（最高优先） | `docs/PAPILLON_Nest_V2.0.1_Experience_Architecture_FROZEN.md` | 已冻结体验架构，作为目标屏数与交互语言的**唯一裁决源** |
| 工程冻结计划 | `docs/PAPILLON_Nest_计划工作_V1.9.md` | 模块清单 / 数据结构 / Freeze Order / Coding Task 15 条 |
| 产品主基线 | `docs/PAPILLON_Nest_Product_Design_Master_V1.8.5.docx`（等价文本 `/tmp/papillon_docx.txt`）、`.pptx`（等价 `/tmp/papillon_pptx.json`，本次已逐 slide 提取） | 五世界 / LifeMode / 灯效 / 验收 |
| 设计对话原始记录 | `docs/PAPILLON_Nest_完整对话记录_V1.8.5.md`（2185 行） | 逐页语义、TAP/SWIPE/HOLD、Recovery、Saver、Pairing、Slot |
| 第 1 页专项 | `docs/page1_dial_plan.md` | 表盘布局（**现状**描述已过期；**布局目标**仍有效） |
| 第 4 页专项 | `docs/page4_music_plan.md` | **现状**描述已过期；**硬件/引脚/1-bit SDMMC/双音源架构**仍有效 |
| BLE 配网（已落地） | `docs/phase4_ble_provisioning.md` | GATT `9f7d0010~0013`、按需广播、角色约束 |
| 硬件依据 | `docs/ESP32-S3-Touch-LCD-1.85C_HW_interface_analysis.md` | 原理图级引脚/总线（含 IO15/16/17 勘误） |
| 前身设计稿 | `docs/esp32_ui_design.docx`（4 屏、12 LED、JSON、C3） | **已作废的产品形态**，仅用于解释冲突来源 |
| 代码真相 | `README.md` + `main/*.c/.h` | 判定「已实现 / 未实现」的唯一依据 |
| 工程约束 | `AGENTS.md` | 模块规则、禁 C++（**页面数说法已过期**） |
| 过期汇总 | `docs/solution_summary.md` | 标注为过期，不作依据 |

> 注：`AGENTS.md:34` 与 `docs/solution_summary.md:5` 引用的 `docs/v0_prototype.md` **在仓库中已不存在**（`find` 无结果），属过期引用。

---

## 1. 基线声明与裁决表

**裁决优先级**：已冻结 > 版本号最高 > 日期最晚 > 与代码真实实现相符。
**两类区分**：`[文档过期]` = 用旧的现状描述，直接以新基线覆盖；`[产品分歧]` = 两条真实现路线冲突，需用户拍板。

| 编号 | 冲突点 | 各方说法 | 裁决 | 裁决依据 | 需用户拍板 |
|---|---|---|---|---|---|
| 1 | 页面数 | 代码/README=**4 页**；`AGENTS.md:37`+`solution_summary.md:7`=**3 页**；`page4_music_plan.md` 按第 4 页=MP3；设计=**5 世界** | **目标 5 世界 + 屏 0 开机段（非世界）**；当前代码 4 页；"3 页"作废 | V2.0.1 已冻结且版本最高（`..._FROZEN.md:4-6,176-189`）；`nest_ui.h:12-17` 实测 4 页枚举；屏 0 由用户本轮确认 | 否（第 5 屏本期范围**已定：Q3=A 要做**） |
| 2 | 第 1 页命名 | V1.8.5 docx/pptx、对话记录=`**HOME**`；`计划工作_V1.9` §4.2、V2.0.1=`**TIME**` | **屏名取 TIME**；HOME 作为 V1.8.1 历史别名（同屏同义） | V2.0.1 FROZEN §4 表 + V1.9 §4.2 表（更晚、更高版本） | 否 |
| 3 | 第 1 页内容（温湿度） | README/代码有温湿度；`page1_dial_plan.md:20` 先说"先不放"；V1.8.5 说"时间是唯一主信息" | **移除蝴蝶温湿度**；改为**联网天气**；屏 1 常驻仅"时间 + Wi-Fi 图标" | docx §8（`/tmp/papillon_docx.txt:46`）"时间是唯一主信息"；**用户本轮明确裁决（Q1=A）**，原"降级为非常驻"作废 | **已定（Q1=A）** |
| 4 | MUSIC 屏语义 | 代码/README=传统 MP3 播放器（封面/频谱环/进度条/切歌）；V1.8.5=**Listening Field**，明令"**禁止默认 Waveform / Spectrum / EQ UI**""不是音乐播放器" | 目标语义=**Listening Field**；播放能力保留为 `AUDIO_SD` 音源，但频谱/封面/进度条**不得作为主视觉** | docx §11（`:52`）+ pptx slide13"禁止默认 Waveform / Spectrum / EQ UI"；对话记录 `:1000-1006` | **是（Q2）** `[产品分歧]`（需推翻已上机播放器 UI） |
| 5 | LifeMode 档数 | docx §1 / pptx slide6=**5 档**（无 TRIAD）；docx §5 表 / 对话记录 §3 / V1.9 §3=**6 档**（含 `3=TRIAD`） | **6 档**：`EMPTY/SOLO/DUET/TRIAD/SWARM/UNITY`（0/1/2/3/4–8/9） | 三处一致：对话记录 `:95-116`、V1.9 `:71-92`、V2.0.1 §11-12 有 TRIAD 独立章节 | 否（判为 docx/pptx 排版漏项） |
| 6 | 蝴蝶 MCU | pptx slide3=`Butterfly ESP32-C6`；实际=**ESP32-C3** | **ESP32-C3** | `phase4_ble_provisioning.md:3` 明写 ESP32-C3，且与工程实际一致 | 否（pptx 笔误） |
| 7 | LED 数量 | `esp32_ui_design.docx`=**12 颗**（每翼前 3+后 3）；V1.8.5/V1.9=**24 颗**（L1~L12/R1~R12） | **24 颗** | V1.9 §7 `:340-345` + pptx slide15；前身稿为已作废形态 | 否 |
| 8 | ESP-NOW 协议形态 | 前身稿=**JSON 下行 + 星形 Master/Slave**；实际=**二进制命令字节 + 广播 fire-and-forget + 18 帧突发** | **二进制广播**（唯一有效形态） | `README.md:70-95`、`nest_espnow.h:12-25`、`nest_espnow.c` 实现 | 否 |
| 9 | 交互语义 | 设计=TAP/SWIPE/**HOLD** 三层（3s EXIT_ARMED / 5s DESTRUCTIVE / Dissolve 二次确认）；代码仅有左右切页、上下切灯效/切歌、环拖动，**HOLD 全套未实现** | **以设计为契约**，HOLD 状态机列为 P1 缺口 | V2.0.1 §8 `:345-411`、V1.9 §4.3 `:170-198`；`app_main.c:257-262` 中 `LONG_PRESS` 仅触发刷新快照 | 否（缺口明确） |
| 10 | MIC 归属 | V1.8.5 RHYTHM(第5屏) 依赖 **MIC→Beat Engine（ES7210）**；`page4_music_plan.md:26` 写"ES7210 本方案不用" | **ES7210 归 RHYTHM 所有**；MUSIC(第4屏) 用 `AUDIO_SD`；**SD 与 MIC 永不同时 active** | 对话记录 `:1686-1728` Audio Source Manager 唯一所有者 + `:1716`"SD+MIC 永不同时 active"；`nest_audio.h:19`"ES7210 record path not wired" 佐证尚未接线 | **已定（Q3=A：RHYTHM 本期要做；ES7210 须接线，见 C8）** |
| 11 | 版本号两套体系 | 产品 V1.8.5/V1.9/V2.0.1 ↔ 固件 `version_code=68 / build=75`（云端 OTA），无映射 | 建立**产品版本 ↔ 固件版本**映射表；**本期发布号 = 产品 V1.9.0**；映射规则见 `coding_plan.md §3.6`（定稿版） | 两套体系各自独立，无任何文档给出映射 | **已定（Q4：V1.9.0）** |
| 12 | 数据结构语言 | 设计文档全为 C++（`enum`/`struct`/`& context` 引用传参）；`AGENTS.md:60` 禁 C++ | **全部转 C**：`*_t` 后缀 + 指针传参（如 `void recover_experience(const recovery_context_t *ctx)`） | `AGENTS.md:60`"Do not introduce C++"（工程硬约束） | 否 |
| 13 | Global Saver | 对话记录定"5 分钟无触摸→Saver（停高频动画、MIC/BEAT 降级、低亮度、保留 pairing/page/device state）"；代码未实现 | **契约采纳**，列 P1 | 对话记录 `:1730-1753`、docx §17（`/tmp/papillon_docx.txt:77`） | 否 |
| 14 | 小程序边界 / BLE 角色 | `phase4_ble_provisioning.md`=小程序与终端唯一交集=**BLE 配网**；V1.9 §9=BLE 用于**初始配对/配置**；代码现状 BLE 主要用途=**连蝴蝶读状态** | **三层并存的物理层角色，不矛盾**：①central→蝴蝶（读状态，主用途，已实现）②peripheral→小程序（配网，已实现）③ESP-NOW→群控下行（已实现）。**BLE Unicast 单蝶定向控制**尚未实现，列 P1 | `README.md:33-45` + `nest_ble_central.c:28,295,474` + `phase4_ble_provisioning.md:30-40` | 否（可澄清；unicast 缺口见需求池） |

### 1.1 过期标注清单（不整篇作废）

| 文档 | 过期部分 | 仍有效部分 |
|---|---|---|
| `AGENTS.md` | `:37`"当前 UI 是 3 页"、`:38-39`"温湿度是 planned extension" | 模块规则、禁 C++、Git/构建约束、圆屏安全边距规则 |
| `docs/solution_summary.md` | 全篇"3 页 / MP3 未实现 / 温湿度不显示" | 无（仅作历史） |
| `docs/page4_music_plan.md` | `:4-9`"音频输出未接线 / 视觉假数据"（V0.7 起已真实出声） | `:18-39` 引脚/1-bit SDMMC 选型、双音源架构、`:158-170` 风险（I2C 互斥等） |
| `docs/page1_dial_plan.md` | `:20`"先不放温湿度"（与代码现况冲突） | 纯黑底、中心表盘、`lv_scale` 刻度复用的布局目标 |
| `docs/esp32_ui_design.*` | 整体产品形态（4 屏/12 LED/JSON/C3） | 引脚的早期参考（已被硬件分析文档取代） |

---

## 2. 逐屏契约表

### 2.0 圆屏几何基线（所有屏共用）

- 逻辑画布 360×360，**屏心 = (180,180)**，外半径 R180。
- **安全内容半径 Rsafe = 168 px**（留 12 px 出血，避免圆角裁切）。超出 Rsafe 的元素只允许是无语义装饰（刻度/光晕）。
- 分区：**上区**（y 80–140，距心 40–100）｜**中区**（距心 ≤ 60）｜**下区**（y 240–300，距心 60–120）。
- 已实现几何（可直接复用，均以屏心为原点）：
  - 表盘刻度 `outer_radius=175 / inner=163 / 整点 150`（`nest_ui.c:518-519`）；数字刻度 `r=126`（`:538`）；时针/分针/秒针长度 `82/120/150`（`:408`）。
  - 原温湿度标签对齐 `(-68,-46)` / `(+68,-46)`（`nest_ui.c:552,554`）—— **目标：移除**（用户已裁决，Q1=A，见 §6）；该左右两处位置可复用给天气（形态待定，见 C5）。
  - Wi-Fi 图标三段弧对齐 `(0,-95)`（`nest_ui.c:568,577`）。
  - 颜色页：色相环 `r 58→132`，亮度环 `r 140→180`；标记 `r 96 / 161`（`nest_ui.c:61-66`、`:1185-1193`）。
  - 开机段（屏 0）：白蝶飞入起点 `(352,412)` → 中控 `(8,96)` → 落点 `(180,172)`；彩蝶飞出 `(198,-36)` → 屏外 `(468,-118)`（`nest_ui.c:37-46`，均为 360×360 画布坐标，非屏心相对）。
- 字号层级：主信息 `montserrat_24`（表盘数字）；次要信息 `montserrat_20`（**天气/状态**，原为温湿度，已改）；标题/状态沿用现有 `make_label` 家族。

---

### 屏 0 / BOOT / Awakening（开机段，**不参与左右滑的世界序列**）

> 用户原话（照抄）：「0。开机动画 白色蝴蝶飞入 彩蝶飞出 如果当天是24节气的一个 按节气嵌入相对应的元素 飞出后 进入1.表盘」
> **定位**：屏 0 是**开机流程段**（boot sequence），不是 5 个世界之一；不计入世界序列，也不可左右滑抵达。

| 字段 | 内容 |
|---|---|
| 屏号 / 世界名 / 精神内核 | 0 / BOOT / Awakening（开机唤起；非世界） |
| 一句话产品语义 | **白蝶飞入 → 彩蝶飞出；若当天"处于节气"，按节气嵌入对应元素；飞出后进入屏 1 表盘** |
| 当前代码状态 | **部分实现**（节气元素未实现）。boot 动画已实现：总时长 `NEST_UI_BOOT_DURATION_MS 18000U`（`nest_ui.c:36`）；五相位 `FLY_IN→LANDING→BREATHING→FLY_OUT→FADE→COMPLETE`（`:75-80`，时间阈值 `:51-55`）；素材 `assets/butterfly_white.c` + `assets/butterfly_color.c`（`nest_ui.c:18-19`）；入口 `nest_ui_show_boot()`（`:1010`，由 `app_main.c:332` 调用）；结束 `boot_finish()` 滑入 `NEST_UI_PAGE_ENV`（`:707-718`）。**「按节气嵌入元素」为新增，未实现** |
| 屏内内容元素 | ① 白色蝴蝶（飞入相位，`butterfly_white`，zoom 128，`nest_ui.c:37-42,49`）② 彩色蝴蝶（飞出相位，`butterfly_color`，`nest_ui.c:43-46,50`）③ 中心表盘/光晕（`boot_dial`/`boot_glow`，落点对准屏心 `(180,172)`≈屏心 180,180，`:41-42`）④ **节气元素（新增，未实现）**：按当天节气嵌入的装饰/色彩/物候元素，位置与形态待定（判据见 C3）。所有元素受 Rsafe=168 约束；飞入/飞出轨迹允许短暂超出 Rsafe（无语义装饰） |
| 交互点清单 | ① **无主动触摸交互**（开机段自动推进，`boot_timer` 驱动；`nest_ui.c:127,882`）② 现有代码在 `boot_finish()` 后 `pause_boot_timer()`（`:697-705,715`）—— **"触摸跳过开机动画"当前未实现**（若需要另开需求） |
| 数据来源 | 动画相位：`s_ui.boot_phase` + `boot_phase_from_time()`（`nest_ui.c:743-754,882`）。**节气数据（新增）**：需在**动画开始前**已就绪（见下行「硬约束」）；依赖节气模块（与屏 3 NATURE 同一数据源，见 `docs/engineering/nature_screen_research.md`） |
| 硬件依赖 | QSPI 屏（D0–D3=46/45/42/41、CLK=40、CS=21、BL=5、RST=EXIO2）；图像素材需 Flash/PSRAM。**不依赖触摸**；节气需 RTC 日期（`nest_rtc.c`） |
| 上下游联动 | **无下行灯效命令**。⚠ **硬约束**：本屏把「节气数据的可用时机」从屏 3 **提前到开机阶段** —— 节气模块必须在 boot 动画开始前完成初始化并给出「当前节气」，否则屏 0 无法嵌入节气元素（**此约束由主理人转发架构师**） |
| 验收标准 | 总时长 **18000 ms**（`nest_ui.c:36`）；分相位阈值 7000 / 12000 / 14500 / 17000 / 18000 ms（`:51-55`）；结束时正确落到屏 1（`boot_finish()`→`NEST_UI_PAGE_ENV`，`:717`）；**节气元素**：当天"处于节气"时嵌入（判据见 **C3：已按推断 ②＝按当天所处节气执行**） |

---

### 屏 1 / TIME / Presence（历史别名 HOME）

| 字段 | 内容 |
|---|---|
| 一句话产品语义 | **「我和你一起存在。」时间是唯一主信息；低振幅 Life Breath；不常驻设备拓扑**（`..._FROZEN.md:179`；docx `/tmp/papillon_docx.txt:46`；pptx slide8）。用户原话：「表盘只显示 **表盘时间 + Wi-Fi 图标**」 |
| 当前代码状态 | **部分实现**。黑底表盘 + 三针动画已实现（`nest_ui.c:398-422`、`:508-554`）；右上角 Wi-Fi 图标已实现（`:556-577`）；温湿度标签已实现且**常驻**（`:550-554`）—— **用户已裁决移除**（Q1=A，见 §6），改为**联网天气**（待建，R25） |
| 屏内内容元素 | ① 60 刻度环（r150–175）② 12 数字刻度（r126，`montserrat_24`）③ 时/分/秒三针（r82/120/150，色 `0xD9D9DE/0x3A3A3F/0xFF8C2B`）④ 右上 Wi-Fi 三弧+点（距心 R95，色 `#4A5262` 离线 / 亮白在线）⑤ **天气信息（新增，形态待定 C5）** ⑥ **Life Breath 低振幅呼吸（已确认保留，周期约 4200 ms）**。常驻元素**只有时间 + Wi-Fi 图标**；**不显示蝴蝶温湿度** |
| 交互点清单 | ① 点按 Wi-Fi 图标（命中区 `NEST_UI_CONTROL_WIFI_CONFIG`，`nest_ui.c:1200`）→ **发配网请求/打开配网** → 立即 → 屏上引导浮层 + BLE 按需广播（`nest_wifi_ui_open()` + `nest_wifi_prov_set_mode(true)`，`phase4_ble_provisioning.md:97`）→ **已实现**（动线简化见 C1/R26）② 点按屏幕其他区域 → 刷新当前蝴蝶状态快照（`app_main.c:211-218`）→ **已实现** ③ 本屏无左右滑（左右滑=切世界） |
| 数据来源 | 时间：`nest_time_get_local()` ← `nest_rtc.c`（**主源，离线可显示**）+ SNTP（**仅作时间校准**）（`nest_time.h:15`）；Wi-Fi 态：`nest_wifi_get_state()`（`nest_wifi.h:22-28` 五态）；**天气：天气模块（待建，R25）**，数据源/定位待定（C4）。**不再读取** `nest_device_store` 的 `status.temperature_c_x100` / `humidity_percent_x100`（`nest_papillon_protocol.h:56-57`） |
| 硬件依赖 | QSPI 屏（D0–D3=46/45/42/41、CLK=40、CS=21、BL=5、RST=EXIO2）；触摸 I2C（1/3/4）；RTC/IMU I2C（11/10，RTC INT=9）。见 `..._HW_interface_analysis.md` §10；天气需 Wi-Fi 联网 |
| 上下游联动 | 无下行灯效命令；上行仅 BLE 状态 notify（`NEST_PAPILLON_STATUS_VERSION 3`，`nest_papillon_protocol.h:11`）；`07` 请求状态（`:29`）。**本屏不再向电子蝴蝶获取温湿度**（用户原话；改为联网天气，见 R25） |
| 验收标准 | 时间可**离线运行**（RTC 主源，Wi-Fi 仅校时；README `:42`）；**Life Breath 周期约 4200 ms、gain 0.015–0.045**（对话记录 `:620-624`，**已确认保留**）；Time morph 180–240 ms（`:616-617`）；点按响应 80–250 ms（`:1920`）；Wi-Fi 图标点击后 ≤1 个交互步进入配网（见 C1）；**断网时天气区域须优雅降级/隐藏**（形态由 C5 决定） |

---

### 屏 2 / COSMOS / Explore（代码「效果页」）

| 字段 | 内容 |
|---|---|
| 一句话产品语义 | **「这里还有更大的世界。」Space first, stars second；星星是空间实体不是 UI 控件；主运动 DRIFT**（`..._FROZEN.md:180`；docx `/tmp/papillon_docx.txt:48`；对话记录 `:687-756`）。⚠ 其中「星星不是 UI 控件 / Tap=Attention 只让周围响应」等语义**依赖多蝶空间关系**，**本期不实现**（见下「多蝶未决」） |
| 当前代码状态 | **本期已实现（单蝶）**。已实现"9 颗行星效果选择器"（`nest_ui.c:157` 行星名数组、`:424-447` 选中态、`:611` 标签）：点选行星 → 下发 `0E~16` → **单只蝴蝶**显示对应灯效（`app_main.c:201-202,69-87`）。**即为本期交付能力** |
| 屏内内容元素 | ① 行星/星点阵列（9 个，围绕屏心环布）② 当前选中项高亮（zoom +50 / 其余 `LV_OPA_80`，`nest_ui.c:428-437`）③ 名称标签（`s_planet_names`：水星…冥王星）④ 背景近黑、低饱和。**本期 = 星空视觉 + 行星选择**（视觉层目标见 R28） |
| 交互点清单 | ① 点按行星（`NEST_UI_CONTROL_EFFECT`，`nest_ui.c:1262`）→ 下发对应行星命令 `0E~16`（`nest_papillon_protocol.h:36-44`）→ 立即 → ESP-NOW 广播 + BLE 写 → **已实现 · 本期交付**（`app_main.c:201-202,69-87`）② 上下滑 → 切换效果 `nest_ui_select_next_light_effect(±1)`（`app_main.c:237-255`）→ **已实现 · 本期交付** ③ ~~点按星星 = **Tap=Attention**（周围场响应、**不每次全体响应**，对话记录 `:728-738`）~~ → **依赖多蝶空间关系，本期不实现**（未决） |
| 数据来源 | 效果索引：`nest_ui.c` 内部 `s_ui.effect_index`；`nest_ui_select_light_effect(index)`（`nest_ui.h:60`） |
| 硬件依赖 | 仅屏 + 触摸；无额外外设 |
| 上下游联动 | 下行 ESP-NOW 广播行星命令 `0E~16`（fire-and-forget，18 帧突发，`README.md:76-79`）；BLE 复用同一命令字节。**本期作用对象 = 单只蝴蝶** |
| 验收标准 | 点按响应 80–250 ms；drift 2–12 s、page transition 350–450 ms（对话记录 `:762-765`）；**不做**流星雨/爆炸/银河旋转/高密度粒子秀（`:751-757`）。~~星星 star response 100–250 ms（`:761`）~~ → 多蝶语义，**本期不适用** |
| ⚠ 多蝶未决 | **本期收窄为「单只蝴蝶」**（用户原话："目前的功能是按一只电子蝴蝶做的，只控制一只蝴蝶的灯效"）。**接入 2/3/9 只时的交互，用户明确"还没想好如何交互"** → **登记为未决项，本期不实现、不发明**。详见 §6.3 |

---

### 屏 3 / NATURE / Living

| 字段 | 内容 |
|---|---|
| 一句话产品语义 | **「世界正在变化。」24 节气=连续世界状态；核心运动 GROW = seed→sprout→growth→bloom→fade→return；Natural Time = life time**（`..._FROZEN.md:181`；docx `/tmp/papillon_docx.txt:50`；对话记录 `:795-975`） |
| 当前代码状态 | **未实现**。当前代码第 3 页是"快速颜色 + 亮度环"（`nest_ui.h:15` `NEST_UI_PAGE_COLOR`），**不属于五个世界中的任何一个**，是纯控制页 |
| 屏内内容元素（目标） | ① 节气氛围层（光/色温/breath/粒子密度，对话记录 `:858-864`）② 动物/植物呼吸式慢动效（内→中→外 8–20 s，`:904-909`）③ **Layer C（信息层）= 节气 + 候序 + 候名**，如 **`惊蛰三候 · 鹰化为鸠`**（用户已定 Q8）；**默认隐藏**，仅在 Attention / 每日一次时短暂浮现（保持"Show, don't tell"，`:873-878`）④ **不做**"春=绿/夏=红"式直白配色（`:880-887`） |
| 交互点清单（目标） | ① 点按 → Touch Nature：`touch→disturbance→field response→return`（`:911-922`）② 无固定"节气按钮"（`:815`"节气不是按钮"）③ 左右滑=切世界（NATURE↔COSMOS/MUSIC） |
| 数据来源（目标） | 系统日期 → 节气查表（含**候序 / 候名**，算法与 72 候清单见 `docs/engineering/nature_screen_research.md` §1/§2；`nest_time.c`/`nest_rtc.c`）；当前无 NATURE 模块 |
| 硬件依赖 | 屏 + 触摸 + RTC（日期）；无额外外设 |
| 上下游联动 | 按 LifeMode 决定蝴蝶分组呼吸（SOLO/DUET/UNITY 三套响应，`:924-954`）；`NATURE→MUSIC` 转场 = FLOW |
| 验收标准 | Seasonal Awakening 3–8 s、每日/每次进入最多一次（`:956-960`）；内→中→外 slow breath 8–20 s；不做 seasonal effect player（`:960`） |
| ⚠ 关键裁决 | **当前代码第 3 页（COLOR）≠ NATURE**。颜色/亮度控制**已定（Q5=A）：降级为跨屏浮层，不占世界位**；**不得**把 COLOR 页直接改名为 NATURE 就算完成 |

---

### 屏 4 / MUSIC / Listening

| 字段 | 内容 |
|---|---|
| 一句话产品语义 | **「声音来到这里，成为一个世界。」MUSIC = Listening Field；不是音乐播放器 UI**（`..._FROZEN.md:182`；docx `/tmp/papillon_docx.txt:51-54`；对话记录 `:978-1082`） |
| 音频源（用户确认） | **只和 Nest 播放互动，不聆听外界**（用户本轮原话）→ **`AUDIO_SD`**；与屏 5（`AUDIO_MIC`）**互斥**，**「SD + MIC 永不同时 active」**（Audio Source Manager，`docs/PAPILLON_Nest_完整对话记录_V1.8.5.md` §23 `:1686-1728`，尤 `:1716`） |
| 当前代码状态 | **已实现但与目标语义对立**。当前是 LVGL music demo 移植：**圆形频谱环（60 条）+ 封面 + 上/下一首/播放暂停 + 进度条**（`nest_music.c:1-59`、`nest_ui.c:1266-1272`），V0.7 起真实出声（`README.md:129-138`，`nest_audio.c`+`nest_sd.c`+`nest_player.c`）。设计**禁止默认 Waveform/Spectrum/EQ UI** |
| 屏内内容元素 | **本期交付 = 现有播放器 UI**：① 圆形频谱环（60 条）+ 封面 + 进度条 + 上一首/播放暂停/下一首（`nest_music.c:1-59`、`nest_ui.c:1266-1272`）。② ~~Listening Field（声音→MusicState→空间氛围）/ `Butterfly = Listener`（SOLO/DUET/SWARM/UNITY，`:1034-1056`）~~ → **后续版本目标，不作本期验收**。③ ~~**不默认显示** waveform/spectrum/EQ/进度条 Dashboard（`:1000-1006`）~~ → **后续版本目标，不作本期验收**；本期**就是**频谱环/封面/进度条的播放器 UI（Q2=B） |
| 交互点清单 | ① 点按封面 → 目录浮层（`page4_music_plan.md:135-144`，**未实现**）② 点按 上/下/播放暂停（`NEST_UI_CONTROL_MUSIC_*`，`nest_ui.c:1266-1272`）→ **已实现** ③ 上下滑 → 切歌（`app_main.c:241-254`）→ **已实现** ④ 目标新增：Tap=Attention 于 Listener |
| 数据来源 | `nest_player` 状态机（`nest_player.h:21-33` `IDLE/PLAYING/PAUSED`）；能量 `nest_player_get_music_energy()` 0–255（`:63`）；曲目 `nest_sd_track_name()`（`nest_sd.h:37`） |
| 硬件依赖 | ES8311（I2C 0x18，SDA/SCL=11/10）+ I2S（MCLK2/BCK48/LRCK38/DIN47）+ PA=**GPIO15**（`nest_audio.h:13`）+ TF 卡 1-bit SDMMC（CLK14/CMD17/D0=16，`nest_sd.h:14`） |
| 上下游联动 | `1D` music mode（burst）+ `1E <energy>` 每 **80 ms**（`NEST_PLAYER_MUSIC_SYNC_PERIOD_MS=80`，`nest_player.c:36,586-615`）；暂停/停止广播 `09` default（`:605`）；MusicState 字段：energy/smooth_energy/low/mid/high/transient/confidence/warmth/motion（V1.9 `:256-266`） |
| 验收标准 | **本期交付 = 现有播放器 UI 稳定可用**（Q2=B）；音频与 UI 状态一致；SD 起播；~~在线流稳定 10 min+（`page4_music_plan.md:153`）~~（随 R22 顺延，**后续版本**）；`SD 与 MIC 不同时 active`（`:1716`）。**注**：「MUSIC 不依赖 waveform/spectrum」（对话记录 `:1924`）为**设计目标，待后续版本实现，本期不适用**（本期即播放器 UI） |

---

### 屏 5 / RHYTHM / Resonance

| 字段 | 内容 |
|---|---|
| 一句话产品语义 | **「我们正在一起。」RHYTHM = Spatial Resonance；不是音乐灯效页，而是 Nest 与 Butterfly 建立共同节奏后的空间生命状态**（`..._FROZEN.md:183,642-679`；docx `/tmp/papillon_docx.txt:55-61`）。**本期要做**（用户本轮确认，原 Q3"不做"作废） |
| 当前代码状态 | **未实现**。无 MIC 采集、无 Beat Engine、无 Spatial Director |
| 本期交付（用户确认） | ① **Nest 与 Butterfly 交互，实现音乐律动**；② **音频源 = 外界音频（MIC）→ `AUDIO_MIC`**；③ **连接策略：1 只蝴蝶用 BLE（unicast）；多只蝴蝶用 ESP-NOW 广播**；④ **律动覆盖数量递进：1 只 / 2 只 / 加入中的蝴蝶 / 最终 9 只**；⑤ **长按「中央彩蝶」3 秒 → 退回屏 4**（精确语义见 **C7**） |
| 屏内内容元素（目标） | ① 空间共振可视化（**高潮=最高空间/相位一致性，而非最高亮度**，`:1177`）② UDP 空间三层（INNER R45/MIDDLE R85/OUTER R125，`:619-638`）③ 关键量：`resonance = energy × confidence × phase_coherence × spatial_coherence`（`:1166-1172`）。**本期做到什么程度见 C9** |
| 交互点清单 | ① Tap 打断 Resonance → 重新聚焦（Recovery `:1533`）② **HOLD=EXIT（用户明确「长按中央彩蝶 3 秒 → 退到 4 屏」）**：设计为 **3–<5 s 释放 → Page 5 → Page 4**（MIC off / SD restore）（`..._FROZEN.md:345-411`、V1.9 `:196-198`）→ 精确语义见 **C7** ③ 持续≥5 s → `DISSOLVE_ARMED`，Dissolve 需**第二次意图确认**（`:198`、`:1482-1484`） |
| 数据来源（目标） | `BeatFrame{seq,timestamp_ms,energy,onset,bpm,confidence,phase}`（V1.9 `:318-328`）；Audio Source Manager 状态 `AUDIO_MIC`（对话记录 `:1710-1712`） |
| 硬件依赖 | ⚠ **【本期最大硬件前提 · 必须用户表态】** **ES7210 四麦 ADC（I2C 0x40，AEC）**（`..._HW_interface_analysis.md:86`）+ I2S；**当前 `main/nest_audio.h:19` 明确标注 ES7210 record path 未接线** —— **不接线则屏 5 无法实现**，见 **C8**。**接线前必须先裁决 I2S 数据脚**：`main/nest_audio.c:34` 将 `NEST_AUDIO_I2S_DIN` 误定义为 **GPIO39**（原理图网标 `NLIO39\|NLMIC0SD`，IO39 实为 `MIC0SD` 麦克风关断控制），**接线不得沿用该定义**，须按原理图确认 ES7210 数据脚（见架构 §15 / `B7-01` 验收前置） |
| 上下游联动 | MIC→Audio Analyzer→Beat Engine→BeatFrame→Resonance→Spatial Director→Effect Engine→Butterfly Renderer→24 LED（`:652-670`）；**三种时间尺度分离**：Audio 10–30 ms / UI 30–60 FPS / ESP-NOW 用 Onset 即时+State 周期，**不按 30 ms 广播**（`:1136-1162`）；page 4↔5 切换 = SD off↔MIC on。**下行连接策略（用户原话）**：**1 只蝴蝶 → BLE unicast**；**多只（2/…/9）→ ESP-NOW 广播**（复用现有 `nest_espnow`） |
| 验收标准 | ~10% 丢包仍保持连续运动（`:1926`）；3s/5s 长按无误触、Dissolve 二次确认（`:1929-1930`）；无线频率与 UI 帧率分离（`:1932`） |
| 与屏 4 的对齐（Audio Source Manager） | **用户直觉与已冻结设计一致**：屏 4 = `AUDIO_SD`（**只和 Nest 播放互动，不聆听外界**）；屏 5 = `AUDIO_MIC`（**聆听外界音频**）；**「SD + MIC 永不同时 active」**，Page4→5 = SD off / MIC on，Page5→4 = MIC off / SD restore（`docs/PAPILLON_Nest_完整对话记录_V1.8.5.md` §23 `:1686-1728`，尤 `:1716`） |

---

### 2.6 交互点交叉矩阵

行=各屏，列=手势。**"代码现状"与"设计目标"分列**，差距显式标注。

| 屏 | 点按（TAP） | 左右滑（SWIPE） | 上下滑（SWIPE） | 长按（HOLD，≥1s） | 拖动（DRAG） | 双击（DOUBLE） |
|---|---|---|---|---|---|---|
| **0 BOOT** | **无**（开机段自动推进，`nest_ui.c:127,882`）；"触摸跳过"**未实现** | —（不参与世界序列） | — | — | — | — |
| **1 TIME** | 现状：Wi-Fi 图标→配网；其余→刷新快照。目标：**Tap=Attention**（`0–100ms` 本地响应→`100–500ms` 关系→`500ms–2s` 空间→`2–4s` 回呼吸） | 现状：切页；目标：**Move=移动意识**（连续/可中断/可反向，非整页切换） | —（本屏无上下滑） | **未实现**。目标：Hold=Ritual（NOTICE/INTENT/EXIT_ARMED/DESTRUCTIVE） | — | 现状：等同刷新快照（`app_main.c:258-261`）。目标：累积 attention（`:1534`） |
| **2 COSMOS** | **本期：单蝶 + 行星选择**（选行星→发 `0E~16`，已实现）；多蝶 Attention 语义 **未决 · 后置** | 同 TIME（Move） | 现状：切效果（**本期保持**） | **未实现** | — | 现状：刷新 |
| **3 NATURE** | **未实现**。目标：Touch Nature（disturbance→field response→return） | 同 TIME（Move） | — | **未实现** | — | **未实现** |
| **4 MUSIC** | 现状：封面/上一下/播放暂停（**本期保持现状**，Q2=B） | 同 TIME（Move） | 现状：切歌（**本期保持现状**） | **未实现** | — | 现状：刷新 |
| **5 RHYTHM** | **未实现**。目标：Tap 打断共振→重新聚焦 | 同 TIME（Move） | **未实现** | **未实现**。目标：3–<5s 释放=退到 Page 4；≥5s=DISSOLVE_ARMED（二次确认） | — | **未实现** |
| **3' COLOR（当前控制页 → 已定降级为跨屏浮层，Q5=A）** | 现状：底部色点→同步颜色 | 现状：切页 | — | **未实现** | 现状：拖亮度环→松手发 `06 <brightness>`（`app_main.c:184-188`）；拖色相环 | — |

**关键差距（须写入架构规划）**：
1. **SWIPE 语义差**：设计要求"连续、可中断、可反向、三层（Screen/Butterfly/Atmosphere）共同变化、快速 swipe 快速提交、慢速拖动显示进度"，并对每种转场定义了 `TransitionType`（DRIFT/GROW/FLOW/RESONATE/CONTRACT/FADE/SETTLE，V1.9 `:142-154`）；代码是**整页瞬时切换**（`app_main.c:223-235` → `nest_ui_next_page`）。→ 需新增 `transition_context_t` 与可中断转场引擎。
2. **HOLD 全套缺失**：`nest_touch.h:23` 已能上报 `LONG_PRESS`，但 `nest_ui` 无长按推进入口，`app_main.c:259-262` 把 `LONG_PRESS` 当普通刷新。阈值：现有长按判定 `NEST_TOUCH_LONG_PRESS_MS=700`、tap 容忍 `NEST_TOUCH_TAP_MAX_PX=22`（`app_main.c:32-33`），与设计的 1s/3s/5s 阶段**不同层**，需新增 HoldStage 状态机（对话记录 `:1440-1448`）。
3. **拖动判定**已存在（亮度/色相环），是唯一实现"连续交互"的手势，可作为可中断转场的实现参考。

---

## 3. 目标屏数结论

**目标 = 5 个世界（5 屏）+ 1 个开机段（屏 0）**；屏 0 **不属于世界序列**（不可左右滑抵达），故"左右滑世界数"仍为 5。与当前代码 4 页的差异如下：

| 目标屏 | 目标命名 | 与当前代码的关系 | 处理类型 |
|---|---|---|---|
| 0 | BOOT（Awakening） | 已存在 boot 动画（`nest_ui.c` `NEST_UI_BOOT_*`） | **新增契约** + **按节气嵌入元素**（未实现） |
| 1 | TIME（Presence） | = 代码 `NEST_UI_PAGE_ENV` | **改名**（HOME→TIME）+ 内容收口（**移除温湿度**，改联网天气，Q1=A + R25） |
| 2 | COSMOS（Explore） | = 代码 `NEST_UI_PAGE_EFFECT` | **本期收窄为「单蝶 + 星空视觉」**；多蝶交互**后置**（未决，见 §6.3） |
| 3 | NATURE（Living） | **无对应** | **新增** |
| 4 | MUSIC（Listening） | = 代码 `NEST_UI_PAGE_MUSIC` | **本期刊保持现状**（不重做）；Listening Field 标注为**后续版本目标**（Q2=B） |
| 5 | RHYTHM（Resonance） | **无对应** | **新增**（依赖 MIC/Beat Engine；**Q3=A 本期要做**，前置 ES7210 接线见 C8） |
| — | （当前 `NEST_UI_PAGE_COLOR`） | 代码第 3 页 | **已定：移出世界序列，降级为跨屏浮层**（不占世界位，Q5=A；第 3 屏归 NATURE） |

**结论**：5 个世界中 **1 屏（TIME）改名收口**、**1 屏（COSMOS）本期收窄为单蝶 + 星空视觉**（多蝶后置）、**2 屏（NATURE/RHYTHM）新增**（NATURE 按文档执行）；**MUSIC 本期保持现状**（Listening Field 顺延，Q2=B）；另需处理 1 个"无世界归属"的控制页，并新增 **屏 0 开机段**（含节气元素，见 §6）。

---

## 4. 需求池（P0 / P1 / P2）

**分级原则**：P0=让当前 4 页在硬件上稳定可用的收口项；P1=补齐设计语义；P2=表现力与打磨。

| 编号 | 需求 | 对应屏 | 优先级 | 理由 | 依赖 |
|---|---|---|---|---|---|
| R01 | BLE 主链路稳定：扫描/连接/通知/状态包 v3 解码/reconnect | 全屏 | **P0** | 全产品数据来源；`nest_ble_central.c` + `nest_device_store` 已是单一来源 | — |
| R02 | 时间链路收口：RTC 恢复 + SNTP 校时 + 离线回退 | 1 TIME | **P0** | 表盘唯一主信息；`nest_time.c`+`nest_rtc.c` 已有基础链路 | RTC I2C 互斥 |
| R03 | I2C 互斥：ESP8311/RTC/IMU/TCA9554/触摸共享总线加锁 | 1/4 | **P0** | `page4_music_plan.md:167-168` 列 M1 必做；音频与 RTC 读时并发 | R06/R04 |
| R04 | 音频时序：PA(GPIO15) 上电/下电去爆音 + I2S 起停 | 4 MUSIC | **P0** | 已出声，需防爆音验收（`page4_music_plan.md:150`） | — |
| R05 | 手势边界锁定：左右切页 vs 上下效果/切歌 vs 环拖动互不串扰；**调色/亮度（原 COLOR 页）已定为「跨屏浮层」形态**（架构 `B4-03`），其环拖动须纳入分层串扰判定 | 1–4（+ 跨屏浮层） | **P0** | `app_main.c:224-254` 现有条件判断已实现，需回归测试固化。**依赖 `B4-01` / `B3-07`**（架构师侧已登记，本契约对齐措辞） | — |
| R06 | **移除蝴蝶温湿度显示，改为联网天气**（原「温湿度常驻与否收口」） | 1 TIME | **P0** | 用户已裁决（Q1=A）；移除后屏 1 常驻仅剩"时间+Wi-Fi"，是本期明确收口项 | R25 |
| R07 | 圆屏安全边距统一（Rsafe=168）与 UI 几何冻结 | 全屏 | **P0** | Freeze-6（V1.9 `:725`）；防圆角裁切 | — |
| R08 | Hold 状态机：NOTICE/INTENT/EXIT_ARMED/DESTRUCTIVE/COMMIT + 3s/5s + 二次确认 | 全屏（含 5） | **P1** | Freeze-1（V1.9 `:717`）；设计核心交互语言 | R09 |
| R09 | Tap=Attention 语义：`0–100ms` 本地响应优先，非"执行命令" | 1–5 | **P1** | V2.0.1 §5 冻结原则 | R08 |
| R10 | 可中断转场引擎：`transition_context_t` + 7 种 TransitionType | 1–5 | **P1** | Swipe=Move 的落地前提 | R09 |
| R11 | Recovery：`recovery_reason_t` + `interrupt_experience()/recover_experience()` | 全屏 | **P1** | 对话记录 `:1506-1573`；"中断≠错误" | R10 |
| R12 | Global Saver：5 min 无触摸→停高频动画/MIC-BEAT 降级/低亮度，保留 pairing/page/device state | 全屏 | **P1** | 对话记录 `:1730-1753` | R13 |
| R13 | 9 蝶 Slot/NVS/Device State：Slot Allocator 8 条规则 | 全屏 | **后置** | **依赖多蝶交互定型**（用户明确"还没想好"）；本期只连单蝶。当前 `MAX_DEVICES=3`（`nest_ble_central.c:295,474`） | R01 |
| R14 | LifeMode 6 档（含 TRIAD）落 C 数据结构 | 全屏 | **P1** | 裁决 #5。**本期只实现 `SOLO` 一档行为**，其余 5 档仅保留数据结构（多蝶未决） | R13 |
| R15 | BLE Unicast 单蝶定向控制 + Identify | 2/4 | **P1** | 裁决 #14 缺口；"指定单蝶必须 BLE Unicast"（pptx slide17） | R01 |
| R16 | **第 5 屏 RHYTHM + ES7210 录音 + Beat Engine**（**本期要做**，原"不纳入"作废） | 5 RHYTHM | **P1**（⚠ 前置 C8 = **P0 级阻塞**） | 用户本轮已确认要做（Q3 推翻）；设计 Hero Experience。**分级依据**：仍属"补齐设计语义"故 P1；但**无 ES7210 接线则无法交付**，故前置为 P0 级关键路径 | **C8（ES7210 必须接线）**、音频接线、R01 |
| R17 | NATURE 第 3 屏（节气→氛围，非按钮化） | 3 NATURE | **P1** | 五世界完整路径依赖 | R07 |
| R18 | 播放器目录浮层 + SD/在线双源 | 4 MUSIC | **本期不做（后续版本）** | Q2=B：第 4 屏保持 LVGL 原生播放器，不新增目录浮层/在线源；`page4_music_plan.md:135-153` 顺延 | R04 |
| R19 | 真实频谱能量接入（helix PCM 均值替代 demo 假数据） | 4 MUSIC | **P2**（暂不动，待架构师评估） | `page4_music_plan.md:132-133`。**备注：第 4 屏保持现状后，频谱仍为 demo 假数据**，是否升 P1 见架构师评估 | R18、Q2 |
| R20 | 24 LED 编舞/Behr Renderer（L1~L12/R1~R12 空间语言） | 全屏（下行） | **P2**（限定单蝶范围） | V1.9 §7；**判断：不整体后置** —— L1~L12/R1~R12 是**单只蝴蝶**自身 24 灯，编舞/Renderer 在单蝶范围内即可落地，不依赖多蝶交互；但**需要多蝶协同的空间编排部分后置**（随 R13），本文件不设计该部分 | R14 |
| R21 | 中文字库/曲名编码（ASCII→UTF-8/GBK 转换） | 4 MUSIC | **P2** | `page4_music_plan.md:162-164`；已有 `nest_font_16_loader.c` | R18 |
| R22 | 在线音源 `nest_netstream`（HTTP 环形缓冲 + 自动重连） | 4 MUSIC | **P2** | `page4_music_plan.md:95-96,153` | R18 |
| R23 | 视觉微调与动效曲线 | 全屏 | **P2** | Freeze-7（V1.9 `:726`）；"先冻结架构，再增加表现力" | R07 |
| R24 | **屏 0 开机动画**：白蝶飞入 → 彩蝶飞出 + **按节气嵌入对应元素**（增量） | 0 BOOT | **P1** | 基础动画已实现（`nest_ui.c` `NEST_UI_BOOT_*`），**增量仅在"节气元素"**；非收口项故非 P0。⚠ 附带一条 **P0 级架构硬约束**：节气数据必须在动画开始前就绪 | 节气模块（同 R17/nature 调研）、**C3** |
| R25 | **天气获取与显示**：新模块 + 数据源 + 定位方案 + 断网降级 | 1 TIME | **P1** | 用户已明确要求（"Wi-Fi 获取当地天气"），且取代被移除的温湿度；但属**新功能**（非"现有 4 页收口"），且数据源/定位未定 | **C4**、Wi-Fi 联网、R06 |
| R26 | **配网动线简化**：点 Wi-Fi 图标 → 小程序配网 → nest 保存 → 下次自动联网 | 1 TIME | **P1** | 底层配网已落地（`nest_wifi_ui.c`/`nest_wifi_prov.c`），增量是**动线/引导**；"发配网请求"的可行语义待定 | **C1**、**C2** |
| R27 | **重新生成中文字库，补 20 个生僻字**（候名用字） | 3 NATURE（+ 屏 0 / Layer C） | **P1** | 用户已定 Q8（显示到候）。`nature_screen_research.md §2.5` 实测：**24 节气名用字已 100% 覆盖**，缺的只是**候名用字 20 个**：`溽 蚓 蚯 蜃 蜩 蝈 蝼 螂 螳 蟀 蟋 陟 雉 雊 鴠 鴽 鵙 鸠 鹖 麋`；重跑 `lv_font_conv` 约 **+15 KB**，白名单生成、确定性工作 | **R17** |
| R28 | **屏 2 星空视觉**：Star field（Space first）+ DRIFT 主运动（现状为行星选择器控件，星场/漂移未实现） | 2 COSMOS | **P1** | 用户已定屏 2 本期交付含"进入星空"的星空视觉；**不依赖多蝶**，可单蝶落地 | R07 |

---

## 5. 待确认问题清单（**仅列必须用户拍板项**）

| 编号 | 问题 | 选项 A | 选项 B | 我的推荐 | 影响面 |
|---|---|---|---|---|---|
| **Q1** ✅ **已定（A）** | 第 1 屏 TIME 是否显示温湿度？（裁决 #3） | A：**移除**温湿度，严格"时间是唯一主信息" | B（原推荐，已作废）：保留但降级 | **结论：A（用户本轮拍板）**——移除蝴蝶温湿度，改为**联网天气**；原推荐 B 作废 | 第 1 屏布局、`nest_ui.c:550-554` 移除、R06/R25 |
| **Q2** ✅ **已定（B）** | MUSIC 屏是否**推翻重做**为 Listening Field？（裁决 #4） | A（原推荐，**未被采纳**）：推翻现有播放器 UI（删频谱环/封面/进度条），改为 Listening Field | B：**保留播放器 UI**，Listening Field 推迟 | **结论：B（用户本轮拍板）**——**本期刊保持现有 LVGL 原生播放器**（圆形频谱环 / 封面 / 进度条 / 上一首 / 播放暂停 / 下一首 **全部保留**），**Listening Field 推迟到后续版本**；原推荐 A 未被采纳 | 第 4 屏整体视觉、`nest_music.c` **本期不改**、R18/R19、R21/R22 顺延 |
| **Q3** ✅ **已定（A）** | 本期是否纳入 **RHYTHM（第 5 屏）+ MIC/ES7210**？ | A：**纳入**（需接线 ES7210、实现 Beat Engine） | B（原推荐，**已作废**）：不纳入，本期收口 1–4 屏 | **结论：A（用户本轮拍板）—— 屏 5 本期要做**，原推荐 B 作废；⚠ **仍以 ES7210 接线为前提**（C8） | 硬件接线（ES7210）、第 5 屏、R16、`page4_music_plan.md:26`"不用 ES7210"的有效性边界 |
| **Q4** ✅ **已定（B）** | 目标发布版本号？（裁决 #11） | A：沿用固件 `version_code=68/build=75` 体系，产品号旁挂 | B（**已采纳**）：以产品号 **V1.9.0** 为发布目标，重建映射 | **结论：B（用户本轮拍板"按建议走"）—— 以产品号 V1.9.0 为发布目标**，重建 产品版本号 ↔ 固件 `version_code` 映射；映射规则与"68→10900 防 OTA 降级"过渡说明见 `coding_plan.md §3.6`（架构师定稿） | OTA 版本、README/文档版本号、发布验收 |
| **Q5** ✅ **已定（A）** | 当前代码第 3 页（快速颜色+亮度环）如何安置？ | A（**已采纳**）：**降级为跨屏浮层**（不占世界位） | B：并入 COSMOS 屏作为其控制入口 | **结论：A（用户本轮拍板"按建议走"）—— 调色页降级为跨屏浮层，不占世界位；第 3 屏归 NATURE** | 第 3 屏（NATURE）落位、`nest_ui.h:15` 枚举调整、`app_main.c:197-206` 命中逻辑、**R05（浮层形态）** |
| **Q8** ✅ **已定** | 节气信息显示到哪一级？ | A（原二选一）：Layer C 只显示 24 节气名（L0，零字库改动） | B：显示到**候**（需补字库 L1） | **结论：B（用户本轮拍板）——显示到候 → 字库走 L1**；用户实例 `惊蛰三候 · 鹰化为鸠`。L0/L1 二选一**取消**，直接走 L1 补字 | 屏 3 Layer C、**R27**、字库生成 |

> 说明：其余 9 条裁决（#2/#5/#6/#7/#8/#9/#12/#13/#14）依据充分，无需用户拍板，已直接写入契约。**Q1/Q2/Q3/Q4/Q5/Q8 已由用户拍板定案**（Q1=A 移除温湿度、Q2=B 保持原生播放器、Q3=A 屏 5 本期要做、Q4=B 发布目标 V1.9.0、Q5=A 调色页降级跨屏浮层、Q8=显示到候）。**仍待用户拍板/表态的是：C8（麦克风接线）、C6（多蝶律动语义）、C5（天气形态）、C2（配网兜底）**（§6.2 / §6.4.3）。

---

## 6. 增量确认记录（逐屏确认）

> **首轮**：用户逐屏确认了 **屏 0（开机动画）** 与 **屏 1（表盘）**。以下 6 条为确认结论，C1–C5 为首轮待澄清项。

### 6.1 已确认结论（6 条）

| # | 结论（用户原话照抄要点） | 对契约 / 代码的影响 |
|---|---|---|
| 1 | **新增「屏 0 = 开机动画」**：白色蝴蝶飞入 → 彩蝶飞出；**若当天是 24 节气的一个，按节气嵌入相对应的元素**；飞出后进入屏 1 表盘 | 屏序列新增 1 段（屏 0 **不参与**左右滑世界序列）；已写入 §2「屏 0」 |
| 2 | **屏 1 只显示两样东西：表盘时间 + Wi-Fi 图标** | **推翻原裁决 #3**；温湿度**移除**（Q1=A） |
| 3 | **温湿度改为从网络获取**（"不向电子蝴蝶获取温湿度"） | **全新需求 R25**；屏 1 数据源由 `nest_device_store.status.*` 改为天气模块（待建） |
| 4 | **配网动线**：点 Wi-Fi 图标 → 向小程序发配网请求 → 小程序配网完 → nest 保存 → 下次自动联网 | R26；"发配网请求"的可行语义见 C1/C2 |
| 5 | **时间源**：主源 = `nest RTC`（离线也能显示）；**Wi-Fi 作为时间校准** | 与现状一致，纯确认（R02） |
| 6 | **Life Breath 保留**：第 1 屏 **4.2 秒**一次的极轻微呼吸感 | 从"待拍板"转为"已定"；写入屏 1 验收标准 |

### 6.2 待澄清项（C1–C5；**每条给推荐默认值 + "不表态即按推荐执行"**）

| 编号 | 澄清点 | 选项 | 推荐默认值（不表态即按此执行） | 影响面 |
|---|---|---|---|---|
| **C1** | 「向小程序发配网请求」的可行语义 | ①设备打开 BLE 广播 + 屏上引导文案，用户打开小程序点"配网"；②设备经 ESP-NOW / 云端通知手机 | **①（零新增）**：BLE 外设**无法主动推送**给一台尚未连接的手机，②不可行或成本极高；①复用现有 `nest_wifi_prov` / `nest_wifi_ui` | R26、屏 1 交互动线、`main/nest_wifi_prov.c` |
| **C2** | 屏上配网浮层是否废弃 | ①保留为兜底、入口降级；②彻底移除 | **①（保留兜底）**：手机不在身边时，屏上 AP 列表+键盘（`main/nest_wifi_ui.c`）是唯一入口，移除会造成"配网死锁" | 屏 1、`nest_wifi_ui.c` 去留、R26 |
| **C3** ✅ **已按推断执行** | **节气判据**：用户说"如果当天是 24 节气的一个" | ①当天恰好是交节日（一年仅 24 天会变，其余 **341 天不变**）；②**按当天所处节气**（约每 15 天变一次） | **②（按当天所处节气）**：**该结论为依据用户 Q8 要求（要显示"当前是哪一候"）的推断**——既然要显示候，心智模型即"每天都有节气/候归属"；①会让开机动画一年 341 天完全一样。**用户可纠正** | 屏 0 动画差异化频率、R24、节气模块调用时机 |
| **C4** | 天气的"当地"如何确定 | ①IP 地理定位；②手动选城市（存 NVS）；③小程序下发 | **暂挂**（数据源调研已交架构师，避免重复）：倾向 ③ 或 ①（取决于所选 API 能力）；不表态时按"先支持手动城市（②）"兜底 | R25、屏 1 |
| **C5** | 天气显示形态（屏 1"只显示时间和 Wi-Fi"） | ①取代原温湿度左右两处位置；②仅降雨/极端天气时 Attention 式短暂浮现；③常驻小图标 | **②（Attention 式短暂浮现）**：最符合"时间是唯一主信息"；断网时不出现、零突兀 | 屏 1 布局、`nest_ui.c:550-554` 位置复用、R25 |

> **默认执行规则**：C1/C2/C4/C5 若用户不表态，按"推荐默认值"执行。**C3 已按推断 ② 执行**（见上表 ✅ 标注），用户可纠正——C3 不再阻塞。

> **Q6 已消解**：Q6（第 4 屏去掉频谱/进度条后"看起来在唱歌"该是什么样）**已随 Q2=B 消解**——用户选择本期刊保持现有播放器 UI，故该项无需独立回答。

### 6.3 屏 2 / 屏 3 确认（本轮）

**屏 3 / NATURE —— 用户原话照抄**：「3屏 节气 目前先按文档定设计需求」

> **用户已确认：屏 3 按文档设计需求执行** —— 采纳 `docs/engineering/nature_screen_research.md` 全套（24 节气视觉参数表：色温/亮度基线/breath 周期/粒子密度/主色 tint + 72 候 + 24 组灯色 + 内→中→外 8–20 s 慢呼吸 + Layer A/B/C，信息层默认隐藏）。屏 3 契约**保持现有写法**（含 Q8「显示到候」）。

**屏 2 / COSMOS —— 用户原话照抄**：「2屏 进入星空 目前的功能是按一只电子蝴蝶做的 只控制一只蝴蝶的灯效 蝴蝶显示行星对应的灯效 当后续接入 2只 3只 和9只接满的 交互还没想好如何交互」

| 层 | 用户原话要点 | 解读 |
|---|---|---|
| **本期功能** | "目前的功能是按一只电子蝴蝶做的，只控制一只蝴蝶的灯效，蝴蝶显示行星对应的灯效" | 本期 = **单只蝴蝶**；交互 = **点选行星 → 下发 `0E~16` → 那只蝴蝶显示对应行星灯效**（现状**已实现**） |
| **多蝶交互** | "当后续接入 2 只 3 只 和 9 只接满的，**交互还没想好如何交互**" | **多蝶编排（2/3/9）是未决项，本期不实现、不发明** |

> ⚠ **多蝶未决项登记（本节为唯一登记处）**：以下设计语义**都依赖多蝶空间关系**，**本期不实现** —— 「星星不是 UI 控件」「Tap=Attention 只让周围响应」「不每次全体响应」（对话记录 `:728-738`）。**多蝶交互方案属越界，本文件不提供任何设计建议**，仅登记为未决，随 **R13** 后置。
> **注**：本轮屏 5 确认的「多蝶律动」= **同一节拍广播**（见 §6.4 / C6），**不解锁**此处的多蝶**空间编排**。

### 6.4 屏 4 / 屏 5 确认（本轮）

**屏 5 / RHYTHM + 屏 4 音频源 —— 用户原话照抄**：「5屏 nest 和蝴蝶交互 实现音乐律动 一只蝴蝶用蓝牙 多只蝴蝶直接esp now 广播连接 当聆听到外界音频时 蝴蝶随音乐律动 但要考虑 与一只蝴蝶 2只蝴蝶 以及 加入进来的蝴蝶 最终9只蝴蝶的律动 当长按 中间彩蝶3秒后 退到4屏界面 这是只和 nest 播放互动 不聆听外界」

#### 6.4.1 重要观察：用户末句说的是**屏 4**（与设计一致）

| 屏 | 音频源 | 用户原话 |
|---|---|---|
| **屏 4 MUSIC** | **只和 Nest 播放互动，不聆听外界** = `AUDIO_SD` | 末句「这是只和 nest 播放互动 不聆听外界」 |
| **屏 5 RHYTHM** | **聆听外界音频** = `AUDIO_MIC` | 「当聆听到外界音频时」 |

> **这与设计「Audio Source Manager」完全吻合**（`docs/PAPILLON_Nest_完整对话记录_V1.8.5.md` §23 `:1686-1728`，尤 `:1716`「SD + MIC 永不同时 active」；Page4→5 = SD off / MIC on，Page5→4 = MIC off / SD restore）——**用户直觉与已冻结的设计是一致的**。

#### 6.4.2 已确认结论（7 条）

| # | 用户确认结论 | 落点 |
|---|---|---|
| 1 | 屏 5 **本期要做**（原"不做"作废）；语义 = Nest 与 Butterfly 交互，实现音乐律动 | §2 屏 5 契约 + R16 |
| 2 | **音频源 = 外界音频（MIC）→ `AUDIO_MIC`**；硬件 **ES7210** | §2 屏 5 契约 |
| 3 | **连接策略：1 只蝴蝶用 BLE（unicast）；多只用 ESP-NOW 广播** | §2 屏 5 契约「上下游联动」 |
| 4 | **律动覆盖数量递进**：1 只 / 2 只 / 加入中的蝴蝶 / 最终 9 只 | §2 屏 5 契约 |
| 5 | **长按「中央彩蝶」3 秒 → 退回屏 4** | §2 屏 5 契约「交互点清单」 |
| 6 | 屏 4 **只和 Nest 播放互动，不聆听外界**（`AUDIO_SD`） | §2 屏 4 契约「音频源」 |
| 7 | **R16 改为本期要做** | §4 需求池 |

#### 6.4.3 待澄清项（C6–C9；**每条给推荐默认值 + "不表态即按推荐执行"**）

| 编号 | 澄清点 | 选项 | 推荐默认值 | 影响面 |
|---|---|---|---|---|
| **C6** | 「多蝶律动」与「多蝶空间交互」是两件事吗？ | ①同一节拍广播给所有蝶（律动随数量递进），**不涉及**"谁响应谁"；②需要空间编排 | **①**：屏 5 的"多蝶"= **同一节拍广播**（律动随 1→2→…→9 递进），**不是**空间编排。**空间编排（谁响应谁）仍属未决**，继续保留在 §6.3 未决登记处，**不因屏 5 确认而解锁** | 屏 5 律动实现、§6.3 未决登记 |
| **C7** | 「长按 3 秒」的精确语义 | ①按满 3 秒**立即**退回；②3 秒后**松手**才退回 | **②（按设计）**：设计为 **3–<5 s 释放 → Page 5 → Page 4**（`..._FROZEN.md:345-411`、V1.9 `:196-198`）——**3 秒是"武装"，不是触发**；<3 s 松手不动作，≥5 s 转 DISSOLVE | 屏 5 长按状态机、R08 |
| **C8** ⚠ **最大硬件前提 · 必须用户表态** | ES7210 麦克风是否接线？ | ①**接线 ES7210**；②不接线 | **①（必须接线）**：`main/nest_audio.h:19` 明确 **ES7210 record path 未接线**；不接线则屏 5 无法实现（无外界音频输入）。**此项须用户明确表态**，是屏 5 的关键路径。**C8 不只是"接不接"，还包含"按原理图裁决 I2S 数据脚"这一前置动作**：`main/nest_audio.c:34` 把 `NEST_AUDIO_I2S_DIN` 误定义成 **GPIO39**（实为 `MIC0SD`，网标 `NLIO39\|NLMIC0SD`），接线不得沿用 | 屏 5 能否交付、R16、音频接线 |
| **C9** | 屏 5 视觉做到什么程度 | ①完整空间共振可视化（UDP 三层 + phase/spatial coherence）；②先做"律动 + 基础共振表达" | **②（先做基础）**：完整可视化依赖 Spatial Director 从零建，风险高；先交付"律动随音乐 + 基础共振表达"，可视化细化随 R23 打磨 | 屏 5 视觉范围、R16/R23 |

> **默认执行规则**：C6/C9 不表态按推荐执行；**C7 按设计（②）执行**；**C8 必须用户表态**（否则屏 5 不可交付）。

---

## 附：本文件用到的关键标识符（供下游架构师直接对接）

| 类别 | 标识符 | 出处 |
|---|---|---|
| 页面枚举 | `NEST_UI_PAGE_ENV / EFFECT / COLOR / MUSIC` | `main/nest_ui.h:12-17` |
| 命中控件 | `NEST_UI_CONTROL_*`（含 `BRIGHTNESS/EFFECT/HUE/COLOR_SYNC/MUSIC_*/WIFI_CONFIG`） | `main/nest_ui.h:19-29` |
| 状态包 | `NEST_PAPILLON_STATUS_VERSION`=3、`NEST_PAPILLON_STATUS_PACKET_LEN`=15 | `main/nest_papillon_protocol.h:11-12` |
| 命令字节 | `NEST_PAPILLON_CMD_OFF`=0x01 … `MUSIC_MODE`=0x1D、`MUSIC_ENERGY`=0x1E、`WAVE`=0x1F | `main/nest_papillon_protocol.h:22-48` |
| 蝴蝶服务 UUID | `9f7d0001`（服务）/`0002`（状态）/`0003`（命令） | `main/nest_papillon_protocol.h:14-16` |
| 终端配网 UUID | `9f7d0010`（服务）/`0011`（写入）/`0012`（notify）/`0013`（SSID） | `docs/phase4_ble_provisioning.md:34-39` |
| ESP-NOW 帧 | 帧头 `50 4E 01`（"PN"+v1），`NEST_ESPNOW_MAX_PAYLOAD`=16 | `main/nest_espnow.h:12-25` |
| 播放器状态 | `NEST_PLAYER_STATE_IDLE/PLAYING/PAUSED`；`NEST_PLAYER_MUSIC_SYNC_PERIOD_MS`=80 | `main/nest_player.h:21-25`、`main/nest_player.c:36` |
| Wi-Fi 五态 | `NEST_WIFI_STATE_DISABLED/IDLE/CONNECTING/CONNECTED/FAILED` | `main/nest_wifi.h:22-28` |
| 设备表 | `CONFIG_PAPILLON_NEST_MAX_DEVICES`=3、`nest_device_t`、`status` 字段 | `main/nest_device_store.h:13-15,28-47` |
| 触摸事件 | `NEST_TOUCH_EVENT_*`（含 `SWIPE_*`/`SINGLE_CLICK`/`DOUBLE_CLICK`/`LONG_PRESS`） | `main/nest_touch.h:12-24` |
| 触摸阈值 | `NEST_TOUCH_TAP_MAX_PX`=22、`NEST_TOUCH_LONG_PRESS_MS`=700 | `main/app_main.c:32-33` |
| 音频引脚 | ES8311 I2C 0x18、I2S MCLK2/BCK48/LRCK38/DIN47、PA=GPIO15 | `main/nest_audio.h:13`、`docs/ESP32-S3-Touch-LCD-1.85C_HW_interface_analysis.md:89-99` |
| SD 引脚 | 1-bit SDMMC：CLK=GPIO14 / CMD=GPIO17 / D0=GPIO16 | `main/nest_sd.h:14` |
