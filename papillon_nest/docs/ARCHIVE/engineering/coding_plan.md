# PAPILLON Nest · 项目设计与 Coding 规划

> 角色：架构师（高见远）｜团队：software-papillon-nest｜主理人：齐活林
> 上游：`docs/engineering/screen_contract.md`（R01–R23）+ `docs/engineering/architecture_analysis.md`（本文的架构依据）
> 冻结顺序依据：`PAPILLON_Nest_计划工作_V1.9.md` §14 Freeze Order（`:712-727`）与 §16 Coding Task 15 条（`:757-779`）
> 工程：ESP-IDF v6.0.2｜纯 C｜LVGL 9.2.2｜改动的每个批次都必须「一次上机可验证」
>
> **可追溯性**：每个批次、每个任务都标注其对应的 **R 编号**（R01–R23 双向可追溯）。契约未编号的项（屏 1 改名收口、屏 2 星空视觉）在任务里显式标注「↔ 最近 R」。

---

## 1. 编码批次划分

> **本期实际执行 6 个批次**（按依赖顺序，每批次**独立上机可验证**）：**批次 1 → 2 → 3 → 4 → 6 → 7**。
> ⚠️ **原「批次 5（9 蝶扩展 + Saver + 打磨）」已整体移出本期**（Q2=B 定案 + 多蝶交互未定 + 用户后置，见 **§9 本期不做 / 后置簇**）；故**序号 5 空缺**，保留以示可追溯，其任务 ID（B5-xx）本期不再引用。
> ⚠️ **新增「批次 7 — 屏 5 RHYTHM」**（**Q3 反转为 A**：用户确认屏 5 本期要做，见 §10 + `architecture_analysis.md` §15）；因**风险最高且依赖 ES7210 接线**，**排在最后**。
> 原则遵循 V1.9 §16 第 11–15 条：**每个批次结束时旧功能必须仍可编译、硬件接口不变、不实现新视觉灯效**。

**本期批次总表（批次重算后）**：

| 批次 | 目标（一句话） | 主要 R / 模块 | 状态 |
|---|---|---|---|
| **1** | P0 稳定收口（现有 4 屏在硬件上稳） | R01–R07 | 本期 |
| **2** | Domain 模型 + 模块骨架（旧 4 屏行为不变） | R14、R05、R08–R11 接口、**`nest_solar_term`（B2-12，追加）**、**音频源抽象（B2-13，追加）** | 本期 |
| **3** | 交互引擎（Tap / Swipe / Hold / Recovery） | R08–R11 | 本期 |
| **4** | 世界重做 + 跨屏浮层（**MUSIC 保留原生播放器**） | R17、**R28 星空视觉**、**R27 字库 20 字**、**R19（升 P1）**、R15-UI、Q5 | 本期 |
| ~~5~~ | ~~9 蝶扩展 + Saver + 打磨~~ | R12、R13、R20、R21、R22、R23 | **整体移出本期（§9）** |
| **6** | 开机节气体验 + 联网天气 | `nest_solar_term`（复用）、**`nest_weather`** | 本期 |
| **7** | **屏 5 RHYTHM**（MIC 采集 + Beat Engine + 律动广播 + 屏 5 视觉 + 中央彩蝶 HOLD） | **R16**（**Q3 反转为 A**）、`nest_beat`、`nest_world_rhythm` | 本期（**须 ES7210 接线**，C8） |

> 批次 2 的额外追加任务见 §8.1（`nest_solar_term`）与 §10.2（音频源抽象）；批次 4 内含「R27 / R28 / R19」的落位依据见 §9 + `architecture_analysis.md` §14；**批次 6 详情见 §8.2，批次 7 详情见 §10**。

### 批次 1 — P0 稳定收口（让现有 4 屏在硬件上稳）

| 字段 | 内容 |
|---|---|
| 目标 | 契约 §4 的 7 条 P0 全部落地；不改任何产品语义 |
| 包含 R | **R01**（BLE 主链路稳定）、**R02**（时间链路收口）、**R03**（I2C 互斥）、**R04**（音频时序/PA 去爆音）、**R05**（手势边界锁定）、**R06**（温湿度收口，Q1=B）、**R07**（Rsafe 几何冻结） |
| 涉及文件 | 修改：`main/nest_lcd.c/.h`、`main/nest_audio.c`、`main/nest_rtc.c`、`main/nest_device_store.c/.h`、`main/app_main.c`、`main/nest_ui.c`、`main/CMakeLists.txt`、`main/Kconfig.projbuild`<br>新建：`main/nest_i2c.c/.h`、`main/nest_geometry.h`、`main/nest_diag.c/.h` |
| 前置依赖 | 无 |
| 验收方式（能跑什么日志/看到什么现象） | ① 串口出现 `nest_i2c: shared bus mutex ready`；并发播放 MP3 + 每 60 s RTC 读，连续 30 min 无 `i2c` 错误日志；② PA 上电/下电无爆音（示波器或听感）；③ 左右滑/上下滑/环拖动互不串扰（回归矩阵）;④ TIME 屏温湿度默认**不可见**；⑤ 圆屏元素不越 Rsafe（截图叠加 168 px 圆） |
| 改动面 | 中（`nest_lcd.c` 抽总线 + 3 处调用点迁移；其余为局部） |

### 批次 2 — Domain 模型 + 模块骨架（把架构写进代码，旧功能保持可编译）

| 字段 | 内容 |
|---|---|
| 目标 | 落地 V1.9 §16 Coding Task 1–5、9–11：建立 core/domain 数据模型、LifeMode、Intent、SpatialNode/Relation、接口、单向依赖；**旧 4 屏行为不变** |
| 包含 R | **R14**（LifeMode 6 档落 C 结构）、**R09/R10/R11/R08 的接口先行**（本轮只落接口与空实现）、**R05**（手势迁入新模块）↔ 屏 1 改名收口（无独立 R，归 R06/R07 邻近） |
| 涉及文件 | 新建：`main/nest_domain.h`、`main/nest_page_manager.c/.h`、`main/nest_gesture.c/.h`、`main/nest_effect.c/.h`、`main/nest_radio.c/.h`、`main/nest_audio_source.c/.h`、`main/nest_saver.c/.h`、`main/nest_pair.c/.h`、`main/nest_beat.h`（占位）<br>修改：`main/app_main.c`（改为装配根）、`main/nest_ui.c/.h`（页面枚举切到 `page_id_t`）、`main/CMakeLists.txt` |
| 前置依赖 | 批次 1 |
| 验收方式 | ① `idf.py build` 通过；② 上机后 4 屏行为与批次 1 完全一致（逐屏回归）；③ 串口 `nest_page_manager: page=TIME` 可打印；④ `#include` 检查：`nest_ble_central.c` 不再 include `nest_ui.h` |
| 改动面 | 大（新增 9 个模块骨架 + `app_main.c` 重构），但**行为零变化**是硬验收 |

### 批次 3 — 交互引擎（Tap / Swipe / Hold / Recovery）

| 字段 | 内容 |
|---|---|
| 目标 | V1.9 §14 Freeze Order 1–2（Page Navigation、Long Press State Machine）+ 需求池 R08–R11 |
| 包含 R | **R08**（Hold 状态机）、**R09**（Tap=Attention）、**R10**（可中断转场引擎）、**R11**（Recovery） |
| 涉及文件 | 修改：`main/nest_page_manager.c/.h`、`main/nest_gesture.c/.h`、`main/nest_effect.c/.h`、`main/nest_ui.c`、`main/app_main.c`<br>新建：`main/nest_world_transition.c/.h` |
| 前置依赖 | 批次 2 |
| 验收方式 | ① 左右滑**连续可中断可反向**（慢拖见进度，快滑快速提交）；② HOLD：1 s NOTICE→3 s EXIT_ARMED→5 s DESTRUCTIVE_ARMED，<3 s 松手=取消，3–<5 s 松手=提交，无误触；③ Tap 本地响应 <100 ms（用 `esp_timer` 打点日志）；④ 转场中途反向不崩、不跳变 |
| 改动面 | 大（新状态机 + `nest_ui` 页面切换改渲染订阅） |

### 批次 4 — 世界重做 + 跨屏浮层（**MUSIC 保留原生播放器，Q2=B 定案**）

| 字段 | 内容 |
|---|---|
| 目标 | 契约 §3 的 5 世界落位；COLOR 移出世界序列（Q5=A）；**MUSIC 保留原生 LVGL 播放器（Q2=B 定案，本期不重写为 Listening Field）**；**屏 2（COSMOS）本期 = 单蝶 + 行星选择 + R28「星空视觉」**（**不是**交互语义重做）；NATURE 新建；**补 R27 字库 20 字** |
| 包含 R | **R06**（TIME 收口复核）、**R17**（NATURE）、**R28**（星空视觉，屏 2）、**R27**（字库补 20 字）、**R19**（真实能量，**已由 P2 升 P1**，见 §9 + §架构 §14）、**R15 的 UI 侧**（Tap=Attention 入口）<br>~~R18（MUSIC 目录浮层 + 双源）~~ → **移出本期**（Q2=B，见 §9）<br>↔ **Q5 浮层**（无 R，归 R05）、↔ **屏 2 行星选择器收口**（归 R09/R10） |
| 涉及文件 | 新建：`main/nest_world_time.c/.h`、`main/nest_world_cosmos.c/.h`、`main/nest_world_nature.c/.h`、`main/nest_overlay_color.c/.h`<br>修改：`main/nest_ui.c`（改为世界容器 + 命中转发）、`main/assets/nest_font_16.c`（**R27 补 20 字**）、`main/nest_music.c`（**保留**，仅去掉对 demo 假频谱数据的依赖 → R19）、`main/CMakeLists.txt`<br>**不新建** `nest_overlay_music_list.c/.h`（R18 后置）；**不重写** `nest_music.c`；**不改** `CONFIG_LV_USE_DEMO_MUSIC`（保留） |
| 前置依赖 | 批次 3 |
| 验收方式 | ① 5 世界可依次到达，转场类型与 V1.9 `:142-154` 一致；② MUSIC 屏**保留原生播放器 UI**（Q2=B），但其频谱环**能量来自真实 PCM RMS**（R19），SD 播放出声且 UI 与音频状态一致；③ COLOR 不再占世界位，可从任意屏呼出并返回原屏；④ NATURE 无「节气按钮」，Tap=disturbance→field→return；⑤ 屏 2 呈现**单蝶 + 行星选择 + 星空视觉**（R28）；⑥ R27 补字后新文案无缺字（豆腐块） |
| 改动面 | 中（新增 3 个世界模块 + 1 个浮层；MUSIC 由「重写」改为「去 fake 数据」） |

### 批次 5 — 9 蝶扩展 + Saver + 打磨 ⚠️ **整体移出本期（后置）**

> ⚠️ **本批次整体移出本期**（→ **§9 本期不做 / 后置簇**）。移出理由：① **多蝶交互（2/3/9 蝶）用户未定**——R13 / Slot Allocator / `MAX_DEVICES` 扩展无落地依据；② **Q2=B 定案**后 MUSIC 不再重写，R18 / R22 等音源扩展失去前置；③ 用户后置的打磨项（R12 / R20 / R21 / R23）。
> **下方表格保留仅为可追溯**：本期**不排期、不进入 §2 任务顺序**，任务 ID（B5-xx）本期冻结。
> **B5-06 特别说明**：**BLE Unicast 单蝶定向控制 + Identify（R15 的 BLE 侧）技术上不依赖多蝶**（单蝶即可定向），但其**功能价值仅在 ≥2 蝶时显现**（单蝶下 broadcast ≡ unicast，Identify 无对象可区分）→ **随批次 5 一同后置**；若产品需在本期"单蝶"内做按蝶 Identify，可**单独提前**，不牵连其它 9 蝶任务。详见 §9。

| 字段 | 内容 |
|---|---|
| 目标 | ~~V1.9 §14 Freeze Order 3/4/7/8/9/10；需求池 P1 尾 + P2~~（**后置**） |
| 包含 R | **R12**（Global Saver）、**R13**（9 蝶 Slot/NVS/Slot Allocator）、**R20**（24 LED Renderer，占位/规范）、**R21**（中文名编码，P2）、**R22**（在线音源，P2）、**R23**（视觉微调，P2）<br>**R16（RHYTHM/MIC）**：⚠️ **Q3 反转为 A** → **移入本期批次 7**（**不随本后置批次**，见 §10） |
| 涉及文件 | 修改：`main/nest_device_store.c/.h`、`main/nest_pair.c/.h`、`main/nest_ble_central.c`、`main/nest_saver.c/.h`、`main/Kconfig.projbuild`、`main/sdkconfig.defaults`<br>新建：`main/nest_led_renderer.h`（规范占位）、`main/nest_netstream.c/.h`（P2） |
| 前置依赖 | 批次 4（部分任务仅依赖批次 2/3，可提前并行，见 §2 标注） |
| 验收方式 | ① 用 3 只真实蝴蝶验证 3 槽；② `MAX_DEVICES` 提到 9 后 `idf.py build` 并上机连接 ≥4 只（如条件允许）；③ 5 min 无触摸进入 Saver（亮度下降、动画降频），触摸后从微小响应恢复；④ 串口可打印 heap/uptime 诊断 |
| 改动面 | 中（`MAX_DEVICES` 相关面较广，但改动集中） |

### 批次 6 — 开机节气体验 + 联网天气

> **等于原 §8.2 的「批次 6」**（本次批次重算后**仍为第 6 个批次**，序号不变，任务 ID 保持 **B6-01..B6-07**）。因批次 5 移出，本期**实际执行顺序为 1→2→3→4→6**。**可提前**：其依赖仅为批次 1（B1-06 时间收口）+ 批次 2 的 `nest_solar_term`（B2-12），若产品把屏 0/1 前置，可整体移到「批次 2 之后」，不影响 3/4 相对顺序。

| 字段 | 内容 |
|---|---|
| 目标 | 屏 0 开机动画**按当天节气**嵌入参数化元素（**判据已定 B：按当天所处节气**）+ 屏 1 天气**改为联网获取**（推翻原从蝶取温湿度） |
| 包含 R | **R17 的屏 0 部分**（节气→boot 元素）、**R06 改写**（温湿度 UI 删除 → 天气显示）、**R02 的天气链路**（SNTP 前置 + HTTPS）<br>↔ `nest_solar_term`（屏 0/屏 3 共用）、`nest_weather`（新模块） |
| 涉及文件 | 新建：`main/nest_weather.c/.h`、`main/nest_solar_term.c/.h`、`tools/gen_solar_terms.c`<br>修改：`main/CMakeLists.txt`、`main/idf_component.yml`、`main/nest_ui.c`（boot 段 + 屏 1）、`main/nest_wifi_prov.c/.h`、`main/nest_wifi_ui.c`、`main/app_main.c` |
| 前置依赖 | 批次 1（B1-06 时间链路收口，天气必须先于 SNTP 同步之后）+ 批次 2（B2-12 `nest_solar_term`，开机动画共用） |
| 验收方式 | ① 联网后 30 min 内 `nest_weather: state=OK`，屏 1 显示温度/现象/AQI；② 断网保留旧值并标 `stale`；③ 屏 1 **无蝴蝶温湿度**；④ 开机动画按"当天所处节气"呈现差异（参数化，无新增美术）；⑤ 每 30 min ≤1 次 NVS 写 |
| 改动面 | 中（新增 2 个模块 + 1 个主机生成器 + 依赖 2 项） |

---

## 2. 有序任务列表（严格按实现顺序）

> 粒度：**一个任务 ≈ 一个 commit**。`依赖` 列出前置任务；`并行` 标注可并行组（同组内无依赖）。
> 任务 ID 规则：`B<批次>-<序号>`。

### 批次 1

| 任务 ID | 任务 | 涉及文件 | 依赖 | 对应 R | 验收标准 |
|---|---|---|---|---|---|
| B1-01 | 新建极薄共享 I2C 总线模块（互斥 + 句柄缓存） | `nest_i2c.c/.h`（新） | — | R03 | `idf.py build` 通过；`nest_i2c_init()` 日志；上机 RTC 读写正常 |
| B1-02 | `nest_lcd` 的 TCA9554 与 `nest_lcd_i2c_*` 迁移到 `nest_i2c`（保留兼容壳） | `nest_lcd.c/.h` | B1-01 | R03 | 触摸复位/LCD 复位/RTC/ES8311 均正常；兼容壳签名不变（`nest_lcd.h:24-25`） |
| B1-03 | `nest_rtc` / `nest_audio` 改调 `nest_i2c_*` | `nest_rtc.c`、`nest_audio.c` | B1-01 | R03 | 播 MP3 同时每 60 s 读 RTC，30 min 无 I2C 错误 |
| B1-04 | 音频时序回归：PA 上电/下电去爆音 + I2S 起停 | `nest_audio.c` | B1-03 | R04 | 示波器/听感无爆音；暂停/恢复/切歌各 20 次无异常 |
| B1-05 | BLE 主链路稳定：重连 + 状态包 v3 + reconnect 加固 | `nest_ble_central.c`、`nest_device_store.c` | — | R01 | 蝴蝶断电→上电自动重连；状态包解码无 `invalid status packet` |
| B1-06 | 时间链路收口：RTC 恢复 + SNTP 回写 + 离线回退 | `nest_time.c`、`nest_rtc.c` | B1-03 | R02 | 断网重启后表盘时间正确；联网后 RTC 被 SNTP 回写 |
| B1-07 | **删除 BLE 回调对 UI 的直接依赖**（改为置 store + 主循环/LVGL 拉取） | `nest_ble_central.c`、`nest_ui.c` | B1-05 | R01 | `nest_ble_central.c` 不再 `#include "nest_ui.h"`；状态更新仍可见 |
| B1-08 | 温湿度降级（Q1=B）：默认隐藏、Attention 短暂显示 | `nest_ui.c` | — | R06 | TIME 屏默认无温湿度；Tap 后出现 ~3 s 自动隐藏 |
| B1-09 | 几何基线冻结：抽出 `Rsafe=168` 等常量到 `nest_geometry.h` | `nest_geometry.h`（新）、`nest_ui.c` | — | R07 | 常量与 `nest_ui.c:518-519,538,552-554,568,61-66` 数值一致；圆屏无裁切 |
| B1-10 | 手势边界回归固化（左右/上下/环拖动互不串扰） | `app_main.c`（若需微调） | — | R05 | 回归矩阵全绿（每屏每手势逐一验证） |
| B1-11 | 轻量诊断模块 `nest_diag`（heap / uptime / 丢弃计数） | `nest_diag.c/.h`（新）、`app_main.c` | — | R23 前置 | 串口每 60 s 打印 heap/uptime |

**并行建议**：`{B1-01→B1-02/03/04/06}` 一条链；`{B1-05→B1-07}` 一条链；`{B1-08, B1-09, B1-10, B1-11}` 互不依赖，可并行。

### 批次 2

| 任务 ID | 任务 | 涉及文件 | 依赖 | 对应 R | 验收标准 |
|---|---|---|---|---|---|
| B2-01 | 落地 `nest_domain.h`：19 个 `_t`（§架构 4.1–4.7） | `nest_domain.h`（新） | B1-09 | R14,R10,R11,R08 | 头文件**不含**任何 `esp_*`/`lvgl.h`/`host/*`；`life_mode_from_count` 单测通过（0→EMPTY…9→UNITY） |
| B2-02 | `nest_page_manager` 骨架（状态 + 只读快照 + tick 占位） | `nest_page_manager.c/.h`（新） | B2-01 | R10 | 页面状态独立于 `nest_ui`；`nest_ui` 改为读 `nest_page_manager_get()` |
| B2-03 | `nest_gesture` 骨架：把 `app_main.c:134-267` 迁入，行为不变 | `nest_gesture.c/.h`（新）、`app_main.c` | B2-02 | R05 | 逐屏回归与批次 1 完全一致；`app_main.c` 行数显著下降 |
| B2-04 | `nest_effect` 骨架：EffectCommand → 行星 `0E~16` 映射集中 | `nest_effect.c/.h`（新） | B2-01 | R19,R15 | 点行星仍发正确命令字节（`nest_papillon_protocol.h:36-44`） |
| B2-05 | `nest_radio` 骨架：统一 broadcast 入口（复用 `nest_espnow`） | `nest_radio.c/.h`（新） | B2-01 | R20 | ESP-NOW 广播行为与现状一致（`50 4E 01` 帧头、18 帧突发） |
| B2-06 | `nest_audio_source` 骨架：状态机 + SD/MIC 互斥（MIC 返回未支持） | `nest_audio_source.c/.h`（新） | B2-01 | R12 | `request(AUDIO_SD)` 成功；`request(AUDIO_MIC)` 返回 `ESP_ERR_NOT_SUPPORTED` |
| B2-07 | `nest_saver` 骨架（5 min 判定骨架） | `nest_saver.c/.h`（新） | B2-01 | R12 | `note_touch`/`tick` 可驱动；超时日志正确 |
| B2-08 | `nest_pair` 骨架 + Slot Allocator 8 规则（临时 3 槽） | `nest_pair.c/.h`（新） | B2-01 | R13 | 单元自测：重复 MAC 保留槽；9/9（此处 3/3）拒绝 |
| B2-09 | `nest_beat.h` 接口 + 空实现（**Q3 反转为 A 后，实现移至批次 7**） | `nest_beat.h`（新） | B2-01 | R16 | 接口就位、编译通过（本批不实现算法） |
| B2-10 | `app_main.c` 收敛为**装配根**（只 init + 主循环 poll） | `app_main.c` | B2-03..B2-09 | R05 | 无业务判断；只调 `*_init()` 与 `*_poll/tick()` |
| B2-11 | `CMakeLists.txt` 注册新源文件；`#include` 方向审计 | `CMakeLists.txt` | B2-10 | — | `idf.py build` 通过；**hal 不再 include ui** |
| **B2-12** | **`nest_solar_term` 模块（批次 6 与批次 4 共用）**：查表 + 第几候 + 24 行视觉参数 | `nest_solar_term.c/.h`（新）、`tools/gen_solar_terms.c` | —（零依赖） | R17 | 见 §8.1 |
| **B2-13** | **★ 音频源可替换抽象**：`nest_audio_source` 归一化帧接口（`nest_audio_frame_t` + `publish/latest/request`），**先用 `AUDIO_SD` 打通** | `nest_audio_source.c/.h`（新）、`nest_player.c`（暴露 RMS） | B2-01（扩展 B2-06） | R16,R12 | 见 §10.2；`AUDIO_SD` 下 `latest()` 有有效帧；下游不见来源 |

**并行建议**：`B2-01` 后 `{B2-02, B2-04, B2-05, B2-06, B2-07, B2-08, B2-09}` 全部可并行；`B2-03` 依赖 `B2-02`；`B2-10` 最后；**`B2-12` 零依赖、`B2-13` 依赖 B2-01，均可在 `B2-01` 后任意并行（追加任务，见 §8.1 / §10.2）**。

### 批次 3

| 任务 ID | 任务 | 涉及文件 | 依赖 | 对应 R | 验收标准 |
|---|---|---|---|---|---|
| B3-01 | `transition_context_t` + `transition_type_for()` 落地 | `nest_domain.h`、`nest_page_manager.c` | B2-02 | R10 | `transition_type_for(TIME,COSMOS)==DRIFT` … 8 组映射正确（V1.9 `:142-154`） |
| B3-02 | 可中断转场引擎：progress/velocity/反向/中断 | `nest_page_manager.c`、`nest_world_transition.c/.h`（新） | B3-01 | R10 | 慢拖见进度；半途反向从当前进度反向；快滑快速提交 |
| B3-03 | Hold 状态机：NOTICE/INTENT/EXIT_ARMED/DESTRUCTIVE_ARMED/COMMIT | `nest_gesture.c`、`nest_domain.h` | B2-03 | R08 | 阈值 1s/3s/5s；<3s 松手取消；3–<5s 松手提交；≥5s 进 ARMED；无误触 |
| B3-04 | Hold 提交目标**参数化**（第 5 屏未纳入，先提交到可配置 page） | `nest_gesture.c`、`nest_page_manager.c` | B3-03 | R08 | 提交目标由配置决定，第 5 屏到位后仅换参数（§架构 9③） |
| B3-05 | Tap=Attention：**DOWN 采样层就地响应** <100ms | `nest_gesture.c`、`nest_effect.c`、`app_main.c` | B2-04 | R09 | `esp_timer` 打点：DOWN→本地视觉 ≤100 ms；命令仍异步 |
| B3-06 | Recovery：`interrupt_experience`/`recover_experience`（指针传参） | `nest_gesture.c`、`nest_page_manager.c`、`nest_domain.h` | B3-02, B3-03 | R11 | 松手/反向/动画中断/离线/音频丢失 各触发正确 reason 并回到生命态 |
| B3-07 | 覆盖层栈（通用手势让位仲裁，复用 `nest_wifi_ui` 模式） | `nest_gesture.c/.h` | B2-03 | R05 | `nest_wifi_ui` 改注册为覆盖层；下滑关闭逃生口保留 |
| B3-08 | 交互引擎上机验收脚本（日志打点 + 时序） | `app_main.c`（打点） | B3-06 | R08,R09 | 输出 Tap/Hold/Transition 时序表 |

**并行建议**：`{B3-01→B3-02}` 与 `{B3-03→B3-04}` 两条链可并行；`B3-05` 依赖 B2-04；`B3-06` 汇合；`B3-07` 可早做。

### 批次 4

| 任务 ID | 任务 | 涉及文件 | 依赖 | 对应 R | 验收标准 |
|---|---|---|---|---|---|
| B4-00 | 世界枚举落地：`nest_ui_page_t` → `page_id_t`（5 项，**移除 COLOR**） | `nest_ui.h`、`nest_page_manager.c` | B2-02 | Q5 | 世界枚举 5 项；COLOR 不在其中 |
| B4-01 | `nest_ui` 改为世界容器 + 命中转发 | `nest_ui.c` | B4-00 | R07 | 各世界注册自己的命中函数 |
| B4-02 | `nest_world_time`：改名收口 + 几何复用（**温湿度 UI 交批次 6 天气显示接管**） | `nest_world_time.c/.h`（新）、`nest_ui.c` | B4-01 | R06,R07 | 与批次 1 的 TIME 视觉一致；温湿度 UI 归批次 6（§13.4） |
| B4-03 | `nest_overlay_color`：颜色/亮度环迁出世界序列 | `nest_overlay_color.c/.h`（新）、`nest_ui.c`、`app_main.c` | B4-01, B3-07 | Q5,R05 | 任意屏可呼出；命中区（原 `nest_ui.c:1184-1194`）正确；返回原屏 |
| B4-04 | `nest_world_cosmos`：**单蝶 + 行星选择收口 + 星空视觉** + DRIFT + Tap=Attention（非全体响应） | `nest_world_cosmos.c/.h`（新） | B4-01 | R28,R09,R10 | 星点稀疏非网格；**保留行星选择器**（`nest_ui.c:1202-1264`）；屏 2 = 单蝶 + 行星选择 + 星空视觉；**不做**流星雨/爆炸（契约 `:105`） |
| B4-05 | `nest_world_nature`：节气氛围 + Touch Nature（非按钮化） | `nest_world_nature.c/.h`（新） | B4-01 | R17,R07 | 无固定节气按钮；Tap=disturbance→field→return；内→中→外 8–20 s 慢呼吸 |
| **B4-08** | 屏 4 播放器频谱改用**真实能量**（替换 LVGL demo 假数据）→ **R19 升 P1** | `nest_player.c`、`nest_music.c` | B4-00 | **R19** | 频谱环能量来自**真实 PCM RMS**（已有 `pcm_rms_energy_u8`，`nest_player.c:112`）；**不再显示 demo 假数据** |
| **B4-10** | **屏 2「星空视觉」（R28，新增）**：星场图层/密度/闪烁节奏参数化 | `nest_world_cosmos.c`、复用现图元 | B4-04 | **R28** | 星空视觉可见且参数可调；**不新增美术资源**；**不做**交互语义重写 |
| **B4-11** | **R27 字库补 20 字（新增）**：新文案所需 CJK 字形补入 `nest_font_16` | `main/assets/nest_font_16.c`、字库生成工具 | B4-00 | **R27** | 新文案逐字无缺字（豆腐块）；字库体积增量可控 |
| ~~B4-06~~ | ~~`nest_music` 重写为 Listening Field~~ | — | — | ~~R18,Q2~~ | **移出本期**（Q2=B，MUSIC 保留原生播放器，见 §9） |
| ~~B4-07~~ | ~~MUSIC 目录浮层 + SD 双源~~ | — | — | ~~R18~~ | **移出本期**（Q2=B，见 §9） |
| ~~B4-09~~ | ~~关 `LV_USE_DEMO_MUSIC`~~ | — | — | ~~Q2~~ | **移出本期**（Q2=B，**保留** `LV_USE_DEMO_MUSIC=y`，见 §9） |

### 批次 5 ⚠️ **整体移出本期（后置）→ 见 §9**

> 本批次**不进入本期任务顺序**，下表保留仅为可追溯；任务 ID（B5-xx）本期冻结。移出理由见 §1 / §9。

| 任务 ID | 任务 | 涉及文件 | 依赖 | 对应 R | 验收标准 |
|---|---|---|---|---|---|
| B5-01 | `nest_device_store` → 9 槽 + `device_record_t` | `nest_device_store.c/.h` | B2-08 | R13,R14 | （后置） |
| B5-02 | `Kconfig` `MAX_DEVICES` range 1–6 → **1–9** | `Kconfig.projbuild` | B5-01 | R13 | （后置） |
| B5-03 | `CONFIG_BT_NIMBLE_MAX_CONNECTIONS` 4 → **10**（9 蝶 + 1 手机） | `sdkconfig.defaults` | B5-02 | R13 | （后置） |
| B5-04 | `nest_pair` 完整：PairSession + NVS 持久化 + 8 规则 | `nest_pair.c/.h`、`nest_device_store.c` | B5-01 | R13 | （后置） |
| B5-05 | Global Saver 完整：5 min → 降亮/停高频/保留 page-pairing-device | `nest_saver.c/.h`、`nest_ui.c`、`nest_page_manager.c` | B2-07 | R12 | （后置） |
| B5-06 | BLE Unicast 单蝶定向控制 + Identify | `nest_ble_central.c`、`nest_radio.c` | B1-07, B5-01 | R15 | （后置；**技术上不依赖多蝶**，可单独提前——见 §9） |
| B5-07 | 24 LED Renderer 规范占位（L1~L12/R1~R12 语义） | `nest_led_renderer.h`（新） | B2-01 | R20 | （后置） |
| B5-08 | 中文曲名编码（ASCII→UTF-8/GBK） | `nest_sd.c`、`nest_music.c` | B4-07 | R21 | （后置） |
| B5-09 | 在线音源 `nest_netstream`（HTTP 环形缓冲 + 重连） | `nest_netstream.c/.h`（新）、`nest_audio_source.c` | B4-07 | R22 | （后置） |
| B5-10 | 视觉微调与动效曲线（Freeze-7） | `nest_world_*.c` | B4-* | R23 | （后置） |

### 批次 6 — 开机节气体验 + 联网天气

> 任务明细见 **§8.2（B6-01..B6-07）**，此处不重复。

### 批次 7 — 屏 5 RHYTHM（**新增**）

> 任务明细见 **§10（B7-01..B7-07）**，此处不重复。执行顺序：**1→2→3→4→6→7**（批次 5 已移出）。

**并行建议（批次 5，**已后置**，此处仅存档）**：~~`{B5-01→B5-02→B5-03, B5-04}` 一条链；`{B5-05}`、`{B5-07}` 早做；`{B5-06}` 依赖 B1-07+B5-01；`{B5-08, B5-09, B5-10}` 尾部并行~~。

**本期并行建议（批次 4 + 6）**：批次 4 内 `{B4-00→B4-01→{B4-02,B4-03,B4-04,B4-05}}`；`B4-08`、`B4-10`、`B4-11` 依赖 `B4-00`/`B4-04`，可与世界模块并行。批次 6 见 §8.2（`B6-06` 可与 `B6-02` 链并行）。

---

## 3. 依赖包与配置

### 3.1 第三方组件

| 组件 | 现状 | 决策 | 依据 |
|---|---|---|---|
| `libhelix_mp3` | **已 vendored** 在 `components/`（`main/CMakeLists.txt:38`） | **复用，不升级** | 纯 C，无 IDF 版本耦合 |
| `lvgl` | managed component **9.2.2**（`main/idf_component.yml`、`dependencies.lock`） | **复用，不改**（`AGENTS.md:49-50`） | 视觉仅用公开 API 组合 |
| `esp_codec_dev` | **未引入** | **不引入** | ES8311 初始化已手写并跑通（`nest_audio.c:1-13`：移植自 esp_codec_dev v1.5.11 的 256×fs 系数表）。引入会带来 IDF v6 兼容风险（`page4_music_plan.md:160-161`），且违反最小依赖原则 |
| `esp-libhelix-mp3` 上游包 | — | **不引入** | 已有 vendored 版 |
| ESP-NOW / NimBLE / FATFS / SDMMC | IDF 内置（`main/CMakeLists.txt:24-42`） | 复用 | — |

**结论**：**本期不新增任何第三方组件**，只需在 `main/CMakeLists.txt` 的 `SRCS` 注册新 `.c` 文件。

### 3.2 `main/CMakeLists.txt` 改动清单

新增 SRCS（本期）：`nest_i2c.c`、`nest_page_manager.c`、`nest_gesture.c`、`nest_effect.c`、`nest_radio.c`、`nest_audio_source.c`、`nest_saver.c`、`nest_pair.c`、`nest_diag.c`、`nest_world_time.c`、`nest_world_cosmos.c`、`nest_world_nature.c`、`nest_overlay_color.c`、`nest_world_transition.c`；**批次 6 追加**：`nest_weather.c`、`nest_solar_term.c`（见 §8.3）；**批次 7 追加**：`nest_beat.c`、`nest_world_rhythm.c`（见 §10.3）。
`PRIV_REQUIRES`：本期原为「不变」；**批次 6 修正为新增 `esp_http_client`、`esp-tls`**（见 §8.3）。
**本期不新建**：`nest_overlay_music_list.c`（R18 后置）、`nest_netstream.c`（R22 后置）、`nest_led_renderer.h`（R20 后置）——见 §9。

### 3.3 `sdkconfig.defaults` 改动项

| 项 | 改前 | 改成 | 批次 | 原因 |
|---|---|---|---|---|
| `CONFIG_LV_USE_DEMO_MUSIC` | `y`（`:62`） | **不变（保留 `y`）** | — | **Q2=B 定案**：MUSIC 屏保留原生 LVGL 播放器，**不关** demo；R19 只是把频谱数据换成真实能量 |
| `CONFIG_BT_NIMBLE_MAX_CONNECTIONS` | `4`（`:14`） | **不变**（提至 `10` 随「9 蝶」后置） | ~~5~~ 后置 | 9 蝶 + 1 手机 → 本期不做（§9） |
| `CONFIG_ESP_MAIN_TASK_AFFINITY_CPU1` | `y`（`:40`） | **不变** | — | 保持；LVGL 任务是否显式绑 CPU0 待上机定（§架构 A1） |

### 3.4 `Kconfig.projbuild` 改动项

| 项 | 改前 | 改成 | 批次 |
|---|---|---|---|
| `PAPILLON_NEST_MAX_DEVICES` range | `1 6`（`:6`） | **不变**（`1 9` 随「9 蝶」后置） | ~~5~~ 后置 |

### 3.5 分区表

**不改**（`partitions.csv`）：bin 3.19 MiB / app 分区 15 MiB，余量充足（§架构 §7）。

### 3.6 产品版本 ↔ 固件 `version_code` 映射方案（Q4 假设 B）

**问题**：产品侧用 `V1.9.0`，固件侧用 `version_code=68 / build=75`（云端 OTA 用），两套体系无映射（契约裁决 #11，`screen_contract.md:46`）。

**方案**：定义编码公式，历史值保留，`V1.9.0` 起按公式重编。

```
version_code = major * 10000 + minor * 100 + patch      /* 产品版本 → 固件主版本码 */
build        = 单调递增的 OTA 构建计数（不随产品版本重置）
```

| 产品版本 | 固件 `version_code` | `build` | 说明 |
|---|---|---|---|
| V1.8.5（历史） | `68` | `75` | 历史值，无公式关系，**保留**（不回溯重编） |
| **V1.9.0（本期发布目标）** | **`10900`** | **≥76** | 首个按公式编码的发布；`build` 从 75 递增 |
| V1.9.1 | `10901` | 递增 | — |
| V2.0.0 | `20000` | 递增 | — |

- 实现点：`esp_app_get_description()->version` 与 OTA 接口处的版本字段统一由该公式生成。
- 文档义务：README 增加「产品版本 ↔ 固件版本」对照表（`AGENTS.md:95-97` 协议规则要求同步）。

---

## 4. 共享知识（跨文件约定）

### 4.1 命名约定
- 模块文件 `nest_<role>.c/.h`；类型 `xxx_t`；函数 `nest_<module>_<verb>()`；宏 `NEST_<MODULE>_<NAME>`。
- 新数据模型集中在 `nest_domain.h`，**不散落**。
- 世界视觉模块统一 `nest_world_<name>.c/.h`；浮层统一 `nest_overlay_<name>.c/.h`。

### 4.2 错误处理与返回码
- 所有可失败 API 返回 `esp_err_t`；成功 `ESP_OK`。
- `ESP_ERR_INVALID_STATE` 表示「依赖未就绪」（沿用 `nest_ble_central.c:104` 惯例）；`ESP_ERR_NOT_SUPPORTED` 表示「本期占位未实现」（如 `AUDIO_MIC`）。
- 启动期失败一律 `ESP_LOGW` + 降级，**不 `ESP_ERROR_CHECK` 崩溃**（沿用 `app_main.c:318-376` 的既有风格）。

### 4.3 日志 TAG 约定
- 每个 `.c` 一个 `static const char *TAG = "<模块名>";`（与文件名一致）。
- 时序关键点（Tap/Hold/Transition）用 `ESP_LOGI`，便于批次 3 验收脚本抓取。

### 4.4 新模块初始化顺序与注册点
在 `app_main()` 内按此顺序（在既有 `nest_lcd_init`/`nest_ui_init` 之后、`nest_ble_central_init` 之前插入）：
```
nest_device_store_init();  nest_lcd_init();  nest_ui_init();
nest_i2c_init();                 /* 必须早于 rtc/audio */
nest_domain（无 init，纯头）;
nest_page_manager_init(); nest_gesture_init(); nest_effect_init();
nest_radio_init(); nest_audio_source_init(); nest_saver_init(); nest_pair_init(); nest_diag_init();
/* 既有：wifi → espnow → time → ble → touch → audio/sd/player */
```
约束：`nest_ble_central_init()` 内注册 prov 服务的**唯一窗口**不得移动（`phase4_ble_provisioning.md:106-114`）。

### 4.5 事件 / 队列跨模块契约
- 跨任务传递一律「post 事件 + 目标任务 poll」，**不跨任务直接调 LVGL / NimBLE**。
- 触摸：`nest_gesture_feed` 取代 `app_main.c:134`；采样仍在 `app_main` 循环（CPU1）。
- 命令：`nest_effect` → `nest_radio`（异步队列，复用 `nest_espnow.c:99` 的 burst 任务）。
- 状态回读：一律 `nest_page_manager_get()` / `nest_device_store_*` 只读快照（KISS，无回调风暴）。

### 4.6 编码硬约束（来自 AGENTS.md，必须遵守）
- **禁 C++**（`:60`）；无引用传参/模板/类/命名空间。
- 不改 `managed_components/lvgl__lvgl`（`:49-50`）；不手改 `main/assets/*.c` 字节数组（`:51-52`）。
- BLE/UI/touch/RTC/display 职责分离（`:61`）。
- 协议字节变更必须同步 README 与蝴蝶固件（`:95-97`）。

---

## 5. 待明确事项（**仅工程性**，不回推产品问题）

| 编号 | 待明确项 | 归属批次 | 需要的输入 |
|---|---|---|---|
| E1 | `lvgl` 任务是否显式绑 CPU0（现未绑，`nest_lcd.c:532`） | 1 | 一次 `vTaskGetRunTimeStats` 采样 |
| E2 | 9 蝶 BLE 常连接的内部 RAM 增量 | 5 | 上机 `esp_get_free_internal_heap_size` |
| E3 | 触摸实际总线（GPIO1/3 vs GPIO10/11） | 1 | 逻辑分析仪或改线验证（§架构 9①） |
| E4 | `BT_NIMBLE_MAX_CONNECTIONS=10` 是否可满足 | 5 | 查 controller `BT_CTRL_BLE_MAX_ACT` |
| E5 | `bin 3.34 MB` 中 PSRAM 镜像占比 | 1 | `idf.py size` 明细 |
| E6 | 现有 `nest_player.c:7` 注释错误（称 LVGL 在 core 0） | 1 | 一并修正注释 |
| E7 | 在线音源（R22）是否确需本期 | 5 | 用户/主理人确认优先级（P2 可与 R23 互换） |

---

## 6. 不做清单（本规划明确排除）

1. **不改 GPIO / PCB / 硬件接线**（V1.9 §16 第 13 条）。⚠️ **修订（Q3=A）**：屏 5 需 **ES7210 接线**，该接线**超出本边界** → **列为独立评审项**（§10.3 `B7-01`；契约 C8）。
2. **不引入 C++**（`AGENTS.md:60`）。
3. **不新增视觉灯效**（V1.9 §16 第 12 条；24 LED Renderer 仅落规范占位，B5-07）。
4. **不修改 `managed_components/lvgl__lvgl`**（`AGENTS.md:49-50`）。
5. **不手改 `main/assets/*.c` 字节数组**（`AGENTS.md:51-52`）。
6. **不修改现有硬件接口**（V1.9 §16 第 14 条）：不改命令字节（`0E~16`/`1D`/`1E`/`1F` 保留）、不改 GATT UUID、不改 ESP-NOW 帧头 `50 4E 01`。
7. ~~**不实现 RHYTHM / MIC / Beat Engine 功能**~~。⚠️ **修订（Q3=A）**：RHYTHM / MIC / Beat Engine **本期要做**（**批次 7**，见 §10）；`nest_beat` 由占位升级为实现。
8. **不调整分区表**（§3.5）。
9. **不做产品语义裁决**（契约未覆盖处标「待明确」回抛主理人）。
10. **不重构 `nest_touch.c`**（仅在 `nest_gesture` 之上消费其事件；触摸总线独立，§架构 9①）。

---

## 7. 因 Q1–Q5 假设而不同的 Coding 分支

> 与 `architecture_analysis.md` §10 一一对应。采用值：**Q1=B / Q2=B（已定案）/ Q3=A（已定案）/ Q4=B / Q5=A**。用户拍板后按下表**局部调整任务**，不必重排批次。
>
> ⚠️ **Q2 已定案为 B**（用户原话「4 屏就是目前就是 lvgl 播放器」）；**Q3 已定案为 A**（用户原话见 `architecture_analysis.md` §15，屏 5 本期要做）。本表格 Q2/Q3 行按**定案**更新，不再作为"假设"。

| 问题 | 采用假设 | 本规划据此的任务/文件选择 | 改为另一选项时的差异 |
|---|---|---|---|
| **Q1** 温湿度 | B：保留但降级 | `B1-08`：`nest_ui.c` 中 `temp`/`humi` label 加 `LV_OBJ_FLAG_HIDDEN`，Attention 时显示。**保留** `env_temp_color/env_humi_color` | 改 A（移除）：`B1-08` 改为「删除 label + 两个取色函数 + `nest_ui_show_device_snapshot` 简化」，验收改为「无残留」 |
| **Q2** MUSIC | **B（已定案）**：保留原生 LVGL 播放器 | `B4-08`（**R19 升 P1**：频谱换真实能量）；**不重写** `nest_music.c`、**不关** `LV_USE_DEMO_MUSIC`；`B4-06 / B4-07 / B4-09` **移出本期**（→ §9） | 若改回 A（推翻播放器 UI）：恢复 `B4-06`/`B4-09`（重写 + 关 demo）、`B4-07`（目录浮层）重启、`B4-08` 降回 P2。**本项已定案，不再回抛产品** |
| **Q3** RHYTHM/MIC | **✅ A（已定案）**：本期要做 | `B2-09` 仅建 `nest_beat.h` **接口**；**新增批次 7**（`B7-01..B7-07`）：ES7210 接线评审 + `nest_beat.c` 实现 + `AUDIO_MIC` 仲裁 + 律动广播（单蝶 BLE/多蝶 ESP-NOW）+ 屏 5 视觉 + 中央彩蝶 HOLD（见 §10） | 若改回 B（不纳入）：删除批次 7 与 R16 实现，`AUDIO_MIC` 返回 `ESP_ERR_NOT_SUPPORTED`。**注：已定案为 A，B 仅作历史存档** |
| **Q4** 发布版本 | B：产品 V1.9.0 | `§3.6` 映射表；本期 `version_code=10900`、`build≥76` | 改 A（沿用 68/75）：删除映射公式，只在 README 维护对照表；`§3.6` 改为「两列对照、不重编」 |
| **Q5** COLOR 页 | A：降级为跨屏浮层 | `B4-00`（枚举移出 COLOR）+ `B4-03`（`nest_overlay_color`） | 改 B（并入 COSMOS）：**删除** `B4-03`；`B4-04` 增加 COLOR 子面板；`B4-00` 的世界枚举仍为 5 但 COLOR 不独立占位；改动面更小 |

---

## 8. 增量批次：屏 0 开机节气动画 + 屏 1 联网天气

> **性质**：用户确认**屏 0（开机动画）**与**屏 1（表盘）**后提出的增量需求。**本节只追加**，不改 §1–§7 已有结论；对既有结论的修正（如 §3.1「本期不新增任何第三方组件」）在**本节内**标注。架构依据见 `architecture_analysis.md` **§13**。
>
> **结论先行**：`nest_solar_term` 排 **批次 2**（追加 1 个任务）；开机节气动画 + 联网天气 = **批次 6**（任务 ID B6-01..B6-07）；**本期执行顺序 1→2→3→4→6**（**原批次 5 已整体移出本期**，见 §9）；天气任务**绑 core 0 / prio 3 / 栈 8 KB**；**最大体积风险=节气美术"24 套独立素材"（≈19 MB 不可行）→ 走参数化**；**W1 节气判据已定案 B（按当天所处节气）**。

### 8.1 批次 2 追加任务（纯模块，零依赖）

| 任务 ID | 任务 | 涉及文件 | 依赖 | 对应 R | 验收标准 |
|---|---|---|---|---|---|
| **B2-12** | `nest_solar_term` 模块：查表（1900–2200）+ 第几候 + 24 行视觉参数（复用 `nature_screen_research.md §3.3` 结构） | `nest_solar_term.c/.h`（新）、`tools/gen_solar_terms.c`（主机侧生成器） | —（可选 B1-09） | R17 | 表 ≈7.1 KB 落 `.rodata`；`nest_solar_term_current(t)` 对已知日期返回正确 term；**无浮点、无堆分配**；被批次 6 与批次 4 复用 |

> **为什么放批次 2**：纯整数、无 UI、无网络、无硬件依赖，完全符合批次 2「把架构写进代码（Domain + 骨架）」定位；放这里可让**批次 6（开机动画）**与**批次 4（NATURE）**同时复用，避免两处各写一份。

### 8.2 新增批次 6 — 开机体验（节气）+ 联网天气

| 任务 ID | 任务 | 涉及文件 | 依赖 | 对应 R | 验收标准 |
|---|---|---|---|---|---|
| B6-01 | **依赖与配置**：加 `esp_http_client`/`esp-tls` 到 `PRIV_REQUIRES`；加 `espressif/cjson` 到 `idf_component.yml` | `main/CMakeLists.txt`、`main/idf_component.yml`、`dependencies.lock` | — | R02 | `idf.py build` 通过；`#include "cJSON.h"` 可编译；**证书包配置不改**（已开） |
| B6-02 | `nest_weather` 模块：状态机（IDLE/FETCHING/OK/STALE/ERROR）+ 任务（**core 0 / prio 3 / 栈 8 KB**）+ NVS 缓存（城市码 + 成功数据 blob） | `nest_weather.c/.h`（新）、`main/CMakeLists.txt` | B6-01, B1-06 | R02 | 联网后 30 min 内出现 `nest_weather: state=OK`；断网保留旧值并置 `stale`；**每 30 min ≤1 次 NVS 写** |
| B6-03 | 天气数据源 adapter（首选和风 QWeather）+ SNTP 前置门（`nest_wifi_is_connected && nest_time_is_synced`） | `nest_weather.c`（adapter 子模块） | B6-02 | R02 | HTTPS 拉取成功（需系统时间已同步）；解析→归一化 snapshot；**不建立 provider 私有 key 到 UI 的直连** |
| B6-04 | 屏 1 天气显示（温度/现象/AQI + Wi-Fi 图标状态）+ **删除蝴蝶温湿度 UI** | `nest_ui.c`（`nest_ui_world_time` 或屏 1 容器） | B6-02；屏 1 契约定稿 | R06,R02 | 表盘显示时间 + 天气；**无蝴蝶温湿度**；`stale` 时有可见"陈旧"表达；删 `env_temp_color/env_humi_color`（`nest_ui.c:205-222`）后无 dead-code 警告 |
| B6-05 | "当地"：小程序配网**下发城市码** → NVS（③+② 方案） | `nest_wifi_prov.c/.h`、`nest_weather.c`、`nest_wifi_ui.c` | B6-02 | R02 | 配网完成即写 `city_id` 并触发刷新；重启后立即可用；**IP 定位默认关闭** |
| B6-06 | 屏 0 开机**节气元素（参数化）**：boot 渲染读 `nest_solar_term` 参数调制颜色/粒子/节奏 | `nest_ui.c`（boot 段，`nest_ui.c:36-55,740-860`）、`nest_solar_term.c` | B2-12；屏 0 契约定稿 | R17 | 开机动画按"当天节气"呈现差异（**参数化，无新增美术资源**）；判据遵循 §8.5 |
| B6-07 | 上机验收脚本：联网成功 / 断网降级 / 陈旧标记 / NVS 写频次 | `app_main.c`（打点）、`nest_diag.c` | B6-04, B6-05, B6-06 | R02,R06 | 四项场景逐条通过；日志可见状态流转与 NVS 写次数 |

**并行建议**：`B6-01 → B6-02 → {B6-03, B6-04, B6-05}` 一条主链；`B6-06` 依赖 `B2-12`，可**独立并行**（仅触 boot 渲染）；`B6-07` 最后汇合。

### 8.3 依赖包与配置增量（**修正 §3.1/§3.2**）

> ⚠️ **修正既有结论**：§3.1 结论「**本期不新增任何第三方组件**」被本增量**部分推翻**——因 **ESP-IDF v6.0 移除了内置 `json` 组件**（官方迁移指南），HTTP 天气链路**必须**引入 `espressif/cjson`。§3.1 其余（`libhelix_mp3`/`lvgl` 复用、`esp_codec_dev` 不引入）**不变**。

| 变更 | 文件 | 内容 |
|---|---|---|
| 新增第三方组件 | `main/idf_component.yml` | `espressif/cjson: "^1.7.19"`（IDF v6.0 内置 json 已移除） |
| 新增 `PRIV_REQUIRES` | `main/CMakeLists.txt` | `esp_http_client`、`esp-tls`（§3.2 原写"PRIV_REQUIRES 不变"，此处为本增量修正） |
| 新增 SRCS | `main/CMakeLists.txt` | `nest_weather.c`、`nest_solar_term.c` |
| sdkconfig | — | **无需改**：证书包已开（`sdkconfig:2744,2749`）；HTTPS 已开（`:1689`） |
| 分区表 | — | **不改**（增量 Flash 约 +50~100 KB，余量充足） |

### 8.4 对原批次顺序的影响（**批次重算后**）

| 项 | 结论 |
|---|---|
| 本期批次序列 | **1 → 2 → 3 → 4 → 6**（**原批次 5「9 蝶扩展 + Saver + 打磨」已整体移出本期**，见 §9）。批次 1–4 相对顺序**不变** |
| 批次 2 | **追加** B2-12（`nest_solar_term`，零依赖，可在 B2-01 后任意并行） |
| 批次 4 | 按 Q2=B 收窄：**删** `B4-06/B4-07/B4-09`（MUSIC 重写与目录浮层后置）；`B4-08`（R19）**升 P1**；**新增 `B4-10`（R28 星空视觉）、`B4-11`（R27 字库 20 字）** |
| 批次 6 | 保留 **B6-01..B6-07**（序号不变，因其为原规划第 6 批；批次 5 移出后成为本期第 5 个执行批次） |
| 批次 6 可否提前 | **可以**——其依赖仅 **批次 1（B1-06 时间收口）+ B2-12**；若产品把屏 0/1 前置，可将批次 6 整体移到「批次 2 之后」，**不影响 3/4 相对顺序** |
| 对 B1-08 的修正 | §架构 §13.4：**B1-08（蝶温湿度降级显示）被推翻**——蝴蝶温湿度**不再显示**；改由 B6-04 与"天气显示"合并处理（避免同屏两处回归） |

### 8.5 待明确 / 回抛产品（**不替用户拍板**）

| # | 议题 | 选项 | 本规划采用 | 处理 |
|---|---|---|---|---|
| **W1** | 节气判据 | **A 交节日**（仅 24 天有元素）/ **B 所处节气**（常驻、约 15 天缓变） | **✅ 已定 B（按当天所处节气）**；A（仅交节日）作**布尔分支保留** | 接口预留 `nest_solar_term_is_term_day()`（A 分支）+ `nest_solar_term_current()`（B 主路径），**换判据不改渲染管线**。**已由产品定案，非假设**（§架构 §13.7） |
| W2 | 天气服务商 + 商用授权 | 和风/Q心知/彩云/OWM | **和风天气 QWeather** | 商用条款须逐家确认（和风免费档适用范围需按"开发者许可协议"核实） |
| W3 | "当地"入口 | 小程序下发（③）/ 手动选城（②）/ IP 定位（①） | **③+② 为主，① 默认关闭** | IP 定位因 ip-api 免费版**禁商用**，不默认启用 |
| W4 | 屏 0/1 最终布局 | — | — | 由**产品经理**在 `screen_contract.md` 定稿；本规划只提供 `nest_weather_get()` / `nest_solar_term_*` 接口挂接点 |

### 8.6 共享知识补充（增量）

- **纯 C**：`nest_weather` / `nest_solar_term` 均为 C 模块；`nest_weather.h` 只暴露结构体与函数，**不暴露 `esp_http_client` / cJSON 类型**（provider/adapter 细节锁在 `.c`）。
- **不阻塞主循环**：HTTP 只在 `nest_weather` 任务（core 0）内发生；`app_main`（CPU1）只读 `nest_weather_get()` 快照。
- **NVS 写约束**：仅"成功刷新（≥30 min 一次）"与"用户改城"写 NVS；**禁止**每次进屏/每次拉取写。
- **不编造 provider 字段**：adapter 负责把所选服务商 JSON 映射到 `nest_weather_snapshot_t`；**不把 provider 私有字段名写进架构/代码接口**。
- **不改协议**：`nest_papillon_status_t` 温湿度字段**保留解析**（`AGENTS.md:95-97` 协议同步义务），仅删 UI。

---

## 9. 本期不做 / 后置簇（**未来重新拾取的唯一入口**）

> 本节登记**本期明确不做**的项，作为**未来重新拾取的唯一入口**。每条给出**后置理由**与**归属判据**（`多蝶交互未定` / `用户后置` / `Q2=B 派生`）。
>
> ⚠️ **硬纪律**：**多蝶交互（2/3/9 蝶）用户明确「还没想好」——本节只登记"未决"，不发明任何方案**，也不给任何设计建议（仅记录后置事实与保留项）。
>
> ⚠️ **数据结构保留原则（关键）**：下表中因「多蝶交互未定」后置的项，其**数据结构定义必须保留**（随 Domain 层在**批次 2** 落地于 `main/nest_domain.h`），**只后置"行为 / 编排"，绝不删类型**。这样未来「重新拾取」时**只写行为、不动模型**。
> → **必须保留的类型清单**：`life_mode_t`（含 `LIFE_MODE_DUET/TRIAD/SWARM/UNITY`）、`spatial_node_t`、`spatial_relation_t`、`spatial_intent_t`、`spatial_response_t`、`spatial_behavior_t`、`spatial_ring_t`、`spatial_role_t`、`device_record_t`、`pair_session_t`、`effect_command_t`、`#define NEST_DOMAIN_MAX_SLOTS 9`（`architecture_analysis.md:277,361-405,453-495`）。

### 9.1 因「多蝶交互未定」后置 —— **数据结构保留 / 行为后置**

| # | 后置项 | 原批次 | 后置理由 | **保留的结构（批次 2 已落地，不删）** | **后置的行为（未来拾取）** |
|---|---|---|---|---|---|
| 1 | **R13** 9 蝶 Slot / NVS / Slot Allocator | 5 | 多蝶交互未定 | `device_record_t`、`pair_session_t`、`NEST_DOMAIN_MAX_SLOTS` | 9 槽扩容、Slot Allocator 8 规则、NVS 持久化 |
| 2 | **Spatial Director 编排逻辑** | 5 | 多蝶交互未定（"谁指挥谁 / 空间关系如何编排"未定） | `spatial_node_t`、`spatial_relation_t`、`spatial_intent_t`、`spatial_response_t` | 空间场编排 / 调度行为 |
| 3 | **Effect Engine 多蝶部分** | 5 | 多蝶交互未定 | `effect_command_t`、`spatial_behavior_t` 枚举 | 单蝶之外的**多蝶协同效果**（**单蝶 Attention 本期仍做**，见批次 4） |
| 4 | **`MAX_DEVICES` 3→9 扩展** | 5 | 多蝶交互未定（扩到 9 无落地场景） | `nest_device_store` 数组结构、`NEST_DOMAIN_MAX_SLOTS` | `Kconfig` range 1→9、`CONFIG_BT_NIMBLE_MAX_CONNECTIONS` 4→10 |
| ~~5~~ | ~~R16 RHYTHM / MIC~~ → **已移出本后置簇** | — | **Q3 反转为 A**（屏 5 本期要做）——R16 **不再后置**，见 §10 | （`nest_beat.h` 接口、`AUDIO_MIC` 枚举**本期落地**） | **本期做**（批次 7） |
| 6 | **R15 的 BLE 侧**（B5-06 单蝶 Unicast + Identify） | 5 | 用户后置（判据见 §9.4） | 命令 / 帧结构（`nest_papillon_protocol.h`） | BLE unicast 定向写 + Identify 只亮目标蝶 |

> ⚠️ **注意**：本后置簇**因"多蝶交互未定"**成立的项（#1–#4）**不受屏 5 影响**——**屏 5 的"多蝶律动"= 同一节拍广播（§10.6），不是空间编排**；**"谁响应谁 / Spatial Director / Effect Engine 多蝶协同" 仍留在本簇**（数据结构保留，行为后置）。

### 9.2 因「用户后置 / Q2=B 派生」后置

| # | 后置项 | 原批次 | 后置理由 |
|---|---|---|---|
| 1 | **R18** MUSIC 目录浮层 + 在线双源 | 4 | **Q2=B 定案**：保留原生 LVGL 播放器，不新增目录浮层 / 双源 |
| 2 | **R22** 在线音源 `nest_netstream` | 5 | 用户后置（P2）；且依赖 R18 的音频源扩展 |
| 3 | **R12** Global Saver | 5 | 用户后置（打磨项）；随批次 5 移出 |
| 4 | **R20** 24 LED Renderer 规范占位 | 5 | 用户后置；且依赖 PCB（无硬件可验） |
| 5 | **R21** 中文曲名编码 | 5 | 用户后置（P2）；随 MUSIC 相关项后置 |
| 6 | **R23** 视觉微调 / 动效曲线 | 5 | 用户后置（打磨项）；待世界重做（批次 4）完成后再评 |

### 9.3 R19 的最终结论：**由 P2 升为 P1（本期批次 4 / 任务 B4-08）**

**结论：R19（真实频谱能量）P2 → P1，纳入本期。**

理由：
1. **Q2=B 定案后，屏 4 保留原生播放器 UI —— 其频谱环即该屏"主视觉"**。此前按 Q2=A（推翻播放器）时频谱被移除，R19 无足轻重（P2）；**保留后频谱成为产品门面**，以 LVGL demo 的**假数据**充当主视觉，属**正确性 / 可信度缺陷**，非"打磨"。
2. **成本极低**：真实能量**已存在** —— `pcm_rms_energy_u8`（`nest_player.c:112`）已从 PCM 计算，只需把它接到频谱，无需新写算法。
3. **收益直接可见**：频谱与音频同步是"音乐屏像不像被听见"的核心体感。
→ **P1（本期必做）**；若产品另有裁剪，须显式覆盖本结论。

### 9.4 B5-06（单蝶 Unicast + Identify）判据 —— **可单独提前**

- **技术上不依赖多蝶**：单蝶即可定向（unicast 目标就是那一只），Identify 亦然。
- **价值上依赖 ≥2 蝶**：单蝶下 broadcast ≡ unicast（只有一个收包者），Identify 无"目标蝶 vs 其它蝶"可区分。
- **裁决：随批次 5 一同后置**（本期屏 2/4 = 单蝶，Identify 无差异可表达）。**若产品确需本期做"按蝶 Identify"，可单独提前该任务**（因其无多蝶耦合），**不牵连其它 9 蝶任务**。→ 这是**唯一**可从批次 5 单独拣出的任务。

---

## 10. 增量批次：屏 5 RHYTHM（**Q3 由「不做」反转为「要做」**）

> **性质**：用户本轮确认**屏 5（RHYTHM）= 要做**，**推翻 Q3=B**。本节**只追加**，不改 §1–§9 已有结论；对 Q3/R16 既有结论的**就地标注**已同步（§1 总表 / §2 / §7 / §9.1）。**架构依据见 `architecture_analysis.md` §15**（接口/切换/频率/HOLD 的完整设计在此，本节只给排期与任务）。
>
> **结论先行**：**新增批次 7（屏 5），排最后**；本期执行顺序 **1→2→3→4→6→7**；批次 2 **追加 B2-13（音频源抽象）**；**唯一硬阻塞 = ES7210 接线**（C8，P0，超 `AGENTS` 边界须单独评审）；**蝶固件零改动**（复用 `1D/1E/1F`）。

### 10.1 新增批次 7 与执行顺序

**执行顺序：`1 → 2 → 3 → 4 → 6 → 7`**（批次 5 仍在后置簇，见 §9）。

**为什么"独立批次、排最后"**（理由同 §架构 §15.1）：
1. **硬件阻塞隔离**：唯一硬阻塞是 ES7210 接线（`nest_audio.h:19`），不在软件可控范围 → 独立批次让 **1–4、6 可先交付**。
2. **风险最高**：I2S **RX** + ES7210 + 实时音频分析 + 新屏，集中了本期最大风险。
3. **依赖靠后**：屏 5 依赖 **批次 2（`nest_audio_source`）+ 批次 3（HoldStage）+ 批次 4（世界容器）** → 必须排在 4 之后。
4. **契合 Freeze Order**：`计划工作_V1.9:712-727` 将 Audio Source Manager → Beat Timing 排在 Page nav/Hold 之后。

> **软开发可前置（不改批次归属）**：靠 §10.2 的音频源抽象，`B7-02/B7-04/B7-05` **可在 MIC 到位前用 `AUDIO_SD` 开发**，与批次 4 尾部并行；**只有 `B7-01/B7-03/B7-07` 硬依赖接线**。

### 10.2 批次 2 追加：**B2-13 音频源可替换抽象**（★ 让软件不被硬件卡住）

| 任务 ID | 任务 | 涉及文件 | 依赖 | 对应 R | 验收标准 |
|---|---|---|---|---|---|
| **B2-13** | **`nest_audio_source` = 音源生命周期唯一所有者 + 归一化音频帧接口**：`nest_audio_frame_t{energy,onset,seq,t_us}` + `publish/latest/request/state`；**先用 `AUDIO_SD` 打通全链路** | `nest_audio_source.c/.h`（新）、`nest_player.c`（把 `static pcm_rms_energy_u8` 暴露为可复用） | B2-01（扩展 B2-06） | R16,R12 | 见 §架构 §15.3：`AUDIO_SD` 下 `latest()` 返回有效帧；**下游（Beat/广播/视觉）不见来源**；SD/MIC 互斥 |

> **为什么放批次 2**：这是**纯接口/骨架**，与批次 2「Domain + 骨架」同质；放这里可让**批次 7 的下游与"来源"解耦**，实现"MIC 焊好只换生产者"。

### 10.3 批次 7 任务表（B7-01..B7-07）

| 任务 ID | 任务 | 涉及文件 | 依赖 | 对应 R | 验收标准 |
|---|---|---|---|---|---|
| **B7-01** ⚠ | **硬件前置：ES7210 接线评审 + I2S RX 通道 + ES7210(TDM) 配置 + `MIC_SD`**（**超 `AGENTS`「不改 GPIO/PCB」边界，须单独评审**；引脚**已裁决**，见 §10.7 与 §架构 §15.2，C8） | `nest_audio.c/.h`、`main/CMakeLists.txt` | —（评审）+ B2-13 | R16 | 见 §架构 §15.2；能采到原始 PCM。**⚠ 验收前置（硬性）：接线前必须先按原理图确认 ES7210 数据脚落点；已裁决 `IO39`=`MIC0SD`，绝不得沿用 `nest_audio.c:34` 的 `GPIO_NUM_39` 定义** |
| **B7-02** | **`nest_beat` 实现**：Audio Analyzer + Beat Engine（读 `nest_audio_source_latest()` → `BeatFrame`）**—— 可先对 `AUDIO_SD` 开发** | `nest_beat.c/.h`（新） | B2-13 | R16 | 输出 `BeatFrame{seq,timestamp_ms,energy,onset,bpm,confidence,phase}`（`计划工作_V1.9:316-328`）；**对 SD 能量流可用** |
| **B7-03** | `nest_audio_source` 落地 **`AUDIO_MIC`**（ES7210 RX → `publish`）+ **SD/MIC 互斥**（Page4↔5） | `nest_audio_source.c`、`nest_audio.c` | B7-01, B2-13 | R16 | 请求 `AUDIO_MIC` 后 `latest()` 有 MIC 帧；**SD+MIC 永不同时 active**（§23） |
| **B7-04** | **律动广播**：单蝶 **BLE unicast** / 多蝶 **ESP-NOW 广播** 切换（**去抖**）+ 复用 `1D`/`1E`/`1F` + 新增 **BLE 带载荷写**（用于 `1E`） | `nest_ble_central.c/.h`、`nest_espnow.c`、`nest_beat.c` 或新 `nest_rhythm_broadcast.*` | B7-02, B2-13 | R16,R15 | 见 §架构 §15.4；**1 只→BLE、≥2 只→ESP-NOW**，切换无跳变；**蝶固件零改动** |
| **B7-05** | **屏 5 视觉** `nest_world_rhythm`（Resonance **基础**表达，契约 C9"先做基础"） | `nest_world_rhythm.c/.h`（新）、`nest_ui.c` | B4-00, B7-02 | R16 | 基础共振可视化（**高潮=最高相位一致性，非最高亮度**）；可对 `AUDIO_SD` 先验 |
| **B7-06** | **中央彩蝶 HOLD**：命中区 **(180,180) R45** + `HoldStage` 接线 + 退出副作用 | `nest_gesture.c`、`nest_world_rhythm.c`、`nest_audio_source.c`、`nest_page_manager.c` | B3-03, B7-03, B7-05 | R08,R16 | **3–<5 s 释放 → Page 5 → Page 4**；退出 = **MIC off → SD restore**（§架构 §15.7） |
| **B7-07** | 上机验收：**~10% 丢包连续运动 / 3s·5s 无误触 / SD·MIC 不同时 / 无线频率与 UI 分离** | `app_main.c`（打点）、`nest_diag.c` | B7-04, B7-06 | R16 | 四项逐条通过（`完整对话记录:1916-1932`） |

**并行建议**：软前置链 `B2-13 → {B7-02 → B7-04, B7-05}` 可**先于接线**跑；硬链 `B7-01 → B7-03 → B7-06`；`B7-07` 最后汇合。

**依赖包 / 配置增量**：**不新增任何第三方组件**（纯 C；ES7210 走既有 `driver/i2s_std` + I2C 复用 `nest_i2c`）；**sdkconfig 无必改项**（`MIC_SD` 为普通 GPIO 输出）；**分区表不改**（增量极小）。→ 唯一"非代码"前置 = **硬件接线**（B7-01）。

### 10.4 关键设计落点索引（细节在 §架构 §15）

| 议题 | 落点（§架构 §15） | 一句话 |
|---|---|---|
| **音频源抽象** | §15.3 | `nest_audio_source` 发 `nest_audio_frame_t`；Beat/广播/视觉只消费帧 |
| **单蝶 BLE / 多蝶 ESP-NOW 切换** | §15.4 | 判据 = `nest_device_store_connection_count()` + 去抖；1→BLE、≥2→ESP-NOW |
| **复用命令（蝶零改动）** | §15.4 | `1D`/`1E`/`1F`；起音用既有 `1F WAVE`，**不新增字节** |
| **三频率** | §15.5 | 音频 **20 ms** / UI **~33 ms(30FPS)** / 无线 **`1E` 80 ms + `1F` 事件驱动** |
| **中央彩蝶 HOLD** | §15.7 | 命中区 **(180,180) R45**；**3–<5 s 释放** → Page5→Page4；退出 MIC off→SD restore |
| **屏 4/5 互斥** | §15.8 | `nest_audio_source` 保证 **SD+MIC 永不同时 active** |

### 10.5 与 §9 后置簇 / B5-06 的关系

| 项 | 结论 |
|---|---|
| **R16** | **移出 §9 后置簇** → 本期**批次 7**（Q3 反转为 A） |
| **空间编排（谁响应谁 / Spatial Director / Effect 多蝶）** | **仍留 §9.1 后置簇**（多蝶交互未定，**未被屏 5 解锁**） |
| **数据结构** | `spatial_*_t`/`life_mode_t`/`effect_command_t` **继续保留**（§9.1 原表不变） |
| **B5-06（BLE Unicast 单蝶 + Identify，R15）** | 屏 5 的"1 只蝶走 BLE"**需要其中一小块**：**带载荷的 BLE unicast 写**（用于 `1E`）。→ **该子集随 `B7-04` 落地**；B5-06 的 **Identify 与多蝶 Slot 部分仍后置**（判据见 §9.4） |

### 10.6 ⚠ 硬纪律：**律动递进（本期做） ≠ 空间编排（仍未决）**

- **律动递进（本期做）**：**同一节拍广播** + **蝶由 MAC 派生相位**（`nest_espnow.h:41-42`，既有能力）；数量越多相位越丰富 → **"递进"是涌现的**，不涉及"谁响应谁"。
- **空间编排（仍未决 → §9.1 / §架构 §14）**：**不发明**任何"谁响应谁 / Influence / Relation"方案。

### 10.7 待明确 / 回抛产品

| # | 议题 | 处理 |
|---|---|---|
| **C8** | **ES7210 是否接线** | ⚠ **必须用户表态**（否则屏 5 不可交付）；见 §架构 §15.2 接线清单与边界声明 |
| **引脚裁决** | `IO47`（DOUT vs I2S_DIN）、`IO39`（DIN vs `MIC_SD`）曾"两文档相反" | **✅ 已裁决**（原理图网标，§架构 §15.2）：**HW 文档正确**，`IO39`=`MIC0SD`（麦克风关断，非 I2S 数据脚）；**`nest_audio.c:34` 的 `GPIO_NUM_39` 定义有误**。**剩余待确认**：ES7210 数据脚落点须接线前按原理图+实测确认（未找到可靠来源） |
| **C9** | 屏 5 视觉程度 | **✅ 收口**：按推荐 ②**先做"律动 + 基础共振"**，**完整可视化随 R23**（`B7-05` 验收据此） |
| **C6** | 多蝶=律动 vs 编排 | **按推荐 ①：本期=同一节拍广播**（§10.6） |

### 10.8 共享知识补充（批次 7）

- **纯 C**：`nest_beat` / `nest_world_rhythm` 均为 C 模块；`nest_beat.h` **不暴露 `esp_dsp`/I2S 类型**。
- **不阻塞主循环**：音频分析与广播在**独立任务**（Beat Engine 绑核见 §架构 §6.5）；`app_main`(CPU1) 只读快照。
- **频率解耦**：UI/无线/音频三频率分离（§10.4），**不得**把 UI 帧率当广播频率。
- **蝶固件零改动**：命令字节 `1D/1E/1F` 不变；**若新增 onset 位则必须同步蝶固件**（`AGENTS.md:95-97`）→ **本期避免**。

### 10.9 本轮（Q3 反转）Coding 侧修订索引

| 位置 | 原文 | 修订后 | 依据 |
|---|---|---|---|
| §1 总表 | 本期 5 批（1→2→3→4→6） | **6 批（1→2→3→4→6→7）** | Q3=A |
| §2 批次 2 · B2-09 | `nest_beat.h` 占位（不排后续批次） | 接口 + **实现移至批次 7** | Q3=A |
| §2 批次 2 | — | **新增 B2-13（音频源抽象）** | Q3=A |
| §3.2 SRCS | — | 追加 `nest_beat.c`、`nest_world_rhythm.c` | Q3=A |
| §7 分支表 · Q3 | **B：本期不纳入** | ✅ **A（已定案）** | Q3=A |
| §9.1 后置簇 · R16 | R16 列入后置 | **移出后置簇 → 批次 7**（空间编排仍留） | Q3=A |

---

*（Coding 规划结束。架构依据见 `docs/engineering/architecture_analysis.md`，后置簇见该文 §14、屏 5 设计见该文 §15。）*
