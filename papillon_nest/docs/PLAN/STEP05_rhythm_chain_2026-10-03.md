# STEP 05 — RHYTHM 全链路梳理与专项硬件核验方案（2026-10-03）

> 作者：高见远（架构师）
> 依据：`docs/FINAL/PAPILLON_Nest_V2.0_产品开发手册_定版_v2.md`（V2.0-FROZEN）§8 / §8.2 / §8.3 /
> §8.4 / §8.5 / §8.6 / §8.7 / §8.8 / §8.9 / §9.6 / §9.7 / §11.1 / §12 / §13 / §14 / §19.2 /
> §20 / §21 / §23
> 性质：**交付物 A（链路梳理 + 核验方案）+ 交付物 B（批次化实现步骤）**。
> - 交付物 A = §0–§6、§8–§10（2026-10-03 首轮完成）
> - 交付物 B = **§七**（2026-10-03 二轮补齐：PM 的 `STEP05_rhythm_prd_increment_2026-10-03.md`
>   定稿 550 行、Q1–Q12 全部定案、分期 T0/T1/T2 与 S0–S3 已给出 ⇒ 占位解除，T01–T05 已可执行）
> 纪律：每一条事实断言都带 `文件:行号`。未证实的一律标「待确认」。

---

## 0. 范围、方法与三处订正

### 0.1 三份事实源（优先级从高到低，沿用 `AGENTS.md` §1）

| # | 事实源 | 本文怎么用 |
|---|---|---|
| 1 | 实测 / 真机 | **STEP 05 的唯一裁决者**。第五节的核验方案就是为它服务的 |
| 2 | `docs/FINAL/…手册_定版_v2.md` | 产品语义与分层边界的**唯一依据**（§9 冲突登记见下） |
| 3 | 当前代码 + `sdkconfig.defaults` | 现状证据；与手册冲突时**记录矛盾 + 给修正建议**（§九） |

### 0.2 对上游给定结论的订正（我独立复核后的结果，非照抄）

> 这几条会改变后续实现步骤的写法，请主理人先看这里。
>
> **第二轮补充（主理人 2026-10-03 主动撤回一条后追加，见 §2.1 与 §4.2.1）**：
> - **C4｜「U7/U11 是 MEMS 麦克风」已由主理人撤回**，降回「待确认」。`README.md:30` 记载 U7/U11 是**麦克风偏置 LDO**，与之一直接冲突。
>   **两说都不采信**，只保留三条客观事实，裁决走电学判定。详见 **§2.1**。
> - **C5｜IO47 方向不是「Fatal bug」，是「待实测」**，且项目内部**三份材料给了三个答案**（`README.md:96` / `AGENTS.md:133` / 2026-10-02 MEMORY 已作废）。
>   这是**独立于 H1、且比 H1 更前置**的新发现。详见 **§4.2.1**。
> - **C6｜核验第一步改为「先验 0x18（ES8311）」** —— 零成本、不需要 SD 卡和逻辑分析仪，厂商文档已确认 ES8311 地址 0x18。详见 **§5.3 Step 0**。

| # | 上游结论 | 我的复核结果（含证据） | 影响 |
|---|---|---|---|
| **C1** | 「`nest_audio.c` 的 std config `.dout` 与 `.din` **都**配成了 IO47」 | ❌ 不对。**`.dout = GPIO_NUM_47`（`nest_audio.c:33`、`:415`），`.din = GPIO_NUM_39`（`nest_audio.c:39`、`:416`）**。且因为当前只创建 **TX 单通道**（`nest_audio.c:404` 传 `&tx_chan, NULL`），IDF 对 TX handle 的 `.din` **完全不处理**（`i2s_std.c:188-195`：TX 分支只 set `dout`）——所以 **IO39 目前并未被 I2S 驱动占用** | 不是"方向冲突"而是"**配置错误但无实际副作用**"。修复动作是"把 `.din` 改成 IO47 + 新增 MIC_SD 的 GPIO 控制"，而不是"抢回一个被占用的脚" |
| **C2** | 「`nest_world_rhythm_response()` **也无调用方**」 | ❌ 不准确。它有调用方：`nest_world_rhythm.c:451`（`push_response()` 内，由 `tick_cb` 在 `:463` 调用）与 `:655`（`release_and_leave()` 内）。**真正的断链点是 `nest_world_rhythm_set_frame()`（`:630`）零调用方** → `s_have_consumed` 恒 false → `response()` 在 `:475` 直接 `return false` → 每 40 ms 空转一次、**永远不产出响应** | 因果要写对：**不是"没人调 response"，而是"上游没有帧，response 永远返回 false"**。修的是 `set_frame` 的调用方，不是 `response` |
| **C3** | 「I2C MAIN 挂 TCA9554 0x20 / PCF85063 / ES8311 0x18，**ES7210 也在这一条**」 | ✅ 成立，补两条：① `README.md:208` 与 DesignSpec §0.4b 都把 ES7210 明确列在 I2C0 上；② 地址约定有 **7-bit / 8-bit 陷阱**——ES7210 默认（AD0=AD1=GND）**7-bit = 0x40**（Korvo 原理图、Linux DTS `codec@40`、pschatzmann 驱动 `ES7210_AD1_AD0_00 >> 1` 三处一致），8-bit 形式是 0x80。`H1_H2_硬件门禁结论_2026-09-19.md:21` 写的"0x40 / 0x41"是**另一种表述**，易被误读成 7-bit 0x40/0x41 | 核验方案第一步**必须全总线扫描**（`i2c_master_probe`），不要只 probe 两个猜的地址 |

### 0.3 本文的证据规范

- 代码证据一律 `main/xxx.c:行号` 或 `main/xxx.h:行号`。
- IDF 内部行为证据一律 `$IDF/components/esp_driver_i2s/xxx.c:行号`（本机 IDF = `~/.espressif/v6.0.2/esp-idf`）。
- 外部器件（ES7210 寄存器/地址）标注来源与置信度；拿不到一手 datasheet 的标「待确认」。
- **引用核实纪律**（PM 在 PRD §6.2 新建，我沿用）：**任何引用写入前必须先 grep 验证其存在**。本轮已出现一条不存在的引用（「§0.4 Twinkle Budget」），
  这类东西极易在传递中变形。本文所有 `文件:行号` 与手册 § 号**均在写入前 grep 过**；本轮追加复核的手册引用：
  **§5.2**（250-264 行，确有「0 \| 空宇宙 / 微弱星尘 \| 等待生命」）与 **§5.4**（273-288 行，确有「01–09 是系统身份，不是默认 UI 信息」）。

### 0.4 本轮从 PM 处接收并已并入的修正

| # | PM 的修正 | 我的处置 |
|---|---|---|
| **P-1** | R4 / **R-8**：25 Hz energy 更新率 vs wing 最大 flash 率，无据可查 | 已登记 R-8（**不阻塞开工**），并补 §4.6.1：**用 MUSIC 既有 12.5 Hz 基线把问题缩小为"2 倍关系"**（§8.1） |
| **P-2** | `nest_effect.c:134` 是门禁、**`:140` 才是下发** | 已核实（`:134` = `if (!nest_radio_broadcast_ready())`；`:140` = `return nest_radio_broadcast_music_energy(...)`）。本文原即按此口径，已在 §4.9 显式列出统一口径 |
| **P-3** | **`0x13` / `0x14` 已占用**（PLANET_SATURN / URANUS） | 已核实（`nest_papillon_protocol.h:56-57`）。已在 §4.8 给出**真正空闲的号段 `0x17`–`0x1c`** |
| **P-4** | Q10 = 不改容量；第 4–9 slot 恒未连接**不是 bug** | 已登记 **A17**：STEP 05 不排第 4–9 只的验收用例，只登记 |
| **P-5** | Q11 = 不扩协议；`group_sync` 不做近似/占位 | 已登记 **A18**；并记 PM 的理由："先后呼应"在 `nest_world_rhythm.c:534-546` 的 per-slot settle 里已有表达，先验证现有手段 |

---

## 一、全链路图（声波 → 蝴蝶 LED）

链路骨架沿用主理人给的，我补全了**控制支路（I2C / MIC_SD）**、**分层泳道**与**三条断裂标记**。

```mermaid
flowchart TB
    subgraph HW["硬件 · 板级（原理图）"]
        S1["声波"]
        S2["MEMS 麦克风 ×4<br/>本体是否贴装【待确认 · K-14】"]
        S3["ES7210 U12 · 4ch ADC + AEC<br/>I2C 7-bit 0x40【待确认】"]
        S4["net IO47<br/>ES7210 SDOUT1 与 ES8311 CDATA 共线"]
        S5["MIC_SD 控制线 = IO39<br/>有效电平【待确认】"]
        S1 --> S2 --> S3
        S3 -->|"SDOUT1 / TDMOUT · pin11"| S4
        S3 -.->|"使能"| S5
    end

    subgraph L0["L0 HAL"]
        N0A["nest_audio.c<br/>I2S TX 已有 · RX 缺失"]
        N0B["nest_i2c.c<br/>MAIN = I2C_NUM_0<br/>SDA11 / SCL10"]
        N0C["MIC_SD GPIO 控制<br/>当前不存在"]
    end

    subgraph L1["L1 DOMAIN"]
        N1A["nest_response.h<br/>butterfly_response_t"]
        N1B["nest_device_store<br/>蝴蝶快照"]
    end

    subgraph L2["L2 SERVICE"]
        N2A["nest_audio_source<br/>音源仲裁器 · SD XOR MIC"]
        N2B["nest_beat<br/>§14 十级流水线<br/>算法已就绪"]
        N2C["nest_effect<br/>语义 → 协议 + 节流"]
        N2D["nest_radio<br/>传输统一出口"]
    end

    subgraph L3["L3 UI / WORLD"]
        N3A["nest_world_rhythm<br/>§8.6 五状态机"]
    end

    subgraph L4["L4 APP"]
        N4A["app_main · 策略唯一持有者"]
        N4B["nest_page_manager"]
    end

    subgraph TX["传输（L0/L2 之间）"]
        T1["BLE 单播 · 1 只蝶"]
        T2["ESP-NOW 广播 · 2-9 只蝶"]
    end

    W1["电子蝴蝶 · 24 LED"]

    S4 -->|"I2S RX<br/>MCLK IO2 / BCK IO48 / WS IO38"| N0A
    S5 --> N0C
    N0B -->|"ES7210 寄存器配置<br/>【断链 ①】"| S3
    N0A -->|"PCM 帧"| N2B
    N2A -->|"open/close 授权"| N0A
    N2B -->|"nest_beat_frame_t<br/>§8.3"| N3A
    N3A -->|"butterfly_response_t"| N2C
    N1A -.->|"契约类型"| N3A
    N1B -->|"蝴蝶数量"| N3A
    N2C --> N2D
    N2D --> T1
    N2D --> T2
    T1 --> W1
    T2 --> W1
    N4B -->|"enter / exit"| N3A
    N4A -->|"hold / disturb / exit_request"| N3A
    N4A -->|"request AUDIO_SD"| N2A

    NX1["🔴 断链 ①<br/>无 ES7210 驱动<br/>无 I2S RX 通道"]
    NX2["🔴 断链 ②<br/>set_frame 零调用方"]
    NX3["🟠 断链 ③<br/>RHYTHM 分支只有广播<br/>单蝶 BLE 路径缺失"]

    NX1 -.-> N0A
    NX2 -.-> N3A
    NX3 -.-> N2C

    style NX1 fill:#5c1f1f,stroke:#ff6b6b,color:#ffeaea
    style NX2 fill:#5c1f1f,stroke:#ff6b6b,color:#ffeaea
    style NX3 fill:#5c4a1f,stroke:#ffb454,color:#fff4e0
```

**读图要点**

1. **控制支路（I2C）与数据支路（I2S）是两条独立的线**。ES7210 不出声 ≠ 不在线：先在 I2C 上找到它，才有资格谈 I2S。
2. **MIC_SD（IO39）不在数据通路里**，它是麦克风阵列的使能脚。它错了，I2S 会稳定地读出**恒定零**——这正是"焊了但 codec 没配好"与"麦克风没焊"最容易混淆的地方。
3. **世界层（L3）不碰传输**（手册 §11.2 明令禁止 `nest_world_rhythm → 直接操作 I2S`；§15 明令禁止页面直接 `esp_now_send()` / `ble_gatt_write()`）。当前代码**符合**这条红线，见 §4.7 自检。

---

## 二、逐跳状态表

状态图例：**✅ 已实现** ／ **🟡 部分** ／ **🔴 缺失** ／ **⚪ 不属于本次范围**

| # | 跳 | 层 | 状态 | 文件:行号 证据 | 职责边界（谁负责什么，到哪为止） |
|---|---|---|---|---|---|
| 1 | 声波 → MEMS 麦克风 | 硬件 | ⚪**待确认（两说并存，都不采信）** | 见 **§2.1 专章**。客观事实只有三条；U7/U11 究竟是 mic 还是 LDO **存在直接冲突** | 硬件。**原理图答不了**，只能实测（核验 Step 4/5） |
| 2 | 麦克风 → ES7210（4 路差分 `ADC_MICx_P/N`） | 硬件 | 🟡**网络已绘·终端器件未知** | DesignSpec §0.4b 表；`README.md:86`；`README.md:30` | 网络在原理图上是画出来的，**但终端器件（mic 本体）无位号** |
| 3 | ES7210 → net IO47 | 硬件 | ⚠️**方向待实测（三方材料互相打架）** | 见 **§4.2.1 专章**：`README.md:96` / `AGENTS.md:133` / 2026-10-02 MEMORY 三说 | **最高优先门禁**。软件先按分时半双工准备，见 §4.3 |
| 4 | **I2C 上配置 ES7210** | L0 | 🔴**缺失** | `grep -rn ES7210 main/*.c main/*.h` 全仓**仅 4 处命中且全是注释**：`nest_audio.h:19`、`nest_audio_source.h:22`、`nest_beat.h:31/81` —— **零行代码**。I2C 侧只有 ES8311（`nest_audio.c:44` `0x18`） | `nest_audio.c` 或新增 `nest_es7210.c`：**只能经 `nest_i2c`**（AGENTS §2.3，禁 include `nest_lcd.h`） |
| 5 | **MIC_SD = IO39 使能** | L0 | 🔴**缺失** | `nest_audio.c:34-38` 只留了中文警告注释；`:39` 把 IO39 当成 `.din`；全仓无 `MIC_SD` 的 GPIO 输出配置 | 新增 GPIO 输出。**有效电平待确认**（核验 Step 3） |
| 6 | **I2S RX 通道** | L0 | 🔴**缺失** | `nest_audio.h:12-19`「M1 scope: DAC playback only (ES7210 record path not wired)」；`nest_audio.c:404` `i2s_new_channel(&cfg, &tx_chan, NULL)` → **RX handle 传 NULL** | `nest_audio` 私有。不得被上层直接摸到 |
| 7 | **采样任务（I2S read → PCM）** | L2 | 🔴**缺失** | 全仓无 I2S read 调用；`nest_player.c:33-36` 的 `music_sync_task`（80 ms／核 0／prio 3）**是 MUSIC 专用，明确不得复用**（T10 文档 §6 第 4 条） | 新建常驻任务。**不得挂在 `music_sync_task` 上**（改 UI 驱动会导致切页停律动 = 回归） |
| 8 | PCM → `nest_beat_push_pcm()` | L2 | 🟡**算法就绪·零调用方** | 定义 `nest_beat.c:484`，声明 `nest_beat.h:160`；**固件内零调用方**（仅 `scripts/test_nest_beat.c:137/413/475/505/520/555`） | 单写者。只能由一个任务调（见 `nest_beat.h:46-52`） |
| 9 | §14 十级流水线 | L2 | ✅ 已实现 | `nest_beat.c`：`stage_energy()` `:172-201`、噪声底 `:207-216`、平滑 `:217-223`、onset `:224-280`、间隔/BPM/置信度/相位 `:282-363`、出帧 `emit_frame()` `:365-408` | 纯算法，无 ESP-IDF 依赖。**参数未冻结**（T10 §5） |
| 10 | `nest_beat_frame_t`（§8.3） | L2 | ✅ 已冻结 | `nest_beat.h:67-75`，字段名/类型与手册逐字一致 | 冻结，不得增删字段 |
| 11 | **帧 → 世界** | L2→L3 | 🔴**断链** | `nest_world_rhythm_set_frame()` 定义 `nest_world_rhythm.c:630`、**全仓零调用方**（`grep` 仅定义 + 注释命中） | 唯一合法入口；生产者侧可跨任务调用（`nest_world_rhythm.h:50-53` 明确允许） |
| 12 | §8.6 五状态机 | L3 | ✅ 已实现 | 枚举 `nest_world_rhythm.h:70-76`；迁移 `nest_world_rhythm.c:315-357`；日志 `:288` | 状态只上日志，**不上屏**（`nest_world_rhythm.c:51-54` 引 §5.4） |
| 13 | 世界 → `butterfly_response_t` | L3→L1 | ✅ 已实现（但恒不产出） | `nest_world_rhythm.c:470-510`；`:475` `if (!s_have_consumed) return false` | 世界只产语义，**不碰传输** |
| 14 | 世界 → `nest_effect_apply_response()` | L3→L2 | 🟡**调用方存在·恒返回 false** | 调用 `nest_world_rhythm.c:454`（`push_response()`，由 `tick_cb` `:463` 每 40 ms 调）与 `:657`（退出时 release） | 见订正 C2 |
| 15 | `nest_effect` RHYTHM 分支 | L2 | 🟡**部分** | `nest_effect.c:132-141`；`:134` 只查 `nest_radio_broadcast_ready()`；`:140` 只发 `nest_radio_broadcast_music_energy()` | 缺：① **单蝶 BLE 单播路径**（手册 §8.4）；② **进入宣告**（MUSIC 分支 `:188-192` 有，RHYTHM 无）；③ **节流**（NATURE 有 `:19-20`，RHYTHM 无） |
| 16 | `nest_radio` → 传输 | L2→L0 | ✅ 已有（RHYTHM 只用一半） | `nest_radio.c:52-55` `nest_radio_broadcast_music_energy()`；单蝶路径 `nest_radio.c:23-45` 存在但 RHYTHM 不用 | 传输统一出口 |
| 17 | ESP-NOW 广播 | L0 | ✅ 已有 | `nest_espnow.c:164-192`；`:187` **直接 `esp_now_send()`（绕过 burst 队列）** | ⚠️ 该调用在 RHYTHM 路径上**会跑在 LVGL 锁内**，见 §8 R-3 |
| 18 | BLE 单播（1 只蝶） | L0 | ✅ 已有（RHYTHM 未用） | `nest_ble_central.c`；`nest_radio.c:28/36/44` | §8.4 要求的 1 蝶路径 |
| 19 | 蝴蝶 LED | 固件外 | ⚪ | `../papillon-wing` | 协议债务 G15：`breath/flow/spread/group_sync` 无字段（AGENTS §8.5） |
| 20 | HOLD 3 s 退出（§8.8） | L4+L3 | 🟡**部分** | `app_main.c:264/294/298` → `hold_begin/hold_end/hold`；`app_main.c:701` `take_exit_request()` → 切 MUSIC；`nest_world_rhythm.c:650-661` release | 缺：**MIC OFF / Beat OFF 无代码**（MIC 从未 ON，`nest_beat_reset()` 零调用方） |
| 21 | TAP（§8.7） | L4+L3 | ✅ 已接线 | `app_main.c:427` → `disturb()`；`nest_world_rhythm.c:585-596` | 打断共振并重新聚焦，**不发设备命令**（符合 §8.7） |
| 22 | 页面 enter/exit | L3+L4 | ✅ 已接线 | `nest_ui.c:982` `create()`、`:1680` `exit()`、`:1694` `enter()` | 已接线，勿重复设计 |

### 2.1 🔴 MEMS 麦克风本体：**两说并存，都不采信为结论**

> 主理人已**主动撤回**其 2026-10-02 的「U7/U11 是 MEMS 麦克风」结论，理由是其判定方法（对厂商 PDF 做 FlateDecode 流抽取 + 正则 `VDD1GND12GND23OUT4U(\d+)` 匹配）
> 作用在**每字符独立成串的失序文本流**上——同一方法也能把 U4.36（ESP32 主芯片）与 U9.6（ES8311）命中为「麦克风通道相关」，故该方法对其余结论同样不可信。
> 按项目纪律「**记录矛盾 + 给修正建议，不要静默选一个**」，此处两说并列。

> **2026-10-03 第二轮更新（README 已改动，未提交）**：`README.md:30` 已被 PM 改写为「模拟 MEMS 麦克风 U7/U11，4 脚 VDD/GND/GND/OUT，由 U12 pin24 `MICBIAS12` 偏置供电，U11→MIC1、U7→MIC2」；
> 新增 `:31`「⚠️ 旧记载更正」行保存旧说（偏置 LDO）并给出 net 成员 `U12.pin24` + `U7.pin1` + `U11.pin1`。
> **但位号身份仍按 DISPUTED 处理**（两说共存于相邻两行），PM 已登记为 R3。本节的处置不变。

| 假说 | 内容 | 来源 | 处置 |
|---|---|---|---|
| **H-A** | U7/U11 = **模拟 MEMS 麦克风**（4 脚 VDD/GND/GND/OUT 是经典模拟麦封装；由 ES7210 的 MICBIAS12 供电，**是受偏置方**） | 主理人正则读取 + `README.md:30`（现版本）+ net 成员 `U12.pin24`/`U7.pin1`/`U11.pin1` | ⚠️ **倾向，但仍不采信为结论** |
| **H-B** | U7/U11 = **麦克风偏置 LDO**（**产生** `ADC_MICBIAS12`） | `README.md:31`「旧记载更正」行保存的旧说（原 `:30`） | ⚠️ **仍不采信为结论** |

> ⚠️ **一处逻辑提醒（我复核 net 成员证据后的判断）**：新给的 net 成员 `ADC_MICBIAS12 = U12.pin24 + U7.pin1 + U11.pin1` **对两种假说都有预言**——
> 若是麦（受偏置方），pin1(VDD) 在偏置网络上；若是 LDO（产生方），其输出脚也在同一网络上。**所以"pin1 在 MICBIAS 网络上"不构成判别依据。**

**可以引用的客观事实（只有这三条，全部有据可查）**

1. 板上存在 **4 路差分模拟麦输入网络**：`ADC_MIC1_P/N`、`ADC_MIC2_P/N`、`ADC_MIC3_P/N`、`MIC4P/N`（DesignSpec §0.4b；`README.md:86`）
2. 板上存在**麦克风偏置网络** `MICBIAS12` / `MICBIAS34` / `ADC_MICBIAS12`（同上）
3. 板上存在 **`MIC0SD`（IO39）控制网络**（`README.md:97`；DesignSpec `NLIO39 NLMIC0SD`），以及 **U7、U11 两个 4 脚器件**（脚位 VDD/GND/GND/OUT）

**一条仍然成立的客观事实**：厂商硬件接口文档**通篇无 `MK*` 位号**（主理人复核后仍成立，DesignSpec K-14 亦如此记载）。

> ⚠️ 无论 H-A / H-B 谁赢，都有一个共同工程要点：ES7210 的 `MICBIAS12/34` 寄存器（`0x41`/`0x42`）**必须开**，
> 且偏置没起来与 mic 没焊在波形上长得一模一样（都是恒定零）——核验时**两处都要查**。

**裁决路径（两条，按性价比排序）**

1. **电学判定（决定性，我推荐加强版）**：PM 的 R3 量 `U7.pin1 ↔ U12.pin24` 只能证明 pin1 在偏置网络上，**不具判别力**（见上方逻辑提醒）。
   **决定性的一量是：量 `U7/U11 的 pin4(OUT)` ↔ `U12 的 MIC1P/N(pin16/15) 或 MIC2P/N(pin19/20)` 是否导通。**
   - 导通 → **麦克风**（麦的输出脚接 ADC 模拟输入脚；LDO 的输出绝不会这样接）
   - 不导通 → **LDO**
   三分钟，万用表通断档，无需上电。
2. **波形判定（最终，无论如何都要做）**：核验 Step 4/5 录静音 + 拍手波形。
   ⚠️ **即便 (1) 判定为麦克风，"原理图有位号" ≠ "实物已贴装"** —— 这条 PM 已强调，我完全同意并记为硬约束。

**裁决路径（补充）**：不要再去抠原理图文本，性价比极低。上面两条都是电学/波形判定。这是唯一能把
「mic 没焊」／「mic 焊了但 codec 没配好」／「mic 焊了但偏置没开」三种情况分开的手段（§5.3 Step 4 判定表）。

---

## 三、断链点清单（按重要性排序）

> 排序依据：**是否阻塞"证明板子能听见"**。前 2 条不过，后面全是空的。

### 🔴 B1 — ES7210 完全没有驱动，I2S RX 通道不存在

| 项 | 内容 |
|---|---|
| **为什么断** | 手册 §21 STEP 05 的门禁原文就是「优先 ES7210 → I2S → ESP32-S3，**没有这一步，不进入 RHYTHM Coding**」。`nest_audio` 从 M1 起就只做 DAC 播放（`nest_audio.h:19`），`i2s_new_channel()` 第二个参数直接传 NULL（`nest_audio.c:404`），RX handle 从未创建 |
| **要动哪些文件** | `main/nest_audio.c`（RX 通道 + `NEST_AUDIO_I2S_DIN` 改 IO47 + 删掉 `.din=IO39`）、**新增** `main/nest_es7210.c/.h`（L0，ES7210 寄存器序列，只经 `nest_i2c`）、`main/CMakeLists.txt`（SRCS 加一项）、`main/nest_audio.h`（补 `nest_audio_start_capture()` / `read` / `stop_capture()` 三件套） |
| **是否受未冻结项阻塞** | **受 H1 阻塞**（H1_H2 门禁文档 §4：T10 仍 ⛔）。但注意：H1 的**文档级结论已经拿到**（IO47），剩下的是"方向冲突"的实测裁定——**而核验方案 Step 4 本身就是这个裁定动作**。所以 B1 与 STEP 05 是同一件事，不是先后的两件事 |
| **附加硬约束** | 见 §4.3：**TX/RX 必须是同一个 I2S port 的两个 handle**（板子只有一组 MCLK/BCK/WS 网络） |

### 🔴 B2 — `nest_world_rhythm_set_frame()` 零调用方，整条下游管线空转

| 项 | 内容 |
|---|---|
| **为什么断** | `nest_world_rhythm.c:630` 定义了帧注入口，**全仓零调用方**（`grep` 结果：仅定义 + 两处注释）。于是 `s_have_frame` 恒 false → `consume_frame()` `:307` 直接 return → `s_have_consumed` 恒 false → `nest_world_rhythm_response()` `:475` 直接 return false → `push_response()` `:451` 每 40 ms 空转一次，**蝴蝶永远收不到任何东西** |
| **连带后果** | §8.6 状态机永远停在 LISTENING（`nest_world_rhythm.c:327-334` 的晋升条件全部依赖 `s_frame`，而 `s_frame` 永远没被填过） |
| **要动哪些文件** | **新增** `main/nest_beat_capture.c/.h`（L2 采样任务：I2S read → `nest_beat_push_pcm` → `nest_beat_pop` → `nest_world_rhythm_set_frame`）、`main/nest_audio_source.h`（拆 `NEST_AUDIO_SOURCE_REQUEST` 的 `sizeof(char[-1])` 守卫，`:74-78`）、`main/app_main.c`（进入 RHYTHM 时 request MIC / 离开时 request OFF；现在只有 MUSIC 的 SD 请求，`:688-693`） |
| **是否受未冻结项阻塞** | 受 **H1** 阻塞（等 B1）。**不受 H3/H4 阻塞**——帧注入与世界渲染是两件事，H4 只影响能量→视觉的映射参数 |

### 🟠 B3 — RHYTHM 分支只有"多蝶广播"，§8.4 的单蝶 BLE 路径缺失

| 项 | 内容 |
|---|---|
| **为什么断** | `nest_effect.c:134` 的就绪判据是 `nest_radio_broadcast_ready()`（= ESP-NOW 就绪，`nest_radio.c:7-10`），`:140` 只发 `nest_radio_broadcast_music_energy()`。手册 §8.4 明确「**1 只 Butterfly → BLE Unicast**」。当前若只有 1 只蝶（或 ESP-NOW 未起），RHYTHM 响应**永远返回 `ESP_ERR_INVALID_STATE`** |
| **佐证** | 世界算出来的 `group_mode`（`nest_world_rhythm.c:484-485`：`count<=1 → SOLO`）在 `nest_effect` 里**根本没被读**——`apply_rhythm_response()` 完全不看 `response->group_mode` |
| **要动哪些文件** | `main/nest_effect.c`（RHYTHM 分支按 `group_mode` 分流：SOLO → `nest_radio_send_current_*`，SWARM → broadcast） |
| **是否受未冻结项阻塞** | **不受阻塞**，可独立修。属于既有代码的一致性缺陷 |

### 🟠 B4 — RHYTHM 没有"进入宣告"，蝴蝶可能停在错误信道

| 项 | 内容 |
|---|---|
| **为什么断** | `nest_espnow.c:182-187` 的注释写得很清楚：energy 是**单帧直发**，蝴蝶要「**parked after the MUSIC_MODE burst**」才收得到。MUSIC 分支在 `nest_effect.c:188-192` 进入时先发一次 `MUSIC_MODE` 走 burst 队列（18×110 ms）；**RHYTHM 分支从头到尾没有这个宣告**，只发单帧 energy |
| **后果** | 蝴蝶在信道间跳扫（约 2 s 一轮，`nest_espnow.c:17-24`），单帧 energy 大概率落在错误信道 → **真机上表现为"偶尔动一下"，最难排查** |
| **要动哪些文件** | `main/nest_effect.c`（RHYTHM 首次进入时发一次 `NEST_PAPILLON_CMD_MUSIC_MODE` burst）、`main/nest_effect.h`（如需新增 API） |
| **推荐默认值** | **复用 `MUSIC_MODE`**（`nest_effect.c:199` 已有 `nest_effect_apply_music_active()`）。等协议扩展出 RHYTHM 专有命令再替换——不要现在新增命令字节（AGENTS §8：改命令字节要同步 `../papillon-wing`） |

### 🟡 B5 — §8.8 的「MIC OFF / Beat OFF」没有代码

| 项 | 内容 |
|---|---|
| **为什么断** | §8.8 HOLD 3 s 要求：`MIC OFF → Beat OFF → Rhythm Radio OFF → AUDIO_SD restore → Music resume`。现状：`release_and_leave()`（`nest_world_rhythm.c:650-661`）只做了 state=EXIT + release 响应 + 置标志位；`app_main.c:701-705` 切页到 MUSIC，`:689` 请求 SD。**MIC 从未 ON，所以"OFF"无从谈起；`nest_beat_reset()`（`nest_beat.c:495`）全仓零固件调用方** |
| **连带** | **离开 RHYTHM 的另外两条路（左右滑、点页点）更完全没有 MIC 释放**。滑走之后采样任务会一直在跑 |
| **要动哪些文件** | 新增的采样任务模块提供 `start()/stop()`；`nest_world_rhythm_exit()`（`nest_world_rhythm.c:567`）或 `nest_ui.c:1680` 的 exit 路径调用 `nest_beat_reset()` + 停采样；`app_main.c` 的页面边缘逻辑补 RHYTHM→非 MUSIC 时的 `request(OFF)` |
| **是否受未冻结项阻塞** | 受 B1/B2 阻塞（得先有东西可关） |

### 🟡 B6 — 9 蝶位 vs 设备表容量 3 不匹配

| 项 | 内容 |
|---|---|
| **为什么断** | `nest_world_rhythm.c:534-546` 建 **9 个**白蝶 slot（`NEST_RHYTHM_NUMBER_MAX 9`，`nest_world_rhythm.h:79`）；但 `count_butterflies()`（`:260-271`）循环上界是 `CONFIG_PAPILLON_NEST_MAX_DEVICES`，而 `Kconfig.projbuild:5` 默认 **3**、range **1–6** |
| **后果** | 终态下最多只能点亮 3 只（Kconfig 改到 6 也只有 6 只），**剩下 6 个蝶位永远熄灭**；slot 与设备编号的映射关系也未定义（§8.5 编号 01–09 属于"RHYTHM 的连接管理状态"，尚未落地，AGENTS §8.3 亦记「ESP-NOW 还没有按蝶寻址与编号」） |
| **要动哪些文件** | `main/Kconfig.projbuild`（`range 1 6` → `1 9`，default 暂留 3 待 9 蝶联调）、`main/nest_device_store.h`（容量终点 9，AGENTS §8.1）、`main/nest_espnow.c`（按蝶寻址，G15 债务的一部分） |
| **推荐默认值** | **本批不动**。STEP 05 只核验"能听见"，编号与 9 蝶容量属 H3/§8.5 未冻结项，等 B1/B2 站稳再排 |

### ⚪ B7 — HOLD 5 s 结束仪式（§8.8）未实现 —— **本批不做**

`nest_world_rhythm.c:606-610` 的注释已说明：手册 §8.8 明写「**本流程具体动画时序尚未进入 UI 参数冻结**」，所以刻意不实现。**属于正确决策，不要"顺手补上"**。

---

## 四、依赖与约束

### 4.1 音源仲裁与所有权

| 约束 | 出处 | 现状代码位置 |
|---|---|---|
| **AUDIO_SD XOR AUDIO_MIC**，永不并存 | 手册 §12.4、§23「SD 与 MIC 不同时工作」 | `nest_audio_source.h:24-27`；单一 `s_owner`（`nest_audio_source.c:40`） |
| **只有仲裁器能调 `nest_audio_*`** | AGENTS §2.4 | `nest_audio_source.c:10` 是**唯一** include `nest_audio.h` 的 `.c`；`nest_player.c` 不 include（绕过即编译失败） |
| **请求 MIC = 编译期错误** | AGENTS §4.2；H1 未闭合不得拆 | `nest_audio_source.h:74-78` `sizeof(char[1 - 2*(mic)])`；运行时兜底 `nest_audio_source.c:152-155` |
| **切换必须两阶段：先 OFF 再 grant** | `nest_audio_source.c:59-66` 注释（跳过会留下旧 DMA 描述符） | `apply_request()` `:67-98` |
| **request 非阻塞**（约 40 ms 的 codec stop 不得落在调用者上） | `nest_audio_source.h:47-54` | 队列 `:157`；arbiter 任务 prio 5 / 核 0 / 栈 4 KB（`:24-26`） |

> **推论**：`NEST_AUDIO_SOURCE_REQUEST` 的守卫**在核验阶段也不能提前拆**。核验模块走**独立的一次性 I2S 通道**（不经过仲裁器），见 §5.6 —— 这样"证明能听见"与"接入仲裁"是两件可以分别验证的事。

### 4.2 引脚归属表（一处改动必须全表复核）

| 引脚 | 用途 | 当前代码 | 备注 |
|---|---|---|---|
| IO2 | I2S MCLK（256·fs） | `nest_audio.c:30` | **ES8311 与 ES7210 共用**，RX 不能另开一组时钟 |
| IO48 | I2S BCK | `nest_audio.c:31` | 共用 |
| IO38 | I2S LRCK / WS | `nest_audio.c:32` | 共用 |
| **IO47** | **I2S 数据：播放 DOUT `CDATA`(ES8311) ＋ 录音 DIN `SDOUT1`(ES7210)** | `nest_audio.c:33` 只当 `.dout` | **共线**，见 §4.3 |
| **IO39** | **`MIC_SD` 麦克风关断/使能** | `nest_audio.c:39` 被误写成 `.din`（TX handle 下**不生效**，见订正 C1） | **有效电平待确认** |
| IO15 | PA 使能（NS4150B） | `nest_audio.c:41` | active high，开前延时 40 ms（`:42`） |
| IO11 / IO10 | I2C MAIN SDA/SCL | `nest_i2c.c:12-13` | ES7210 在这条上（`README.md:208`） |

### 4.2.1 **⚠️ 新增发现：三个 concurrent source disagreement about IO47 direction（ceci dépasse recovers pinned pin assignment）**

> 这不是 H1 的重复，而是**比 H1 更前置的一层**：连「项目自己认为 IO47 是什么方向」这件事，三份材料给了三个答案。
> 措辞刻意**不用「Fatal bug」**——因为三份材料里没有一份拿到过示波器证据。状态：**待实测**。

**三方 pairwise conflict 表**

| # | 来源 | 原文 / 取值 | 方向主张 | 证据强度 |
|---|---|---|---|---|
| **S1** | `README.md:96` | `I2S_DIN \| GPIO47 \| 数据输入（codec/MIC→ESP32）` | **IO47 = 输入**（codec/MIC → ESP32） | 项目既有文档；与原理图网标 `NLI2S0DINNLIO47` 同名 |
| **S2** | `AGENTS.md:133`（§4.1 已确认表） | `I2S \| MCK=GPIO2，BCK=GPIO48，WS=GPIO38，**DOUT=GPIO47**，PA=GPIO15` | **IO47 = 输出**（ESP32 → codec） | 项目工程指引；且**固件照此实现**（`nest_audio.c:33` `.dout=GPIO_NUM_47`） |
| **S3** | 主理人 2026-10-02 MEMORY | `U9(ES8311) pin9 = CDATA` | 隐含 IO47 挂在 ES8311 的**控制/数据脚**上 | ❌ **已被主理人自认为错误**（记录时被 grep 位移坑过一次） |

**主理人 2026-10-03 的新读取（地基较硬，但同样出自失序文本流，故仍标待实测）**：
抽取文本的 net 成员归属表显示，`I2S0DIN` / `IO47` 这个网络上挂的是 **U9(ES8311) pin 9 = `DSDIN`**（播放数据输入），而**不是** ES8311 的 `ASDOUT`（pin 7）。
若这条成立 ⇒ IO47 是 **ESP32 → DAC** 方向 ⇒ 播放通路讲得通 ⇒ S2 正确、S1 的网标名 `I2S0DIN` 是**从 codec 侧命名**（网络终点是 ES8311 的 DIN 脚）。

**三方组合出的四种可能**（与 H1_H2 门禁文档 §2 的 (a)/(b)/(c) 同源，此处按新证据重排）：

| 可能 | 含义 | 对 RHYTHM 的后果 |
|---|---|---|
| **(a) S2 正确**（IO47 = 播放 DOUT） | 网标 `I2S0DIN` 是从 ES8311 侧命名 | ES7210 的 `SDOUT1` 走**另一条网络**（其标签至今未在原理图中找到）→ **H1 仍未闭合，录音可能根本没有硬件通路** |
| **(b) S1 正确**（IO47 = 录音 DIN） | 当前播放通路**根本没有数据输出** | M1 播放从未真机验证过，**可能一直是无声的**——这是比 RHYTHM 更严重的问题 |
| **(c) 同一条线分时复用** | 全双工不成立 | 见 §4.3：必须做分时半双工 |
| **(d) 网标/丝印与实际布线不一致** | 三份材料全错 | 只能靠示波器/逻辑分析仪裁定 |

**判定手段（按成本从低到高，前两步零硬件成本）**

1. **先验（零成本，推荐先做）**：I2C 探测 **0x18（ES8311）**——见核验 **Step 0**。ES8311 都不应答，后面全是空谈，而且这一步**不需要 SD 卡、不需要逻辑分析仪**。
2. **第二步（零额外硬件，需 SD 卡有音频文件）**：播一段 1 kHz 正弦 PCM，用**串口侧证**——播放时 `nest_audio_write()`（`:455-470`）若持续返回 `ESP_OK` 且 `bytes_written` 正常，说明 TX 通道活着；但这**不能证明 IO47 真的是 DOUT**（I2S 发送成功不等于 codec 收到）。要证明方向，仍需看波形。
3. **裁定（需示波器/逻辑分析仪）**：看 **IO47 相对 IO48(BCK)** 有无同步数据跳变；同时听喇叭是否出声 → 一次就能区分 (a)/(b)/(c)/(d)。

> **对本次排期的影响**：**Step 0 与 Step 1–2 现在就能跑，不需要等示波器**。
> 若 Step 1（I2C 扫 0x40/0x41）扫到 ES7210 但 Step 4 录音全零，且示波器证明 IO47 是 DOUT ⇒ 命中 (a) ⇒ **RHYTHM 需要硬件改板或飞线，属产品级决策**（交主理人）。

### 4.3 ⚠️ I2S 通道与"全双工"的硬约束（IDF v6.0.2 实证，**这是本次最容易踩的坑**）

| 事实 | 证据 | 后果 |
|---|---|---|
| 板子只有**一组** MCLK/BCK/WS 网络 | §4.2 | RX **不能**用另一个 I2S 控制器（S3 有 I2S0/I2S1，但没有第二组引脚）。**TX 与 RX 必须是同一个 port 的两个 handle**：`i2s_new_channel(&cfg, &tx, &rx)`（`i2s_common.h:136`） |
| TX/RX 组成 full-duplex 的前置条件是两份 `i2s_std_config_t` **逐字节相同**（含 `gpio_cfg`） | `$IDF/.../i2s_std.c:271-278`（`memcmp(another_handle->mode_info, &curr_cfg, sizeof(i2s_std_config_t)) == 0`） | 不能给 TX 配 `dout=47/din=-1`、给 RX 配 `dout=-1/din=47`。S3（HW_VERSION_2）上不匹配不报错，只是静默降级为 simplex（`i2s_std.c:293-296`） |
| **当 `dout == din` 时，IDF 走 loopback 分支**，把 out_sig 与 in_sig **同时挂到同一个 GPIO** | `$IDF/.../i2s_std.c:188-192` → `i2s_common.c:929-938`（`esp_rom_gpio_connect_out_signal` + `esp_rom_gpio_connect_in_signal`） | ⚠️ **若把 RX 配成 `dout=47/din=47`，RX 读到的是 ESP32 自己发出去的数据**。这是一个**完美假阳性**：串口上能看到"有数据"，但它不是麦克风的声音 |
| `i2s_channel_disable()` **不动 GPIO 矩阵** | `$IDF/.../i2s_common.c:1248-1276`（只停 DMA/时钟，无 gpio 操作） | 禁掉 TX 之后 IO47 可能仍被 ESP32 驱动 → 与 ES7210 的 SDOUT1 **电气争用** |
| `I2S_STD_CLK_DEFAULT_CONFIG(rate)` 的 `mclk_multiple` 是 **256** | `$IDF/.../i2s_std.h:216-222` | 与 ES8311 现有时钟表（`nest_audio.c:79-107`，MCLK=256fs）一致，RX 沿用即可 |

**两个候选接线方案（需拍板，我给出了推荐）**

| 方案 | 做法 | 优点 | 风险 | 我的推荐 |
|---|---|---|---|---|
| **A. 分时半双工（推荐）** | 仲裁器层：**MIC 时必先 `disable(TX)` 并释放 IO47 输出**（`gpio_reset_pin(47)` 或把 TX 的 dout 解绑），再 `enable(RX)` 读 IO47；SD 时反向。TX/RX 配置**不设 loopback**（`din` 只在 RX handle 上配，`dout` 只在 TX handle 上配，两边 gpio_cfg 保持一致以免触发 memcmp 降级） | ① 与手册 §12.4「SD XOR MIC」**天然契合**，本来就没有同时用的场景；② 规避 loopback 假阳性；③ 规避两个输出驱动同一 net 的电气争用 | 切换时多一点 GPIO 操作（一次性、在仲裁器任务上做，不在 LVGL 上下文） | ⭐ **推荐默认** |
| B. 真全双工 | TX/RX 同时 enable，靠 ES7210 的 SDOUT 三态位让出总线 | 代码路径短 | ① 必须先确认 ES7210 `MISC_CTL` 有三态位且上电默认为高阻；② 需逻辑分析仪确认 IO47 无争用；③ 一旦 loopback 生效，读出的是自己 | 不推荐作为默认。等 A 方案实测有问题再评估 |

### 4.4 任务 / 优先级 / CPU 亲和

现有常驻任务（实测自 `main/*.c`）：

| 任务 | prio | core | 栈 | 周期 | 出处 |
|---|---|---|---|---|---|
| `arbiter`（音源仲裁） | 5 | 0 | 4 KB | 队列驱动 | `nest_audio_source.c:24-26, 128-131` |
| `nest_player`（MP3 解码） | 4 | 1 | 6 KB | 流驱动 | `nest_player.c:30-32, 655-657` |
| `music_sync`（MUSIC 律动广播） | 3 | 0 | 4 KB | **80 ms** | `nest_player.c:33-36, 632, 666-667` |
| `nest_espnow`（burst） | 4 | 未钉 | 4 KB | 18×110 ms | `nest_espnow.c:99` |
| `lvgl` | 2 | 未钉 | 6 KB | 10 ms 刷新 | `nest_lcd.c:81-82, 594` |
| app_main | 1（main task 钉核 1） | 1 | — | 5 ms | `sdkconfig.defaults:40`、`app_main.c:714` |

**新增采样任务的推荐默认值**：

| 参数 | 推荐值 | 理由 |
|---|---|---|
| 名称 | `nest_beat_capture` | 与 `music_sync` 对仗，一眼看出不是它 |
| prio | **6** | 必须高于 arbiter(5)/decode(4)/espnow(4)/LVGL(2)，因为 DMA ring 溢出=丢样本且不可恢复；远低于 Wi-Fi/BT，不会抢无线 |
| core | **0** | 与 decode(1)、LVGL 错开；与 arbiter/music_sync 同核但优先级更高，不会互相饿死 |
| 栈 | **4 KB** | 参照 `music_sync` 4 KB（`nest_player.c:33`）。测 `uxTaskGetStackHighWaterMark()` 校核（AGENTS §6） |
| 周期 | **由 I2S read 阻塞驱动**（非定时器） | 一次读 512 帧 @16 kHz stereo = 32 ms 的数据量，读满即醒。不要用 `esp_timer` 轮询（T10 §6 第 4 条只说"不得挂在 music_sync 上"；阻塞读比定时轮询更省） |
| 生命周期 | **常驻**（init 期创建，start/stop 控制） | RTOS 启动后不 malloc（AGENTS §6） |

### 4.4.1 ✅ 已拍板（PRD Q12）：ES7210 驱动**手写**，不引入 `esp_codec_dev`

> PM 给出推荐默认值"手写"并标注为架构判断、不替我决定。**我的判断：手写，且可控。主理人无需再拍。**

**① 寄存器面有多大（量化对比，不是感觉）**

| 项 | ES8311（已手写，`nest_audio.c`） | ES7210（本次，最小集） |
|---|---|---|
| 寄存器操作数 | **约 59 次**（`es8311_open()` `:231-280` 约 20 次 + `es8311_start()` `:283-306` 约 11 次 + `config_sample()` `:149-212` 约 8 次 + `config_fmt()` `:215-228` 4 次 + `suspend()` `:321-339` 12 次 + mute/volume 4 次） | **约 16 次写**（§5.6 的 10 步 + HPF 4 次） |
| 时钟系数表 | **11 行**（`:94-107`，8 k→96 k 共 11 种采样率） | **0 行** —— 只有一个工作点 16 kHz / MCLK 256·fs，分频值可硬编码 |
| 需要 suspend/mute/volume | 是（播放要防爆音、要有音量） | **否**（录音通路无用户音量、无爆音问题） |
| TDM / AEC / ALC | — | **全部不需要**：H2 已降级（无 TDM）；SD XOR MIC ⇒ 录音时从不在播放 ⇒ **AEC 无参考信号，无意义**；**ALC 反而有害**（自动增益会压掉能量起伏，直接破坏 `nest_beat` 的噪声底与 onset 判定） |

**结论：ES7210 的最小寄存器面约为 ES8311 的 1/4，且没有系数表。手写量级小于 ES8311 —— 而 ES8311 已经手写完成并长期工作。**

**② 决定性的不是"量小"，是这三件事组件一个都解决不了**

1. **IO47 共线争用**（§4.3 / R-1 / R-2）：ESP32 与 ES7210 同时驱动同一 net。`esp_codec_dev` 里没有这个概念。
2. **`MIC_SD`（IO39）使能电平未知**（A3）：板级控制脚，组件里没有。
3. **麦克风偏置与"是否贴装"**（§2.1 / A4）：组件里没有。
   → **引入组件的边际收益只覆盖"寄存器怎么配"——而那恰恰是最容易抄的部分。**

**③ 引入组件会与音源所有权红线正面冲突**

`esp_codec_dev` 的 `audio_codec` API 自带 `read()`/`write()`，会成为 **第二个 I2S 所有者**；而 AGENTS §2.4 要求「**只有 `nest_audio_source` 能调 `nest_audio_*`**」。
要合规就得再写一个 `audio_codec_data_if_t` 适配器，把 codec 的 I/O 转接回 `nest_audio` —— **比手写 16 个寄存器更贵，还多一层间接**。

**④ 构建体系代价**：新增 managed_component，并污染 `dependencies.lock`（AGENTS §9 明确要求提交前 `git checkout -- dependencies.lock`，说明这个文件容易被污染）。

**⑤ 手册不要求用它**：§13 / §19.1 提 `esp_codec_dev` 只是说"可行"，不是规定要用；PM 已确认这两处内容**已过时**（R2/U11），按 §22 版本纪律 **STEP 05 内不改 FROZEN 正文**，只回写 PLAN。见 §九 M-9。

**⑥ 回退触发条件（写死，避免届时临时起意）**
- 允许把 `espressif/es7210` 拉进来做 **只读参考**（**不是依赖**）的唯一条件：**Step 2（寄存器读回稳定且非 0x00/0xFF）已通过，但 Step 4 录音恒定零，且已逐一排除 MIC_SD 电平、麦克风偏置、IO47 方向三者**。此时对照其 `es7210_init()` / 配置函数查漏掉的寄存器。
- 若 H2 将来重新升级为 TDM / 4 麦 / AEC → 那时再重新评估引入组件。现在不做。

### 4.5 缓冲区 / DMA / 栈 / 堆

| 项 | 推荐默认 | 依据 / 约束 |
|---|---|---|
| I2S DMA | `dma_desc_num = 8`、`dma_frame_num = 512`（约 4 KB） | 现 TX 是 6/240（`nest_audio.c:400-401`）。RX 抗抖动需要更深；4 KB 需 `MALLOC_CAP_DMA` → **落在内部 DRAM** |
| PCM 读缓冲 | 静态 `int16_t[512 * 2]`（2 KB），放 `.bss` 或 init 期一次分配 | **RTOS 启动后不 malloc**（AGENTS §6） |
| `nest_beat` 内部窗 | 已静态 512 B（`nest_beat.c:117` `window[256]`） | 勿改，改了会破坏"静音 2 s 恰好 125 帧"这条最有价值的断言（T10 §4） |
| **堆**（内部 DRAM） | ⚠️ **这是本项目的第一约束** | `app_main.c:37-49` 实测：Wi-Fi assoc 后 internal ≈ 61 KB / max_blk ≈ 31 KB。**新增 4 KB DMA + 2 KB 缓冲 + 4 KB 任务栈 = 10 KB**，占 max_blk 的 1/3，可接受但**必须在 Wi-Fi 之后打印 `log_heap()` 复核** |
| 超时 | 所有 `i2s_channel_read` 给 **500 ms** | 项目统一（AGENTS §6；`nest_audio_source.c:36`） |

### 4.6 三个周期互不相等（只经快照/队列衔接）

| 周期 | 值 | 出处 |
|---|---|---|
| **音频分析** | 16 ms（256 样本 hop @16 kHz → 62.5 帧/s） | `nest_beat.h:87-90` |
| **UI 帧** | 40 ms（RHYTHM 私有 lv_timer）／10 ms（LVGL 刷新） | `nest_world_rhythm.c:140`、`sdkconfig.defaults:36` |
| **Radio 更新** | 80 ms（MUSIC `music_sync`）；RHYTHM **目前无节流** | `nest_player.c:36, 632`；`nest_effect.c:132-141` |
| ESP-NOW burst | 110 ms × 18 | `nest_espnow.c:23-24` |

> **推荐默认**：给 RHYTHM 分支加 `RHYTHM_MIN_SEND_INTERVAL_MS = 80`（与 MUSIC 对齐），照抄 NATURE 的节流写法（`nest_effect.c:19-20, 97-107`）。理由：RHYTHM 现在每 40 ms 从 **LVGL 锁内**直发一次 `esp_now_send()`，既是速率问题也是上下文问题（见 §8 R-3）。

### 4.7 分层红线自检清单（改完必跑，四条禁令均需无输出）

```bash
cd main
# 1) 世界层不得碰传输（应空）
grep -n 'nest_radio\|nest_ble_central\|nest_espnow' nest_world_rhythm.c nest_world_nature.c
# 2) 解码器不得绕过仲裁器（应空）
grep -nE 'nest_audio_(start|write|stop)' nest_player.c
# 3) HAL 之间不得反向借用（应空）
grep -n 'nest_lcd' nest_audio.c nest_rtc.c
# 4) 全模块跨模块 include 人工核对向上依赖
grep -H '^#include "nest_' *.c
```

**当前状态**：三条禁令均**通过**；`nest_world_rhythm.c:25-28` 只 include `nest_device_store.h` / `nest_effect.h`（均向下），符合。

### 4.8 协议命令号占用表（回应"新增命令要重新选号"）

| 范围 | 状态 | 证据 |
|---|---|---|
| `0x01`–`0x16` | **已占用**（OFF … PLANET_PLUTO） | `nest_papillon_protocol.h:30-59` |
| **`0x17`–`0x1c`** | ✅ **空闲（6 个空位）** | 上界 `:59` `PLUTO = 0x16`，下界 `:60` `MUSIC_MODE = 0x1d` |
| `0x1d` / `0x1e` / `0x1f` | 已占用（MUSIC_MODE / MUSIC_ENERGY / WAVE） | `nest_papillon_protocol.h:60-62` |

> ⚠️ **`0x13` = `PLANET_SATURN`、`0x14` = `PLANET_URANUS`**（`nest_papillon_protocol.h:56-57`）—— **不是空号**，不要拿去当新命令。
> 将来若要加 RHYTHM 专有命令，**从 `0x17` 起取**。且按 AGENTS §8：改命令字节必须**同步 `../papillon-wing`**。

### 4.9 一处行号口径澄清（与 PM 对齐，避免传递中变形）

| 行 | 是什么 | ❌ 不是 |
|---|---|---|
| `nest_effect.c:134` | `if (!nest_radio_broadcast_ready())` —— **就绪门禁判断** | 下发点 |
| `nest_effect.c:140` | `return nest_radio_broadcast_music_energy(response->activity);` —— **真正的下发** | 门禁 |

> 本文 §二第 15 跳与 §三 B3 自始按此口径书写，无需更正；此处列出是为了与 PM 的 PRD 统一口径。

---

## 五、⭐ 最小代价的核验方案

### 5.0 一句话目标

> **在不动任何 RHYTHM 产品功能的前提下，用最小的一次性代码，让"这块板子到底能不能听见"变成一个串口上可以 yes/no 回答的问题。**

它可以而且应该**先于**完整 RHYTHM 功能交付。

### 5.1 GO / NO-GO 门槛（写死，避免事后自我说服）

| 结论 | 判据（三条全满足才算 GO） |
|---|---|
| **GO**（板子能听见，可以进 RHYTHM Coding） | ① **Step 0：0x18(ES8311) 有 ACK**（总线活的）；② I2C 扫描在 **0x40 或 0x41** 有 ACK；③ I2S RX 读到**随环境跳变**的非零样本（不是恒定值、不是 DC）；④ **拍手时 peak ≥ 3 × 静默 RMS** |
| **NO-GO-0** | **0x18 无 ACK** → 共享 I2C 总线不活 / ES8311 不在板。🛑 全停，先修 I2C。**后续四步不必跑** |
| **NO-GO-A** | 0x40/0x41 都无 ACK → **ES7210 未贴装或 CE 电平不同**。STOP，需产品拍板降级方案 |
| **NO-GO-B** | 扫到了，但 RX 全零 → 检查 MIC_SD 电平 / ES7210 初始化序列 / **麦克风偏置（U7/U11 若是 LDO 则查 `ADC_MICBIAS12` 是否真的起来了，见 §2.1）** |
| **NO-GO-C** | RX 有"数据"但拍手无反应，且数值与自己播放的内容相关 → **命中 loopback 假阳性**（§4.3）。立即排查 `dout == din` |
| **NO-GO-D** | ES7210 在板、寄存器可配、但示波器证明 **IO47 是 DOUT**（§4.2.1 可能 (a)）→ **ES7210 的 SDOUT1 没有走回 ESP32**，录音无硬件通路。这是**产品级决策**（改板 / 飞线 / 放弃拾音），交主理人 |

### 5.2 形态选择（**拍板项 A1**）

| 方案 | 触发时机 | 优点 | 代价 |
|---|---|---|---|
| **A. 开机自跑一次**（推荐） | `app_main()` 里，`nest_i2c_init()` 与 `nest_audio_init()` 之后 | 用户烧录即看结果，**零交互**；不依赖 UI、不污染 L3；日志连续，好复制 | 占 ~1.5–2 s 启动时间；用 Kconfig 开关，将来关掉即可，**不用删代码** |
| B. 进 RHYTHM 页时跑 | `nest_world_rhythm_enter()` | 与产品路径一致 | 用户得先滑到 RHYTHM；把诊断代码塞进世界层，违反"世界只管渲染" |
| C. 串口命令触发 | IDF console | 可重复执行 | 需启用 console 组件 + 新增命令表，代价最大 |

**推荐默认值：方案 A + 新增 Kconfig 项 `CONFIG_PAPILLON_NEST_MIC_PROBE`（默认 y）**。

### 5.3 五步核验（对应主理人的 5 个问题）

---

#### Step 0 — I2C 连通性先验（**最高性价比，先做它**）

> 主理人补的一条：**识音之前根本不需要逻辑分析仪，也不需要 SD 卡和 DAC 流量**。
> 厂商硬件接口文档已把播放 codec 的 I2C 地址**明确定为 0x18**（第 48 页 aGroup），所以第一件事是确认共享 I2C 总线本身是活的。

- **动作**：只做一件事 —— **`i2c_master_probe(MAIN, 0x18)`**（ES8311）。
- **判据**：
  | 结果 | 含义 | 下一步 |
  |---|---|---|
  | **0x18 ACK** | I2C MAIN 总线活的、ES8311 在板、可驱动 | ✅ 继续 Step 1 |
  | **0x18 NACK** | 总线不活 / ES8311 不在板 / 地址不是 0x18 | 🛑 **STOP** —— 录音地基都不用谈。先修 I2C（`nest_i2c.c:12-13` 的 SDA11/SCL10 与 `enable_internal_pullup`） |
- **成本**：零。不碰 I2S、不碰 SD、不碰 codec 寄存器配置。
- **为什么它排第一**：后面的 Step 1–5 全部依赖 I2C（ES7210 寄存器配置走 I2C，见逐跳表第 4 跳）。Step 0 不过，Step 1–5 的所有输出都无意义。

---

#### Step 1 — I2C 全总线扫描（答 Q1：ES7210 在 I2C 上应答了吗？）

- **动作**：对 `NEST_I2C_BUS_MAIN`（I2C_NUM_0 / SDA11 / SCL10）扫 7-bit 地址 **0x08 → 0x77**，逐个探测。
- **实现要点**：
  - ⚠️ **不要**用 `nest_i2c_read_reg()` 扫——它每次 `add_device` + `rm_device`（`nest_i2c.c:160-183`），112 个地址 × 失败重试（MAIN timeout 1000 ms，`nest_i2c.c:27`）会拖到几十秒。
  - ✅ 用 IDF 的 `i2c_master_probe(bus, addr, timeout_ms)`（`$IDF/.../i2c_master.h:260`）。
  - **不破坏分层**：在 `nest_i2c.c/.h` 加一个薄封装 `esp_err_t nest_i2c_probe(nest_i2c_bus_t bus, uint8_t addr_7bit, int timeout_ms)`，让 L0 继续保持"I2C 唯一所有者"。
- **期望输出**（示意）：
  ```
  I (1234) mic_probe: I2C MAIN scan: 0x18 ACK  0x20 ACK  0x40 ACK  0x51 ACK
  I (1240) mic_probe: ES7210 present at 0x40
  ```
- **已知期望值**：0x18 ES8311、0x20 TCA9554、0x51 PCF85063（`nest_i2c.h:25-28`）。
- **STOP 闸门**：0x40 / 0x41 都无 ACK → 打印 `ES7210 NOT FOUND — STOP`，**后续步骤全部跳过**（不要浪费用户时间看一堆零）。

---

#### Step 2 — ES7210 身份与寄存器可读性（答 Q1 的加强证据）

- **动作**：对命中的地址读以下寄存器并打印十六进制：

  | 寄存器 | 名字 | 用途 |
  |---|---|---|
  | `0x3D` | `CHP_ID1` | 芯片 ID 高字节 |
  | `0x3E` | `CHP_ID0` | 芯片 ID 低字节 |
  | `0x3F` | `CHP_VER` | 版本 |
  | `0x00` | `RESET_CTL` | 复位/时钟控制（默认值作第二证据） |
  | `0x01` | `CLK_ON_OFF` | ADC 时钟开关 |
  | `0x06` | `POWER_DOWN` | 掉电控制 |
  | `0x08` | `MODE_CONFIG` | 主/从 + 通道数 |
  | `0x11` / `0x12` | `SDP_CFG1/2` | 采样率与格式 |
  | `0x41` / `0x42` | `MICBIAS12/34` | 麦克风偏置 |
  | `0x43–0x46` | `MIC1–4_GAIN` | 各路增益 |

  （寄存器名与地址来自 Everest 官方 Linux 驱动头 `es7210.h` 与 ESPHome `es7210_const.h`，两处一致。）
- **判定标准**：**待确认** —— 我拿不到 ES7210 的一手 datasheet 来核对 ID 期望值，所以**不写死期望值**。判定用「**连续 3 次读回稳定，且既不是 0x00 也不是 0xFF**」。
- ⚠️ 若某个地址 ACK 但读回始终 0xFF → 可能是另一个器件（地址撞车）或总线被拉死，记入日志让人工判断。

---

#### Step 3 — MIC_SD（IO39）有效电平（答 Q2）

> **这是本次最该标"待确认"的一条。不得凭猜测写死。**

- **动作**：I2S RX 跑起来之后（Step 4 就绪），**只改 IO39 一个变量**：
  1. `gpio_set_level(39, 0)` → 稳定 300 ms → 读 300 ms 算 RMS → 记为 `rms_sd0`
  2. `gpio_set_level(39, 1)` → 稳定 300 ms → 读 300 ms 算 RMS → 记为 `rms_sd1`
- **输出**：
  ```
  I (2345) mic_probe: MIC_SD=0 -> rms=0.00012 peak=0.00031
  I (2645) mic_probe: MIC_SD=1 -> rms=0.00841 peak=0.03120
  I (2646) mic_probe: => MIC_SD active level appears to be HIGH (ratio 70.1x)
  ```
- **判定**：RMS 大的一侧即"使能"的有效电平。若两者都 ≈ 0 → 麦克风本体没贴装 **或** codec 还没配好（进 Step 5 分辨）。
- **三条辅助判据**（任选，不需要写代码）：
  1. **电学**：万用表量 IO39 上电默认电平；查原理图 IO39 是否有上/下拉电阻 —— 若有**上拉**且默认使能，则倾向 active-high。
  2. **物理**：对着板子上的麦克风位置吹气/拍手，两种电平各试一次。
  3. **文档**：查原理图上 IO39 是否经反相器再连到 mic 的 SD 脚。
- **推荐默认值**：**先按 active-high 试**（`NEST_MIC_SD_ACTIVE_LEVEL 1`），但做成**一处可改的宏**，并在日志里打印当前取值。理由：带 SD 脚的 MEMS 麦主流是「SD 高 = 工作、SD 低 = 关断」。**这是建议值，不是结论。**

---

#### Step 4 — I2S RX 到底收到什么（答 Q3）

> **这一步同时就是 H1 的裁定动作**（H1_H2 门禁文档 §2 判定动作第 3 条：播 1 kHz 正弦看 IO47 有无同步跳变）。

- **配置**（见 §4.3，按方案 A）：
  ```
  采样率 16000 Hz，MCLK = 256·fs = 4.096 MHz
  slot: I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(16bit, STEREO)
        —— ES7210 标准 I2S 下 SDOUT1 出 2 个 slot（MIC1/MIC2），故配 STEREO
  gpio: mclk=IO2  bclk=IO48  ws=IO38  din=IO47（RX handle 上）
        ⚠️ 严禁让 dout == din（会触发 loopback，见 §4.3）
  ```
- **读**：`i2s_channel_read(rx, buf, 512帧×4B, &bytes_read, 500ms)`
- **打印**（一次读打印一块，共 5 块 = 约 160 ms）：
  ```
  I (3456) mic_probe: rx read=2048 B  frames=512
  I (3457) mic_probe:   first8: 0xFFF2 0x0018 0xFFE9 0x0022 0xFFD0 0x0031 0xFFC5 0x002A
  I (3458) mic_probe:   slot0: rms=0.00841 peak=0.03120 nonzero=498/512
  I (3459) mic_probe:   slot1: rms=0.00793 peak=0.02988 nonzero=497/512
  ```
- **判定表（这是本方案的核心产出）**：

  | 观测 | 含义 | 下一步 |
  |---|---|---|
  | `bytes_read == 0` 或超时 | **RX 根本没起来**：时钟/引脚/通道配置错 | 查 `i2s_channel_init_std_mode` 返回值、IO47 方向、TX 是否仍占用 IO47 |
  | 全 `0x0000` | **有帧无信号** → codec 未初始化 / MIC_SD 关着 / **麦克风没贴装** | 进 Step 3 换电平；再不行进 Step 5 分辨 |
  | 全 `0xFFFF` | 同上（另一种"线被拉高"的表现） | 同上 |
  | 恒定非零但**纹丝不动**（DC） | 收到的不是音频：slot/对齐错，**或读到了自己的回环** | 立刻查 `dout == din`（NO-GO-C） |
  | `nonzero` 占比高、`|x|` 在几百以内随机抖动 | ✅ **codec 在工作，这是本底噪声** | 进 Step 5 |
  | 拍手时 peak 明显跳 | ✅ **麦克风在板** | GO |

---

#### Step 5 — slot 0 假设 + 量化输出（答 Q4 / Q5）

- **验证 slot 0（`nest_beat.h:31-38` 声明的唯一硬件假设）**：
  打印 **slot0 RMS 与 slot1 RMS 的比值**，判定：
  | 观测 | 结论 |
  |---|---|
  | slot1 ≈ 0，slot0 有信号 | ES7210 只出 1 个 slot → **slot 0 假设成立** |
  | 两者数量级相当 | MIC1/MIC2 都在响 → **slot 0 仍成立**（取 MIC1） |
  | **slot0 ≈ 0 而 slot1 有** | ⚠️ **假设被推翻**，需改 `nest_beat_configure(16000, 2)` 的 stride / 改取 slot 1 |
- **喂给算法**：`nest_beat_configure(16000, 2)` → `nest_beat_push_pcm(buf, 512)`
  （`channels=2` + `stride=2`（`nest_beat.c:177, 182`）正好取 slot 0。）
- **串口可读的量化输出**（每 500 ms 一行，连打 20 行 = 10 s，够用户拍手/放音乐）：
  ```
  I (4567) mic_probe: t=+0.5s rms=0.00841 peak=0.03120 zc=312 | slot0=0.00841 slot1=0.00793
                      beat: energy=0.0098 onset=0 bpm=0.0 conf=0.00 floor=0.0025 thr=1.0e-04
  I (5067) mic_probe: t=+1.0s rms=0.04210 peak=0.19800 zc=188 | slot0=0.04210 slot1=0.03980
                      beat: energy=0.0401 onset=3 bpm=0.0 conf=0.12 floor=0.0089 thr=6.2e-03
  ```
  字段全部来自现成的 `nest_beat_stats_t`（`nest_beat.h:198-208`：`noise_floor` / `smoothed_energy` /
  `onset_threshold` / `onset_count` / `samples_seen` / `tempo_locked` / `bpm` / `confidence` / `phase`），
  **不需要新增任何 API**。
- **用户动作脚本**（写进文档，让用户照做）：
  1. 静默 3 s → 记录基线 `rms_silent`
  2. 拍手 5 次 → 看 `peak` 是否跳到 ≥ 3 × `rms_silent`
  3. 手机放一首有明显鼓点的歌，离板 30 cm → 看 `bpm` 是否收敛、`conf` 是否上升（`conf ≥ 0.35` 才锁，`nest_beat.c:89`）
  4. 停 → 看 `noise_floor` 是否缓慢回落（验证不对称噪声底跟踪，`nest_beat.c:39-40, 209-211`）

### 5.4 最小 UI：**本批不做**

理由：串口是本项目的第一诊断面（`AGENTS.md` §6），且串口结论出来之前做 UI 是浪费。
**推荐默认值：Stage 1 只做串口。** 若主理人要求"用户不看串口也能懂"，最小 UI 是：RHYTHM 页中央蝶的呼吸深度直接绑 `energy`（现状已经有，`nest_world_rhythm.c:407-409`）+ 一行 `rms` 小字（用 montserrat 14，§8.5.1 允许的字号）。**留到批次 3。**

### 5.5 落地改动清单（估工：约 0.5–1 天）

| 文件 | 改动 | 量级 |
|---|---|---|
| **新增** `main/nest_mic_probe.c/.h` | L0 诊断模块：scan → ID → MIC_SD → I2S RX → 喂 nest_beat → 打日志 | ~250 行 |
| `main/nest_i2c.h/.c` | 加 `nest_i2c_probe()` 薄封装（保持 L0 单一 I2C 所有者） | ~15 行 |
| `main/nest_audio.c` | 拆出一段"创建 RX 通道"的内部函数供 probe 复用（**先不改现有 TX 行为**） | ~30 行 |
| `main/Kconfig.projbuild` | 加 `PAPILLON_NEST_MIC_PROBE`（默认 y） | ~6 行 |
| `main/CMakeLists.txt` | SRCS 加 `nest_mic_probe.c` | +1 |
| `main/app_main.c` | 在 `nest_audio_init()` 之后、Wi-Fi 之前/之后调用 `nest_mic_probe_run()`，前后各打一次 `log_heap()` | ~10 行 |

> **明确不改**：`nest_audio_source.h` 的 MIC 守卫（`:74-78`）**保持不动**（AGENTS §4.2：H1 未闭合不拆）。
> probe 走**自己的一次性 I2S 通道**，与仲裁器零交互 —— 这样"证明能听见"与"接入仲裁"可以分别验证、分别回退。

### 5.6 ES7210 初始化与 DMA 的配置思路（给工程师，不是最终代码）

```
1) I2C 写 0x00 (RESET_CTL)      —— 软复位
2) I2C 写 0x01 (CLK_ON_OFF)      —— 打开 ADC 时钟
3) I2C 写 0x02/0x03/0x04/0x05   —— MCLK 分频，目标 MCLK = 256·fs = 4.096 MHz @16 kHz
4) I2C 写 0x06 (POWER_DOWN)      —— 退出掉电
5) I2C 写 0x07 (OSR)             —— 过采样率
6) I2C 写 0x08 (MODE_CONFIG)     —— slave 模式 + 通道数（先用 2，对应 SDOUT1 两 slot）
7) I2C 写 0x11/0x12 (SDP_CFG)    —— I2S / 16 bit / 标准格式，与 ESP32 侧 slot_cfg 对齐
8) I2C 写 0x41/0x42 (MICBIAS)    —— 开麦克风偏置（⚠️ 没有偏置，模拟麦不会出声）
9) I2C 写 0x43–0x46 (MIC_GAIN)   —— 增益，先取中间值
10) I2C 写 0x4B/0x4C (MIC_PDN)   —— 解除各路 mic 掉电
```
- 上述寄存器**名与地址**来自 Everest 官方 Linux 驱动头与 ESPHome 常量表（两处一致）；**具体取值需以 ES7210 datasheet / `espressif/es7210` 组件为准，标「待确认」**。
- **本项目当前没有任何 codec 组件依赖**（实证）：`components/` 只有 `libhelix_mp3`，`managed_components/` 只有 `lvgl__lvgl`，`main/idf_component.yml` 只声明 `lvgl/lvgl 9.2.2`。`esp_codec_dev` 在代码里**只以注释形式出现**——`nest_audio.c:9`「The ES8311 register sequence is ported from espressif/esp_codec_dev v1.5.11 … flattened for slave-mode DAC playback」、`nest_audio.c:79`「Clock coefficients … (from the esp_codec_dev table)」。
  → **既定做法是"抄序列、摊平进模块"，不是"加依赖"**。ES7210 建议**沿用同一做法**（手工摊平一份精简寄存器序列），理由：① 与 ES8311 路径对称，好维护；② 不引入新的 managed_component，不碰 `dependencies.lock`（AGENTS §9：提交前要 `git checkout -- dependencies.lock`，说明这个文件容易被污染）；③ 只做"读波形 + 打日志"的核验，不需要完整 codec device 抽象。
- 若确要参考现成实现：`espressif/es7210`（ESP Component Registry，Apache-2.0，只做 I2C 配置层、不接管 I2S）可作**只读参考**，但**它的地址是 8-bit 形式**（`ES7210_CODEC_DEFAULT_ADDR = 0x80`）——正是 §0.2 C3 那个 7-bit/8-bit 陷阱。本项目 `nest_i2c` 用的是 `I2C_ADDR_BIT_LEN_7`（`nest_i2c.c:145`），**要填 0x40，不是 0x80**。
- DMA：见 §4.5。所有 `i2s_channel_read` 超时 500 ms，禁 `portMAX_DELAY`。

### 5.7 需要补的资料清单（requests to 主理人）

> 规则：**拿不到一手证据的，一律写 `unknown`，不编数字。**

| 项 | 项目侧的既有取值（有据可查） | 厂商文档侧 | 状态 |
|---|---|---|---|
| TP0 / 触摸 INT | **GPIO4**（`AGENTS.md:130`「CST816，INT=GPIO4」；`nest_i2c.h:28-29` TOUCH 总线独占） | 与主理人给的 **IO4** 一致 | ✅ 一致 |
| SDMMC CMD / D0 | **CMD = IO17**、**D0 = IO16**（`README.md:159`、`:196-197` 引 DesignSpec K-13：`NLIO17 NLSD0CMD` / `NLIO16 NLSD0D0`，并明确「原表把 SD_D0/SD_CMD/PA_CTRL 三者整体错位一格」） | 主理人给的 **IO11 / IO7** | ⚠️ **冲突**。IO11 在本项目是 **I2C MAIN SDA**（`nest_i2c.c:12`），不可能同时是 SD 信号。**以 README/DesignSpec 的 IO17/IO16 为准**，请主理人复核来源 |
| TCA9554 地址 | **0x20**（`nest_i2c.h:27`、`AGENTS.md:128`） | **未在厂商文档中找到确定值** | ⚠️ 厂商侧 = **unknown**。项目侧 0x20 可用（且已长期工作），但**不要在文档里把 0x20 写成"厂商确认值"** |
| ES8311 地址 | **0x18**（`nest_audio.c:44`、`AGENTS.md:128`） | **0x18**（厂商文档第 48 页 aGroup，主理人确认） | ✅ 两处一致 |
| ES7210 地址 | 无代码（零实现） | 三方资料指向 7-bit **0x40**（见 §0.2 C3） | 🔴 **待实测**（核验 Step 1） |
| U7 / U11 器件性质 | `README.md:30` = 麦克风偏置 LDO | 主理人正则读作 MEMS 麦克风（**已撤回**） | ⚠️ **两说并存**，见 §2.1 |
| IO47 方向 | `AGENTS.md:133` = DOUT；`README.md:96` = DIN | 新读作 U9 pin9 = DSDIN（待实测） | ⚠️ **三方打架**，见 §4.2.1 |

---

## 六、时序图

### 6.1 进入 RHYTHM → 开始采集 → 出一帧 → 驱动蝴蝶

```mermaid
sequenceDiagram
    autonumber
    participant U as 用户
    participant PM as L4 nest_page_manager
    participant UI as L3 nest_ui
    participant W as L3 nest_world_rhythm
    participant ARB as L2 nest_audio_source
    participant CAP as L2 nest_beat_capture_new
    participant AUD as L0 nest_audio
    participant ES as ES7210_and_I2C
    participant BEAT as L2 nest_beat
    participant EFF as L2 nest_effect
    participant RAD as L2 nest_radio
    participant BF as 电子蝴蝶

    U->>PM: 左滑 / 点页点 → request_page(RHYTHM)
    PM->>UI: nest_ui_set_page(RHYTHM)
    UI->>W: nest_world_rhythm_exit() 离开旧页
    UI->>W: nest_world_rhythm_enter()
    W->>W: enter_listening() → state=LISTENING
    W->>W: lv_timer_resume(40ms)
    Note over UI,ARB: ⚠️ 页面边缘在 app_main 上被检测（app_main.c:684-694）
    UI-->>PM: page 已切
    PM-->>U: 渲染 RHYTHM

    rect rgb(38, 46, 62)
    Note over ARB,ES: 音源切换（当前仍是编译期错误，H1 闭合后生效）
    ARB->>ARB: apply_request(MIC)：先 OFF 再 grant
    ARB->>AUD: nest_audio_stop()（停 TX、释放 IO47）
    ARB-->>CAP: MIC granted
    CAP->>AUD: start_capture(16000, STEREO)
    AUD->>ES: I2C 初始化序列（经 nest_i2c）
    AUD->>ES: MIC_SD(IO39) = 有效电平
    AUD->>AUD: i2s_channel_enable(rx_chan)
    end

    loop 每次 i2s_channel_read 阻塞返回（~32ms 数据量）
        CAP->>AUD: i2s_channel_read(buf, 512帧, 500ms)
        AUD-->>CAP: PCM 帧
        CAP->>BEAT: nest_beat_push_pcm(buf, 512)
        BEAT->>BEAT: §14 十级流水线（每 256 样本出一帧）
        BEAT-->>CAP: 产出的 nest_beat_frame_t
        CAP->>W: nest_world_rhythm_set_frame(frame)
        Note right of W: 跨任务安全（nest_world_rhythm.h:50-53）<br/>只做一次 plain struct copy
    end

    loop LVGL 40ms tick（nest_world_rhythm.c:457-464）
        W->>W: consume_frame() → advance_states()
        W->>W: render()（呼吸 / 蝶位透明度）
        W->>W: push_response()
        W->>EFF: nest_effect_apply_response(&response)
        EFF->>EFF: RHYTHM 分支：节流 + 进入宣告
        EFF->>RAD: broadcast_music_energy / send_current_*
        RAD->>BF: ESP-NOW 广播 或 BLE 单播
        BF-->>U: 24 LED 随房间律动
    end
```

### 6.2 HOLD 3 s 退出 → 释放资源

```mermaid
sequenceDiagram
    autonumber
    participant U as 用户
    participant AM as L4 app_main
    participant W as L3 nest_world_rhythm
    participant EFF as L2 nest_effect
    participant RAD as L2 nest_radio
    participant CAP as L2 nest_beat_capture_new
    participant ARB as L2 nest_audio_source
    participant AUD as L0 nest_audio
    participant BEAT as L2 nest_beat
    participant PM as L4 nest_page_manager

    U->>AM: TOUCH_DOWN（RHYTHM 页内任意位置）
    AM->>W: nest_world_rhythm_hold_begin()
    Note over AM,W: app_main 拥有按压几何（app_main.c:259-265）
    U->>AM: 持续按住（中央蝶变暗，nest_world_rhythm.c:431-436）
    U->>AM: TOUCH_UP（位移 ≤ 22px）
    AM->>W: nest_world_rhythm_hold_end()
    AM->>W: nest_world_rhythm_hold(held_ms)
    alt held_ms ≥ 3000
        W->>W: release_and_leave()：state=EXIT
        W->>W: 组 release 响应（duration_ms = 0）
        W->>EFF: nest_effect_apply_response(&release)
        EFF->>RAD: broadcast_simple(DEFAULT)
        RAD-->>U: 蝴蝶松开 → 默认行为
        W->>W: s_exit_requested = true
        W-->>AM: true
        Note over W: 世界不反向依赖 page_manager（L3→L4 禁用）
        AM->>AM: nest_world_rhythm_take_exit_request()（app_main.c:701）
        AM->>CAP: stop_capture()  ★新增：MIC OFF
        AM->>BEAT: nest_beat_reset()  ★新增：Beat OFF
        AM->>ARB: NEST_AUDIO_SOURCE_REQUEST(SD)
        ARB->>AUD: nest_audio_start(音乐采样率) → AUDIO_SD restore
        AM->>PM: request_page(MUSIC)
        PM->>W: nest_world_rhythm_exit() → state=IDLE，timer pause
        PM-->>U: Screen 4 MUSIC，Music resume
    else held_ms < 3000
        W-->>AM: false（不退出，保持 LISTENING/BEAT/RESONANCE）
    end
```

> ★ 标记的两步（**MIC OFF / Beat OFF**）是手册 §8.8 明列但**当前无代码**的动作，对应断链 B5。

---

## 七、批次化实现步骤（2026-10-03 收口）

> **占位已解除。** PM 的 `STEP05_rhythm_prd_increment_2026-10-03.md`（550 行，已定稿）已完成全部拍板：**Q1–Q12 全部定案**（其 §6 表头），分期口径 §7.6（T0/T1/T2）与 §8.0（S0–S3）均已给出 ⇒ 本节从"骨架"转为**可执行批次划分**。

### 7.0 三条总原则

1. **先证明能听见，再谈好不好看。** 批次 0 的交付物是 **GO / NO-GO 结论**，不是功能代码。
2. **「证明能听见」与「接入仲裁」分开验证、分别回退。** 探针走**自己的一次性 I2S 通道**，与 `nest_audio_source` 零交互；这样即使 T02/T03 全废，T01 的硬件结论仍然成立。
3. **每批独立可编译、独立可回退、独立可判定。** 不接受"改到一半跑不起来"的中间态；每批结束必须 `bash scripts/build_v6_0_2.sh` 干净。

### 7.1 文件变更总表

**新增（4 个模块 / 8 个文件）**

| 文件 | 层 | 批次 | 职责 |
|---|---|---|---|
| `main/nest_mic_probe.c` / `.h` | L0 | **T01** | 一次性硬件核验：I2C 扫址 → ES7210 ID → MIC_SD → I2S RX → 统计量 → 打印 `MIC_PRESENT/ABSENT/INCONCLUSIVE` |
| `main/nest_es7210.c` / `.h` | L0 | **T02** | ES7210 寄存器序列（手写，§4.4.1）。**只经 `nest_i2c` 访问** |
| `main/nest_beat_capture.c` / `.h` | L2 | **T03** | 常驻采样任务：读 PCM → `nest_beat_push_pcm()` → `nest_beat_pop()` → `nest_world_rhythm_set_frame()`。**不得挂 `music_sync_task`** |
| `main/nest_beat_synth.c` / `.h` | L2 | **T03** | **合成注入源（一等公民，非测试脚手架）**：生成可控 BPM 的合成 PCM，走与真实采集**完全相同**的下游路径 |

**修改（8 个文件）**

| 文件 | 批次 | 改动 |
|---|---|---|
| `main/nest_i2c.c` / `.h` | T01 | 加 `nest_i2c_probe()` 薄封装（保持 L0 单一 I2C 所有者，AGENTS §2.4） |
| `main/nest_audio.c` / `.h` | T01 / T02 | T01：拆出"创建 RX 通道"的内部函数供探针复用（**不改现有 TX 行为**）；T02：正式创建 RX handle，补 `nest_audio_start_capture()/read()/stop_capture()` 三件套，`NEST_AUDIO_I2S_DIN` 改 IO47，删除 `.din=IO39` 的误配（`nest_audio.c:39`、`:416`） |
| `main/nest_audio_source.h` / `.c` | T03 | 拆 `NEST_AUDIO_SOURCE_REQUEST` 的 `sizeof(char[1-2*...])` 编译期守卫（`:74-78`），开放 MIC 分支 |
| `main/nest_effect.c` / `.h` | T04 | RHYTHM 分支按 `group_mode` 分流（B3）、进入宣告 burst（B4）、节流（A9） |
| `main/nest_world_rhythm.c` / `.h` | T04 / T05 | T04：退出路径调 `nest_beat_reset()` + 停采样（B5）；T05：H4 参数实测列 |
| `main/app_main.c` | T01 / T03 / T04 | T01：探针调用点 + `log_heap()`；T03：RHYTHM 页边缘 `request(MIC)`；T04：RHYTHM → 非 MUSIC 时 `request(OFF)` |
| `main/CMakeLists.txt` | T01–T03 | SRCS 逐批 +1 |
| `main/Kconfig.projbuild` | T01–T03 | 新增三个开关（见 §7.4 S10） |

**明确不动（红线）**

| 文件 / 位置 | 为什么不动 |
|---|---|
| `main/idf_component.yml` | **本批零新增第三方依赖**（Q12 已拍板手写 ES7210）。`dependencies.lock` 因此不会被污染（AGENTS §9） |
| `main/nest_player.c` | 不得 include `nest_audio.h`（AGENTS §2.4） |
| `PAPILLON_NEST_MAX_DEVICES` | Q10 已拍板 **不改**（default 3 / range 1 6 保持），登记为 A17 |
| `main/nest_papillon_protocol.h` | Q11 已拍板 **不扩协议**；新增命令从 `0x17` 起取（U14）**但本次不加**，登记为 A18 |
| `nest_world_rhythm.c:606-610` 的 HOLD 5 s | 手册 §8.8 明写"未进入 UI 参数冻结"，**刻意不实现，不要顺手补**（B7） |
| `docs/FINAL/` 下任何 FROZEN 正文 | §20 版本纪律：定版手册不改。A7 的回写对象是 README / AGENTS / 新增 PLAN 文档 |

### 7.2 任务分解（T01–T05）

#### T01 — 探针与硬件门禁（批次 0）· **P0** · 依赖：**无**

**目标**：用最小代价回答「这块板子到底能不能听见」，产出 GO / NO-GO。

**文件**：新增 `main/nest_mic_probe.c/.h`；修改 `main/nest_i2c.c/.h`、`main/nest_audio.c/.h`、`main/Kconfig.projbuild`、`main/CMakeLists.txt`、`main/app_main.c`

**要点**
- 形态 = **开机自跑 + Kconfig 开关** `PAPILLON_NEST_MIC_PROBE=y`（A1）。**不新增任何手势**（Q9：§8.8 已把 HOLD 3 s / 5 s 语义占满）
- **Step 0 先做**：probe `0x18`（ES8311，`nest_audio.c:44`）验证 I2C 本身通不通 —— 零成本先验，不通则后面全跳过
- Step 1 做**全总线扫描**，不是只 probe 猜的地址 —— 7-bit/8-bit 有陷阱（§0.2 C3）
- Step 4 判定表把「**DC 恒定值**」直接归类为 NO-GO-C，防 loopback 假阳性（R-1）
- 只打统计量，**不 dump 原始 PCM**；只有 `INCONCLUSIVE` 才允许 dump ≤ 512 样本（Q6）
- 探针**自建一次性 I2S 通道**；`i2s_channel_disable()` 不动 GPIO 矩阵，所以探针结束必须走 `i2s_del_channel()`，否则与 T02 争用（R-2）
- 前后各打一次 `log_heap()`（`app_main.c:50-58` 现成）

**验收**：§5.1 GO/NO-GO 六档门槛；PM 的 **A1 全部** + **A2-2**（必须输出唯一确定结论行）

**回退**：`CONFIG_PAPILLON_NEST_MIC_PROBE=n` → 整模块不参与构建

**主要风险**：R-1（loopback 假阳性）、R-7（把"扫到 ES7210"当成"能听见"）

---

#### T02 — ES7210 驱动 + I2S RX 通路（断链 B1）· **P0** · 依赖：T01 判为 GO

**目标**：让 I2S 真的存在 RX 通道，且 ES7210 被正确配置。

**文件**：新增 `main/nest_es7210.c/.h`；修改 `main/nest_audio.c/.h`、`main/CMakeLists.txt`、`main/Kconfig.projbuild`

**要点**
- **手写**寄存器序列（§4.4.1，Q12 已拍板），沿用 ES8311 的"抄其表、摊平进模块"风格（`nest_audio.c:9`）
- 目标工作点：**16 kHz / 16 bit / STEREO（2 slot）/ MCLK = 256·fs = 4.096 MHz**；`nest_beat_configure(16000, 2)` 取 slot 0（A7）
- ⚠️ `MICBIAS`（`0x41/0x42`）**必须开** —— 没有偏置，模拟麦不会出声
- ⚠️ **不开 ALC** —— 它会压缩能量动态、直接破坏 onset 检测（§4.4.1）
- **TX/RX 必须是同一个 I2S port 的两个 handle**（板子只有一组 MCLK/BCK/WS 网络，§4.3），且两 handle 的 `i2s_std_config_t` 必须**逐字节一致**
- **显式断言 `dout != din`**（R-1）；接线方案取 **A（分时半双工）**（A2）
- `MIC_SD`（IO39）有效电平做成宏 `NEST_MIC_SD_ACTIVE_LEVEL`，**先试 active-high**，日志打印当前值（A3）—— **不硬编码猜测**
- `i2s_channel_read` 超时一律 **500 ms**，**禁 `portMAX_DELAY`**

**验收**：核验 Step 2/3/4 复跑通过 + PM 的 A1-2 / A1-3 / A1-4；**A6-1（MUSIC 仍出声）必须过** —— 不过即触发 Q7 硬改道，**并同时触发 IO47 方向裁定**

**回退**：RX 通道创建独立成函数，关掉即回到纯 TX 现状

**主要风险**：R-2（IO47 电气争用）、A14（IO47 方向三方打架）

---

#### T03 — 采样任务 + 仲裁接线 + `set_frame` + 合成注入源（断链 B2）· **P0** · 依赖：T02

**目标**：**把节拍送进 `nest_world_rhythm_set_frame()`** —— 这是整条链真正的断点。

**文件**：新增 `main/nest_beat_capture.c/.h`、`main/nest_beat_synth.c/.h`；修改 `main/nest_audio_source.h/.c`、`main/app_main.c`、`main/CMakeLists.txt`、`main/Kconfig.projbuild`

**要点**
- 新增**常驻**任务 `nest_beat_capture`：**prio 6 / core 0 / 栈 4 KB / 阻塞读驱动 / 超时 500 ms**（A8、A10）。**绝对不挂 `music_sync_task`** —— 挂在它上面会在切页时停摆，那是 T07 已修过的回归
- 链路：`i2s_channel_read()` → `nest_beat_push_pcm()`（`nest_beat.h:160`）→ `nest_beat_pop()` → `nest_world_rhythm_set_frame()`（`nest_world_rhythm.c:630`）
- 拆 `nest_audio_source.h:74-78` 的编译期守卫，开放 MIC；`app_main.c` 补 RHYTHM 页边缘请求（现状只有 MUSIC 的 SD 请求，`:688-689`）
- **合成注入源是一等公民**（PM §7.6 的 T1 依赖它）：合成 PCM 只替换**最上游数据源**，下游路径与真实采集**逐字节相同**。它同时承担三个角色：① T1 期调参的定量输入；② `MIC_ABSENT` 时 A3-2 / A3-3 的验收通道（Q1 改道要求）；③ 宿主单测 → 固件的桥
- 成本近零：`set_frame()` 本来就是按"可注入"设计的接缝，`nest_beat_push_pcm()` 是纯函数接口，`scripts/test_nest_beat.c` 已在用它
- 三个周期保持独立：音频分析 ≠ UI 帧率 ≠ radio 更新率，只经快照 / 队列衔接（§4.6）

**验收**：串口出现 `state LISTENING -> BEAT`（PM A4-1）+ A3-2 / A3-3 + **A6-2 宿主单测 63 checks PASS**

**回退**：`CONFIG_PAPILLON_NEST_BEAT_SYNTH` 可切回真实采集；捕获任务 `stop()` 后世界回到无帧状态（即今日现状）

**主要风险**：R-4（内部 DRAM 新增约 10 KB）、R-5（阈值未经真机调校）

---

#### T04 — 响应链路闭合（B3 / B4 / B5）+ Radio 节流 · **P1** · 依赖：T03

**目标**：让蝴蝶真的收到东西，且离开 RHYTHM 后资源真释放。

**文件**：修改 `main/nest_effect.c/.h`、`main/nest_world_rhythm.c/.h`、`main/app_main.c`

**要点**
- **B3**：`nest_effect.c:134` 的就绪判据只认 ESP-NOW → 按 `response->group_mode` 分流：`SOLO`（≤1 只）→ `nest_radio_send_current_*`，`SWARM` → broadcast。现状 `group_mode`（`nest_world_rhythm.c:484-485`）**根本没被读**
- **B4**：RHYTHM 首次进入时补一次 `MUSIC_MODE` burst（复用 `nest_effect.c:199`，**不新增命令字节**）。理由：蝴蝶约 2 s 一轮信道跳扫（`nest_espnow.c:17-24`），单帧 energy 大概率落在错误信道 → 真机上表现为"偶尔动一下"，最难排查
- **B5**：退出路径调 `nest_beat_reset()`（`nest_beat.c:495`，现全仓零固件调用方）+ 停采样；**左右滑 / 点页点离开也要释放**（现状只有 HOLD 3 s 一条路走 `app_main.c:701`）
- **A9 节流**：`RHYTHM_MIN_SEND_INTERVAL_MS = 80`，照抄 NATURE 写法（`nest_effect.c:19-20, 97-107`）
- ⚠️ 节流与"把下发移出 LVGL 上下文"是**两个独立决策**，别混为一谈（R-3）

**验收**：PM A5-1 / A5-3 / A5-4；`AUDIO_SD` 与 `AUDIO_MIC` 从未同时 active

**回退**：三处改动彼此独立，可逐项回退

**主要风险**：R-3（LVGL 锁内调 Wi-Fi）、R-8（25 Hz 闪率，仍 OPEN，见 §8.1）

---

#### T05 — H4 视觉参数实测 + 文档回写 · **P2** · 依赖：T03（**不**依赖 T04）

**目标**：把真机实测值写回文档，收尾。

**文件**：修改 `main/nest_world_rhythm.c`、`README.md`、`AGENTS.md`、`docs/PLAN/STEP05_rhythm_chain_2026-10-03.md`、`docs/PLAN/STEP05_rhythm_prd_increment_2026-10-03.md`

**要点**
- 只有拿到 **T2 期**（真实麦克风 + 真实房间）数据后才能调 §7.5 共振动画；**T1 值必须经 T2 复校**，不许把 T1 值标成 T2 值（PM §7.6 纪律 2 / 3）
- H4 参数**不就地冻结**（Q8），只写进 PRD §7 的"实测"列，标注是 T1 还是 T2
- **A7-2**：`README.md:96`（IO47 标为"数据输入"）与 `nest_audio.c:34-39` 的 H1 注释必须同步修正 —— **这是 IO47 三方冲突的收口动作**
- **A7-1**：H1 状态改为「已验证（附实测证据）」或「已证伪」
- `AGENTS.md §4.1` 硬件表按实测结果更新
- U7 / U11 器件性质、`MIC_SD` 有效电平两项**实测结论**同步回写（A13 / A3）

**验收**：PM A7-1 / A7-2 / A7-3；S3 期收尾

**回退**：纯文档批，无代码风险

### 7.3 任务依赖图

```mermaid
graph TD
    T01["T01 探针与硬件门禁（批次 0）· P0 · 无依赖<br/>nest_mic_probe / nest_i2c / nest_audio<br/>app_main / Kconfig / CMakeLists"]
    T02["T02 ES7210 + I2S RX（断链 B1）· P0<br/>nest_es7210 / nest_audio"]
    T03["T03 采样任务 + 仲裁接线 + set_frame（断链 B2）· P0<br/>nest_beat_capture / nest_beat_synth<br/>nest_audio_source / app_main"]
    T04["T04 响应链路闭合 B3/B4/B5 + 节流 · P1<br/>nest_effect / nest_world_rhythm / app_main"]
    T05["T05 H4 实测 + 文档回写 · P2<br/>nest_world_rhythm / README / AGENTS / docs"]
    NOGO["NO-GO 或 MIC_ABSENT<br/>Q1 = C 分层降级 · 不停工"]

    T01 -->|"GO"| T02
    T02 --> T03
    T03 --> T04
    T03 --> T05
    T01 -->|"NO-GO"| NOGO
    NOGO -->|"改道：跳过 T02，直连 T03 合成源"| T03

    style T01 fill:#ffe6e6,stroke:#cc0000
    style NOGO fill:#fff2cc,stroke:#d6b656
```

> **关键**：`MIC_ABSENT` 不是死路 —— 它跳过 T02（无麦可配），但**仍走 T03 的合成注入源**完成节拍链路验收（PM §8.0 门禁特例 2），此时 P1-3 自动升 P0。

### 7.4 共享约定（Shared Knowledge）

> 跨批次一律生效，工程师照此执行，不必到每个任务里重复推导。

| # | 约定 | 出处 |
|---|---|---|
| **S1** | 所有 I2C 访问**只经 `nest_i2c`**（MAIN = `I2C_NUM_0`，SDA=IO11 / SCL=IO10，400 kHz，超时 1000 ms）。ES7210 驱动**不得**直接 include `driver/i2c.h` | AGENTS §2.4；`nest_i2c.c:12-13, 27` |
| **S2** | 所有 I2S 超时 **500 ms**，**禁 `portMAX_DELAY`** | 项目统一约定 |
| **S3** | RTOS 启动后**不 malloc**；缓冲区全部静态或一次性 `heap_caps_` 分配 | AGENTS |
| **S4** | **串口是第一诊断面**。凡屏幕上看不出来的，串口必须可判定 | AGENTS §6 |
| **S5** | 依赖**只向下**：L4 → L3 → L2 → L1 → L0；世界层不得碰传输层 | AGENTS §2 |
| **S6** | BLE / ESP-NOW 回调内**不得调 LVGL** | AGENTS §2 |
| **S7** | `nest_player.c` **不得** include `nest_audio.h` | AGENTS §2.4 |
| **S8** | **音源所有权只在 `nest_audio_source`**；`AUDIO_SD` XOR `AUDIO_MIC` | §4.1 |
| **S9** | 三个周期互不相等：音频分析 / UI 帧率 / radio 更新，只经快照或队列衔接 | §4.6 |
| **S10** | 本批新增 Kconfig 共三项：`PAPILLON_NEST_MIC_PROBE`（默认 **y**）、`PAPILLON_NEST_MIC_SD_ACTIVE_LEVEL`（默认 **1 = active-high**，⚠️ **待实测**）、`PAPILLON_NEST_BEAT_SYNTH`（默认 **n**） | A1 / A3 / PM §7.6 |
| **S11** | 新增命令字节**本次不加**；若将来要加，从 **`0x17`** 起取（`0x01`–`0x16` 已占，`0x1d/0x1e/0x1f` = MUSIC 系） | §4.8 / U14 |
| **S12** | 分层红线自检（§4.7 四条禁令）**每批结束必跑**，要求零输出 | §4.7 |
| **S13** | **只打统计量，不 dump 原始 PCM**；节拍摘要降频到 **1 Hz**；仅 `INCONCLUSIVE` + 编译期开关才允许 ≤ 512 样本 | Q6 |
| **S14** | **第三方依赖零新增**。`main/idf_component.yml` 与 `dependencies.lock` 本批不动 | Q12 / AGENTS §9 |

### 7.5 批次 ↔ PM 分期 ↔ 验收条目 对照

| 批次 | PM 调参分期 | PM 验收分期 | 门禁项（不过即停 / 改道） | 观察项（不过只记录） |
|---|---|---|---|---|
| **T01** | — | **S0** | A1 全部、**A2-2** | A1 各子项数值美观度 |
| **T02** | — | S1 → S2 | A1-2 / A1-3 / A1-4、**A6-1** | — |
| **T03** | **T1**（合成注入） | **S1** | A3-2 / A3-3、A4-1 / A4-3、A6-2 | A3-4、A4-2 |
| **T04** | — | S2 → S3 | A5-1 / A5-3 / A5-4 | A5-2 |
| **T05** | **T2**（真实麦克风） | **S3** | A7 全部 | — |

**两处硬改道（PM §8.0，架构侧照此执行）**

1. **A6-1 失败**（MUSIC 不出声）→ STEP 05 **暂停**，先修 MUSIC；且**同时**触发 IO47 方向裁定（§4.2.1 的可能 **(b)**）。**不要当成 MUSIC 单独的 bug 分开查。**
2. **A2-2 = `MIC_ABSENT`** → **不停工**，走 §5.2 分层降级；A3-2 / A3-3 改用合成注入源验收（**T02 跳过，T03 照做**）。

### 7.6 与 PM PRD 的对齐结论（双方已确认，不再变更）

1. **实现顺序与 PM 的 T0/T1/T2 一致，PM 不需要改 PRD。** T0 落在 T01（无输入）/ T1 落在 T03（合成注入）/ T2 落在 T05（真实麦克风）。
2. **合成注入源是一等公民**，不是测试脚手架 —— 承担 T1 调参、`MIC_ABSENT` 验收通道、宿主→固件桥三个角色。
3. **A6-1 与 IO47 方向裁定联动**：A6-1 失败时**同时**触发 IO47 裁定。
4. **PM 的两条纪律照单接受**：① T1 调到满意 ≠ 定版，T2 必须复校；② Q10 / Q11 已登记为 A17 / A18，STEP 05 内不做容量对齐、不做 `group_sync` 近似或占位。
5. **Radio 侧负载按 25 Hz 算**。A9 推荐值 80 ms 基于"LVGL 锁内直发 `esp_now_send()`"的上下文风险（R-3），**不是**带宽。若把下发移出 LVGL 上下文，25 Hz 可以保留 —— 两者是**独立决策**。

### 7.7 第三方依赖：本批零新增

```
（无新增。既有依赖保持不变）
- lvgl/lvgl 9.2.2  —— main/idf_component.yml，UI
- libhelix_mp3      —— components/，MP3 解码
```

> **Q12 已拍板**：ES7210 驱动**手写**，不引入 `esp_codec_dev`。因此 `main/idf_component.yml`、`managed_components/`、`dependencies.lock` **本批全部不动**。止损条件三条见 §4.4.1 与 PRD Q12。

---

## 八、已知风险与待明确事项（每条附推荐默认值）

> 项目铁律：待拍板问题必须附推荐默认值。

| # | 事项 | 现状 | **推荐默认值** | 谁拍板 |
|---|---|---|---|---|
| **A1** | 核验模块的形态（开机自跑 / 进页才跑 / 串口命令） | 未定 | **开机自跑 + Kconfig 开关 `PAPILLON_NEST_MIC_PROBE=y`** | 主理人 |
| **A2** | I2S 接线方案：分时半双工(A) / 真全双工(B) | §4.3 两案 | **A（分时半双工）** —— 契合 SD XOR MIC，规避 loopback 假阳性与电气争用 | 主理人 + 真机 |
| **A3** | `MIC_SD`（IO39）有效电平 | **待确认** | **先试 active-high（=1 使能）**，做成宏 `NEST_MIC_SD_ACTIVE_LEVEL 1`，日志打印当前值 | 真机（核验 Step 3） |
| **A4** | MEMS 麦克风本体是否贴装 | **待确认**（原理图无 `MK*` 位号，DesignSpec K-14） | 不做假设。**未贴装则 RHYTHM 无输入，需产品定降级方案**（如：RHYTHM 改为"仅连接管理 + 无律动"或硬件改板） | 真机（核验 Step 4） |
| **A5** | ES7210 的 7-bit I2C 地址 | 三方资料一致指向 **0x40**（AD0=AD1=GND） | **全总线扫描确认**，不要只 probe 0x40 | 真机（核验 Step 1） |
| **A6** | ES7210 初始化序列取值 | 寄存器地址有两处一致来源，**取值待确认** | 复用 `espressif/es7210` 组件的默认值；⚠️ 注意其地址是 **8-bit（0x80）** | 工程师 |
| **A7** | ES7210 采样率 / slot 布局 | H2 已降级为选型 | **16 kHz / 16 bit / STEREO**（ES7210 标准 I2S 出 2 slot）；`nest_beat_configure(16000, 2)` 取 slot 0 | 架构师（已定） |
| **A8** | 采样任务参数 | 新增 | **prio 6 / core 0 / 栈 4 KB / 阻塞读驱动 / 超时 500 ms** | 架构师（已定） |
| **A9** | RHYTHM 的 Radio 更新率 | 现在无节流（40 ms 直发） | **`RHYTHM_MIN_SEND_INTERVAL_MS = 80`**，与 MUSIC 对齐，照抄 NATURE 节流写法 | 架构师（已定） |
| **A10** | 采样任务挂哪 | T10 明令不得挂 `music_sync_task` | **新建 `nest_beat_capture` 常驻任务** | 架构师（已定） |
| **A11** | 设备表容量 3 vs 9 蝶位 | 不匹配 | **本批不动**；`Kconfig range` 待 9 蝶联调时改到 9 | 主理人 |
| **A12** | §8.5 编号 01–09 落地 | 未落地（AGENTS §8.3） | **本批不做**，属 H3 | 产品 |
| **A13** | **U7 / U11 器件性质**（MEMS 麦 vs 偏置 LDO） | 两说并存，主理人已撤回其假说（`README.md:30` 反证） | **都不采信**。走电学判定（核验 Step 4/5），**不再抠原理图文本** | 真机 |
| **A14** | **IO47 信号方向** | 三方材料打架：`README.md:96`=DIN / `AGENTS.md:133`=DOUT / 2026-10-02 MEMORY 已作废 | **措辞用「待实测」，不用「Fatal bug」**。先验做 Step 0（probe 0x18，零成本），裁定看 IO47 vs IO48 波形 | 真机 + 示波器 |
| **A15** | SDMMC CMD/D0 引脚 | 主理人给 IO11/IO7；`README.md:196-197` 给 IO17/IO16 | **以 README/DesignSpec 的 IO17/IO16 为准**（有网标证据）；IO11 是 I2C SDA，不可能复用 | 主理人复核 |
| **A16** | **ES7210 驱动：手写 vs 引入 `esp_codec_dev`**（PRD Q12） | PM 推荐默认"手写"但标注为架构判断 | ✅ **已拍板：手写**。理由与回退触发条件见 **§4.4.1** | **架构师（已定）** |
| **A17** | `PAPILLON_NEST_MAX_DEVICES` 是否扩到 9 | PRD Q10 已拍板 **(a) 不改** | ✅ **STEP 05 不动**。第 4–9 slot 恒未连接**不是 bug**（符合 §5.2「0 = 空宇宙 / 等待生命」）。H3 的第 4–9 只加入流程**不排验收用例，只登记** | 产品（已定） |
| **A18** | 是否为 `group_sync` / `breath` 做近似或占位 | PRD Q11 已拍板 **(a) 不扩协议** | ✅ **不做近似、不做占位**。只要求 `breath_period_ms` / `group_sync` 在 **Nest 侧被算出且串口可观测**（`nest_world_rhythm.c:500-508` 已在算），协议侧一律丢弃 | 产品（已定） |

### 风险登记

| # | 风险 | 触发条件 | 缓解 |
|---|---|---|---|
| **R-1** | **Loopback 假阳性** —— RX 读到 ESP32 自己发的数据，串口上"看起来有信号" | `dout == din`（§4.3） | 代码里**显式断言** `dout != din`；核验 Step 4 的判定表把"DC 恒定值"直接归类为 NO-GO-C |
| **R-2** | **IO47 电气争用** —— ES7210 与 ESP32 同时驱动同一 net | TX 未真正释放就 enable RX（`i2s_channel_disable` 不动 GPIO 矩阵，`i2s_common.c:1248-1276`） | 方案 A：MIC 时显式释放 IO47 输出；ES7210 断电时 SDOUT 应高阻（**待确认**其三态位） |
| **R-3** | **在 LVGL 锁内调 Wi-Fi** —— `tick_cb` → `nest_effect` → `esp_now_send()` | 现状即如此：`nest_lcd.c:515-517` 在持 `s_lvgl_lock` 时跑 `lv_timer_handler()`，而 `nest_world_rhythm.c:463` 的 `push_response()` 就在里面 | ① 加 A9 节流降低频率；② 中期把响应下发移出 LVGL 上下文（专用 L2 任务或队列）；③ 与 `nest_ui.c:1676-1679` 的既有意图保持一致（那里刻意把 enter/exit 放在锁外） |
| **R-4** | **内部 DRAM 不够** —— 新增约 10 KB（DMA 4 KB + 缓冲 2 KB + 栈 4 KB） | Wi-Fi assoc 后 internal ≈ 61 KB / max_blk ≈ 31 KB（`app_main.c:43-48`） | 在 `nest_mic_probe` 前后各打一次 `log_heap()`（`app_main.c:50-58` 现成）；若 max_blk 吃紧，先降 `dma_desc_num` 到 6 |
| **R-5** | **参数未经真机调校** | `nest_beat` 所有阈值（0.20/0.002、0.55/0.18、1.6、1.35、0.05）都是合成信号初值（T10 §5） | 核验 Step 5 把 `nest_beat_stats_t` 全部打出来，**看图调参而不是猜**（T10 §5 明确这是设计意图） |
| **R-6** | **H4 视觉参数被当成规格** | `nest_world_rhythm.c:109-116` 已打 H4 banner 声明"不是规格" | 保持 banner 不动；调参时才删（文件内已写明） |
| **R-7** | **误把"扫到 ES7210"当成"能听见"** | 芯片在板 ≠ 麦克风贴装（K-14） | GO 门槛必须三条全满足（§5.1），**不允许只凭 Step 1 就宣布通过** |
| **R-8** | **25 Hz energy 更新率可能超过 wing 固件允许的最大 flash 率**（PM 编号 R4） | RHYTHM 分支无节流 → `tick_cb`(40 ms) → `nest_effect.c:140` → `esp_now_send()` **25 帧/秒连续 level 更新** | 🟡 **不阻塞 STEP 05 开工**（属 tuning/taste 层，不影响"能不能听见"这个门禁目标）。**保持 OPEN**，解除途径：向 wing 工程侧索取 energy 命令的执行语义 —— **「set level and hold until next」还是「pulse per frame」**。⚠️ **若结论是 pulse-per-frame，节流参数是产品决策（PM 拥有），架构层不自拍数值**。⚠️ **范围可能扩大：若 wing 是 pulse-per-frame，MUSIC 侧同样需要评估，不能只修 RHYTHM**（§8.1 第四层）。详见 §8.1 |

### 8.1 R-8 的一条既有证据：问题可缩小为"2 倍关系"，不是"未知"

> PM 把 R4 定性为「**无据可查**」。我复核后同意"wing 端语义无据可查"，但**Nest 侧有一条既有基线可以把它从"未知"缩小到"2 倍关系"**：

| 通道 | 命令字节 | 既有更新率 | 证据 |
|---|---|---|---|
| **MUSIC** energy | `NEST_PAPILLON_CMD_MUSIC_ENERGY = 0x1e`（`nest_papillon_protocol.h:61`） | **12.5 Hz**（80 ms） | `nest_player.c:36` `NEST_PLAYER_MUSIC_SYNC_PERIOD_MS 80` → `:632` → `nest_music_profile_feed()` → `nest_effect_apply_response()` → `:194` `nest_effect_apply_music_energy()` |
| **RHYTHM** energy | **同一个 `0x1e`** | **25 Hz**（40 ms，无节流） | `nest_world_rhythm.c:140` `TICK_PERIOD_MS 40` → `:463` → `:454` → `nest_effect.c:140` |

**推论**：MUSIC **已经在用同一个命令字节、以 12.5 Hz 持续下发 level**，且这是 T07 以来既定的、被认为可接受的行为。
→ 所以 wing 端**已经**在承受连续 level 更新，R4 的真问题不是"能不能连续收"，而是「**25 Hz 相对既有 12.5 Hz 的 2 倍是否过快**」。
→ 这给 PM 一个有锚点的讨论起点：**先问的是"12.5 Hz 现在的观感是否被接受"，而不是从零定义 wing 的闪率上限。**

**两条通道最终汇聚到同一个函数、同一个命令字节**（PM 独立核实后补充的一跳，我复核成立）：
`nest_music_profile.c:95` → `nest_effect.c:194` `nest_effect_apply_music_energy(response->activity)` → `:204` `nest_radio_broadcast_music_energy()`。
这是上述推论成立的**硬证据**。

---

#### 第四层（PM 提出，方向与前三层相反，**必须一起记住**）：这条锚点可能让活变多，不是变少

> 若 wing 是 **pulse-per-frame**，那么 **MUSIC 现在也已经在 12.5 Hz 闪** —— 只是从来没有人把它当问题提出来。
> ⇒ 也就是说 **R4 可能不只是「RHYTHM 的新问题」，而是一个既存状况被 RHYTHM 翻倍**。
> ⇒ 若真如此，**MUSIC 侧同样需要评估，不能只修 RHYTHM**。

**处置（写死，防届时措手不及）**

| 若 wing 答复是 | 影响面 | 动作 |
|---|---|---|
| **set level and hold until next** | 仅 RHYTHM（且可能根本没问题） | R-8 关闭；A9 的 80 ms 节流按带宽/上下文需要自行决定 |
| **pulse per frame** | **RHYTHM + MUSIC 两侧** | ① R-8 **不关闭**，转为跨页问题；② **MUSIC 侧同步评估**（12.5 Hz 是否已过快）；③ 节流参数由 **PM（产品侧）** 定，架构层不自拍数值；④ 两个世界的节流值需一起定，不能各定一个 |

**⚠️ 这条锚点让讨论更容易开始，但它不能替代 wing 的答复，R-8 仍 OPEN —— 而且它可能让活变多而不是变少。不给自己找台阶。**

---

## 九、manual ↔ code 冲突登记

> 规则：核心且无可替代的 manual 以手册为准；**但必须显式指出不一致处**。

| # | 手册写法 | 代码/AGENTS 现状 | 判定与修正建议 |
|---|---|---|---|
| **M-1** | §8.2 音源链路：`MIC → ES7210 → I2S RX → nest_audio → nest_audio_source → nest_beat`（**nest_audio 在 nest_audio_source 之上**） | AGENTS §2 / §2.4 与代码：`nest_audio_source`(**L2**) → `nest_audio`(**L0**)，仲裁器在上（`nest_audio_source.c:10` 是唯一 include） | **手册画的是数据流向，不是依赖方向**。以代码/AGENTS 分层为准（依赖只能向下）。建议：手册下次修订时把 §8.2 的箭头标注为"数据流"以免再被误读。**本报告按代码分层执行** |
| **M-2** | §8.2 只画 `MIC-L / MIC-R` 两路 | 硬件是 **4 路** `ADC_MIC1–4_P/N`（`README.md:86`、DesignSpec §0.4b） | 记矛盾。实现不影响：`nest_beat` 只读 slot 0。建议手册补一句"4 路硬件，v1 取 1 路" |
| **M-3** | §8.9「当前 ES7210 record path 尚未接线」+ §21 STEP 05 | 与现状一致（`nest_audio.h:19`） | ✅ 一致。STEP 05 正是为闭合它而存在 |
| **M-4** | §19.2 H1「ES7210 实际数据 GPIO」仍列为"必须继续验证" | 文档级结论已拿到：IO47（`README.md:96`、DesignSpec `NLI2S0DINNLIO47`）；剩"方向冲突"待实测 | ✅ 一致。**核验 Step 4 就是 H1 的裁定动作**，两者合并执行，不重复排期 |
| **M-5** | §8.5「编号 01–09」属于 RHYTHM | 代码有 `NEST_RHYTHM_NUMBER_MAX 9`（`nest_world_rhythm.h:79`）与 9 个 slot，但设备表容量只有 3（Kconfig:5） | 记矛盾（断链 B6）。**本批不动**，属 H3 |
| **M-6** | §8.4「1 只 → BLE Unicast」 | `nest_effect.c:132-141` RHYTHM 分支只有广播 | **代码缺陷**，非手册问题（断链 B3）。按手册修 |
| **M-7** | ⚠️ **项目内部三份材料对 IO47 方向互相打架** | `README.md:96`=DIN / `AGENTS.md:133`=DOUT / 2026-10-02 MEMORY=CDATA(已作废) | **三者都不是实测结论**。见 §4.2.1。处置：先验 Step 0（probe 0x18）＋ 播 1 kHz 看 IO47 vs IO48 波形裁定；裁定后**回写 `AGENTS.md` 与 `README.md` 使其一致**（H1_H2 门禁文档 §5 第 2 条早已预见这条） |
| **M-8** | SD 引脚：主理人给 CMD/D0 = IO11/IO7 | `README.md:196-197` + DesignSpec K-13：CMD=IO17、D0=IO16，且明写「原表整体错位一格」 | **以 README/DesignSpec 为准**（有 `NLIO17 NLSD0CMD` 网标证据）。IO11 是 I2C MAIN SDA（`nest_i2c.c:12`），物理上不可能同时做 SD 信号 |
| **M-9** | 手册 §13 称「ES7210 / ES8311 可通过 Espressif `esp_codec_dev` 体系管理」 | 项目**不依赖** `esp_codec_dev`：`components/` 只有 `libhelix_mp3`、`managed_components/` 只有 `lvgl__lvgl`、`main/idf_component.yml` 只声明 `lvgl/lvgl 9.2.2`；`esp_codec_dev` 仅在注释里作为**移植来源**出现（`nest_audio.c:9`「ported from esp_codec_dev v1.5.11」、`:79`「from the esp_codec_dev table」） | 记矛盾但**不改现状**：本项目既定模式是**把寄存器序列 flatten 进模块**（ES8311 已这么做）。ES7210 **沿用同一模式**，不新增组件依赖 —— 理由见 §5.6 |
| **M-7** | §13「Espressif `esp_codec_dev` 同时提供 ES8311 playback 与 ES7210 record 的统一 Codec Device API」；§19.1 把「ES7210/ES8311 可通过 `esp_codec_dev` 体系管理」列为**已确认** | 项目**根本没有这个依赖**（`components/` 仅 `libhelix_mp3`；`managed_components/` 仅 `lvgl__lvgl`；`main/idf_component.yml` 仅 `lvgl/lvgl 9.2.2`）。`esp_codec_dev` 只出现在注释里当**出处**（`nest_audio.c:9, 79`），代码是**手工摊平**的 | 手册 §19.1 说的是"**技术上可行**"（这点成立），不是"**本项目已采用**"。**按现状执行**：ES7210 沿用"抄序列、摊平进模块"的既定做法（§5.6）。建议手册下次修订时把 §19.1 那条改成"可通过 esp_codec_dev 管理（本项目选择直接摊平寄存器序列）" |

---

## 十、本次检查了什么、什么仍未验证（如实列出）

**已检查（静态证据，全部带 `文件:行号`）**

- 26 个 `main/*.c` TU 中 RHYTHM 相关的全部调用点（`grep` 逐个符号核实）
- IDF v6.0.2 的 I2S std 驱动源码（`i2s_std.c` / `i2s_common.c`）与 `i2c_master.h`，确认 §4.3 的两条硬约束
- 手册 §8 / §9.6 / §11 / §12 / §13 / §14 / §19.2 / §20 / §21 / §23
- `docs/PLAN/H1_H2_硬件门禁结论_2026-09-19.md` 与 `docs/PLAN/T10_beat_algorithm_2026-10-02.md`
- `README.md` §6 / §11、`../AI/Design/PapillonNestV0_DesignSpec-2026-09-10.md` §0.4b
- ES7210 寄存器名/地址的**外部交叉验证**（Everest 官方 Linux 驱动头 + ESPHome 常量表，两处一致）与 7-bit 地址 **0x40**（Korvo 原理图 + Linux DTS `codec@40` + pschatzmann 驱动，三处一致）
- 项目依赖现状：`components/` = `libhelix_mp3`、`managed_components/` = `lvgl__lvgl`、`main/idf_component.yml` = `lvgl/lvgl 9.2.2` → **无 `esp_codec_dev`**（新增冲突登记 M-7）
- **PM 定稿 PRD**（`STEP05_rhythm_prd_increment_2026-10-03.md`，550 行）：Q1–Q12 全部定案、§7.6 分期（T0/T1/T2）、§8.0 验收分期（S0–S3）→ §七 的批次划分与验收口径全部以上述三表为准，未自行发明判据

**未验证（不许含糊成"已验证"）**

- ❌ **未烧录、未真机运行**。STEP 05 的全部结论都要等 §5 的核验跑完才算数
- ❌ MEMS 麦克风本体是否贴装 —— **原理图答不了**；U7/U11 的器件性质**两说并存且都不采信**（§2.1）
- ❌ **IO47 的信号方向** —— 项目内部三份材料互相打架（§4.2.1），**三方均无实测证据**；本文按"待实测"处理，未据任何一方下结论
- ❌ `MIC_SD` 有效电平 —— **待实测**
- ❌ ES7210 上板地址与 ID 期望值 —— **待实测**（我给的是交叉验证的*建议值*，不是板上实测值）
- ❌ ES7210 初始化序列的具体取值 —— **未拿到一手 datasheet**
- ❌ slot 0 假设 —— **未用真实交织波形验证**（T10 §5 已声明）
- ❌ `nest_beat` 阈值在真实录音上的表现 —— 全部是合成信号初值
- ❌ 方案 A / 方案 B 在真机上的电气行为（IO47 争用）—— 需逻辑分析仪确认

---

## 十一、2026-10-03 夜 · 厂商样例对齐与两项实测发现（增量）

> 增量章节。来源三类：厂商同板型 Arduino 例程（一手代码）、正机原理图 PDF（文本层）、
> IDF v6.0.2 源码。**凡未实测的一律标「待实测」。**

### 11.1 ⭐ IO47 方向：官方样例与原理图网名相反，与本项目代码一致

厂商包 `docs/ESP32-S3-Touch-LCD-1.85C-main/Arduino/examples/` 两份**用途相反**的例程，
引脚定义**完全一致**：

| 文件 | 行 | 定义 |
|---|---|---|
| `08_esp_sr/08_esp_sr.ino`（录音，ES7210） | `:12` | `#define I2S_PIN_DIN GPIO_NUM_39` |
| 同上 | `:13` | `#define I2S_PIN_DOUT GPIO_NUM_47` |
| `03_audio_out_no_tf/03_audio_out_no_tf.ino`（播放，ES8311） | `:10` | `#define I2S_DOUT_PIN GPIO_NUM_47` |
| 同上 | `:11` | `#define I2S_DIN_PIN GPIO_NUM_39` |

⇒ **IO47 = DOUT（播放，去 ES8311 CDATA）；IO39 = DIN（录音，来自 ES7210 SDOUT1）。**

与项目现状对照：

- ✅ 与 `main/nest_audio.c:33` `NEST_AUDIO_I2S_DOUT GPIO_NUM_47` 一致
- ✅ 与 `main/nest_audio.c:39` `NEST_AUDIO_I2S_DIN GPIO_NUM_39` 一致
- ❌ 与原理图网名 `NLI2S0DIN NLIO47` 相反
- ❌ 与 `README.md:96`（把 IO47 标为"数据输入"）相反

**⚠ 两条必须一起看的限定**

1. **这是强证据，不是实测裁定。** 它证明"厂商自己的固件把 IO47 当 DOUT 用"，
   不证明"原理图网名错了"。两者都可能是真的（比如网名沿用了 ESP32 侧命名）。
   **A6-1（播一首歌听有没有声）才是裁定动作**，本节只是把证据摆平。
2. **§7.1 文件变更总表里「T02：…删除 `.din=IO39` 的误配（`nest_audio.c:39`、`:416`）」
   这条指令是错的，应予撤销。** IO39 正是官方例程的 DIN。
   按原指令删掉，等于把录音数据线接到错误引脚上。

**对 M-7（IO47 方向三方打架）的处置建议**：以官方例程为准，
`README.md:96` 与原理图网名列为"待 A6-1 复验的反向证据"，不再作为开工阻塞。

### 11.2 ⭐ `i2c_master_probe()` 把速率写死 100 kHz —— "400 kHz 假设"从未成立

IDF v6.0.2（`IDF_PATH` 由 `../scripts/_idf_env.sh:43` 钉死）：

```
components/esp_driver_i2c/i2c_master.c:1385
    i2c_hal_set_bus_timing(hal, 100000, bus_handle->base->clk_src, ...);
//  I2C probe does not have i2c device module. So set the clock parameter independently
```

`nest_i2c_probe()`（`nest_i2c.c:187`）直接转调它，**不经过任何 device config**。
⇒ **T01 那次全总线扫描（0x00–0x7F）本来就是跑在 100 kHz** —— 与官方例程
`Wire.begin(SDA, SCL)` 的默认速率**完全相同**。

**结论：`NEST_I2C_FREQ_HZ 400000` 不是 ES7210 不应答的原因。** 该假设（今天下午
"最可能原因"排序第 1）**已证伪**，不必再排期验证。

已落地（`e82de9f`）：
- `CONFIG_PAPILLON_NEST_I2C_MAIN_FREQ_KHZ`，默认 **100 kHz**（对齐厂商例程）
- **TOUCH 固定 400 kHz**（8 ms 轮询 CST816，降到 100 kHz 会吃掉轮询预算）
- `nest_lcd.c:47` 那份重复的 `NEST_I2C_FREQ_HZ 400000` 已删除，改走
  `nest_i2c_bus_speed_hz()` —— 它原本让 TCA9554 绕过总线速率设置
- `nest_mic_probe.c` 每次扫描都打一行「scan ran at 100 kHz regardless of Kconfig」，
  防止后来者重复这个假设

⚠ 此项**只改寄存器事务速率**，不改变扫描速率（扫描恒 100 kHz）。
所以它对"ES7210 不应答"这个问题的**判别力是零**，别把它当成修复。

**ES7210 仍不应答，剩下未排除的假设（按可查性排序）**
1. `CE` / 复位脚挂在 TCA9554 的 EXIO2–EXIO7 上，而全项目对 EXIO2–7 **零驱动**
   （`nest_lcd.c` 只用了 `EXIO_TOUCH_RST=BIT(0)` 与 `EXIO_LCD_RST=BIT(1)`）。
   若如此，"不应答"是**固件漏使能**而非"器件没贴" —— 两者处置完全不同。
   ⇒ **第一步是查原理图确认 CE 脚接法，不是改代码。**
2. 数字电源轨（VDDP/VDDD）上电时序 —— 2.87 V 偏置只证明模拟侧（VDDM/VDDA）活着
3. 焊接/器件本身

### 11.3 ⭐ PRD A3-4 的 0.230 基线是测试产物，不是算法性质

PRD `STEP05_rhythm_prd_increment_2026-10-03.md` A3-4 写：
「抖动 ±60 ms 输入：`confidence < 0.5`（宿主单测基线 0.230，`T10_beat_algorithm_2026-10-02.md:94`）」

**该基线不可复现，原因在测试源本身。**

`scripts/test_nest_beat.c:196-204`（`src_clicks`）先加抖动、再做块内范围检查：

```c
const int64_t at   = (int64_t)(k * c->period_samples) + jitter;
const int64_t rel  = at - (int64_t)start;
if (rel < 0 || rel >= (int64_t)frames) { continue; }   // ← 抖动出块的 click 被丢弃
```

抖动 ±960 samples、块长 160 samples ⇒ **绝大多数 click 被丢弃**。
实测输出：`jitter: confidence 0.230, onsets 7`，而 12 s @120 BPM 应放 **24** 个 click。
⇒ 那个"抖动序列"实际是**抽稀序列**（7/24），间隔被拉成大而不规则的 gap，
CV 自然很高。**它不是 ±60 ms 抖动。**

用不丢 click 的合成源重测（`nest_beat_synth`，抖动挂在理想栅格上不漂移）：

| jitter | 实测间隔 sd | CV | confidence | bpm |
|---|---|---|---|---|
| ±0 ms | 0 ms | 0.000 | 0.986 | 120.0 |
| ±30 ms | — | — | 0.954 | 118.8 |
| ±60 ms | 44.9 ms | 0.090 | **0.922** | 116.5 |
| ±120 ms | — | — | 0.840 | 116.5 |
| ±240 ms | — | — | 0.765 | 92.3 |

**为什么 < 0.5 不可能达到**：`nest_beat.c:326` 定义 `consistency = 1 - (sd / mean)`。
CV 0.090 ⇒ 0.91，与实测吻合。要掉到 0.5 以下需要 **CV > 0.5**，
即 500 ms 的拍子上 sd > 250 ms —— 那不是"±60 ms"，那是半拍的散架。

⇒ **A3-4 的绝对阈值需要重切**，二选一：
- **(a) 改判据（推荐）**：改成"±60 ms 的 confidence 必须显著低于节拍器"，
  例如 `< steady − 0.05`；绝对值交给 ±240 ms 档（实测 0.765，仍 > 0.5，故阈值建议定 0.85）
- **(b) 改公式**：把 `consistency` 换成 `1 − CV/k`（k≈0.2），让 ±60 ms 落在 0.5 附近。
  ⚠ 这会同时压低所有场景的 confidence，**A3-2 的 ≥0.6 需一并复校**，不是单边改动

**未动既有 63-check 基线**：`scripts/test_nest_beat.c` 是 A6-2 的门禁项，
修它的抖动源会让它自己的 `< 0.5` 断言失败（0.230 → ~0.92），
属**判据变更**而非 bug 修复，**须先拍板 (a)/(b)**。此处只登记，不擅自改。

### 11.4 官方 ESP-SR 例程与本项目配置逐项对齐（供 T02 手写 ES7210 序列用）

`08_esp_sr.ino:9-21` 与 `:74-92`：

| 项 | 官方值 | 本项目目标 | 一致? |
|---|---|---|---|
| I2C SDA / SCL | IO11 / IO10 | 同 | ✅ |
| `ES7210_I2C_ADDR` | `0x40` | 扫描 0x40–0x43 | ✅ |
| `ES7210_SAMPLE_RATE` | `16000` | 16 kHz | ✅ |
| `ES7210_MCLK_MULTIPLE` | `256` | MCLK = 256·fs | ✅ |
| `ES7210_BIT_WIDTH` | `16B` | 16 bit | ✅ |
| `ES7210_I2S_FORMAT` | `I2S_FMT_I2S`（Standard） | H2 选型 Standard | ✅ |
| `ES7210_MIC_BIAS` | `2V87` | 实测偏置 2–3 V | ✅ |
| `ES7210_MIC_GAIN` | `36DB` | 待定 | — |
| `ES7210_ADC_VOLUME` | `40` | 待定 | — |
| I2S slot | `STEREO` | T02 目标 2 slot 取 slot 0 | ✅ |
| **I2C 速率** | **`Wire.begin(SDA,SCL)` 无第三参 ⇒ 100 kHz** | 现已切 100 kHz | ✅（本次对齐） |
| I2S DIN / DOUT | **IO39 / IO47** | 同（见 §11.1） | ✅ |

官方初始化序列关键两步（`docs/REF/es7210.cpp` 尾部，PRD/架构文档已引用）：
`RESET_REG00 = 0x71` → `0x41`（Enable device）；`MIC12_POWER_REG4B` / `MIC34_POWER_REG4C` = `0x0F`。
⚠ **不开 ALC**（会压掉能量动态，直接破坏 onset 检测）。

### 11.5 本轮产物

| 文件 | 内容 |
|---|---|
| `main/nest_beat_synth.c/.h`（新） | L2 合成注入源，纯 C 无 ESP-IDF，显式 xorshift32 |
| `scripts/test_nest_beat_synth.c`（新） | **68 checks / 0 failures**：A3-2 / A3-3 / A3-3b / A3-4 排序 + 抖动扫描 / 双声道 slot-0（PRD U7）/ 复位后可重收敛 |
| `main/Kconfig.projbuild` | `PAPILLON_NEST_I2C_MAIN_FREQ_KHZ`（默认 100） |
| `main/nest_i2c.c/.h` | MAIN/TOUCH 速率分离 + `nest_i2c_bus_speed_hz()` |
| `main/nest_lcd.c` | 删除重复的 `NEST_I2C_FREQ_HZ` |
| `main/nest_mic_probe.c` | 扫描日志增补"IDF 写死 100 kHz"事实行 |

**未做**：`nest_beat_capture`（T03 的另一半，需先解决 ES7210 通路）、
T04/T05、README/AGENTS 回写（属 T05，等 A7 实测值）。

---

## 十一（续）· 11.6 ✅ U7 / U11 器件身份已确认：表贴模拟 MEMS 麦克风

> 收口 PRD `U1`。此前只能靠 net 成员反推（`ADC_MICBIAS12` 含 `U12.pin24` + `U7.pin1` +
> `U11.pin1` ⇒ 受偏置方），属**间接推断**。本轮拿到的是**元件本体标注**——位号旁边
> 直接写着的引脚定义，不经过任何推理。

### 11.6.1 实证（V2 原理图文本层原文）

`docs/ESP32-S3-Touch-LCD-1.85C-main/hardware/schematics/
ESP32-S3-Touch-LCD-1.85C-V2--Schematic.pdf_.pdf`（`pypdf` 提取），两处独立出现：

```
VDD1
GND1 2
GND2 3
OUT 4
U11                       ← 紧邻 ADC_MIC1_N / ADC_MICBIAS12
```
```
VDD1
GND1 2
GND2 3
OUT 4
U7                        ← 紧邻 ADC_MIC2_N / ADC_MIC2_P
```

**全板只有这两个器件匹配 `VDD / GND / GND / OUT` 这个 4 脚模式。**

旁证（同一份文本层，说明这份原理图**是标型号的**，所以"没标"本身有信息量）：

| 位号 | 型号 | 位号 | 型号 |
|---|---|---|---|
| U1 | ETA6098 | U8 | TCA9554PWR |
| U2 | MP1605GTF-Z | U9 | ES8311 |
| U3 | W25Q128JVSI | U10 | NS4150B |
| U4 | ESP32-S3R8 | U12 | ES7210 |
| U5 | PCF85063ATL | U13 | MP1605GTF-Z |
| **U7** | **（无型号）** | **U11** | **（无型号）** |

### 11.6.2 三条判据

| 结论 | 判据 |
|---|---|
| **模拟**（非数字） | 4 脚中只有 `OUT`，**无 `CLK` / `SD` / `WS` / `SCK`**。PDM 数字麦必须有 CLK，I2S 数字麦需 ≥4 脚含 WS+SCK。缺时钟脚 ⇒ 只能输出已偏置的模拟电平 |
| **MEMS 麦克风**（非 LDO/其他） | ① `VDD` 由 `U12.pin24 MICBIAS12`(2.87 V) 供电 = 典型 MEMS 麦偏置接法；② 双地脚 `GND1/GND2` 是 MEMS 麦封装的常态；③ `OUT` 经耦合电容汇入 `ADC_MIC1/2_P/N` —— LDO 的输出绝不会接到 ADC 的模拟输入脚（那是把电源灌进传感器输入端） |
| **表贴（SMD）** | 该引脚排列的 MEMS 麦只有 LGA/DFN 类表贴封装（约 3.5×2.65×0.98 mm 量级），不存在直插形态。周边器件亦全为 SMD：`L5/L6` 标 `0R`（贴片零欧跳线）、`C38/C39/C40/C83/C87` 贴片电容 |

### 11.6.3 ⚠️ 位号随硬件版本变 —— 这正是此前误判的根源

同一厂商包里的 **V1** 原理图（`...V1--Schematic.pdf_.pdf`）：

- `U7` = **`PCM5101APWR`**（I2S DAC，播放）—— 与 V2 的 U7 毫无关系
- `U11` 出现 **0 次**；`MICBIAS12` 出现 **0 次**；`OUT 4` 模式 **0 次**

⇒ **V1 板根本没有麦克风。** 上表结论**只对 V2 成立**（本项目 `main/nest_audio.c:4`
注明 `Hardware (ESP32-S3-Touch-LCD-1.85C V2)`）。跨版本引用位号前务必确认版本。

### 11.6.4 仍未确认（不许写成已确认）

| # | 项 | 状态 |
|---|---|---|
| 1 | **U7 / U11 的具体型号** | ⚠️ 原理图未标注。U13/U9/U12 等带型号的都标了，这两个没标 ⇒ 无法从原理图取得 |
| 2 | **实物是否贴装** | ⚠️ **未确认。** 原理图有此位号 ≠ 板上焊了。判定需：① 目视；② 万用表量 `U7/U11 pin4(OUT)` ↔ `U12 MIC1P/N(pin16/15)`、`MIC2P/N(pin19/20)` 导通（❌ 量 `U7.pin1 ↔ U12.pin24` 无判别力——bias net 对"麦受偏置"和"LDO 产偏置"两说都有预言） |

> 注：U1 中「MEMS 麦克风本体是否真的贴装」这一半仍未闭合，
> 「U7/U11 是模拟 MEMS 麦克风」这一半**已闭合**。

---

## 十一（续）· 11.7 ⛔ 推翻一条旧结论：ES7210 **在** MAIN 总线上，"扫不到"是异常不是答案

> 2026-10-03 夜，主理人指出「ES7210 挂在 I2C SDA=IO11 / SCL=IO10」。核实后**成立**，
> 且它是原理图级实证。由此**10-03 下午那条「ES7210 不在总线上」作废**——
> 那是把"I2C 不应答"错误地外推成了"器件不在"。两者差着一个电源轨。

### 11.7.1 实证

**① 原理图 net label 组**（V2 文本层）——一个网络的全部别名，格式 `NL<name>`：

```
NL EXIO0SDA  NL IO11  NL RTC0SDA  NL SDA  NL TP0SDA
NL EXIO0SCL  NL IO10  NL RTC0SCL  NL SCL  NL TP0SCL
```

⇒ **IO11 与全局 `SDA` 同一网络；IO10 与 `SCL` 同一网络。** 同网络还挂着
`RTC0SDA/SCL`（PCF85063，U5），这与"0x51 在总线上应答"完全吻合。

**② ES7210 引脚区紧邻 SDA/SCL 网络**（V2 文本层，U12 前后）：

```
... I2S_MCLK I2S_MCLK / I2S_BCK / I2S_LRCK / I2S_LRCK / I2S_BCK / SCL / PA_CTRL
    AD0 1 / AD1 2 / CDATA 3 / CCLK 4 / MCLK 5 / VDDP 6 / VDDD 7 / GNDD 8 /
    SCLK 9 / LRCK 10 / SDOUT1-TDMOUT 11 ... MICBIAS12 24 ... EP 33 / U12 / ES7210
... A3V3 / AGND / A3V3 / SDA SDA / SCL / SCL / SCL / SDA / SDA / MIC_SD / I2S_DIN ...
```

`CDATA`(pin3) / `CCLK`(pin4) 即 ES7210 的 I2C 数据/时钟脚。

**③ 厂商例程**（一手代码）：`08_esp_sr.ino:15-16`
`#define I2C_PIN_SDA GPIO_NUM_11` / `#define I2C_PIN_SCL GPIO_NUM_10`。

**④ 本项目**：`main/nest_i2c.c:14-15` `NEST_I2C_MAIN_SDA GPIO_NUM_11` /
`NEST_I2C_MAIN_SCL GPIO_NUM_10`。

⇒ 四方一致。**ES7210 物理上就挂在 I2C_NUM_0（IO11/IO10）上，与 TCA9554、PCF85063 同总线。**

### 11.7.2 因此矛盾变了：不是"不在"，而是"在却不答应"

同一条总线上，0x20(TCA9554) / 0x51(PCF85063) 应答，0x40–0x43 全部 NACK。
且扫描是 100 kHz（§11.2），与厂商例程同速。⇒ **"不在总线上""速率不对"两条都排除。**

### 11.7.3 ⭐ 最自洽的新假设：数字电源 VDDD 没上电

这是唯一能**同时解释全部三个观测**的解释：

| 观测 | 解释 |
|---|---|
| 用户量到 U12.pin24 `MICBIAS12` = 2.87 V | MICBIAS 由 **VDDM(pin23)** 供电 ⇒ **模拟侧有电** |
| I2C 完全不 NACK 也不 ACK（0x40–0x43 全 NACK） | I2C 接口由 **VDDD(pin7)** 供电 ⇒ **数字侧可能没电** |
| 官方例程"芯片工作" | 需核实是否真的读到 chip ID（见下） |

⇒ **MICBIAS 有输出 ≠ I2C 能通信。** 这两个电源轨在 ES7210 上是分开的
（`VDDP` pin6 / `VDDD` pin7 / `VDDA` pin22 / `VDDM` pin23）。
此前"量到 2.87 V 偏置 ⇒ 芯片是好的"这一步，跳过了数字侧。

**原理图里 ES7210 附近有 `L5 0R` / `L6 0R` 两个 0 欧跳线**（同一文本层）。
0R 跳线在这类板上常用来做版本选配——**没焊就是开路**。这是"同一 PCB 多个版本"的典型手法。

### 11.7.4 判别动作（按性价比排序，全部需万用表/目视）

1. **量 U12 四个电源脚对地电压**：`VDDP(pin6)` / `VDDD(pin7)` / `VDDA(pin22)` / `VDDM(pin23)`
   - `VDDD ≈ 0` ⇒ **数字侧没上电**，查 A3V3 → VDDD 路径上的 `L5`/`L6` 及 0R 电阻是否焊接
   - `VDDD ≈ 3.3 V` 而仍不应答 ⇒ 转下一条
2. **量 U12 pin3(CDATA) ↔ IO11、pin4(CCLK) ↔ IO10 通断** —— 排除虚焊
3. **目视 U12 本体及周边 0R/磁珠**是否焊接（L5、L6）
4. 复核"官方例程芯片正常工作"的判定依据：**是否真的读回了 chip ID**
   （ES7210 ID 在 `0x3D`–`0x3F`）。若只是"例程没崩"，则不构成 I2C 通信成功的证据。

### 11.7.5 需要更正的既有表述

| 位置 | 旧表述 | 更正为 |
|---|---|---|
| MEMORY.md / 10-03 下午结论 | "`0x40`/`0x41` 无应答 ⇒ ES7210 **不在总线上**（NO-GO-A）" | "ES7210 **在**总线上（IO11/IO10，原理图+厂商例程实证）；**不应答**是待查异常，最可能是数字电源 VDDD 未上电" |
| `nest_mic_probe.c` NO-GO-A 文案 | 措辞暗示"器件不在" | 应改为"在总线上但不应答"，并指向电源/焊接方向（**待改**，属 T05） |

⚠ **MIC_ABSENT 的判定不变** —— 链路仍然不通，STEP 05 仍走 Q1=C 分层降级。
变的是**归因**：从"没这个器件"改成"器件在但没上电/没焊好"，后者**可修**。

### 11.7.6 主理人确认：RTC(0x51) / ES8311(0x18) / ES7210(0x40) **三者同挂 IO11/IO10**

确认成立，与 §11.7.1 的四方证据一致，并补一条：原理图 net label 组里
`IO11` 与 `RTC0SDA` 同网络、`IO10` 与 `RTC0SCL` 同网络（PCF85063 = U5），
与"0x51 稳定应答"完全吻合 —— **这条总线的活性是被 0x51 证明过的**，
所以 0x18 / 0x40 不应答**不是总线问题**。

#### ⛔ 排除一条假设：codec 的 CE 没有挂在 TCA9554 上

上一轮把「`CE` 挂 EXIO2–7 而全项目零驱动」列为第一假设。原理图 net label 组给出了
TCA9554 的**完整分配**，假设**不成立**：

| EXIO | 网络 | 用途 |
|---|---|---|
| EXIO1 | `TP0RST` | 触摸复位 |
| EXIO2 | `LCD0RST` | LCD 复位 |
| EXIO3 | `SD0D3` | SD 卡 D3 |
| EXIO4 | `RTC0INT` | RTC 中断 |

（与代码一致：`nest_lcd.c` 只用 `EXIO_TOUCH_RST=BIT(0)` / `EXIO_LCD_RST=BIT(1)`。）

⇒ **没有任何 EXIO 接 codec 的 `CE`。** 从"固件漏使能"方向上排除。

#### ⭐ 改写后的问题：这是**共因**，不是两个独立故障

同一条总线上：**RTC 应答，两个 codec 都不应答**。两个不同厂商、不同型号、
不同地址的器件同时"不在"，几乎不可能是巧合 —— 要找的是**codec 有而 RTC 没有**的那个条件。

RTC(PCF85063) 与两个 codec 的结构性差別只有两个：

| 候选共因 | 说明 | 判别动作 |
|---|---|---|
| **模拟电源 A3V3** | 原理图 ES8311 侧与 ES7210 侧都出现 `A3V3`，来自 **U13 MP1605GTF-Z**（模拟 3.3 V 降压）。RTC 挂在 3V3（数字）上，两个 codec 挂 A3V3。**U13 不工作 ⇒ 两个 codec 同时哑** | 量 `A3V3` 对地电压（预期 ≈3.31 V，见 README 主 3.3V 那条的计算式）；若 ≈0，查 U13 及 `L7`/`R39`/`R62` |
| **MCLK** | 两个 codec 都吃 `I2S_MCLK`(IO2)，RTC 不需要。**⚠ 但 I2C 应答通常不需要 MCLK**，故此项可能性较低，仅作备选 | 量 IO2 在播放时是否有 4.096 MHz |

⚠ **与"量到 MICBIAS12 = 2.87 V"的冲突必须记下来**：MICBIAS 由 `VDDM`(pin23) 供电，
若 A3V3 没电它不该有 2.87 V。两种可能：(a) 那次量测是在官方例程运行下取得的
（例程先写寄存器开了 bias）；(b) 量测点/条件不同。**这项冲突本身就是下一个判别点**，
不能默认 A3V3 一定是好的。

#### 判别动作（重排，全部需万用表）

1. **量 `A3V3` 对地电压** —— 一把区分"两个 codec 同时没电"与"有电但不应答"
2. 量 **U12 `VDDD`(pin7)** 与 **U9 `DVDD`(pin4)/`AVDD`(pin11)** 对地电压
3. 量 **U9 `CE`(pin20)** 电平 —— 原理图扁平文本未抓到该脚网络，**只能实测**
   （ES8311 的 CE 拉低则整片不响应 I2C，这是 0x18 不应答最直接的候选）
4. 量 **U12 pin3(CDATA)↔IO11、pin4(CCLK)↔IO10** 通断 —— 排除虚焊
5. 目视 U12 / U9 周边 0R 跳线（`L5`、`L6`、`R33 0Ω`）是否焊接

#### ⚠ 遗留矛盾：IO39 到底是 `MIC_SD` 还是 `I2S_DIN`

ES7210 区文本里出现 `MIC_SD` 与 `MIC_SDI2S_DIN` 相邻，而 net label 组写
`NLIO39 NLMIC0SD` —— 与厂商例程 `08_esp_sr.ino:12` 的 `I2S_PIN_DIN GPIO_NUM_39`
**仍相反**。两种可能：同一物理网络在不同图纸处用了两个名字，或其中一个标错。
**仍以厂商例程为准（可工作），待 A6-1 复验。** 扁平 PDF 文本无法判定，不再从文本推断。
