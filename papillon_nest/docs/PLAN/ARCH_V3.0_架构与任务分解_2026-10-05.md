# PAPILLON Nest V3.0 系统架构设计与任务分解

> 作者：高见远（架构师）
> 日期：2026-10-05
> 依据：`docs/PLAN/PAPILLON_Nest_V3.0_产品开发手册_FROZEN_2026-10-05.md`（2546 行）、`docs/PLAN/T18_product_v3_hardware_redefinition_2026-10-04.md`、`main/` 现网代码实测通读、`dependencies.lock`、`main/Kconfig.projbuild`、`main/CMakeLists.txt`
> 性质：**设计与任务分解**，不含实现代码。所有"现有实现"结论均为**读代码核实**结果，未臆造模块。

---

## 0. 阅读结论摘要（先看这里）

### 0.1 必须立刻知道的三件事

| # | 事实 | 证据 | 影响 |
|---|---|---|---|
| 1 | **`AGENTS.md` 是 0 字节空文件** | `wc -c AGENTS.md` → `0` | 团队引用的"分层铁律"在当前工作区**无文本依据**。本文的分层判定依据三条：(a) 手册 §11.1/§11.2；(b) 现有代码中普遍自述的层标注（`nest_page_state.h` 标 L1、`nest_page_manager.h` 标 L4、`nest_world_*.h` 标 L3、`nest_effect.c` 注释标 L2）；(c) team-lead 转述的规则。**在下述第 8 节列为必须由用户处理的最高优先级事项** |
| 2 | **音频 HAL 仍整条基于 ES8311**，且引脚与新板事实**直接冲突** | `main/nest_audio.c:44/382` `es8311_open()`；`:30` `MCK=GPIO2`；`:41` `PA=GPIO15` | 与你给的硬件事实冲突：`IO2=MIC_WS`、`IO15=MIC_SCK`。这不是"待优化"，是**两个 GPIO 被两个功能同时占用**，MIC 一旦启用必与 playback 抢脚 |
| 3 | **已有 5 处代码行为与已拍板的 37 项取值冲突**，其中 3 处是与 FROZEN 决策**显式相反**（代码注释还写着理由） | 见附录 A 冲突登记表 C3/C4/C5/C6/C9 | 不修即"实现违反冻结决策"，必须进 Batch 0 |

### 0.2 门禁对本文的约束

手册 §21 STEP 05 与 §22.1：**H1**（板型/BOM 目视）与 **H2**（麦克风选配电阻 + GPIO + I2S 格式）未闭环前，**不进入麦克风采集与 IMU 运动交互的产品化 Coding；纯算法与不依赖硬件的模拟测试可以继续**。
因此本文任务分三个批次：**Batch 0（无门禁阻塞，可立即开工）**、**Batch 1（依赖 H1）**、**Batch 2（依赖 H1+H2）**。

---

## 1. 实现方案与选型

### 1.1 技术难点

| 难点 | 说明 | 对策 |
|---|---|---|
| D1 音频事实链断裂 | 固件按 ES8311 编写，硬件事实是 PCM5101A（I2S 从机 DAC，无 I2C）+ APA2068A 功放。现有 `nest_audio_init()` 必然失败 → 播放链路永远"不可用" | **删除 Codec I2C 层**：播放只需 I2S TX +（若原理图有使能脚）功放 GPIO。这让"可用/不可用"退化为 I2S 通道能否创建，判定更简单也更诚实 |
| D2 两音源互斥但不是同一条硬件 | SD 走 I2S0 TX；MIC 走 I2S1 RX。物理上未必互斥，但 §12.4/§19.1 已冻结 **SD XOR MIC** 且"退出不自动恢复" | 互斥是**产品规则**不是硬件属性，必须由 `nest_audio_source` 单点执行，并在里面把 A3 的"停 SD → 静默 200 ms → 启 MIC"做成**不可绕过的内部顺序** |
| D3 全局交互层缺失 | N1–N5 / S1–S6 / T1–T6 / E1–E6 共 22 项已拍板，但代码中：无手势几何判定、无转场引擎、屏保只认 TIME、无自检单元 | 新增 4 个模块承载（gesture / transition / saver / selftest），把 app_main 里散落的触摸几何代码迁出，便于宿主单测 |
| D4 硬件门禁未闭环 | H1/H2 未过 | 引入**注入式 Beat 接口**（已存在 `nest_world_rhythm_set_frame()` + `nest_beat_synth`），让 RHYTHM 全部 UI/语义在 Batch 0/1 就能真机验收，H2 闭合后只换数据源不换下游 |
| D5 资源约束 | 主任务栈 3584 B 禁 KB 级局部数组；同时禁 `portMAX_DELAY`；PSRAM 8 MB 但 `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16384`，内部 DRAM 才是瓶颈（注释实测：Wi-Fi assoc 后内部约 61 KB / max_blk 31 KB） | 所有新缓冲用 **static DRAM**（≤4 KB），新增任务栈单独核定并写进 §7 共享约定；**修复现存的 `portMAX_DELAY` 违规** |
| D6 隐私边界 | 原始 PCM 只在 RAM 处理，不落盘、不外发 | 采集缓冲 static + 单写者 + 帧队列深度有界；禁止在任何非 `nest_mic_capture.c` 的 TU 出现 I2S read 调用（可以 grep 验收） |

### 1.2 选型结论：**不引入新框架**

| 候选 | 结论 | 理由 |
|---|---|---|
| ESP-IDF **v6.0.2** | 沿用 | `dependencies.lock` 锁定 6.0.2，target `esp32s3` |
| LVGL **9.2.2** | 沿用 | `dependencies.lock` + `main/idf_component.yml` 锁定；`CONFIG_LV_USE_DEMO_MUSIC` 已用于 MUSIC 页素材 |
| **esp_codec_dev** | **不引入** | 本板播放链为 PCM5101A，**无 I2C 配置环节**（这是本次硬件事实的核心收益）。esp_codec_dev 的价值在于统一 Codec 寄存器序列；引入它等于为一个不存在的寄存器序列加一层硬件抽象，还会把 `i2c` 依赖重新拉回播放路径。现有 `nest_audio.c` 里"移植自 esp_codec_dev v1.5.11"的那整套 `es8311_*` 表，正是要**删掉**的部分 |
| espressif/es7210 | **不引入**（且整份不见了） | ES7210 已被实装事证伪，屏不存在该芯片 |
| esp-sr / 唤醒词 | **明确排除** | 手册 §1.4：单颗板载麦克风不承诺语音识别/持续监听/唤醒词 |
| 第三方 Beat 库 | 不引入 | 手册 §14：暂不锁死第三方 Beat 算法库，算法参数须设备实测确定；现有自研 `nest_beat` 已通过宿主单测 63 checks / 0 fail |
| libhelix-mp3 | 沿用 | `components/libhelix_mp3` 已本地 vendored，MP3 解码现成可用 |
| C++ / new framework | 禁止 | 手册基线"纯 C11"。新文件一律 `.c` + `#ifdef __cplusplus extern "C"` 头守卫，延续现有风格 |

### 1.3 架构模式

严格**单向分层**（手册 §11.2）：`UI → Service → Domain → HAL`，四条硬规则：

```text
R1 世界层禁碰传输      L3 nest_world_* / nest_music 不得 #include nest_ble_central.h / nest_espnow.h
R2 BLE 回调禁调 LVGL   NimBLE/ESP-NOW 回调内不得出现 lv_* 调用，也不得改 UI 世界状态
R3 HAL 间不得反向借用   nest_i2c 不得 include nest_lcd / nest_audio；共用资源必须由上层注入或由 nest_i2c 统一持有
R4 音源所有权唯一      I2S TX/RX 的启停只由 nest_audio_source 决定；页面只发请求
```

补充两条本设计新增的工程约束（用于把已拍板的 22 项落地）：

```text
R5 展示 Instant it -> 转场/屏保/手势属于 L3/L4，不得下沉到 nest_ui 的页面绘制函数里散写
R6 L2 不得反向调用 L3：转场交叉淡化权重由 L3 nest_transition 计算后 **push** 给 L2 nest_effect
```

---

## 2. 文件清单

相对路径以 `papillon_nest/` 为根。**层**列取值：L4 APP / L3 UI·WORLD / L2 SERVICE / L1 DOMAIN / L0 HAL。

### 2.1 新增文件

| # | 路径 | 层 | 职责（一句话） |
|---|---|---|---|
| N01 | `main/nest_gesture.h` / `main/nest_gesture.c` | L4 | 触摸元事件的几何判定：N1 圆周拖动 vs 左右滑仲裁、N4 吸附/回弹、N2/N3 按页绑定垂直滑与 HOLD，含 §10.4 五态 HOLD 状态机 |
| N02 | `main/nest_transition.h` / `main/nest_transition.c` | L3 | 转场引擎：`transition_context_t` 生命周期、T2 260 ms ease-out、T3 0.5 反向界、T4 SETTLING 锁输入 + 80 ms 冷却、T5 响应权重计算并 push 给 `nest_effect` |
| N03 | `main/nest_saver.h` / `main/nest_saver.c` | L2 | 屏保仲裁：S2 每页独立计时（5 分钟）、S1 RHYTHM 免计、S4 配网暂停、S5/S6 统一呼吸彩蝶且 MUSIC 不断音 |
| N04 | `main/nest_selftest.h` / `main/nest_selftest.c` | L2 | E6 静默启动自检（I2C 总线 / RTC / SD / 音频输出 / IMU），结果只写降级位，不弹窗；E3 致命分支的裁决出口 |
| N05 | `main/nest_pair.h` / `main/nest_pair.c` | L2 | Butterfly 配对与编号业务：§16 槽位 01–09、六态迁移、重复使用 echoed / 解除配对，替代散在 app_main 与 L0 的配对策略 |
| N06 | `main/nest_rhythm_layout.h` / `main/nest_rhythm_layout.c` | L1 | RHYTHM §8.5.2 九白蝶栖息位与几何自检的**纯算法**版（常量表 + 最小间距/安全圆校验），可在宿主上跑，便于 CI |
| N07 | `main/nest_imu_qmi8658.h` / `main/nest_imu_qmi8658.c` | L0 | QMI8658C 驱动：MAIN 总线 0x6B、量程序列、100 ms 轮询读数；**不含任何产品语义** |
| N08 | `main/nest_motion.h` / `main/nest_motion.c` | L2 | 运动上下文派生：低通重力方向、抖动抑制、静止回弹、死区与幅值上限；E1 降级的开关执行者 |
| N09 | `main/nest_mic.h` / `main/nest_mic.c` | L0 | **ICS-43434**（2026-10-05 由已停产的 MSM261S4030H0R 换型，电路已调整、拾音孔位置不变）的 I2S1 RX 通道：`WS=IO2 / SCK=IO15 / SD=IO39`。帧格式（24-bit 补码 / 每 WS 帧 64 SCK / LR 接地⇒左声道）已由 datasheet 定死为常量；**采样率 16 kHz 落在 LP 档内，可保留**（原「16 kHz 不支持 / PDM」两条假设已作废）。仅剩 BCLK 精度与 SD 实测待 H2，见本文档 §9 |
| N10 | `main/nest_mic_capture.h` / `main/nest_mic_capture.c` | L2 | 采集任务：I2S1 读 → int16 PCM → `nest_beat_push_pcm()`；进出页由 `nest_audio_source` 授权；隐私边界的唯一执行点 |
| N11 | `scripts/test_nest_gesture.c` | — | 宿主测试：N1/N4 几何判定、N3 按页绑定，合成坐标序列做断言 |
| N12 | `scripts/test_nest_transition.c` | — | 宿主测试：T2/T3/T4/T5 的纯状态机与权重曲线 |
| N13 | `scripts/test_nest_saver.c` | — | 宿主测试：S1/S2/S4 计时矩阵 |
| N14 | `scripts/test_nest_pair.c` | — | 宿主测试：9 槽位状态机与边界（满槽、重复 MAC、解除配对） |
| N15 | `scripts/test_nest_rhythm_layout.c` | — | 宿主测试：九坐标最小间距 / 距圆心 / 最远角 自检（把 §8.5.2 表变成可执行断言） |

### 2.2 修改文件

| # | 路径 | 层 | 改动要点（一句话） |
|---|---|---|---|
| M01 | `main/nest_page_state.h` | L1 | `transition_context_t` 补齐 T1 七字段（`from_page/to_page/direction/progress/velocity/phase/interruptible`），`velocity` 升 32 位；保留 `NEST_PAGE_PROGRESS_PERMILLE_FULL` |
| M02 | `main/nest_page_manager.c` | L4 | 去掉 N5 的世界环绕（TIME 左滑、RHYTHM 右滑 = 无动作），新增 `nest_page_manager_can_step()` 供 N5 边缘回弹复用 |
| M03 | `main/nest_ui.c` / `main/nest_ui.h` | L3 | 屏保从"TIME 专属"泛化为 S1 四页通用 + S5 统一中央呼吸彩蝶；`nest_ui_set_page()` 改为经 `nest_transition` 驱动；（`nest_ui.c:982` 已挂 `nest_world_rhythm_create`） |
| M04 | `main/app_main.c` | L4 | 摘掉内联触摸几何（约 200 行）→ `nest_gesture`；接线 `nest_saver` / `nest_selftest`；音源策略改为只向 `nest_audio_source` 发"目标音源"意图 |
| M05 | `main/nest_effect.h` / `main/nest_effect.c` | L2 | 新增响应权重存储 + 按 `butterfly_response_source_t` 缩放；补 TIME/COSMOS 分支占位；MUSIC/RHYTHM 改为调用新的 `nest_radio_send_effect()` 而不是直呼 broadcast |
| M06 | `main/nest_radio.h` / `main/nest_radio.c` | L2 | 新增 `nest_radio_send_effect()`；按 `butterfly_group_mode_t` 做 SOLO→BLE 单播 / DUET·SWARM→ESP-NOW 广播 的选择（§15） |
| M07 | `main/nest_papillon_protocol.h` / `.c` | L1 | 新增 `nest_butterfly_effect_t`（命令 id + payload + 长度 + 优先级），作为 `nest_effect → nest_radio` 之间的唯一过手单据 |
| M08 | `main/nest_audio.h` / `main/nest_audio.c` | L0 | **迁移到 PCM5101A**：删除全部 ES8311 寄存器/I2C 访问；`MCK=IO2` 移除（与 `MIC_WS` 冲突）；`PA=IO15` 按 H1 结论重定或删除；保留 `start/write/stop/volume` 接口签名不变（上层零改动） |
| M09 | `main/nest_audio_source.h` / `.c` | L2 | 接管 MIC 所有权；内部实现 A1/A3（停 SD → 静默 200 ms → 启 MIC，失败不回滚）；拆除 `NEST_AUDIO_SOURCE_REQUEST` 编译期守卫；**移除 `portMAX_DELAY`** 违规；新增可用性与回调接口 |
| M10 | `main/nest_player.c` | L2 | music-energy 下发改为受"是否前台 activity"门控（§7.11）：离页停发、在页续发，播放本身不受影响 |
| M11 | `main/nest_music_profile.c` / `.h` | L2 | 新增 `nest_music_profile_set_active(bool)`；非 active 时不再向 `nest_effect` 投递 MUSIC 响应 |
| M12 | `main/nest_music.c` | L3 | MUSIC 不可用态文案去 ES8311 字样，改为"音频输出不可用"（§7.11 音频不可用状态） |
| M13 | `main/nest_world_rhythm.c` / `.h` | L3 | 落地 §8.5.2 七项（引用 `nest_rhythm_layout`）；新增 `MIC_UNAVAILABLE` 态与用户重试入口；HOLD 3 s / 5 s 二段分界；帧来源从"注入"切到 `nest_mic_capture` |
| M14 | `main/nest_i2c.h` / `main/nest_i2c.c` | L0 | 设备清单更新（MAIN：TCA9554 0x20 / PCF85063 0x51 / QMI8658C 0x6B；移除 ES8311/ES7210 描述） |
| M15 | `main/nest_mic_probe.c` / `.h` | L0 诊断 | 从"问询 ES7210"改写为"H2 格式取证"：不再读任何 Codec 寄存器，改为按候选 slot/位宽/采样率组合抓 I2S1 波形，输出 `MIC_FORMAT=...` 唯一结论行 |
| M16 | `main/Kconfig.projbuild` | — | `PAPILLON_NEST_MAX_DEVICES` 范围 `1..9` 默认 `9`（§16）；更新 I2C MAIN 帮助文本；MIC 探针选项改述 H2 |
| M17 | `main/CMakeLists.txt` | — | 追加 N01–N10 源文件；新增模块的依赖沿用现 `PRIV_REQUIRES` |
| M18 | `README.md` | — | 页面类型表格与 §2.1 对齐（COSMOS 描述仍为旧版"行星灯效选择"，已过时） |
| M19 | `docs/PLAN/H1_H2_硬件门禁结论_2026-09-19.md` | — | 文档自述基于 ES7210/ES8311 假设，需按新板事实**重写证据表**（IO2/IO15/IO39 语义、`I2S0DIN` 方向冲突的历史结论作废） |
| M20 | `AGENTS.md` | — | **当前 0 字节**，需恢复分层铁律正文（第 8 节待办 D1） |

---

## 3. 模块接口

### 3.1 类图（分层与依赖）

```mermaid
classDiagram
    direction TB

    class L4_app_main {
        -GestureContext
        -s_last_page
        +app_main()
        +policy_audio_source_for(page)
    }
    class L4_nest_gesture {
        <<L4 APP>>
        -held_state_
        +nest_gesture_feed(nest_touch_event_t*) nest_gesture_verdict_t
        +nest_gesture_hold_begin(page, x, y)
        +nest_gesture_hold_poll(held_ms) bool
        +nest_gesture_hold_end()
    }
    class L4_nest_page_manager {
        <<L4 APP>>
        +nest_page_manager_can_step(int8) bool
        +nest_page_manager_request_next_ex(int8, transition_context_t*) bool
        +nest_page_manager_context() transition_context_t*
    }

    class L3_nest_transition {
        <<L3 UI WORLD>>
        -phase_
        -progress_permille_
        +nest_transition_begin(from,to,direction)
        +nest_transition_tick(uint32 dt_ms) bool
        +nest_transition_weight(page) uint16
        +nest_transition_input_locked() bool
    }
    class L3_nest_ui {
        <<L3 UI WORLD>>
        +nest_ui_set_page(page)
        +nest_ui_set_screensaver(bool)
    }
    class L3_nest_world_rhythm {
        <<L3 UI WORLD>>
        +nest_world_rhythm_create(parent)
        +nest_world_rhythm_enter()
        +nest_world_rhythm_exit()
        +nest_world_rhythm_set_frame(nest_beat_frame_t*)
        +nest_world_rhythm_response(butterfly_response_t*) bool
        +nest_world_rhythm_state() nest_rhythm_state_t
    }
    class L2_nest_saver {
        <<L2 SERVICE>>
        -per_page_elapsed_ms_[5]
        +nest_saver_init()
        +nest_saver_notify_page(page)
        +nest_saver_notify_input()
        +nest_saver_tick(uint32 dt_ms) bool
        +nest_saver_suspend(bool)
    }
    class L2_nest_effect {
        <<L2 SERVICE>>
        -weights_[5]
        +nest_effect_apply_response(butterfly_response_t*) esp_err_t
        +nest_effect_set_response_weight(source, uint16)
    }
    class L2_nest_radio {
        <<L2 SERVICE>>
        +nest_radio_send_effect(nest_butterfly_effect_t*, butterfly_group_mode_t) esp_err_t
        +nest_radio_broadcast_ready() bool
        +nest_radio_current_ready() bool
    }
    class L2_nest_audio_source {
        <<L2 SERVICE>>
        -owner_
        -requests_
        +nest_audio_source_request_ex(src, cb, ctx) esp_err_t
        +nest_audio_source_is_available(src) bool
        +nest_audio_source_open(who, rate) esp_err_t
        +nest_audio_source_write(who, pcm, frames) esp_err_t
    }
    class L2_nest_mic_capture {
        <<L2 SERVICE>>
        -pcm_buf_[512] static DRAM
        +nest_mic_capture_start(rate, slot_cfg) esp_err_t
        +nest_mic_capture_stop() esp_err_t
        +nest_mic_capture_last_rssi() uint8
    }
    class L2_nest_pair {
        <<L2 SERVICE>>
        -slots_[9]
        +nest_pair_claim(addr, name) int8
        +nest_pair_release(slot) void
        +nest_pair_ready_count() uint8
        +nest_pair_slot_number(slot) uint8
    }
    class L2_nest_selftest {
        <<L2 SERVICE>>
        +nest_selftest_run() nest_selftest_result_t
        +nest_selftest_fatal() bool
        +nest_selftest_degraded(cap) bool
    }
    class L2_nest_motion {
        <<L2 SERVICE>>
        +nest_motion_update() void
        +nest_motion_tilt_xy(int16*, int16*) bool
        +nest_motion_available() bool
    }
    class L2_nest_music_profile {
        <<L2 SERVICE>>
        +nest_music_profile_set_active(bool)
        +nest_music_profile_feed(energy, playing) esp_err_t
    }

    class L1_transition_context_t {
        <<L1 DOMAIN>>
        +nest_page_t from_page
        +nest_page_t to_page
        +int8 direction
        +int16 progress_permille
        +int32 velocity_px_s
        +nest_transition_phase_t phase
        +bool interruptible
    }
    class L1_butterfly_response_t {
        <<L1 DOMAIN>>
        +butterfly_response_source_t source
        +butterfly_group_mode_t group_mode
        +uint16 duration_ms
        +uint8 activity
        +uint8 breath_amplitude
        +uint8 wing_spread
        +uint8 density
        +uint8 group_sync
        +uint8 warmth
    }
    class L1_nest_beat_frame_t {
        <<L1/L2 DOMAIN>>
        +uint32 seq
        +uint32 timestamp_ms
        +float energy
        +bool onset
        +float bpm
        +float confidence
        +float phase
    }
    class L1_nest_butterfly_effect_t {
        <<L1 PROTOCOL>>
        +nest_papillon_command_id_t command_id
        +uint8 payload[8]
        +size_t payload_len
        +uint8 priority
    }
    class L1_nest_rhythm_layout {
        <<L1 DOMAIN pure>>
        +nest_rhythm_layout_count() size_t
        +nest_rhythm_layout_slot(i, uint16*x, uint16*y, int16*rot) bool
        +nest_rhythm_layout_selfcheck() bool
    }

    class L0_nest_audio {
        <<L0 HAL>>
        +nest_audio_init() esp_err_t
        +nest_audio_start(rate) esp_err_t
        +nest_audio_write(pcm, frames) esp_err_t
        +nest_audio_stop() esp_err_t
    }
    class L0_nest_mic {
        <<L0 HAL>>
        +nest_mic_init(rate, slot_bits) esp_err_t
        +nest_mic_read(int16* dst, size frames, int timeout_ms) esp_err_t
        +nest_mic_deinit() esp_err_t
    }
    class L0_nest_imu_qmi8658 {
        <<L0 HAL>>
        +nest_imu_init() esp_err_t
        +nest_imu_read(acc[3], gyro[3]) esp_err_t
        +nest_imu_present() bool
    }
    class L0_nest_i2c {
        <<L0 HAL>>
        +nest_i2c_read_reg(bus, addr, reg, buf, len) esp_err_t
        +nest_i2c_probe(bus, addr7, timeout_ms) esp_err_t
    }

    L4_app_main --> L4_nest_gesture : feed / hold
    L4_app_main --> L4_nest_page_manager : request
    L4_app_main --> L2_nest_saver : notify_input
    L4_app_main --> L2_nest_selftest : run at boot
    L4_app_main --> L2_nest_audio_source : request intent
    L4_nest_gesture --> L1_transition_context_t : fill
    L4_nest_page_manager --> L1_transition_context_t : own lifecycle
    L4_nest_page_manager --> L3_nest_ui : set_page
    L3_nest_ui --> L3_nest_transition : drive animation
    L3_nest_ui --> L3_nest_world_rhythm : create/enter/exit
    L3_nest_transition --> L2_nest_effect : push weights (T5)
    L3_nest_world_rhythm --> L1_nest_rhythm_layout : perches
    L3_nest_world_rhythm --> L2_nest_effect : apply_response
    L3_nest_world_rhythm --|> L1_nest_beat_frame_t : consumes
    L2_nest_effect --> L1_nest_butterfly_effect_t : translate
    L2_nest_effect --> L2_nest_radio : send_effect
    L2_nest_radio --> L1_nest_butterfly_effect_t : serialize
    L2_nest_audio_source --> L0_nest_audio : grants TX to owner
    L2_nest_audio_source --> L2_nest_mic_capture : grant MIC
    L2_nest_mic_capture --> L0_nest_mic : read
    L2_nest_mic_capture --> L1_nest_beat_frame_t : push_pcm -> pop
    L2_nest_music_profile --> L2_nest_effect : apply_response
    L2_nest_motion --> L0_nest_imu_qmi8658 : read
    L0_nest_audio --> L0_nest_i2c : REMOVED after migration
    L0_nest_imu_qmi8658 --> L0_nest_i2c : bus
```

> 依赖方向说明：`L0_nest_audio --> L0_nest_i2c` 标注为 **REMOVED**：这是本次迁移的关键删除项（C2）。

### 3.2 L1 — 转场上下文（T1，改动 `main/nest_page_state.h`）

```c
/* T1 要求字段：from_page / to_page / direction / progress / velocity / phase /
 * interruptible。phase 取五值 IDLE·DRAGGING·SETTLING·COMMITTED·CANCELLED。 */
typedef enum {
    NEST_TRANSITION_PHASE_IDLE = 0,
    NEST_TRANSITION_PHASE_DRAGGING,   /* progress 由手指实时驱动（T2） */
    NEST_TRANSITION_PHASE_SETTLING,   /* 锁 TAP/HOLD，只接受反向滑（T4） */
    NEST_TRANSITION_PHASE_COMMITTED,
    NEST_TRANSITION_PHASE_CANCELLED,
} nest_transition_phase_t;

typedef enum {
    NEST_TRANSITION_DIR_LEFT  = -1,
    NEST_TRANSITION_DIR_NONE  = 0,
    NEST_TRANSITION_DIR_RIGHT = 1,
} nest_transition_direction_t;

typedef struct {
    nest_page_t from_page;
    nest_page_t to_page;
    nest_transition_direction_t direction;
    int16_t progress_permille;   /* -1000..1000；符号跟随 direction */
    int32_t velocity_px_s;       /* 带符号，px/s。原实现用 int16_t，会在慢速大位移下溢出 */
    nest_transition_phase_t phase;
    bool interruptible;
} transition_context_t;

#define NEST_PAGE_PROGRESS_PERMILLE_FULL 1000   /* 沿用既有常量 */
/* T3：反向取消分界 */
#define NEST_TRANSITION_REVERSE_BOUNDARY_PERMILLE 500
```

兼容说明：现有 `nest_page_manager.c` 与 `app_main.c` 使用的 `from / to / interrupted / reversed` 四字段将被上面七字段取代；`interrupted` 并入 `phase == CANCELLED`，`reversed` 由 `direction` 与 `progress_permille` 的符号关系表达。

### 3.3 L1 — `butterfly_response_t`（**保持不动**）

`main/nest_response.h` 已定义且字段与手册 §9.2 一致（含 NATURE 的 `warmth/moisture/growth`）。本轮**不增字段**，只新增一条使用约定：

```c
/* T5：跨极大的转场期间，两个世界的响应按权重交叉淡化。权重不进结构体，
 * 由 L2 nest_effect 在序列化前对标量字段做等比缩放（见 3.5）。 */
void nest_effect_set_response_weight(butterfly_response_source_t source, uint16_t permille);
uint16_t nest_effect_get_response_weight(butterfly_response_source_t source);

/* 语义：duration_ms == 0 表示 release（既有约定，保留） */
#define BUTTERFLY_RESPONSE_DURATION_RELEASE_MS 0
```

### 3.4 L1 — 新增 Butterfly effect 单据（`nest_papillon_protocol.h`）

```c
/* nest_effect 与 nest_radio 之间唯一过手单据。radio 因此不必知道
 * butterfly_response_t（保持"radio 只负责传输"，手册 §9.7 / §15）。 */
#define NEST_BUTTERFLY_EFFECT_PAYLOAD_MAX 8

typedef struct {
    nest_papillon_command_id_t command_id;                  /* MUSIC_MODE / DEFAULT / ENERGY ... */
    uint8_t payload[NEST_BUTTERFLY_EFFECT_PAYLOAD_MAX];
    size_t  payload_len;
    uint8_t priority;                                       /* 去抖排序用 */
} nest_butterfly_effect_t;
```

### 3.5 L2 — `nest_effect`（改动）

```c
/* 语义入口：世界表达"想让蝴蝶感受到什么"，本层负责翻译 + 节流 + 权重。 */
esp_err_t nest_effect_apply_response(const butterfly_response_t *response);

/* T5 交叉淡化的开关：由 L3 nest_transition 在每帧 push（上层→下层，合法）。
 * permille 1000 = 全量；0 = 该世界的响应不再下发。
 * 不变量：任一时刻所有 source 的权重之和 <= 1000（宿主测试断言）。 */
void     nest_effect_set_response_weight(butterfly_response_source_t source, uint16_t permille);
uint16_t nest_effect_get_response_weight(butterfly_response_source_t source);
```

翻译规则（沿用现有实现，仅补 TIME/COSMOS 占位）：

| source | 当前可表达的协议能力 | 处理 |
|---|---|---|
| TIME | 极低振幅呼吸 | 占位返回 `ESP_ERR_NOT_SUPPORTED`（待 TIME 响应契约，不猜） |
| COSMOS | 身份/状态/关系 | 占位同上 |
| NATURE | color + 30 s 节流 | 沿用 |
| MUSIC | `MUSIC_MODE` 一次 + `energy` 持续 | 沿用，**并受 3.6 的前台门控** |
| RHYTHM | `energy`（复用 music-energy 通道，禁止虚构 BPM/phase） | 沿用（E5） |

### 3.6 L2 — `nest_radio`（改动，STEP 06 要求冻结项）

```c
/* 传输层唯一新增出口：单据已是协议级，本层只做 选路 / 序列化 / 重试 / 去抖。 */
esp_err_t nest_radio_send_effect(const nest_butterfly_effect_t *effect,
                                 butterfly_group_mode_t mode);
/* mode 语义（§8.4、§15）：
 *   BUTTERFLY_GROUP_MODE_SOLO  -> BLE unicast（当前焦点蝶）
 *   BUTTERFLY_GROUP_MODE_DUET  -> ESP-NOW broadcast
 *   BUTTERFLY_GROUP_MODE_SWARM -> ESP-NOW broadcast
 * 失败语义：接收通道未就绪返回 ESP_ERR_INVALID_STATE，调用方（nest_effect）
 * 不吞状态迁移——沿用 nest_music_profile 的"未发出则下轮重试"策略。 */
```

### 3.7 L2 — `nest_audio_source`（改动，A6 唯一仲裁者）

```c
typedef enum {
    NEST_AUDIO_SOURCE_OFF = 0,
    NEST_AUDIO_SOURCE_SD,        /* SD 解码占用 I2S0 TX */
    NEST_AUDIO_SOURCE_MIC,       /* MIC 占用 I2S1 RX（H2 闭合后启用） */
} nest_audio_source_t;

typedef enum {
    NEST_AUDIO_SOURCE_RESULT_GRANTED        = 0,
    NEST_AUDIO_SOURCE_RESULT_DENIED_BUSY,
    NEST_AUDIO_SOURCE_RESULT_DENIED_NO_DEVICE, /* A4/A5：播放链路不可用 -> MUSIC 显示不可用态 */
    NEST_AUDIO_SOURCE_RESULT_FAILED,           /* A3：MIC 启动失败 -> MIC_UNAVAILABLE，不回滚 SD */
} nest_audio_source_result_t;

typedef void (*nest_audio_source_cb_t)(nest_audio_source_t source,
                                       nest_audio_source_result_t result,
                                       void *ctx);

/* 唯一请求入口。页面/策略层只传"要哪个音源"，不判断另一条路径状态（A6）。 */
esp_err_t nest_audio_source_request_ex(nest_audio_source_t source,
                                       nest_audio_source_cb_t cb, void *ctx);
static inline esp_err_t nest_audio_source_request(nest_audio_source_t source)
{
    return nest_audio_source_request_ex(source, NULL, NULL);
}

/* 可用性查询，供 UI 决定"显示不可用态"还是"允许继续"（A4/A5）。 */
bool nest_audio_source_is_available(nest_audio_source_t source);

/* 所有权不变的既有 API 保留：open / write / close / current / is_granted / name */
```

**内部强制顺序（由仲裁者执行，调用方不可绕过）：**

```c
/* A3：SD -> MIC 必须先释放 SD，静默 200 ms，再启动 MIC；
 *      MIC 启动失败仅停在 MIC_UNAVAILABLE，绝不回滚恢复 SD 播放。 */
#define NEST_AUDIO_SOURCE_ENTER_SILENCE_MS 200
/* A1：不论从哪个世界进入 RHYTHM，只要 SD 在放，一律先停 SD。 */
/* A2：离开 RHYTHM -> 目标为 OFF，不自动恢复 SD。 */
```

> 待拆除：`nest_audio_source.h` 里用于阻止 `AUDIO_MIC` 请求的编译期宏 `NEST_AUDIO_SOURCE_REQUEST`（`sizeof(char[1-2*(...)]`）。它是 H1 未闭环时的正确守卫，**在 Batch 2 任务中由同一个提交删除**，并在注释里写明"删除依据：H2 已闭合 + 硬件取证记录"。

### 3.8 L1/L2 — `nest_beat_frame_t`（**保持不动**）

```c
typedef struct {
    uint32_t seq;
    uint32_t timestamp_ms;
    float    energy;
    bool     onset;
    float    bpm;
    float    confidence;
    float    phase;
} nest_beat_frame_t;   /* main/nest_beat.h —— 与手册 §8.3 逐字段一致，不可改 */
```

配套接口已经成体系且通过宿主单测，本轮**不改动**：

```c
bool   nest_beat_configure(uint32_t sample_rate_hz, uint16_t channels);
size_t nest_beat_push_pcm(const int16_t *pcm, size_t frames);
void   nest_beat_reset(void);            /* §8.8 "Beat OFF" */
bool   nest_beat_pop(nest_beat_frame_t *out);
bool   nest_beat_latest(nest_beat_frame_t *out);
size_t nest_beat_pending(void);
bool   nest_beat_stats(nest_beat_stats_t *out);
```

唯一开放：`NEST_BEAT_DEFAULT_SAMPLE_RATE_HZ 16000` / `DEFAULT_CHANNELS 1` 这两个**默认值**由 H2 实测结论决定是否需要改；改的是调用点常量，不动字段。

### 3.9 L0 — 新 HAL 接口

```c
/* main/nest_mic.h —— ICS-43434 via I2S1（H2 部分阻塞；见本文档 §9）
 * 2026-10-05 由已停产的 MSM261S4030H0R 换型，麦克风电路已同时调整、拾音孔位置不变。
 *
 * 帧格式不是可选项：ICS-43434 只输出 24-bit 补码、每个 WS 帧固定 64 SCK、LR 接地⇒左声道。
 * 因此不再保留 nest_mic_slot_t 枚举——把物理常量做成入参只会诱导调用方传错值（删死常量原则）。
 * 唯一留给调用方的是采样率：16 kHz 落在 LP 档(6.25–18.75 kHz)内可保留，但最终由 H2 实测 BCLK 精度定。 */

esp_err_t nest_mic_init(uint32_t sample_rate_hz);
esp_err_t nest_mic_read(int16_t *dst, size_t frames, int timeout_ms);  /* 有界等待，禁 portMAX_DELAY */
void      nest_mic_deinit(void);

/* 仅 nest_mic_probe 取证用：原样吐 32-bit 字，不做移位（§9.4 示波器证据集配套）。
 * 量产固件不得调用。 */
esp_err_t nest_mic_read_raw32(uint32_t *dst, size_t words, int timeout_ms);

/* main/nest_imu_qmi8658.h —— QMI8658C @ MAIN bus（H1 阻塞） */
typedef struct { float acc[3]; float gyro[3]; } nest_imu_sample_t;
esp_err_t nest_imu_init(void);                 /* 失败返回错误，由 E1 降级吸收，绝不阻塞启动 */
esp_err_t nest_imu_read(nest_imu_sample_t *out);
bool      nest_imu_present(void);
```

### 3.10 L4 — 手势判定接口（N1–N4 / §10.4）

```c
typedef enum {
    NEST_GESTURE_NONE = 0,
    NEST_GESTURE_PAGE_STEP,      /* 切世界 */
    NEST_GESTURE_CIRCULAR_DRAG,  /* 仅 COSMOS 生效 */
    NEST_GESTURE_VERTICAL,       /* 仅 COSMOS Focus 态 */
    NEST_GESTURE_HOLD_ARMED,     /* ≥ NOTICE */
    NEST_GESTURE_HOLD_INTENT,    /* ≈1 s */
    NEST_GESTURE_HOLD_EXIT_ARMED,     /* RHYTHM 3 s */
    NEST_GESTURE_HOLD_DESTRUCTIVE,    /* RHYTHM 5 s */
    NEST_GESTURE_HOLD_COMMIT,
} nest_gesture_verdict_t;

/* N1 阈值集中于此，禁止散落到 nest_touch.c（L0 不得知道 COSMOS） */
#define NEST_GESTURE_RECOGNIZE_MIN_PX    24
#define NEST_GESTURE_TANGENT_ANGLE_MAX   35
#define NEST_GESTURE_ARC_MIN_PX          60
#define NEST_GESTURE_STEP_MIN_PX         48
#define NEST_GESTURE_STEP_DX_DY_RATIO    1.5f
/* N4 吸附 */
#define NEST_GESTURE_COMMIT_WIDTH_RATIO_PPM 300
#define NEST_GESTURE_COMMIT_VELOCITY_PX_S   600

nest_gesture_verdict_t nest_gesture_feed(nest_page_t page, const nest_touch_event_t *event);
void nest_gesture_hold_begin(nest_page_t page, uint16_t x, uint16_t y);
bool nest_gesture_hold_poll(nest_page_t page, uint32_t held_ms, nest_gesture_verdict_t *out);
void nest_gesture_hold_end(void);
```

---

## 4. 调用时序

### 4.1 图一：MUSIC 播放链路（SD → player → audio_source → I2S0 TX → PCM5101A → APA2068A）

```mermaid
sequenceDiagram
    autonumber
    participant U as User
    participant App as app_main (L4)
    participant PM as nest_page_manager (L4)
    participant UI as nest_ui / nest_music (L3)
    participant SRC as nest_audio_source (L2)
    participant PL as nest_player (L2)
    participant HAL as nest_audio (L0)
    participant DAC as PCM5101A + APA2068A
    participant PRF as nest_music_profile (L2)
    participant EFX as nest_effect (L2)
    participant RDO as nest_radio (L2)
    participant BF as Butterfly

    Note over App,HAL: 上电：nest_selftest 静默自检 I2C/RTC/SD/音频输出(E6)，结果只写降级位
    App->>SRC: nest_audio_source_init()
    App->>HAL: nest_audio_init()
    Note right of HAL: PCM5101A 无 I2C：不探测 Codec，不写寄存器；<br/>仅配置 I2S0 TX 引脚 (BCK48/WS38/DOUT47) 与功放使能脚
    HAL-->>App: ESP_OK / ESP_FAIL -> available[SD]
    App->>PL: nest_player_init()  （仅当 SD 就绪）

    U->>UI: 点击中心（播放）
    UI->>App: music control PLAY
    App->>PM: 当前页 = MUSIC（页面边界）
    App->>SRC: request_ex(SD, cb)
    SRC->>SRC: apply_request(SD)：两阶段切换 旧主 -> OFF -> SD
    alt SD 未被授予
        SRC-->>App: cb(SD, DENIED_NO_DEVICE)  §7.11 音频不可用
        App->>UI: 显示"音频输出不可用"+真实曲目数，禁用控制
    else SD 授予成功
        SRC-->>App: cb(SD, GRANTED)
        App->>PL: nest_player_toggle() -> 解码任务启动
        loop 每帧 PCM
            PL->>SRC: open(SD, 44100) -> HALnest_audio_start(rate)
            Note over PL,HAL: 迁移后不再有 Codec 寄存器序列；DAC 由 I2S 时钟自同步
            PL->>SRC: write(SD, pcm, frames)
            SRC->>HAL: nest_audio_write(pcm, frames)
            HAL->>DAC: I2S0 TX (BCK48 / WS38 / DOUT47)
            DAC-->>U: J10 喇叭出声
            PL->>PL: 更新 s_music_energy = RMS(pcm)
        end
    end

    loop 80 ms music_sync（仅当 MUSIC 前台）
        Note over App,PRF: §7.11：离页即停发 energy（M10/M11 新增门控）
        App->>PRF: set_active(page==MUSIC ? true : false)
        PRF->>EFX: apply_response(source=MUSIC)
        EFX->>EFX: 按 weight(MUSIC) 缩放标量字段 (T5)
        EFX->>RDO: send_effect(MUSIC_MODE/ENERGY, group_mode)
        RDO->>BF: BLE 单播(1) / ESP-NOW 广播(2..9)
    end

    U->>UI: 左滑离开 MUSIC
    App->>PRF: set_active(false)
    PRF->>EFX: apply_response(release)   §7.11 停止 MUSIC energy，交还活动世界
    Note over PL: SD 解码继续，音乐不断——只是声场与本页下发收起
```

### 4.2 图二：RHYTHM 进页 / 离页 的音源仲裁与 MIC → Beat → 响应

```mermaid
sequenceDiagram
    autonumber
    participant U as User
    participant G as nest_gesture (L4)
    participant App as app_main (L4)
    participant PM as nest_page_manager (L4)
    participant UI as nest_ui (L3)
    participant W as nest_world_rhythm (L3)
    participant SRC as nest_audio_source (L2)
    participant CAP as nest_mic_capture (L2)
    participant MIC as nest_mic (L0 I2S1)
    participant BT as nest_beat (L2)
    participant EFX as nest_effect (L2)
    participant RDO as nest_radio (L2)
    participant BF as Butterfly

    U->>G: 右滑（在 MUSIC）
    G-->>App: PAGE_STEP(dx=60, v=700)  N4：位移≥108 或 速度≥600 ⇒ 提交
    App->>PM: request_next_ex(+1, ctx{direction,progress,phase=SETTLING})
    PM->>UI: set_page_transition(RHYTHM)  T2：260 ms ease-out
    UI->>SRC: 意图：目标音源 = MIC（页面只发意图，A6）

    rect rgb(255,244,235)
    Note over SRC,CAP: A1/A3 由仲裁者强制执行，调用方无法绕过
    SRC->>SRC: 若 SD 在放 -> 释放 SD（停 I2S TX + 关闭 DAC 输出）
    SRC->>SRC: 静默等待 NEST_AUDIO_SOURCE_ENTER_SILENCE_MS = 200
    SRC->>CAP: start(rate=16k, slot)  —— 仅当 H2 已闭合
    alt MIC 启动成功
        CAP->>MIC: nest_mic_init() + 采集任务起
        SRC-->>UI: cb(MIC, GRANTED)
    else MIC 启动失败
        SRC-->>UI: cb(MIC, FAILED)   A3：不回滚恢复 SD 播放
        UI->>W: state = MIC_UNAVAILABLE
        W-->>U: 显示"麦克风不可用" + 重试入口（不显示正在聆听）
    end
    end

    Note over UI,W: 进页动画走完 -> nest_ui_set_page() 调 nest_world_rhythm_enter()
    W->>W: state = LISTENING（§8.6）

    loop 每 ~16 ms（hop 256 @16 kHz ≈ 62 fps）
        MIC->>CAP: nest_mic_read(pcm, 512, timeout=200ms)
        CAP->>BT: nest_beat_push_pcm(pcm, frames)
        BT->>BT: PCM → Energy → NoiseFloor → Smoothing → Onset → Interval → BPM/Conf/Phase
        BT-->>CAP: 产出 nest_beat_frame_t 入队（深度 8，满则丢最旧）
        CAP->>W: nest_world_rhythm_set_frame(&frame)（跨任务，仅拷结构体）
        W->>W: 40 ms lv_timer：按 §8.5.2 布局与 H4 占位参数更新中央彩蝶/白蝶群落
        W->>EFX: apply_response(source=RHYTHM, activity=energy)   §8.3 只下发已验证通道
        EFX->>RDO: send_effect(ENERGY, mode)
        RDO->>BF: 1 只 BLE unicast / 2..9 ESP-NOW broadcast
    end

    Note over U,BF: —— 离开（HOLD 3 s 或左滑）——
    U->>G: 按住中央彩蝶
    G->>W: hold_begin()
    loop HOLD 期间
        G->>G: poll(held_ms)：≈1 s INTENT；3 s EXIT_ARMED；5 s DESTRUCTIVE
        alt 按住 ≥5 s
            G-->>App: HOLD_DESTRUCTIVE
            App->>W: 结束仪式（急促呼吸 + Butterfly 散去），期间 MIC 必须停止
        else 3 s ≤ 松手 < 5 s
            G-->>App: HOLD_EXIT_ARMED
            App->>PM: request_page(MUSIC)
        end
    end

    App->>PM: 页面离开 RHYTHM
    PM->>UI: set_page(MUSIC)
    UI->>W: nest_world_rhythm_exit()
    W->>EFX: apply_response(release)   Rhythm Radio OFF
    W->>BT: nest_beat_reset()          Beat OFF
    App->>SRC: request(OFF)            A2：不自动恢复 SD
    SRC->>CAP: stop() + MIC->>MIC: nest_mic_deinit()
    Note over SRC,PL: 返回 MUSIC 显示停止态，用户手动播放（§7.11 RHYTHM→MUSIC）
```

### 4.3 图三：启动自检与降级（E1–E6）

```mermaid
sequenceDiagram
    autonumber
    participant App as app_main (L4)
    participant ST as nest_selftest (L2)
    participant I2C as nest_i2c (L0)
    participant RTC as nest_rtc (L0)
    participant SD as nest_sd (L0)
    participant AUD as nest_audio (L0)
    participant IMU as nest_imu_qmi8658 (L0)
    participant UI as nest_ui (L3)

    App->>ST: nest_selftest_run()  E6：静默，不打断 BOOT 动画
    ST->>I2C: probe 0x20 / 0x51 / 0x6B（有界超时）
    alt I2C 总线整体不可用
        ST-->>App: fatal = true   E3：致命
        App->>UI: BOOT 结束后显示一次"设备异常"，不进入世界
    else 总线可用
        ST->>RTC: 应答？
        Note right of ST: E2 无应答 -> 用 NVS 最后已知时间走时并标记未校时；BOOT 省略节气元素
        ST->>SD: 挂载？
        Note right of ST: A5 无卡/无曲目 -> MUSIC 显示 0 首、控制禁用，不阻塞其他世界
        ST->>AUD: I2S TX 可创建？
        Note right of ST: A4 不可用 -> available[SD]=false，MUSIC 显示不可用态；<br/>RHYTHM 仍可进入采集
        ST->>IMU: 0x6B 应答？
        Note right of ST: E1 无应答 -> 退回纯触控，仅日志，不阻塞启动、不显示错误；<br/>COSMOS/NATURE 微幅姿态反馈静默关闭
        ST-->>App: degraded[]
    end
    App->>UI: nest_ui_show_boot()（不可跳过，§3 允许省略节气元素）
```

---

## 5. 任务列表

> 共 **5 个任务**。每个任务含多个文件与多个**可测验收项**（编号 V-xx），验收项均映射到手册条款。
> **门禁列**：`—` = 不受 H1/H2 阻塞；`H1` = 需板型/BOM 目视闭环；`H2` = 需麦克风选配电阻 + GPIO + I2S 格式取证闭环。

### T01 · 契约冻结：转场上下文 / Butterfly 效应单据 / Effect·Radio·Pair

| 项 | 内容 |
|---|---|
| **依赖** | 无（唯一前置：第 8 节 D1 的 `AGENTS.md` 分层文本需恢复或确认） |
| **批次** | **Batch 0** |
| **门禁** | — |
| **涉及文件** | 新增：`main/nest_pair.h`、`main/nest_pair.c`、`main/nest_rhythm_layout.h`、`main/nest_rhythm_layout.c`、`scripts/test_nest_pair.c`、`scripts/test_nest_rhythm_layout.c`、`scripts/test_nest_effect_weight.c`、`scripts/test_nest_radio.c`、`scripts/host_stubs/{esp_err,esp_log,esp_timer}.h`；修改：`main/nest_page_state.h`(M01)、`main/nest_effect.h/.c`(M05)、`main/nest_radio.h/.c`(M06)、`main/nest_papillon_protocol.h/.c`(M07)、`main/nest_device_store.h`、`main/Kconfig.projbuild`(M16)、`main/CMakeLists.txt`(M17) |
| **交付状态** | **T01 已交付（2026-10-05）**：上述文件全部落地；宿主单测 `nest_pair` 72/0、`nest_rhythm_layout` 79/0、`test_nest_effect_weight` 20/0、`test_nest_radio` 20/0；固件构建通过（`build/papillon_nest.bin` 3,455,728 B）。**但 `nest_pair` 尚未接入任何生产路径**——`app_main.c:667` 的 5 s 扫描轮询仍直连 `nest_ble_central_start_scan()`（C21），接线安排在 C21/T06 收口时。详见 `docs/PLAN/T01_contract_freeze_2026-10-05.md` 第 4 节 |

**验收口径（必须可测）**

| 编号 | 映射 | 验收方法 |
|---|---|---|
| V-01 | T1 | `transition_context_t` 具备七字段；`scripts/test_nest_transition.c` 断言 `sizeof` 布局与取值域 |
| V-02 | STEP 06 | 存在并可使用 `butterfly_response_t` / `nest_effect_apply_response()` / `nest_radio_send_effect()` / `nest_butterfly_effect_t` 四个符号，且 `nest_radio_send_effect()` 的入参**不含** LVGL 类型；新增宿主断言 `scripts/test_nest_radio.c`（**实测 20 checks / 0 failures**，L0 用测试自带桩，只链接 `main/nest_radio.c`） |
| V-03 | §15、§8.4 | `group_mode=SOLO` 时 `nest_radio_send_effect()` 走 BLE unicast（`nest_radio_current_ready()` 门控），`DUET/SWARM` 走 ESP-NOW；串口打印 `nest_radio: effect cmd=0x.. mode=SOLO via=BLE`；宿主断言见 `scripts/test_nest_radio.c`（`s_ble_sends=1 / s_espnow_sends=0` 的选路计数） |
| V-04 | §16 | `nest_pair` 支持 01–09 槽位；`scripts/test_nest_pair.c` 覆盖：满槽拒绝第 10 个、同 MAC 复用原槽、解除配对回到 EMPTY、 connects count 与 `butterfly_group_mode_t` 映射一致 |
| V-05 | §16 | `CONFIG_PAPILLON_NEST_MAX_DEVICES` 范围 1..9、默认 9；`scripts/test_nest_pair` 与 `main` 编译同时通过 |
| V-06 | §8.5.2 ②⑥ | `nest_rhythm_layout` 九坐标与手册表逐行一致；`test_nest_rhythm_layout` 断言两两最小间距 ≥ 32 px（实测 77.2）、最远角 ≤ 168 |
| V-07 | T5 | `nest_effect_set_response_weight()` 生效：任一时刻各 source 权重和 ≤ 1000；零权重不下发；TIME/COSMOS 返回 `ESP_ERR_NOT_SUPPORTED`；RHYTHM 只带 1 字节 energy。宿主断言 `scripts/test_nest_effect_weight.c`（**实测 20 checks / 0 failures**） |
| V-08 | E5 / R1 | **分层自检三条命令全部输出为空**（见下方「V-08 修订」小节：原文是文件名白名单，已改为层约束） |
| V-09 | — | 纯 C11：`scripts/` 下新增宿主测试用 `gcc -std=c11 -Wall -Wextra` 零警告编译通过，报告格式对齐 `nest_beat`（63 checks 风格） |

#### V-08 修订（2026-10-05，架构侧勘误）

> **原文缺陷**：V-08 最初写作「`grep -r "esp_now_send\|ble_gatt" main/*.c` 的结果只落在 `nest_espnow.c` / `nest_ble_central.c`」。
> 这是**按文件名枚举的白名单**，而不是规则；它误伤了同为 L0 传输所有者的 `nest_wifi_prov.c`（持有 Wi-Fi 配网 GATT 表，22 处 NimBLE GATT 符号，属合法自有事务）。
> **裁定**：R1 约束的是**层**，不是文件。改按下述三条命令验收，三条**今天均输出为空**（已实测）。

**L0 传输所有者清单（允许出现 NimBLE / ESP-NOW 原生符号的文件）**
`nest_ble_central.c`（Butterfly central GATT）、`nest_espnow.c`（Butterfly 组播）、`nest_wifi_prov.c`（配网 GATT 表，由 `nest_ble_central_init()` 内部注册）。
这三个文件**不得**因此获得访问 LVGL 或任何 L2/L3 状态的权利；反向约束由命令 B 兜底。

```bash
cd main

# A. L2 及以上不得出现传输原生符号（R1 的下半段）
#    范围 = 现有全部 L2 SERVICE / L3 UI·WORLD / L4 APP 单元
grep -nE 'esp_now_send|ble_gatt|ble_gap_|nimble_port|protocomm|wifi_prov_mgr' \
  nest_audio_source.c nest_beat.c nest_effect.c nest_radio.c nest_music_profile.c \
  nest_player.c nest_season.c nest_page_manager.c \
  nest_ui.c nest_music.c nest_world_nature.c nest_world_rhythm.c app_main.c \
  | grep -vE ':[0-9]+:[[:space:]]*(\*|/\*|//)'      # 剥掉注释行
# 期望：无输出

# B. 传输 / HAL 不得触碰 LVGL（R2 的镜像方向）
grep -lE '\blv_[a-z_]+\(' \
  nest_ble_central.c nest_espnow.c nest_wifi_prov.c \
  nest_i2c.c nest_audio.c nest_sd.c nest_rtc.c nest_touch.c
# 期望：无输出
# 例外：nest_lcd.c 是 LVGL 显示端口的宿主，允许 lv_* ——这是唯一的既定例外

# C. 世界层不得出现任何传输调用（R1 的正体）
grep -nE 'nest_radio_|nest_espnow_|nest_ble_central|esp_now_send|ble_gatt' \
  nest_ui.c nest_music.c nest_world_nature.c nest_world_rhythm.c \
  | grep -vE ':[0-9]+:[[:space:]]*(\*|/\*|//)'
# 期望：无输出
```

**已知存量缺陷（不在 T01 修复范围，不得新增）**

| 编号 | 缺陷 | 证据 | 处置 |
|---|---|---|---|
| C19 | `nest_wifi_ui.c`（L3，含 LVGL 对象）直接 `#include "nest_wifi_prov.h"` 并调用 `nest_wifi_prov_set_mode()`；`app_main.c`（L4）直接调 `nest_wifi_prov_poll()` 与 `nest_ble_central_start_scan()` —— L3→L0 与 L4→L0 层跳跃 | `nest_wifi_ui.c:14,1010,1027`；`app_main.c:667,740` | **冻结**：不许新增此类直连；由新增的 T06（配网路径切换）一次性收口为 L2 `nest_prov` 接口 |
| C20 | V3.0 §4.1 / T18-26 / H5-a / H5-b 冻结的配网路径是 **ESP-IDF 官方 `wifi_prov_mgr` SoftAP + 乐鑫 ESP Provisioning App**，并明确"原 BLE 配网流程不再作为 V3.0 产品路径"；但全仓源码 `grep -rn 'wifi_prov_mgr\|wifi_provisioning'` **零命中** —— 现在跑的仍是自建 BLE 配网 + 自建软键盘 UI | 全仓检索 | 属**已冻结产品定义的实现缺口**，见第 8 节 D13；建议单列 T06，不与 T01/T02 混做 |
| C21 | `app_main.c` 每 5 s 直接调用 `nest_ble_central_start_scan()`（L4→L0） | `app_main.c:667` | 由 T01 的 `nest_pair`（L2）收口扫描触发；接收 nowrap 时不阻塞 T01 其余验收 |

** T02 的耦合约束**：T02 的屏保验收 V-21 需要"配网进行中"的信号源。**不得**让 `nest_saver` 去轮询 `nest_wifi_prov`（那会把新的 L2→L0 依赖写死）。T02 实现时只依赖 L2 层的 `nest_prov_is_active()` 意图接口（T06 落地前可用最小返回 `false` 的桩，见 §8 D13）。

---

### T02 · 全局交互层：手势 / 转场 / 屏保 / 自检降级

| 项 | 内容 |
|---|---|
| **依赖** | T01（需要 T1 结构体与 effect 权重 API） |
| **批次** | **Batch 0** |
| **门禁** | — |
| **涉及文件** | 新增：`main/nest_gesture.h/.c`、`main/nest_transition.h/.c`、`main/nest_saver.h/.c`、`main/nest_selftest.h/.c`、`scripts/test_nest_gesture.c`、`scripts/test_nest_transition.c`、`scripts/test_nest_saver.c`、`scripts/test_nest_effect_encode.c`；修改：`main/nest_page_manager.c`(M02)、`main/nest_ui.c/.h`(M03)、`main/app_main.c`(M04)、`main/nest_papillon_protocol.h/.c`(新增 L1 编码函数)、`main/nest_radio.c`(改走 L1 编码)、`main/nest_effect.c`(不再直呼 broadcast) |

#### T02-P0（**前置子项，必须先于 nest_saver 接线完成**）：序列化下沉到 L1

> **裁定（2026-10-05）**：采纳工程师提出的替代方案——**把 effect 的序列化下沉为 L1 纯函数**，L0 只接受字节流。理由：① 线格式可以在 host 上单测，不必挂硬件；② L0 表面不再随语义增长；③ `nest_effect → nest_radio → L0` 三段的边界因此可断言。

```c
/* L1，main/nest_papillon_protocol.h —— 纯函数，无 SDK 依赖，可宿主单测 */
size_t nest_butterfly_effect_encode(const nest_butterfly_effect_t *effect,
                                    uint8_t *out, size_t cap);
```

分工被钉死为：

```text
L3 世界      : 只填 butterfly_response_t（语义）
L2 nest_effect: 语义 → nest_butterfly_effect_t + 权重缩放 + 节流
L1 encode    : nest_butterfly_effect_t → uint8_t[]（纯函数，host 可测）
L2 nest_radio: 按 group_mode 选路（BLE 单播 / ESP-NOW 广播）+ 去抖
L0 传输      : 只收 const uint8_t * / size_t，不知道任何命令语义
```

**L0 表面冻结**（T01 已新增的两个字节级入口**保留**，不再新增第三类）：
`nest_ble_central_send_current_command(const uint8_t*, size_t)`、`nest_espnow_send_command(const uint8_t*, size_t, bool continuous)`。

**随之废弃（不得在新代码中调用，到期删除）**：`nest_ble_central_set_current_brightness/color/send_current_simple`、`nest_espnow_send_simple/brightness/color/music_energy` 等**命令级** L0 入口。它们只在 `nest_effect` 全面改走 `nest_radio_send_effect()` 之后才可删。

**T02-P0 验收**：`scripts/test_nest_effect_encode.c` 断言编码长度、边界 `cap` 不足、命令 id 与 payload 布局；且 `grep -n 'nest_radio_broadcast_music_energy\|nest_radio_send_current_' main/nest_effect.c` **无输出**（effect 层不得再直呼任何 L0/命令级入口）。

**验收口径**

| 编号 | 映射 | 验收方法 |
|---|---|---|
| V-10 | N1 | 合成事件：位移 20 px → 不识别；`dx=50,dy=10` → `PAGE_STEP`；COSMOS 内弧长 60 px 且切线夹角 30° → `CIRCULAR_DRAG` 且不切世界。真机重复 10 次，串口 `nest_gesture:` 判定行一致 |
| V-11 | N2 | 删除 `app_main.c` 的 `SWIPE_UP/DOWN → 切歌` 分支；MUSIC 上下滑 20 次，曲目号不变 |
| V-12 | N3 | 非 RHYTHM 页长按 5 s：仅日志记录 `gesture: hold intent page=MUSIC no-op`，无任何页面动作 |
| V-13 | N4 | `dx≥108` 或 松手速度≥600 px/s 提交；两者都不满足则回弹。用两种手势各 10 次验证 |
| V-14 | N5 | TIME 继续左滑 / RHYTHM 继续右滑 → `nest_page_manager_can_step()` 返回 false + 一次边缘回弹，**世界不再环绕** |
| V-15 | T2/T3 | 转场总时长 260 ms ease-out；`progress<0.5` 反向 → 回原页；`≥0.5` → 到目标页；SETTLING 后 `to_page` 不可改（`test_nest_transition` 断言 + 真机串口 seq） |
| V-16 | T4 | SETTLING 期间 TAP/HOLD 被吞；转场结束后 80 ms 内的新 DOWN 被忽略（计数器可查） |
| V-17 | T5 | 转场 260 ms 内，离场/入场权重从 1000→0 / 0→1000；日志每 40 ms 一行 `nest_transition: w_from=.. w_to=.. sum<=1000` |
| V-18 | T6 | 离场缩放 0.96 + 淡出、入场 1.04→1.0 + 淡入，重叠 40%：录屏逐帧量测 |
| V-19 | S1 | RHYTHM 前台静置 10 min 不屏保；TIME/COSMOS/NATURE/MUSIC 各静置 5 min 进入屏保 |
| V-20 | S2 | 切页后原页计时清零、新页重新计时；任意触摸重置（`test_nest_saver` 计时矩阵覆盖） |
| V-21 | S4 | 配网期间 `nest_saver_suspend(true)` → 10 min 不屏保 |
| V-22 | S5/S6 | 屏保统一为中央呼吸彩蝶（四页一致）；MUSIC 播放中屏保不断音，唤醒后播放位置/状态不变 |
| V-23 | E6/E3 | 自检静默：BOOT 动画不被任何自检输出打断；I2C 总线整体失败才在 BOOT 后显示一次设备异常且不进入世界：拔掉 RTC 供电或人为让 bus 失败可复现 |

---

### T03 · RHYTHM 世界：§8.5.2 七项视觉 / 状态机 / HOLD 3·5 s / 结束仪式

| 项 | 内容 |
|---|---|
| **依赖** | T01（`nest_rhythm_layout`、effect/radio 单据）、T02（HOLD 状态机与 T4 输入锁） |
| **批次** | **Batch 0**（用 `nest_beat_synth` 合成 PCM 注入，**不需要真机麦克风**） |
| **门禁** | — |
| **涉及文件** | 修改：`main/nest_world_rhythm.c/.h`(M13)、`main/app_main.c`（注入源与 5 s 仪式接线）、`main/nest_ui.c`（进/出页动画接入 T6）；复用：`main/nest_beat_synth.c/.h`（已通过 68 checks，不改） |

**验收口径**

| 编号 | 映射 | 验收方法 |
|---|---|---|
| V-24 | §8.5.2 ① | 中央彩蝶缩放 154（200 px 资源 → 120 px），中心 (180,180)：截图量直径 120 px |
| V-25 | §8.5.2 ②③ | 九个白蝶位坐标与手册表一致、缩放 64（128 → 32 px）；`nest_rhythm_layout_selfcheck()` 开机打印 PASS |
| V-26 | §8.5.2 ④ | 每只白蝶独立旋转、幅度限制在 ±24°：截图量角或导出 angle 日志校验极值 |
| V-27 | §8.5.2 ⑤ | 新蝶加入为 900 ms ease-out 屏外曲线飞入（非点亮）：录屏计时 900 ± 60 ms |
| V-28 | §8.5.2 ⑥ | 已连接 opacity 1.0；未连接 opacity 0.28 + 去饱和到灰 `0x4A5262`：像素采样比对 |
| V-29 | §8.5.2 ⑦ | **屏幕任何位置不出现 01–09 数字**：UI 走查 + 截图断言 |
| V-30 | §8.6 | 五态 `IDLE/LISTENING/BEAT/RESONANCE/EXIT` 可在串口观测（不依赖屏幕）；离页立即关闭聆听 |
| V-31 | §8.7 | TAP 打断共振并重新聚焦，且**不产生任何下发**（串口无 radio 行） |
| V-32 | §8.8 | HOLD 3 s：3 s ≤ 松手 < 5 s → 退出回 MUSIC，同时 MIC OFF / Beat OFF / Rhythm Radio OFF 三条下行都停（日志齐全）；按住到 5 s → 取消普通退出、进入结束仪式 |
| V-33 | §8.8 | 结束仪式期间采集必须停止：`grep` 断言此时无 I2S read；仪式结束后是否回 MUSIC 按第 8 节待办确认后实现 |
| V-34 | §8.3 | RHYTHM 只下发 energy 通道：**抓包/日志证实无 BPM / phase / 段落 / 记忆字段** |
| V-35 | §19.2 H4 | 未定参数（energy→visual 曲线、onset 视觉响应、resonance 动画）集中在文件顶部 `H4 PLACEHOLDER` 块并带注释说明"非规格"，不得散落 |

---

### T04 · L0 硬件能力迁移与核验：PCM5101A 播放链 + IMU + 降级接线

| 项 | 内容 |
|---|---|
| **依赖** | T02（`nest_selftest` 框架）；**H1 门禁** |
| **批次** | **Batch 1** |
| **门禁** | **H1**；**2026-10-05 收窄后拆为三档**：`T04-a` 无门禁（H2 部分闭合已解阻）／`T04-b` H1 阻塞／`T04-c` H2 阻塞（随 T05）。详见下表 |
| **涉及文件** | 修改：`main/nest_audio.h/.c`(M08)、`main/nest_i2c.h/.c`(M14)、`main/nest_player.c`(M10)、`main/nest_music_profile.c/.h`(M11)、`main/nest_music.c`(M12)、`main/nest_selftest.c`(接 probe)、`main/Kconfig.projbuild`、`main/README.md`(M18)；新增：`main/nest_imu_qmi8658.h/.c`(N07)、`main/nest_motion.h/.c`(N08) |

**验收口径**

| 编号 | 映射 | 验收方法 |
|---|---|---|
| V-36 | §1.3/§7.12 | `nest_audio.c` 中 `grep -ci es8311` = 0；`grep -c nest_i2c` = 0（播放路径不再经过 I2C） |
| V-37 | 硬件事实 | `MCK=IO2` 配置项移除（与 `MIC_WS=IO2` 冲突）；`PA` 引脚按 H1 结论确定或删除——若删除则代码中不再有任何 IO15 的 gpio_config |
| V-38 | §7.12 | 播放 1 kHz 正弦 PCM：逻辑分析仪在 BCK=IO48 / WS=IO38 / DOUT=IO47 上看到同步数据跳变，且喇叭出声（这是"hear it"级别的强制验收） |
| V-39 | §7.11 | **离页即停 energy**：计数器证明离开 MUSIC 后 `nest_effect` 不再收到 `source=MUSIC` 的响应，而 SD 播放不中断（喇叭持续出声） |
| V-40 | §7.11 / A4 | 音频输出不可用时：留在 MUSIC、显示"音频输出不可用"与真实曲目数、禁用播放控制、不显示假进度；恢复就绪后自动启用 |
| V-41 | §19.1 / E1 | IMU 无应答：启动不阻塞、无错误 UI、仅日志；COSMOS/NATURE 微幅反馈静默关闭 |
| V-42 | E2/E3/E6 | RTC 无应答 → 走 NVS 时间并标记未校时、BOOT 省略节气；I2C 总线整体失败 → BOOT 后一次设备异常、不进世界；自检全程静默 |
| V-43 | §10.5 | IMU **首版不启用拿起唤醒**（§19.1）；`nest_motion` 有死区/平滑/幅度上限/静止回弹且有 `NEST_MOTION_*` 常量表；IMU 峰值不得进入 Beat 计算（断言 `nest_beat_push_pcm` 的唯一调用方是 `nest_mic_capture`） |
| V-44 | — | 主任务栈 3584 B 约束：新增 static 缓冲清单进本文档 §7 表格；`uxTaskGetStackHighWaterMark` 开机日志不低于 512 B 余量 |

> **P4-a（可提前，不必等 H1）**：把 `nest_audio_init()` 的失败从"继续跑但音频不可用"固化为明确的 `nest_audio_source_is_available(SD)=false`，并让 MUSIC 显示 §7.11 的不可用态。这一改动**不改 GPIO**，可在 Batch 0 尾部执行，能让"C2 冲突"不再表现为静默故障。

#### T04 子项拆分（2026-10-05 收窄，依据 T18 第 65 条 + §9.3 的 H2 部分闭合）

| 子项 | 内容 | 门禁 | 何时可做 | 依据 |
|---|---|---|---|---|
| **T04-a** | 全部**删除类**改动：删 `nest_audio.c` 的 ES8311 寄存器序列与 I2C 访问（V-36）；删 `MCK=IO2`（V-37 前半）；删 IO15 功放 `gpio_config`（V-37 后半）；`nest_i2c.h`/Kconfig 设备清单去 ES8311 0x18 / ES7210 0x40、补 QMI8658C 0x6B（C13）；订正 `nest_audio.h/.c` 中 `DIN=IO39` 的注释（C17） | **无** | **Batch 0 尾部**（与 P4-a 并列） | `IO2=MIC_WS`、`IO15=MIC_SCK` 已由 T18 第 65 条裁定；且 ES8311/ES7210 已证伪，**H1 无论结论如何这两处都必删** |
| **T04-b** | IMU 相关：`nest_imu_qmi8658`(N07)、`nest_motion`(N08)、V-41/V-43；功放使能脚是否存在的最终裁定（D2）；README 对齐（C15） | **H1** | Batch 1 | 需实物丝印/BOM 目视；官方已确认 IMU 存在（T18 第 70 条），但型号尾缀与中断极性仍待复核 |
| **T04-c** | `nest_mic_probe.c` 的处置：先删 ES7210 残留（归入 T04-a），完整改写为 H2 取证探针需等格式结论 | **H2** | 随 T05 | D11 / C14 |

> **收窄效果**：H2 的部分闭合把 `V-37`（`MCK=IO2` 与 `PA=IO15` 冲突消除）从 Batch 1 **提前到 Batch 0 尾部**。这是本次收窄唯一的排期收益，不要扩大解读——**T05 仍然硬阻塞**。

---

### T05 · MIC 采集接通与音源仲裁真实化

| 项 | 内容 |
|---|---|
| **依赖** | T01、T04；**H1 + H2 门禁**（H2 为硬阻塞） |
| **批次** | **Batch 2** |
| **门禁** | **H2（剩余 3 项，见 §9.3）**（且 H1 已闭环）。`WS=IO2 / SCK=IO15` 与器件型号、帧格式、16 kHz 可行性已于 2026-10-05 闭合，**不再是阻塞项** |
| **涉及文件** | 新增：`main/nest_mic.h/.c`(N09)、`main/nest_mic_capture.h/.c`(N10)；修改：`main/nest_audio_source.h/.c`(M09)、`main/nest_mic_probe.c/.h`(M15)、`main/nest_world_rhythm.c`(接真实帧与重试)、`main/nest_beat.h`（仅在 H2 结论要求时改默认值注释）、`main/app_main.c`、`main/CMakeLists.txt`(M17)、`docs/PLAN/H1_H2_硬件门禁结论_2026-09-19.md`(M19 重写) |

**验收口径**

| 编号 | 映射 | 验收方法 |
|---|---|---|
| V-45 | §8.9 (1)(2) | 实物板丝印/PCB 版本/BOM 与预期一致；R30/R64/R46（及相关 NC/0R）实装与连通性书面举证；`MIC_EN` 有效电平明确 |
| V-46 | §8.9 (3) | 按 **§9.4 最小示波器证据集（4 项）** 取证：① 一个 WS 周期内 SCK 数 = 64 且 WS = 16 kHz；② SCK 实测频率 vs 1.024 MHz 目标（偏差登记）；③ 静音时 SD 在 WS 低相位有 24 位跳变（证 LR=左 + 器件在驱数）；④ 拍手时 SD 出现明显幅度包络。结论回填 `nest_mic.c` 顶部常量 |
| V-47 | §8.9 (4)(5) | 分别验证录音与播放路径（**V3 首版不要求并发**，见 V-50）；静音/拍手/环境三类波形留档证明拾音链路与噪声表现 |
| V-48 | A1 | 从任意世界进入 RHYTHM，只要 SD 在放，**一律先停 SD**（不看出身页）：日志 `audio_src: SD released (MIC requested)` 必须出现，且与来源页无关 |
| V-49 | A3 | 切换顺序为 停播放 → 静默 200 ms → 启 MIC（时间戳可核）；MIC 启动失败停在 `MIC_UNAVAILABLE`，**日志中不得出现 SD 被重新授予**（不回滚） |
| V-50 | §12.4 / §19.1 | 真机演示 SD 与 MIC 不同时工作：进入 RHYTHM 后喇叭无声；离开后回到 MUSIC 显示停止态，用户手动播放才出声（A2） |
| V-51 | A4/A5 | 播放链路不可用时仍可进入 RHYTHM 采集；SD 卡不可用时 MUSIC 显示 0 首且不阻塞 RHYTHM |
| V-52 | A6 | `grep` 断言：除 `nest_audio_source.c` 外，没有任何文件调用 `nest_audio_start/stop/init` 或 `nest_mic_init/deinit` |
| V-53 | §8.6 | `MIC_UNAVAILABLE` 显示"麦克风不可用" + 主动重试入口；重试前不显示"正在聆听"、不自动切换数据源 |
| V-54 | §1.4 隐私 | 原始 PCM 不出 `nest_mic_capture.c`；检索不到写 SD / Wi-Fi / BLE 的 PCM 通道；缓冲为 static DRAM 且 ≤ 4 KB |
| V-55 | R5/§7 | 拆除 `NEST_AUDIO_SOURCE_REQUEST` 编译期守卫（提交信息须写明依据）；同时把 `nest_audio_source.c` 的 `xQueueReceive(..., portMAX_DELAY)` 改为有界等待 + ticks 计数 |

---

### 5.1 任务依赖图

```mermaid
graph TD
    D1["D1 AGENTS.md 分层文本<br/>(用户处理·非编码任务)"] -.前置.-> T01

    T01["T01 契约冻结<br/>page_state / effect单据 /<br/>effect·radio·pair<br/>Batch 0 · 无门禁"]
    T02["T02 全局交互层<br/>gesture / transition /<br/>saver / selftest<br/>Batch 0 · 无门禁"]
    T03["T03 RHYTHM 世界<br/>七项视觉 / 状态机 /<br/>HOLD 3·5s / 仪式<br/>Batch 0 · 无门禁"]
    T04["T04 L0 迁移与核验<br/>Batch 1 · 阻塞于 H1"]
    T05["T05 MIC 接通与仲裁真实化<br/>I2S1 RX / 所有权 / 拆守卫<br/>Batch 2 · 阻塞于 H1+H2(剩余3项)"]
    T07["T07 无线并发策略<br/>nest_radio_coex<br/>Batch 0 · 无门禁"]

    H1{{"H1 门禁<br/>板型 · BOM 目视"}}
    H2ok{{"H2 已闭合部分<br/>IO2=WS · IO15=SCK<br/>ICS-43434 · 16k LP档"}}
    H2rem{{"H2 剩余 3 项<br/>SD实测 · BCLK精度 · VDD时序"}}

    T01 --> T02
    T01 --> T03
    T01 --> T07
    T02 --> T03
    T02 --> T04
    T02 --> T07
    H1 --> T04
    T04 --> T05
    H1 --> T05
    H2rem --> T05
    H2ok -.解阻 T04-a.-> T04

    P4a["P4-a / T04-a 提前项<br/>音频 init 失败非致命化<br/>删 ES8311 · 删 MCK=IO2 · 删 PA=IO15<br/>(Batch 0 尾部 · 无门禁)"] -.-> T04
```

---

## 6. 批次划分

| 批次 | 任务 | 何时可开工 | 阻塞条件 |
|---|---|---|---|
| **Batch 0** | **T01、T02、T03**（+ T04 的提前子项 **P4-a / T04-a**）+ **T07**（无线并发，见 §10） | **立即可开工** | 无。T03 用 `nest_beat_synth` 合成 PCM 注入，完全不依赖麦克风；T04-a 是纯删除类改动，H1 结论无论如何都成立 |
| **Batch 1** | T04（剩余 **T04-b**） | H1 闭环后 | H1：实物板丝印 / PCB 版本 / BOM 目视确认（IMU 型号尾缀、功放使能脚） |
| **Batch 2** | T05（含 **T04-c**） | H1 **且** H2 闭环后 | H2 **剩余 3 项**（§9.3）：SD(IO39) 实测有数、BCLK 精度、麦克风 VDD 上电时序与 `MIC_EN` 有效电平 |

> **冻结范围（2026-10-05 重划，明确口径）**：**T02、T03 不冻结、继续推进**；**只有 T05 处于冻结（H2 硬阻塞）**；T04 按上表拆三档，其中 T04-a 立即解冻。

**每一批的收罄定义（沿用手册 §21 STEP 07）**：改码 → Build → Flash → 串口检查 → 实设备验证 → 记录结果 → 冻结。任一批的验收项未全绿，不得推进下一批。

---

## 7. 共享约定

### 7.1 命名

| 类别 | 规则 | 示例 |
|---|---|---|
| 文件 | `nest_<模块>.c/.h`，全部小写下划线 | `nest_mic_capture.c` |
| 公开符号 | `nest_<模块>_<动词/名词>` | `nest_saver_notify_page()` |
| 私有静态 | `s_` 前缀（沿用现风格） | `s_per_page_elapsed_ms` |
| 常量/宏 | `NEST_<模块>_<语义>_<单位后缀>` | `NEST_TRANSITION_REVERSE_BOUNDARY_PERMILLE` |
| 日志 TAG | `nest_<短模块名>`，≤ 16 字符 | 见下表 |

| 模块 | TAG |
|---|---|
| nest_gesture | `nest_gesture` |
| nest_transition | `nest_trans` |
| nest_saver | `nest_saver` |
| nest_selftest | `nest_selftest` |
| nest_pair | `nest_pair` |
| nest_rhythm_layout | `nest_rhythm_lay` |
| nest_mic | `nest_mic` |
| nest_mic_capture | `nest_mic_cap` |
| nest_imu_qmi8658 | `nest_imu` |
| nest_motion | `nest_motion` |
| 既有保留 | `nest_audio_src` / `nest_rhythm` / `nest_nature` / `nest_page_mgr` / `papillon_nest` |

### 7.2 错误处理

1. 所有跨层公开接口返回 `esp_err_t`；纯查询类接口（结构体快照）返回 `bool`。
2. **非致命外设一律不用 `ESP_ERROR_CHECK`**：IMU / SD / audio / RTC 失败只写降级位 + `ESP_LOGW`。只有 `nest_i2c_init()` 允许 `ESP_ERROR_CHECK`（沿用现状，总线全局失败属 E3 致命）。
3. 错误不外泄技术词给 UI：用户可见文案只出现"设备异常""音频输出不可用""麦克风不可用""配网已超时，可再次点击图标重试"。
4. `ESP_ERR_INVALID_STATE` 保留给"通道未就绪"，并约定调用方**不吞事件**（沿用 `nest_music_profile` 的"未发出则下轮重试"语义）。

### 7.3 超时统一值

| 场景 | 值 | 来源 |
|---|---|---|
| LVGL 锁等待 | 1000 ms | 现有 `nest_lcd_lock(1000)` |
| I2C MAIN 事务 | 1000 ms | `nest_i2c.h` 既定 |
| I2C TOUCH 事务 | 20 ms | 同上（轮询路径不得被卡） |
| 音频仲裁锁 | 500 ms | `nest_audio_source.c` 既定 |
| I2S TX 写 | 200 ms | `nest_audio_write()` 既定 |
| I2S RX 读（新增） | **200 ms** | 与 TX 对称，便于解释"一次读失败" |
| 队列接收（仲裁任务） | **1000 ms**（改造点：替换现有 `portMAX_DELAY`） | 禁 `portMAX_DELAY` |
| 主循环周期 | 5 ms | 现有 |
| 触摸派发 | 10 ms（`lv_timer`） | 现有 |
| 配网无操作超时 | **180 s** | H5-b |
| 屏保无操作 | **5 min**（四页各自计时，RHYTHM 免计） | S1/S2 |
| SD→MIC 静默窗 | **200 ms** | A3 |
| 转场时长 / 反向界 / 冷却 | **260 ms / 0.5 / 80 ms** | T2/T3/T4 |
| 新蝶飞入 | **900 ms ease-out** | §8.5.2 ⑤ |
| RHYTHM HOLD | **3000 ms / 5000 ms** | §8.8 |
| 按钮判定(Press/Swipe) | 22 px slop、700 ms long-press | 现有，保留供 HOLD 复用 |

### 7.4 栈与缓冲

```c
/* 所有新增任务的栈与缓冲集中登记，改动需同步本表 */
#define NEST_TASK_STACK(t)        /* 见下 */
```

| 任务/模块 | 栈或缓冲 | 尺寸 | 位置 | 说明 |
|---|---|---|---|---|
| `nest_mic_capture` 任务 | 4096 B 栈 | 4 KB | internal | 只做一次 `i2s read` + `push_pcm`，不含日志大缓冲 |
| `nest_mic_capture` PCM 缓冲 | `static int16_t[512]` ≈ 1 KB | 1 KB | internal DRAM | 必须是 DMA 可达的内部内存；**禁止栈上分配**（主任务栈仅 3584 B） |
| `nest_audio_source` 仲裁任务 | 4096 B 栈（现状） | — | internal | 保持不变；任务 Core 0 Prio 5 不变 |
| `nest_ble_central` / `nest_player` | 现状 | — | — | 不改 |
| `nest_pair` | 无任务，仅在既有时序上被调用 | — | — | 槽位数组 ≤ 9 × ~120 B |
| `nest_motion` | 无任务，`nest_motion_update()` 由现有轮询调用 | — | — | 状态 < 128 B |
| `nest_saver` | 无任务，`tick(dt_ms)` 由主循环驱动 | — | — | 5 × uint32 |

**硬性规则**：**新增 static/全局数组不得在主任务的栈上出现**；任何 ≥ 256 B 的缓冲必须是 `static`（内部 DRAM 或按需 PSRAM），并在文件顶部注释标注字节数。

---

## 8. 待明确事项（需用户拍板，架构阶段不自作主张）

| # | 事项 | 为什么必须由你决定 | 建议 |
|---|---|---|---|
| **D1** | **`AGENTS.md` 当前是 0 字节** | 团队把分层铁律的仲裁权交给它，但工作区里它是空的。本文的层判定退而依据手册 §11.1 与代码自述，若原文与本文冲突，以何者为准？ | 优先恢复该文件的正文（哪怕只是粘贴原文），或明确授权本文 §1.3 的六条规则作为判定依据 |
| **D2** | **APA2068A 功放是否有使能/MUTE 控制脚？** 现有 `nest_audio.c` 把 `PA=GPIO15` 当使能脚，而 `IO15` 是新板的 **`MIC_SCK`** | 两者不可能同时成立。若新板功放常使能（无 GPIO），则 `nest_audio` 里不应有任何功放 GPIO 操作 | 查原理图确认 J10 前级 APA2068A 的 SD/MUTE 网络连接；若无 GPIO 控制，方案改为删除 PA 引脚操作，并在停播时靠 I2S 通道关闭实现静音 |
| **D3** | **PCM5101A 是否需要 MCLK？** 现有 `MCK=IO2`，而 `IO2` 是 **`MIC_WS`** | 同理不可能同时成立。板级样例为 `MCLK=NC`，即不需要外部 MCLK | 按 `MCLK=NC` 删除 `MCK` 配置，由 PCM5101A 内部 PLL 自同步；若实测低采样率下有抖动再议 |
| **D4** | **COLOR 色盘是否删除？** `nest_ui.c` 仍有双击唤出的色盘 overlay，`app_main.c` 仍有 `send_current_color/brightness`，而手册 §9.3 明确"不提供色盘界面、不要求用户主动选择颜色、不许页面直接下发无语义 RGB" | 这是已冻结的 §9.3 与现存 UI 的直接冲突，删除会改变用户可见功能 | 建议删除（与 §9.3 一致），并把 COSMOS 的 identity/state 交互留给 COSMOS 原型阶段；需你确认，因为会移除一个现在能用的功能 |
| **D5** | **`MAX_DEVICES` 是否本期改为 1..9 / 默认 9？** | 手册 §16 `MAX_SLOTS=9`、§8.5 编号 01–09，但 Kconfig 范围写死 1..6 默认 3 | 建议改为 range 1..9，默认先保持 3（避免一次拉满影响内存与 ESP-NOW 广播密度），待多蝶实测后调默认值。请确认默认值 |
| **D6** | **单蝶（BLE unicast）场景下 music-energy 是否补协议通道？** 现状 `nest_effect` 对 MUSIC/RHYTHM 一律走 ESP-NOW 广播，单蝶 BLE 连接时**收不到任何音乐/节奏能量** | E5 说"只下发已验证通道"，但也意味着 1 只蝴蝶时 RHYTHM 的 §8.1 第 7 项（共同律动）在 BLE 侧无法兑现 | 需与蝴蝶固件侧确认：BLE 是否已有可用 energy 命令。若没有，建议在 Butterfly 协议中**新增并验证**一条 energy 命令，否则 §8.1 第 7 项在单蝶场景不成立 |
| **D7** | **H1/H2 的判定动作由谁在何时执行？** 手册 §8.9 列了 5 步，本文 T05 把它们做成验收项，但"目视/BOM/逻辑分析仪"需要时间与负责人 | 门禁不闭环，Batch 1/2 无法开工 | 建议指定一次 30–60 分钟的板级取证会，输出：(a) 板型照片 + BOM 摘项；(b) R30/R64/R46 实装表；(c) WS/SCK/SD 波形截图；(d) 1 kHz 播放的 IO47/48/38 波形 |
| **D8** | **结束仪式动画时序与 Butterfly 连接收尾**（§19.2 开口 ④） | 手册明确未定义，且不许本协议层发明"解绑/清空"语义 | 建议在 T03 只实现前端动画与"停止采集"这一条硬约束，连接收尾留白，等你单独确认 |
| **D9** | **H4 剩余参数（energy→visual 曲线 / onset 视觉响应 / BPM·phase 映射 / resonance 动画）何时做原型实测？** | "接口可以先定、参数待定"已写进本文，但参数不定就无法做 T03 的最终美观验收 | 建议在 T03 完成视觉骨架后安排一次 30 分钟盲测（拍手/音乐/静音三段），把四类数值敲定后回填 H4 常量块 |
| **D10** | **H6 天气是否确认本期不显示？** | 手册 §10.8 E4 与本次任务书都说"本期不显示"，但 §11.1 的架构图里仍列了 `nest_weather` | 建议本期不建 `nest_weather`，并在 §11.1 架构图中标注"H6 未决，暂不实现"，避免架构图暗示已规划模块 |
| **D11** | **`nest_mic_probe.c` 改写还是删除？** | 它是围绕已被证伪的 ES7210 写的（1300+ 行含其寄存器读 returned），继续保留会污染后续判断 | 建议**改写**为 H2 格式取证探针（只做 slot/位宽/采样率候选组合的波形抓取），取证完成后用 Kconfig 关掉并最终删除；请确认不要保留现版本 |
| **D12** | **IMU 启用范围最终确认** | §19.1 已确认首版**不启用**拿起唤醒，只作为验证目标；§10.5 又写了"稳定拿起唤醒"候选 | 建议严格按 §19.1：首版只实现"必要时可直接关闭"的姿态采集能力，`nest_motion` 默认不使能任何 UI 反馈，直到真机实验通过 |
| **D13** | **配网路径缺口（C20）要不要本期补？** V3.0 §4.1 / T18-26 / H5-a / H5-b 已冻结"官方 `wifi_prov_mgr` SoftAP + 乐鑫 ESP Provisioning App、禁止出现 SoftAP/SSID/凭据等技术词、180 s 超时"，但源码零命中 `wifi_prov_mgr`，实际仍跑自建 BLE 配网 + 自建软键盘 UI | 这是**已冻结产品定义没有落到代码**的缺口，不是新需求；但它不在原 T01–T05 任何任务内，且会牵动 T02 的 V-21（配网期间暂停屏保） | 建议**新增 T06 · TIME 配网路径切换**：引入 L2 `nest_prov`（`start/cancel/is_active/state`），L0 实现换成 `wifi_prov_mgr` SoftAP，同时删除自建软键盘 UI 的凭据输入入口。**T02 不受阻塞**：`nest_saver` 只依赖 `nest_prov_is_active()`，T06 落地前允许返回 `false` 的桩。请确认是否纳入本期 |
| ~~**D14**~~ ✅ **已裁定（T18 第 72 条）** | **§4.1 Wi-Fi 图标第四态口径 + 点击行为分叉**：已配网但当前未关联，显示什么？点了做什么？ | 用户裁定**显示"未连接"**（诚实反映关联状态），**与我的建议相反**。由此撞上 §4.1 已冻结的「未连接时点击启动配网」⇒ 会误启动配网重跑已存凭据 | **已裁定**：① 显示未连接；② **NVS 有凭据时点击不启动配网**（非音频态尝试重连已存网络，音频态仅显示状态）；③ **仅 NVS 无凭据时才启动配网**；④ 判据一律 `nest_wifi_has_saved_credentials()`，**严禁读 `main/wifi_config_local.h` 编译期常量**。用户已接受"误以为配网丢失"的 UX 风险，缓解是校时窗口成功后图标回已连接。详见 TD §10.1 / §7-1。<br>**代码侧裁定（2026-10-05）：`nest_ui_wifi_state_t` 新增第 5 值 `NEST_UI_WIFI_PROVISIONED_OFFLINE`（灰），不复用 `UNPROVISIONED`** |
| ~~**D15**~~ ✅ **已裁定（T18 第 72 条）** | **AUDIO 态中点 Wi-Fi 图标启动配网，是否允许？** | 这是"音频 + Wi-Fi 同开"，厂商明确警告的场景 | **允许**，但**必须先过 H7-M6**；**未过前 `AUDIO` 态点击一律降级为「仅显示状态、不启动配网、不开校时窗口」**。由 `nest_radio_coex_on_icon_tap()` 单点裁决（TD §2.2 / §4.2） |
| ~~**D16**~~ ✅ **已裁定（T18 第 72 条）** | **H7 内存实测由谁做、什么顺序？** | M1–M6 拿不到，"释放 0 字节"无反证，SOLO 档能否 stop 定不了 | **用户上板取证，team-lead 分析**；优先 **M1 → M2 → M3 → M6**（M4/M5 后补，M4 需 H2 闭合）。定案判据表由架构师另出（TD §6.4） |

> **D2 / D3 已于 2026-10-05 由 T18 第 65 条裁定**：`IO2 = MIC_WS`、`IO15 = MIC_SCK`；删除 `MCK=IO2`、PA 使能脚待 H1 目视 BOM 后单独定、未裁定前不许硬编码功放 GPIO。**D7 的取证清单已按 §9.4 收窄为 4 项示波器证据。**

---

## 9. ICS-43434 接口事实表与 H2 收窄（2026-10-05 增量）

> 依据：**T18 第 66 条**（麦克风换型）、**第 67 条**（厂商 FAQ 核查）、`.workbuddy/memory/MEMORY.md:18-30`。
> 器件 datasheet：**TDK/InvenSense `DS-000069 v1.2`**。
>
> ⚠ **引用粒度说明**：仓库内**没有** `DS-000069` PDF（已确认 `docs/` 下只有 `ESP32-S3-Touch-LCD-1.85.pdf` 与 Arduino 例程附件），因此下表只能引到 **datasheet 章节名**，**不引页号**——没有原件就写页码等于编造。需要页级引用的话，请把 PDF 放进 `docs/REF/`，我再回填。

### 9.1 电气与接口事实表

| 项 | 值 | 出处（DS-000069 v1.2） |
|---|---|---|
| 封装 / 引脚 | 6 脚 LGA：`1=WS` `2=LR` `3=GND` `4=SCK` `5=VDD` `6=SD` | Pin Description / Pin Configuration |
| WS | **输入**（字时钟 = fS） | 同上 |
| SCK | **输入**（位时钟 = **64 × fS**） | 同上 |
| SD | **输出**（串行数据） | 同上 |
| LR | **输入**，通道选择；**低电平 = 左声道** | 同上 |
| VDD | 1.65 – 3.63 V；建议旁 0.1 µF | Absolute Maximum / Recommended Operating Conditions |
| **MCLK** | ⛔ **没有 MCLK 脚** | Pin Description（6 脚表内无 MCLK） |
| 数字接口 | **标准 I²S 从机**（非 PDM ⇒ 不需要 `pdm2std` 滤波） | Digital Interface / Functional Description |
| 数据格式 | **24-bit 补码，MSB first** | Digital Interface |
| **每 WS 帧 SCK 数** | **64**（硬要求） | Digital Interface / Timing |
| 工作模式（由 fS 自动切换） | **High Performance：23 – 51.6 kHz**（SNR 65 dBA / 490 µA）<br>**Low Power AlwaysOn：6.25 – 18.75 kHz**（SNR 64 dBA / 230 µA） | Electrical Characteristics / Power Modes |
| Sleep | fS < 3.125 kHz 后 1 ms 内进入（12 µA） | Power Modes |
| **唤醒** | **32,768 个 SCK 周期**：@3.072 MHz(fS=48k) ≈ 10.7 ms；**@fS=16k(SCK=1.024 MHz) ≈ 32 ms** | Power Modes（原文：wakes up 32,768 SCK cycles after the clock becomes active） |
| 灵敏度 / HPF | −26 dBFS ±1 dB；高通转折 24 Hz | Electrical Characteristics |
| ESD 纪律 | ⛔ VDD 未上电时**不要给 WS/SCK 活动时钟**（会持续导通 ESD 二极管） | Application Information |

**两条直接可用的工程结论**

1. **`nest_beat` 的 `NEST_BEAT_DEFAULT_SAMPLE_RATE_HZ 16000` 可以保留** —— 16 kHz 落在 LP 档 6.25–18.75 kHz 区间内。代价只是 LP 档的 64 dBA（vs HP 65 dBA），对"取能量包络"这个用途无影响。
2. **手册 §12.5 A3 的「停播放 → 静默 200 ms → 启 MIC」不改** —— 唤醒 ≈32 ms，200 ms 有约 **6 倍**余量。

### 9.2 24-bit in 32-bit slot 对齐与 ESP-IDF v6.0.2 `i2s_std` 配置组合

#### 9.2.1 位对齐

ICS-43434 在 WS 低相位（左声道）后送出 24 位补码，MSB 先出，占据 SCK 1..24；SCK 25..32 无效。放进 32 位采样字后是**左对齐**：

```text
 bit31 .......................... bit8   bit7 ... bit0
 [ D23 D22 ... D0 ][ 8 × 无效位 ]
```

```c
int32_t s24 = (int32_t)raw32 >> 8;      /* 算术右移：丢无效低 8 位，保留符号 */
int16_t pcm = (int16_t)(s24 >> 8);      /* 24 → 16：再丢最低 8 位音频精度 */
```

> 第二步再丢 8 位精度听着可惜，但 `nest_beat` 消费的是**能量包络**（RMS / spectral flux），不是波形保真；且 §12.5 与 §19.1 都未承诺录音回放。**不要为了"保精度"把 `nest_beat_push_pcm()` 的签名改成 int32** —— 它是已通过 63 checks 的既有接口（附录 B）。

#### 9.2.2 配置组合

```c
/* main/nest_mic.c —— ICS-43434 via I2S1 RX（ESP-IDF v6.0.2，ESP32-S3） */
i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
chan.dma_desc_num  = 8;
chan.dma_frame_num = 256;                 /* 缓冲量另见 §7 表登记 */
i2s_new_channel(&chan, NULL, &s_rx_chan); /* RX only，TX 传 NULL */

i2s_std_config_t std = {
    .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(16000),
    .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT,
                                                    I2S_SLOT_MODE_MONO),
    .gpio_cfg = {
        .mclk = GPIO_NUM_NC,   /* ICS-43434 没有 MCLK 脚 */
        .bclk = GPIO_NUM_15,   /* MIC_SCK  （T18 第 65 条裁定） */
        .ws   = GPIO_NUM_2,    /* MIC_WS   （同上） */
        .din  = GPIO_NUM_39,   /* MIC_SD   */
        .dout = GPIO_NUM_NC,
    },
};
/* 三个必须显式覆写的字段： */
std.slot_cfg.slot_mask       = I2S_STD_SLOT_LEFT;        /* LR 接地 ⇒ 器件只在左相位驱数 */
std.slot_cfg.slot_bit_width  = I2S_SLOT_BIT_WIDTH_32BIT; /* 不依赖 AUTO 的隐式解析 */
std.slot_cfg.ws_width        = 32;                       /* WS 高 32 + 低 32 = 64 SCK/帧 */
std.clk_cfg.mclk_multiple    = I2S_MCLK_MULTIPLE_256;    /* 见下方"为什么" */

ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_rx_chan, &std), TAG, "std init failed");
```

#### 9.2.3 为什么必须这样配（逐条给依据）

| 选择 | 理由（可核） |
|---|---|
| **`slot_bit_width = 32` + `ws_width = 32`** | 器件要求 **每帧 64 SCK**。驱动里 `bclk = rate × total_slot × slot_bits`（`esp_driver_i2s/i2s_std.c:40`），`slot_bits=32`、`total_slot=2` ⇒ 16000 × 2 × 32 = **1.024 MHz** = 64 SCK/帧 ✅ |
| **`slot_mode = MONO` 是安全的** | `handle->total_slot = 2` 在 std 模式下是**无条件**的（`i2s_std.c:142`），**不随 MONO/STEREO 变化**；MONO 只把 `active_slot` 从 2 改成 1（`:143`），即 DMA 每帧只收 1 个字。**所以 MONO 不会把 SCK 砍半** —— 这一点与直觉相反，实现时不要"为了凑 64"改回 STEREO 再手工去交织 |
| **`slot_mask = I2S_STD_SLOT_LEFT`** | ESP32-S3 走 `SOC_I2S_HW_VERSION_2` 分支，`I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG` 在 S3 上把 `slot_mask` **恒设为 `I2S_STD_SLOT_BOTH`**，忽略传入的 mono/stereo 参数（`i2s_std.h:144`）。显式写 LEFT，与 `slot_mode=MONO` 的语义对齐，避免驱动版本变动时行为漂移 |
| **`data_bit_width = 32`，不用 24** | `I2S_DATA_BIT_WIDTH_24BIT` 会让 DMA 按 3 字节/样本对齐，ESP32-S3 的 I2S DMA 要求偶数字节对齐 ⇒ 24-bit 会触发驱动拒绝或错位。**用 32-bit 读回再移位是唯一稳的写法**（§9.2.1） |
| **`mclk_multiple = 256`，不是 384** | 头文件明确"24-bit 数据宽时请设 384 的倍数"（`i2s_std.h:196` 注释；驱动在 `i2s_std.c:82` 也会打这条告警）。但**我们实际以 32-bit 数据宽读回**，24 只是器件输出位宽 ⇒ 256 可用。若实测 BCLK 偏差过大，再改 384 复测 |
| **`gpio_cfg.mclk = GPIO_NUM_NC`** | 器件无 MCLK 脚；`i2s_check_set_mclk()` 对 `-1` 直接跳过，安全 |
| **`clk_src` 留 `I2S_CLK_SRC_DEFAULT`（= PLL_F160M）** | ⛔ **ESP32-S3 的 I2S 时钟源枚举里没有 APLL**（`soc/esp32s3/include/soc/clk_tree_defs.h:323-331` 只有 PLL_F240M / PLL_F160M / XTAL / EXTERNAL）⇒ **不能靠 APLL 拿到精确 1.024 MHz** |
| ⚠ **BCLK 精度必须实测** | 160 MHz / 1.024 MHz = 156.25（非整数）；240 MHz / 1.024 MHz = 234.375（非整数）；XTAL 40 MHz / 1.024 MHz = 39.0625（非整数）。**三种源都要靠小数分频**，驱动会打 `the current mclk multiple cannot perform integer division` 的 W（`i2s_std.c:44`）。⇒ 实测 BCLK 是 H2 剩余项之一（§9.3） |

### 9.3 H2 收窄：已闭合 / 剩余

**已闭合（2026-10-05）**

| 项 | 结论 | 依据 |
|---|---|---|
| 器件型号 | **ICS-43434**（MSM261S4030H0R 已 EOL） | T18 第 66 条；微雪 FAQ「新旧版差异说明」 |
| `MIC_WS` / `MIC_SCK` / `MIC_SD` | **IO2 / IO15 / IO39**（走 I2S1） | T18 第 65 条；微雪官方「内部硬件连接」表 |
| 数字接口 | 标准 I²S 从机、24-bit 补码 MSB first、每帧 64 SCK、**无 MCLK** | DS-000069 v1.2 |
| 声道 | LR 接地 ⇒ **左声道** | DS-000069 v1.2 Pin Description |
| 采样率 | **16 kHz 可行**（LP 档） | DS-000069 v1.2 Power Modes |
| 唤醒时间 | **≈32 ms** ⇒ A3 的 200 ms 足够，不改 | DS-000069 v1.2 Power Modes |

**剩余 3 项（H2 仍未闭合，继续硬阻塞 T05）**

| # | 项 | 为什么不能靠文档关掉 |
|---|---|---|
| **R1** | **SD(IO39) 上确实有数据**（含板上 LR 是否真的固定为低） | 官方表给的是网络连接，不等于器件已贴装且驱数；MEMORY §I2C 诊断铁律：「电源+引脚+通断全绿仍不能证明芯片贴装」 |
| **R2** | **BCLK 实测频率与偏差**（目标 1.024 MHz） | 三种时钟源都非整数分频（§9.2.3），偏差量只能测；它决定 `nest_beat` 的能量计算是否需要补偿 |
| **R3** | **麦克风 VDD 上电时序 + `MIC_EN` 有效电平** | datasheet 明令「VDD 未上电时不要给 WS/SCK 活动时钟」。若 VDD 由 `MIC_EN`/EXIO 控制，必须先拉高再给时钟，否则长期导通 ESD 二极管 |

> 原 H2 项中的 **R30/R64/R46 选配电阻实装与连通性** 由官方「内部硬件连接」表部分覆盖（MIC 三网络已明确），剩余与 **R3** 合并取证。

### 9.4 最小示波器证据集（4 项）

| # | 抓什么 | 判据 | 证的是什么 |
|---|---|---|---|
| **E1** | WS(IO2) + SCK(IO15) 同屏 | 一个 WS 周期内 **SCK = 64 个**（±0）；WS 频率 = **16 kHz** | 帧格式与采样率配置正确 |
| **E2** | SCK 频率读数 | 目标 **1.024 MHz**；记录实测值与偏差 | BCLK 精度（R2） |
| **E3** | SD(IO39) + WS 同屏，**静音** | WS **低相位**内 SD 有 24 位跳变；WS 高相位为高阻/恒定 | LR = 左声道，且器件在驱数（R1） |
| **E4** | SD 拍手瞬态 | 拍一次手，SD 上出现明显幅度包络 | 声学链路通（拾音孔 / 灵敏度） |

可选第 5 项：**MIC VDD 与 WS/SCK 的上电时序**（仅当 R3 判定 VDD 可控时才需要）。

### 9.5 关于两处订正的来源（事实核查，供追溯）

T18 第 67 条第 4 点记作「订正架构师本轮两处数量级错误」。核查结果：

- 全仓检索 `完全不支持` / `16 kHz 不` / `340 ms` / `350–400`（`*.md` `*.h` `*.c`，排除 `components/`）⇒ **仅命中 4 处，全部是"订正记录"本身，没有一处是原始的错误表述**：
  - `docs/PLAN/T18_...md:96`（订正记录）
  - `.workbuddy/memory/MEMORY.md:25, 28`（原文写的是「**曾有人**误判」「**曾有人**算成」）
  - `.workbuddy/memory/2026-10-05.md:132-133`（同上）
- 我在本文档 §5 的原文口径是「`NEST_BEAT_DEFAULT_SAMPLE_RATE_HZ 16000` 这两个**默认值**由 H2 实测结论决定是否需要改」（`:513`），即**留待实测**，从未断言"不支持"。N09 的旧尾句「16 kHz … 三假设已破」措辞含混，本次已改写（见 §2.1 N09）。

⇒ **正确的数值（16 kHz 可行 / 唤醒 ≈32 ms）我完全接受并已写入 §9.1；但这两处错误不在我产出的任何文件里。** 建议把 T18 第 67 条第 4 点的主语从"架构师"改为"既有记录"，以免后续追溯时指向错误的产出物。是否修改由 team-lead 定。

---

## 10. 无线并发策略（T18 第 69 条）

**完整设计见 `docs/PLAN/T03A_radio_coex_policy_2026-10-05.md`。** 本节只放架构侧结论。

| 项 | 结论 |
|---|---|
| 裁定 | 进入音频场景（MUSIC / RHYTHM）**允许且应当主动断开 Wi-Fi 关联**；Wi-Fi 只用于 NTP 校时，**按需拉起、校完即断**；配网是一次性行为不受影响；**BLE 蝴蝶 + 音频共存必须保住** |
| 归属 | **新模块 `nest_radio_coex`（L2 SERVICE）**，不扩 `nest_radio`（理由见 TD §2.1：职责边界、不破坏既有 host 桩隔离、遵守 R5 上层 push） |
| 状态机 | `IDLE / SYNC / PROVISIONING / AUDIO / DISABLED` 五态，由**主循环 `tick()` 驱动，不另起任务**（照 `nest_saver` 先例，规避 3584 B 主栈取证成本） |
| 关键约束 | ⛔ **DUET/SWARM 档位禁止 `esp_wifi_stop()`** —— ESP-NOW 依赖 Wi-Fi 射频处于 started（`main/nest_espnow.c:86`）。只允许 `esp_wifi_disconnect()` |
| 内存真相 | **`esp_wifi_disconnect()` 释放 0 字节**（约 56 KB 缓冲在 `esp_wifi_init/start` 阶段分配，实测见 `main/app_main.c:637`）。本策略收益是**射频分时**，不是内存；真内存收益只在 SOLO 档 stop 才有 |
| 时序 | 入 RHYTHM：**断 Wi-Fi → A1 停 SD → A3 静默 200 ms → 启 MIC**；A1/A3 本身一字不改 |
| 退出 | **不自动重连**，等下一校时窗口（默认 24 h） |
| 失败 | 断 Wi-Fi 失败 **不阻塞**进入音频场景，记 `ESP_LOGW` + 计数，3 次后停止尝试 |
| 新任务 | **T07 · 无线并发策略落地**，无 H1/H2 阻塞 ⇒ **Batch 0 尾部**（T01 → T02 → T03 → **T07** → T06） |
| **UI 配套（2026-10-05 裁定）** | `nest_ui_wifi_state_t` **新增第 5 值 `NEST_UI_WIFI_PROVISIONED_OFFLINE`（渲染为灰）**，第四态**不复用** `UNPROVISIONED`。理由：用户 O1 裁定的是**外观**不是状态合并；复用会让"没配过网"与"配过但没连"在代码里不可区分 ⇒ 点击行为被迫回到 UI 内部自行读 NVS，正是 `nest_radio_coex_on_icon_tap()` 单点裁决要消除的反模式。判据统一走 `nest_wifi_has_saved_credentials()`。T07 的四个改动点见 TD §2.3：`nest_ui.h:20-25` / `nest_ui.c:305` / `app_main.c:795`（状态映射分叉）/ `app_main.c:482-483`（**现状无条件 `nest_wifi_ui_open()`，是反模式本体**） |
| 手册影响 | 8 条建议修订清单见 TD §7，**不改 FROZEN 正文**。其中 **§4.1 必须同时改「显示」与「点击行为」**：用户裁定显示"未连接"后，原冻结的「未连接时点击启动配网」会导致已配网用户误启动配网 ⇒ 点击行为按 **NVS 有/无凭据** 分叉 |
| 前提状态 | **O1–O6 全部已裁定**（T18 第 71 / 72 条）：O1 显示未连接 + 点击分叉；O2 取 (a) 同入口 push group_mode；O3 维持默认时序；O4 允许但受 H7-M6 门禁、未过降级；O5 硬编码凭据随 T06 删、T07 只读 NVS；O6 用户取证、优先 M1→M2→M3→M6。见 TD §10.1 |

---

## 附录 A · 冲突登记表（代码 vs 手册已拍板 37 项）

> 结论口径：**手册 §1.1 事实优先级第 3 条**——"V2.0 定版手册中未被 V3.0 明确提出变更的产品定义"优先于代码；而 T18 第 29–60 条是**用户逐项拍板**，因此对冲突一律**改代码，不改决策**。唯一例外是需要在 §8 请用户拍板的 D4/D5/D6。

| # | 冲突 | 代码证据 | 手册依据 | 严重度 | 归属任务 |
|---|---|---|---|---|---|
| **C1** | `AGENTS.md` 为空 | `wc -c` = 0 | — | 高 | D1 / 非编码 |
| **C2** | 播放 HAL 基于 ES8311，且 `MCK=IO2`(≡`MIC_WS`)、`PA=IO15`(≡`MIC_SCK`) 与硬件事实冲突 | `nest_audio.c:30,41,44,382` | §1.3、§7.12、§13 | **致命** | T04 (+P4-a) |
| **C3** | 世界列表**环绕**：TIME 左滑到 RHYTHM | `nest_page_manager.c:93-98` | N5（线性不循环） | 高 | T02 |
| **C4** | MUSIC 上下滑切歌 | `app_main.c:404-422` | N2（除 COSMOS Focus 外垂直滑不绑定任何操作，MUSIC 明确不用上下滑切歌） | 高 | T02 |
| **C5** | 屏保只在 TIME 生效，且 `sleep_layer` 挂在 TIME 页内 | `nest_ui.c:453,1077`；`app_main.c:646` 无条件计时 | S1/S2/S5 | 高 | T02 |
| **C6** | 仍存在 COLOR 色盘 overlay（双击唤出）及 `send_current_color/brightness` | `app_main.c:209-242,438-442`；`nest_ui.c:1700+` | §9.3、T18-61 | 中（取决于 D4） | T02 |
| **C7** | `transition_context_t` 缺 T1 的 `direction/phase/interruptible`；`velocity` 为 `int16_t` 易溢出；无 260 ms 转场、无 0.5 反向界、无 80 ms 冷却 | `nest_page_state.h:45-52`；`nest_page_manager.c:63-85`（瞬时提交，无动画） | T1–T6 | 高 | T01 + T02 |
| **C8** | `CONFIG_PAPILLON_NEST_MAX_DEVICES` range 1..6，default 3 | `Kconfig.projbuild:3-6` | §16 `MAX_SLOTS=9`、§8.5 编号 01–09 | 中（取决于 D5） | T01 |
| **C9** | **离开 MUSIC 后 music-energy 继续下发**，且代码注释明确写着"这是有意的" | `nest_player.c:600-630`（`music_sync_task` 常驻，注释引 §2.6 旧条款） | §7.11、T18-17（离页立即停止该页 energy 下发，由活动世界接管） | **高**（与 FROZEN 决策显式相反） | T04 |
| **C10** | A1 未实现：进入 RHYTHM 不停 SD；且 SD 一经批准从不释放 | `app_main.c:705-715`（仅 `page==MUSIC` 时 request SD，无释放路径） | A1、A2、§12.4 | 高 | T05 |
| **C11** | `nest_audio_source.c` 在仲裁任务里用 `portMAX_DELAY` | `nest_audio_source.c:108` | AGENTS 禁 `portMAX_DELAY` | 中 | T05 |
| **C12** | MUSIC/RHYTHM 只走 ESP-NOW 广播，单蝶 BLE unicast 无 energy 通道 | `nest_effect.c:134,177,194` | §8.1-7、E5 | 中（取决于 D6） | T01 + D6 |
| **C13** | `nest_i2c.h` / Kconfig 设备清单仍列 ES8311 0x18 / ES7210 0x40，未列 QMI8658C 0x6B | `nest_i2c.h:27`；`Kconfig.projbuild:28-41` | §1.3 硬件事实 | 中 | T04 |
| **C14** | `nest_mic_probe.c` 全篇围绕已被证伪的 ES7210（含其寄存器Ⅰ只读策略与 `MIC_SD` 有效电平假设） | `nest_mic_probe.c:320-1290` | §1.3、§8.9、§19.2 H2 | 中（取决于 D11） | T05 |
| **C15** | `README.md` 页面表过时（COSMOS 仍写作"行星灯效选择，当前只控制 1 只 Butterfly"） | `README.md:1-13` | §2.1、§5 | 低 | T04 |
| **C16** | `nest_audio_source.h` 自述"L2 DOMAIN layer"（DOMAIN 是 L1） | `nest_audio_source.h:29` | §11.1 | 低 | T05 顺带 |
| **C17** | `nest_audio.h` / `.c` 注释称 `DIN=GPIO39` 为 I2S 数据脚；新事实里 `IO39=MIC_SD` 确为麦克数据入 | `nest_audio.c:34-39` | §1.3 / `MIC_SD=IO39` | 中 | T04 |
| **C18** | `H1_H2_硬件门禁结论_2026-09-19.md` 的半壁江山（`I2S0DIN` 方向冲突三分支）建立在 ES7210 假设上 | 全文 §2 | §1.3 已证伪 ES7210/ES8311 | 中 | T05 (M19) |
| **C19** | L3/L4 直连 L0 传输：`nest_wifi_ui.c` → `nest_wifi_prov_set_mode()`；`app_main.c` → `nest_wifi_prov_poll()` / `nest_ble_central_start_scan()` | `nest_wifi_ui.c:14,1010,1027`；`app_main.c:667,740` | §11.2 单向依赖 | 中 | 冻结增量；C21 由 T01 收口，其余随 T06 |
| **C20** | **配网路径与 V3.0 冻结不一致**：应为 ESP-IDF 官方 `wifi_prov_mgr` SoftAP + 乐鑫 Provisioning App，源码零命中 `wifi_prov_mgr`；现存仍是自建 BLE 配网 + 自建软键盘 UI | 全仓检索；`nest_wifi_ui.c` 自建软键盘 | §4.1、T18-26、H5-a、H5-b | **高**（已冻结定义的实现缺口） | 待办 D13 / 建议新增 T06 |
| **C21** | `app_main.c` 每 5 s 直接调用 `nest_ble_central_start_scan()`（L4→L0） | `app_main.c:667` | §11.2 | 低 | T01（`nest_pair` 收口扫描触发） |
| **C23** | **Wi-Fi 图标点击无条件启动配网 UI**：TIME 页 TAP 命中图标后直接 `nest_wifi_ui_open()`，**没有任何状态判断** ⇒ 已连接时点击也会开配网界面，直接违反 T18 第 27 条（已连接时点击只显示状态、不启动重新配网）；配网中点击会重复开一次 | `main/app_main.c:480-485`（`if (nest_ui_control_at(...) == NEST_UI_CONTROL_WIFI_CONFIG) { nest_wifi_ui_open(); }`，无前置状态分支） | T18 第 27 条、§4.2 TAP（2026-10-05 增补的三分支） | **高**（已冻结条款的现存实现缺口，与 C20 同类） | **T07**（改走 `nest_radio_coex_on_icon_tap()`，TD §2.3 / V-64） |
| **C22** | **Wi-Fi 图标「配网中」的配色代码与手册冲突**：代码 `NEST_UI_WIFI_PROVISIONING` 注释为 `grey + 0.5 Hz breathe`，手册 H5-a / 语义色表要求**琥珀 `0xFF8C2B` 持续指示**。按事实源优先级（手册 3 > 代码 6）⇒ **代码是缺陷**。另：`nest_ui_wifi_state_t` 缺「已配网但当前未关联」态（2026-10-05 裁定新增 `NEST_UI_WIFI_PROVISIONED_OFFLINE`） | `main/nest_ui.h:20-25`；`main/nest_ui.c:305`；映射点 `main/app_main.c:795` | §19.2 H5-a、§10.8 语义色表、T18 第 36 条 | 中（配色）+ 高（缺第四态，阻塞 T07 的图标语义） | **配色随 T06**（与 C20 同源）；**第四态随 T07**（TD §2.3） |

---

## 附录 B · 现有可复用资产清单（已核实存在且已通过测试）

| 资产 | 层 | 现状 | 本文用法 |
|---|---|---|---|
| `nest_beat.c/.h` | L2（纯算法，无 ESP-IDF/LVGL） | 宿主测试 **63 checks / 0 fail** | 直接复用，不改字段 |
| `nest_beat_synth.c/.h` | L2（纯 C，同源 PRNG） | 宿主测试 **68 checks / 0 fail** | T03 的合成注入源（不需要真机麦克风） |
| `nest_season.c/.h` + 生成表 | L2（纯算法） | 已通过 `scripts/test_nest_season.c` | NATURE 不变 |
| `nest_response.h` | L1 | 字段与 §9.2 一致 | 保持不变，只加权重使用约定 |
| `nest_page_manager.c` | L4 | 已持有 world 列表与 `transition_context_t` 所有权 | 保留，改 N5 + 对接转场引擎 |
| `nest_world_nature.c` | L3 | 进/出页由 `nest_ui_set_page` 统一管理 | 作为 L3 世界的正确范例照抄结构 |
| `nest_effect.c` / `nest_radio.c` / `nest_espnow.c` / `nest_ble_central.c` | L2 / L0 | BLE 回调无 LVGL 调用（已 grep 验证 R2） | 在既有边界上做加法 |
| `nest_i2c.c` | L0 | 已把总线从 `nest_lcd` 里拆出 | IMU 直接接入该总线即可 |
| `scripts/check_font_coverage.py` 等 | — | 字库覆盖闭环 | 不受影响 |

---

*（完）*
