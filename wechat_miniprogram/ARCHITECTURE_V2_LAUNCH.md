# PAPILLON Lumi 小程序 · V2.0 架构与上线方案

> 目标：**快速上线并获得用户**，同时 100% 遵循已冻结的 V2.0 设计规范（THE LIVING SPECIMEN）。
> 核心策略：**换皮不换核** —— 保留已验证的 BLE/OTA/灯效引擎，只把"外壳"换成 V2.0 纸感编辑长卷。
> 适用阶段：本次落地 Phase 1–2（令牌 + 展示组件）；后续 Phase 3–9 见文末路线图。

---

## 0. 现状与约束（先对齐事实）

| 项 | 现状 | 含义 |
|---|---|---|
| 代码形态 | `pages/index/index.{wxml,wxss,js}` 单页巨石（~4000 行） | 业务逻辑全堆在 index.js |
| 视觉风格 | v1：深蓝卡片 + Sensor Dashboard + `BLE`/`WS2812C`/`LED package` 外露 | **与 V2.0 冻结规范冲突** |
| 工程内核 | BLE 状态机 / 状态包解析 / OTA / 日出日落 / 灯效数学引擎 / 2 个云函数 | 审计确认正确，**必须 KEEP** |
| 性能/审核 | 包体 ~470KB、性能 90+、隐私授权前置、`optimization_report.md` 已就绪 | 上线基础已具备 |
| V2.0 交付物 | `V2.0_*.md` + `V2.0_home_prototype.html` + `V2.0_visual_spec.pdf` | 设计已冻结，本次只"翻译"成小程序代码 |

**硬约束（来自 `PAPILLON_Lumi_V2.0_Coding_Specification_FREEZE.md` §27 禁止事项）：**
不动 BLE 协议、不改 UUID、不删 OTA/日出日落、不增 TabBar、不把首页改成 Dashboard、不引入紫蓝渐变/glassmorphism/大量圆角 Card、不让 WXML 直接访问 BLE/Protocol、不因视觉重构破坏已有功能。

---

## 1. 上线策略（关键决策）

```
          ┌─────────────────────────────────────────────┐
          │   V2.0 = 同一套 BLE 内核 + 全新的"编辑式长卷"皮肤   │
          └─────────────────────────────────────────────┘

   内核（KEEP，零改动）              外壳（REPLACE，本次重做）
   ───────────────────              ──────────────────────
   • BLE 扫描/连接/订阅              • 首页 9 章节编辑长卷
   • 状态包 v1/v2/v3 解析           • PAPER/INK 五色 + 光效稀缺
   • OTA 分片 + 0x19 触发           • Butterfly 主角（蝶形光点）
   • 日出日落窗口/守候              • 工程术语全部折叠
   • 灯效数学引擎（极光/行星/…）     • 去卡片化 / 罗马页码 / 拉丁注
   • 色彩空间转换                    • 不规则留白呼吸节奏
   • 云函数 getSunTimes/getFirmwareUrl
```

**为什么"换皮不换核"最快：**
1. 审计已证明 `simulation-section` 的 LED 仿真板**就是** V2.0 的 Butterfly 主角——光点数学已正确，只缺把"芯片贴片"换成"蝶形光晕"、把工程标签换成诗意标签。
2. 全量重写 WXML 会逼着在旧架构上改动可用 BLE 流程，风险高、上线慢。
3. 分层架构（Domain/Services/Protocol 解耦）是"锦上添花"，**不是上线阻塞项**，可上线后增量迁移。

**结论**：保持单页可运行，分阶段把 `index.wxml/wxss` 重排为 9 章节 + 抽组件；`index.js` 的 BLE/OTA 逻辑基本不动，只通过一层 **ViewModel** 把 `this.sessions` 喂给新组件。

---

## 2. 目标架构（分层，但分阶段落地）

```
UI 层            wxml/wxss — 编辑式长卷、PL 页码、蝶形光晕、COSMOS、Nature Clock
  ↓  (本次落地)
Experience 层     presentation/home-view-model.js — 把 sessions 翻译成体验语义（九星呼吸/极光…）
  ↓  (本次落地：仅做映射，不重写逻辑)
─────────────  以下为现有 index.js 内部函数，标"待抽"，不影响上线  ─────────────
Application 层   连接/守候/OTA 触发/校准  （现有 index.js 方法）
Domain 层        Status/Sun/Effects/Device Session 模型  （现有纯函数）
Services 层      BLE/OTA/Cloud 服务  （现有 startScan/connectDevice/startOta…）
Protocol 层      UUID/命令字节/状态包位/ACK  （现有常量与解析）
  ↓
传输             BLE / Wi-Fi
```

> 上线版本只强约束「UI 不直接写 BLE / WXML 不读 BLE state」这一条（Freeze §22）。Domain/Services 彻底解耦作为 V2.1 Backlog，不阻塞 v2.0 发布。

---

## 3. 目录结构（V2.0 推荐 + 当前可运行优先）

```
miniprogram/
├── styles/
│   └── tokens.wxss              ← 新增：V2.0 设计令牌（rpx 化，本轮回填）
├── components/
│   ├── section-header/          ← 章节题头三联（eyebrow + 中文标题 + 拉丁注 + PL 页码）
│   ├── editorial-divider/       ← 分隔线 / 双规 / 虚线 / 拉丁注释条
│   ├── disclosure/              ← 编辑式折叠披露（DEVICE/MAINTENANCE 工程信息容器）
│   ├── butterfly-stage/         ← BUTTERFLY 主角（INK 深底光点蝶形 + 呼吸）  [Phase 3]
│   ├── experience-list/         ← 体验列表（九星呼吸/极光/星河/日出/日落）    [Phase 4]
│   ├── cosmos/                  ← 九世界星图                                [Phase 4]
│   ├── environment-readout/      ← 温湿度编辑式读数                          [Phase 4]
│   ├── nature-clock/            ← 日出日落天象弧                             [Phase 4]
│   ├── light-controls/          ← 色盘 + 亮度                               [Phase 4]
│   ├── device-card/             ← DEVICE 折叠                               [Phase 5]
│   └── maintenance/             ← MAINTENANCE 折叠                          [Phase 5]
├── presentation/
│   └── home-view-model.js       ← 把 sessions 映射成 9 章节 ViewModel       [Phase 3]
├── pages/index/                 ← 9 章节长卷，消费 ViewModel
├── services/  protocol/         ← 从 index.js 迁出的逻辑（V2.1 Backlog）
├── assets/                      ← 现有 PNG/SVG 保留（butterfly-*.png 复用）
├── app.js  app.json  app.wxss   ← 窗口换 PAPER 底；@import tokens
└── sitemap.json
```

---

## 4. 上线分阶段（每阶段保持可运行）

| Phase | 内容 | 风险 | 上线阻塞？ |
|---|---|---|---|
| 0 | `git branch v2.0-ui-freeze`（备份可运行版本） | 无 | — |
| **1** | **tokens.wxss + app.wxss 换肤（PAPER 底/INK 字/禁深蓝）** | 低（纯 CSS 变量，旧类不删） | 否 |
| **2** | **抽展示型组件**：section-header / editorial-divider / disclosure | 低（纯展示，零逻辑） | 否 |
| 3 | 抽 butterfly-stage（复用 boardLedDots 数学，换蝶形视觉）+ home-view-model | 中 | 否 |
| 4 | 抽 experience-list / cosmos / environment-readout / nature-clock / light-controls | 中 | 否 |
| 5 | 抽 device-card / maintenance（工程信息折叠） | 低 | 否 |
| 6 | homepage 9 章节重组（严格顺序 + PL 编号 + 不规则留白） | 中（布局重构） | 否 |
| 7 | 接回 BLE/OTA（ViewModel 桥，index.js 逻辑原样喂数据） | 中 | 否 |
| 8 | Visual QA（Freeze §26 清单）+ 真机 QA（No device/1 Butterfly/Reconnect/CMD/ACK/Temp/Hum/Sun/OTA/Cal/Logs） | — | **是** |
| 9 | 提审上线（沿用 `optimization_report.md` §5 三件套 + 演示视频） | — | 发布 |

> **本次交付**：Phase 1（令牌）+ Phase 2（展示组件）已落地，作为后续章节组件与 9 章节重组的底座。

---

## 5. KEEP / REPLACE / DEFER 清单（对齐 `V2.0_engineering_ui_audit.md`）

| 类别 | 资产 | 本次处理 |
|---|---|---|
| **KEEP** | BLE 状态机、状态包解析、OTA、日出日落、灯效数学、色彩转换、云函数 | 原样保留，仅通过 ViewModel 暴露给 UI |
| **REPLACE** | 深蓝 `#172033`/青绿/蓝/红状态色 → PAPER/INK/五色；`simulation-section` 芯片图 → 蝶形光晕；卡片 → 编辑式分隔线；`BLE/WS2812C` 字面 → 诗意标签 | 本轮回填令牌 + 组件 |
| **MOVE** | `calibration`/`log`/OTA → MAINTENANCE；Device ID/RSSI/BLE/FW → DEVICE 折叠 | Phase 5 |
| **REMOVE** | 首页 `flag-row` 工程状态条、Sensor Dashboard 语气 | Phase 5/6 |
| **DEFER** | Domain/Services/Protocol 彻底解耦、多页导航、i18n、Storage 抽象 | V2.1 Backlog |

---

## 6. 上线检查（沿用已验证基线）

- **包体**：主包 < 2MB（当前 ~470KB，加组件后预估 < 700KB，安全）。
- **性能**：`lazyCodeLoading: requiredComponents` 已开；setData 不携带 `sessions` 大对象（已优化）；静态灯效签名去重已做。
- **隐私**：蓝牙 / 位置(`getFuzzyLocation`，模糊定位) / Wi-Fi 三接口口径已齐（见 `optimization_report.md` §5.3）。注意 `requiredPrivateInfos` 仅接受 8 个定位类接口，Wi-Fi 接口不在其内。
- **审核**：服务类目（个人=工具 / 企业=物联网）、演示视频脚本（10 模块逐体验）已就绪。

---

## 7. 风险与对策

| 风险 | 对策 |
|---|---|
| 一次性重写 WXML 破坏可用 BLE 流程 | 分阶段、每阶段真机验证；旧逻辑不删只外包给组件 |
| 光效色越界 / 工程术语外露 | 以 Freeze §27 禁止项 + `V2.0_design_tokens.md` §8 NEVER DO 为自检清单，CI/grep 门控 |
| 组件化后 setData 路径变多导致性能回退 | 保持分区 setData；ViewModel 仅输出视图所需字段 |
| 真机字体缺失 | 字体栈全部系统回退（Songti SC / Noto Serif SC / IBM Plex Mono 缺失时回 Georgia/serif/monospace），不阻塞布局 |

---

*本方案为 V2.0 上线架构基线。Phase 1–3 已落地于 `miniprogram/styles/tokens.wxss`、`miniprogram/components/{section-header,editorial-divider,disclosure,butterfly-stage}/`、`miniprogram/presentation/home-view-model.js`。*
