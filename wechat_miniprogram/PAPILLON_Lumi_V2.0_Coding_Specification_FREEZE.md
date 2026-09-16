# PAPILLON Lumi 微信小程序 V2.0 Coding Specification
## Design Consistency Patch + Implementation Freeze

**状态：CODING FREEZE**  
**范围：微信小程序 UI / Presentation / Experience 层重构**  
**原则：不推翻现有 BLE / OTA / Protocol 能力，不新增产品大功能。**

---

# 0. 核心原则

> **“我不知道它是怎么做到的，但我知道怎么和它相处。”**

V2.0 不是传统设备控制 App，而是 PAPILLON 的 Living Product / World Portal。

Coding 目标不是把设计稿静态复刻出来，而是把现有工程能力重新组织成：

**Living Product / World Portal / Living Specimen**

用户看到：
- 会呼吸的 Butterfly
- 可以进入的世界
- 有生命关系的 Experience
- 自然、克制、连续的空间

用户不应该看到：
- BLE 状态机
- Service UUID / Characteristic UUID
- RSSI
- Protocol / Session
- OTA transport
- engineering state machine
- 复杂错误码

工程复杂度留在代码内部。

---

# 1. V2.0 Coding 范围

## 必须完成

Homepage 统一为 9 Chapters：

```text
01 PAPILLON
02 BUTTERFLY
03 EXPERIENCE
04 COSMOS
05 ENVIRONMENT
06 LIGHT
07 NATURE
08 DEVICE
09 MAINTENANCE
```

`LIGHT` 必须作为独立章节。

## 必须保留

- BLE
- Device discovery / connection
- Device state parsing
- OTA
- Sunrise / Sunset
- Existing light-effect commands
- Temperature / humidity
- Calibration / logs
- Existing protocol implementation
- Existing device command compatibility

## 本阶段禁止新增

- 云端账号
- 社交
- Marketplace
- 多设备云同步
- 新大型功能
- TabBar
- Dashboard
- 大量 Card UI
- 新 BLE Protocol
- 新产品功能

---

# 2. 工程重构目标

当前 Page 层存在较大的职责集中问题。V2.0 不允许继续把所有业务逻辑堆在 `pages/index/index.js`。

目标：

```text
UI / WXML
   ↓
Presentation / ViewModel
   ↓
Experience
   ↓
Application
   ↓
Domain
   ↓
Services
   ↓
Protocol / BLE / OTA
```

规则：

> WXML 不直接理解 BLE / Protocol。  
> Page 不直接承担设备业务逻辑。  
> Domain 不依赖 UI。

---

# 3. 推荐目录结构

在不破坏现有项目运行能力的前提下逐步整理：

```text
miniprogram/
├── pages/index/
│   ├── index.wxml
│   ├── index.wxss
│   └── index.js
├── components/
│   ├── butterfly-stage/
│   ├── experience-list/
│   ├── cosmos/
│   ├── environment-readout/
│   ├── nature-clock/
│   ├── section-header/
│   ├── editorial-divider/
│   └── disclosure/
├── presentation/
│   ├── home-view-model.js
│   ├── device-view-model.js
│   ├── environment-view-model.js
│   └── experience-view-model.js
├── experience/
│   ├── experience-manager.js
│   ├── experience-state.js
│   └── experience-mapper.js
├── domain/
│   ├── device-state.js
│   ├── butterfly-state.js
│   ├── environment-state.js
│   └── nature-state.js
├── services/
│   ├── ble/
│   ├── ota/
│   ├── lighting/
│   ├── nature/
│   └── storage/
├── protocol/
│   ├── commands.js
│   ├── parser.js
│   └── constants.js
├── styles/
│   └── tokens.css
└── utils/
```

如果现有目录不同，优先保持可运行，再按职责迁移。

---

# 4. Homepage 信息架构

## Section IDs

统一：

```text
papillon
butterfly
experience
cosmos
environment
light
nature
device
maintenance
```

禁止第二套 section 命名。

## 页面顺序

```text
PAPILLON
  ↓
BUTTERFLY
  ↓
EXPERIENCE
  ↓
COSMOS
  ↓
ENVIRONMENT
  ↓
LIGHT
  ↓
NATURE
  ↓
DEVICE
  ↓
MAINTENANCE
```

## PL 编号

```text
PL. I    PAPILLON
PL. II   BUTTERFLY
PL. III  EXPERIENCE
PL. IV   COSMOS
PL. V    ENVIRONMENT
PL. VI   LIGHT
PL. VII  NATURE
PL. VIII DEVICE
PL. IX   MAINTENANCE
```

PL 编号属于 Editorial language，不承担业务逻辑。

---

# 5. PAPILLON Hero

目标：

> 第一眼理解这是 Living Specimen，而不是设备控制面板。

建议结构：

```text
PAPILLON
THE LIVING SPECIMEN
Papilio luminis

Butterfly visual

Specimen No. XXXX
```

Hero 不允许完全静态。使用极低幅度呼吸：

```text
duration: 3200ms
amplitude: very low
```

禁止大幅缩放、强发光、无限旋转、loading 式动画。

目标：

> 用户能感觉它“不是一张图”。

---

# 6. BUTTERFLY

Butterfly 是产品主体，不是 LED preview / hardware diagram / device card。

视觉优先级：

```text
Butterfly
  ↓
Life state
  ↓
Identity
  ↓
Environment
```

推荐 ViewModel：

```js
{
  presence: 'CONNECTED',
  visualState: 'BREATHING',
  specimenName: 'Papillon',
  macSuffix: '4319A6'
}
```

WXML 不直接读取 BLE session。

---

# 7. EXPERIENCE

产品语义：

> **选择“它怎么活”。**

不是选择 LED effect ID。

当前保留：

```text
九星呼吸
极光漫游
星河
日出
日落
```

推荐：

```js
[
  {
    id: 'nine-star',
    title: '九星呼吸',
    semantic: 'CALM',
    active: true
  },
  {
    id: 'aurora',
    title: '极光漫游',
    semantic: 'NATURE',
    active: false
  }
]
```

WXML 不出现 CMD / opcode / BLE mode。

---

# 8. COSMOS

COSMOS = **World Selector**

不是 9 个灯效按钮。

选择后展示：

```text
MARS
赤色世界

A world of rust and stillness.
```

工程 command 由 Application / Service 层负责。

冻结规则：

```text
COSMOS ≠ Effect Selector
COSMOS = World Selector
```

---

# 9. ENVIRONMENT

产品定义：

> **它正在感知的空间。**

不要做传统 TEMP CARD / HUMIDITY CARD。

建议：

```text
23.6°C        36%

TEMPERATURE
HUMIDITY

DRY
```

Humidity 冻结：

```text
< 40%       DRY
40–65%      COMFORT
> 65%       HUMID
```

所有旧实现统一到此规则。

---

# 10. LIGHT

产品定义：

> **调整它的光。**

不是第二套 Effect Selector。

包含：

```text
COLOR
BRIGHTNESS
```

保留现有 Color Wheel / Color Picker 和 Brightness 控制，不新增复杂调色系统。

视觉权重低于：

```text
BUTTERFLY
EXPERIENCE
COSMOS
```

---

# 11. NATURE

产品定义：

> **与日光同息。**

保留：

```text
Sunrise
Sunset
```

不要重新做成 Calendar / Alarm / Schedule。

现有 Sunrise / Sunset command 保持兼容。

---

# 12. DEVICE

用户可见：

```text
CONNECTED
STANDING BY
OFFLINE
```

以及必要的：

```text
Temperature
Device identity
```

首页禁止直接展示：

- RSSI
- Service UUID
- Characteristic UUID
- MTU
- Protocol version
- raw packet
- BLE error code

这些进入 Diagnostics / Logs。

---

# 13. MAINTENANCE

Maintenance 是工程信息容器：

```text
SOFTWARE
CALIBRATION
DIAGNOSTICS
LOGS
OTA
```

原则：

> Maintenance 可以工程化；其他页面尽量不要工程化。

---

# 14. 状态体验映射

工程状态和用户语言分离。

## Domain State

```text
CONNECTED
DISCONNECTED
CONNECTING
OTA
ERROR
```

## Experience State

```text
PRESENT
AWAITING
RETURNING
UPDATING
RESTING
```

## UI

不要把工程状态直接作为主视觉。

例如：

```text
DISCONNECTED
```

内部仍然保留：

```js
connectionState = 'DISCONNECTED'
```

但体验层可映射为：

```text
AWAITING
```

用户语言可以是：

```text
正在等候
```

---

# 15. Presentation / ViewModel

建立统一入口：

```js
getHomeViewModel() {
  return {
    hero: {},
    butterfly: {},
    experience: {},
    cosmos: {},
    environment: {},
    light: {},
    nature: {},
    device: {},
    maintenance: {}
  }
}
```

WXML 只消费 ViewModel。

推荐数据流：

```text
Domain State
      ↓
Presentation Mapper
      ↓
ViewModel
      ↓
WXML
```

例如：

```js
{
  butterfly: {
    presence: 'CONNECTED',
    visualState: 'BREATHING',
    specimenName: 'Papillon'
  },
  environment: {
    temperature: '23.6',
    humidity: '36',
    humidityTier: 'DRY'
  },
  nature: {
    sunrise: '06:12',
    sunset: '18:04',
    state: 'STANDING_BY'
  }
}
```

---

# 16. Token System

## Foundation Palette

```css
--color-paper: #EFE5D0;
--color-ink: #1A1612;
--color-vermilion: #B5394A;
--color-ochre: #C28A3B;
--color-moss: #66755A;
```

## Living Light Palette

单独定义：

```text
GLOW-AMBER
GLOW-VERMILION
GLOW-MOSS
GLOW-CORE
GLOW-HALO
```

命名为：

> Five Foundation Inks + Living Light Palette

不要把所有 Glow 再称作“五色”。

## 状态色

```text
CONNECTED   → MOSS dot
STANDING BY → OCHRE dot
OFFLINE     → INK
ERROR       → VERMILION
```

状态颜色只能作为小面积提示。

禁止扩大成：
- 大面积背景
- 彩色 Card
- 页面 Chrome
- 大按钮

---

# 17. Typography

Display：

```text
Playfair Display
Cormorant Garamond
Georgia
serif
```

Chinese：

```text
Songti SC
STSong
Noto Serif SC
system serif
```

Label：

```text
Inter
Helvetica Neue
system sans
```

Data：

```text
IBM Plex Mono
SFMono-Regular
monospace
```

最小字号：

```text
10px
```

Planet label 不得继续使用 6.5px。

字体缺失不能导致布局崩坏。

---

# 18. Layout

```text
max-width: 640px
margin: auto
page padding: 20px
section rhythm: 56–72px
```

禁止：
- 大量圆角 Card
- SaaS dashboard grid
- 紫蓝渐变
- glassmorphism
- 大阴影
- 巨型按钮
- 过度 pill 化

---

# 19. Editorial Components

允许：

```text
Section Header
PL Number
FIG Number
Editorial Divider
Specimen Annotation
Hairline
```

核心规则：

> **图鉴是语言，不是任务。**

Editorial 元素不能抢走 Butterfly。

不要为了“高级感”继续增加大量：
- 拉丁文
- 编号
- 注释
- 边框
- 装饰标签

---

# 20. Components

## butterfly-stage

负责：
- Butterfly visual
- breathing
- life state
- interaction

不负责 BLE / command / OTA。

## experience-list

负责 Experience selection / selected state / interaction。

不负责实际 BLE command。

## cosmos

负责九世界视觉和 world selection。

## environment-readout

负责 temperature / humidity / humidity semantic。

## nature-clock

负责 sunrise / sunset。

## disclosure

负责 Maintenance expandable areas。

---

# 21. BLE / OTA 兼容

V2.0 UI 重构不得破坏现有 BLE UUID：

```text
SERVICE
9f7d0001-...

STATUS
9f7d0002-...

COMMAND
9f7d0003-...

ACK
9f7d0004-...

DEVICE_INFO
9f7d0005-...

WIFI_CRED
9f7d0006-...

FW_VERSION
9f7d0007-...
```

现有 command：

```text
OTA        0x19
SUNRISE    0x1B
SUNSET     0x1C
```

以及已有灯效命令必须继续兼容。

不要因为 UI 重构重新设计 BLE protocol。

---

# 22. Event Flow

标准操作：

```text
User Tap
   ↓
Component Event
   ↓
Page / Presentation
   ↓
Experience / Application
   ↓
Service
   ↓
BLE / Protocol
   ↓
Butterfly
   ↓
ACK / State Update
   ↓
Domain State
   ↓
ViewModel
   ↓
UI
```

禁止：

```text
WXML
 ↓
BLE API
```

---

# 23. Empty / No Device

没有 Butterfly 时不要做：

```text
NO DEVICE
PLEASE CONNECT
```

作为大面积错误状态。

PAPILLON 页面应该保持完整。

工程状态存在，但产品体验可以表达：

> **世界还没有长出翅膀。**

Hero 保持；Butterfly Stage 可以静默 / 空位；Device section 再提供连接入口。

---

# 24. Motion

基础建议：

```text
micro: 180ms
short: 280ms
standard: 400ms
slow: 700ms
breath: 3200ms
```

原则：
- interruptible
- low amplitude
- no unnecessary looping
- state change > decoration

禁止：
- 所有组件同时动
- 无限旋转
- 强 bounce
- 过多 parallax

---

# 25. Coding 顺序

## Phase 1 — Backup

```text
git branch: v2.0-ui-freeze
```

保留当前可运行版本。

## Phase 2 — Tokens

先完成：
- color
- typography
- spacing
- motion
- layout

## Phase 3 — Presentation

建立：
- home-view-model
- device-view-model
- environment-view-model
- experience-view-model

## Phase 4 — Components

顺序：

```text
section-header
editorial-divider
butterfly-stage
experience-list
cosmos
environment-readout
nature-clock
disclosure
```

## Phase 5 — Homepage

严格按照 9 chapters 实现。

## Phase 6 — BLE Integration

接入现有 BLE / Commands / ACK / Device State / OTA。

不得修改协议。

## Phase 7 — Visual QA

检查 Typography / Spacing / Color / Section rhythm / Animation / Responsive layout。

## Phase 8 — Real Device QA

至少验证：

```text
No device
1 Butterfly
Reconnect
Command
ACK
Temperature
Humidity
Sunrise
Sunset
OTA
Calibration
Logs
```

---

# 26. Acceptance Criteria

## Product

- [ ] 用户不需要理解 BLE
- [ ] 首页不是 Dashboard
- [ ] Butterfly 是主体
- [ ] Experience 是生命状态而非 Effect ID
- [ ] Cosmos 是 World Selector
- [ ] Nature 是自然体验
- [ ] Maintenance 承载工程能力

## Architecture

- [ ] Page 不直接调用 BLE
- [ ] WXML 不读取 BLE state
- [ ] ViewModel 已建立
- [ ] Device state 与 UI state 分离
- [ ] 业务逻辑不继续堆入 index.js

## Visual

- [ ] 9 chapters 顺序一致
- [ ] PAPER / INK 为基础
- [ ] MOSS / OCHRE 只作为有限状态色
- [ ] 无紫蓝渐变
- [ ] 无 glassmorphism
- [ ] 无大量圆角 Card
- [ ] 无大面积阴影
- [ ] 字体 fallback 正常
- [ ] 最小字号规则满足

## Functional

- [ ] BLE discovery 正常
- [ ] BLE connection 正常
- [ ] Existing commands 正常
- [ ] ACK 正常
- [ ] Temperature / humidity 正常
- [ ] Sunrise / sunset 正常
- [ ] OTA 正常
- [ ] Calibration 正常
- [ ] Logs 正常

## Experience

- [ ] Hero 有微弱生命感
- [ ] Tap response 快
- [ ] Motion 可中断
- [ ] Offline 不表现为崩溃
- [ ] No device 不表现为错误页
- [ ] Maintenance 才出现明显工程语言

---

# 27. Coding Agent 禁止事项

1. 不重写 BLE Protocol
2. 不修改 UUID
3. 不删除 OTA
4. 不删除 Sunrise / Sunset
5. 不增加 TabBar
6. 不把首页改成 Dashboard
7. 不增加大量 Card
8. 不引入紫蓝渐变
9. 不引入 glassmorphism
10. 不使用 emoji 作为主要 UI
11. 不自行增加产品功能
12. 不改变 Experience 产品语义
13. 不把 COSMOS 做成普通按钮 Grid
14. 不把 Butterfly 做成 LED preview
15. 不把 Maintenance 内容散落到首页
16. 不让 WXML 直接访问 BLE / Protocol
17. 不因视觉重构破坏已有功能

---

# 28. Git Commit 建议

```text
feat(ui): add v2 design tokens
refactor(ui): add presentation view models
refactor(ui): extract editorial components
refactor(ui): extract butterfly stage
refactor(ui): extract experience and cosmos
refactor(ui): extract environment and nature
refactor(ui): extract light controls
refactor(ui): extract device and maintenance
refactor(ui): migrate homepage to v2 information architecture
fix(ui): unify state semantics
fix(ui): unify humidity thresholds
test(ui): validate v2 homepage
test(device): validate ble ota and commands
```

每一步都必须保持可运行。

---

# 29. Final Definition of Done

V2.0 UI 完成必须同时满足：

```text
Design Brief
     ↓
Visual Spec
     ↓
Tokens
     ↓
Presentation
     ↓
Components
     ↓
Experience
     ↓
Existing BLE / OTA
     ↓
Real Device
     ↓
QA
```

全部一致。

最终用户应该感觉：

> **我不知道它是怎么做到的，**
>
> **但我知道怎么和它相处。**

这句话不是宣传语。

它是 V2.0 的验收标准。

---

# 30. Source Basis

本 Coding 文档以以下 V2.0 文件为设计依据：

- `V2.0_design_brief_summary.md`
- `V2.0_engineering_ui_audit.md`
- `V2.0_visual_spec.pdf`
- `V2.0_home_critique.md`
- `V2.0_tokens.css`

并纳入本次一致性审查后的冻结修正：

1. Homepage 统一为 9 Chapters
2. LIGHT 独立为 Chapter 06
3. 状态色限制为小面积状态提示
4. Foundation Palette 与 Living Light Palette 分离
5. Componentization 从 Future 提升为 V2.0 Required Refactor
6. 增加 Presentation / ViewModel 层
7. Hero 增加低幅度生命证据
8. Editorial 元素服从 Butterfly / Living Object
9. Humidity `<40% = DRY` 规则统一
10. Planet label 不低于 10px 视觉下限

---

## FINAL

**从本文件开始进入 Implementation / Coding / QA。**

任何 Coding 过程中发现的新需求、新功能、新交互，应进入 V2.1 Backlog，而不是直接修改 V2.0 Freeze。
