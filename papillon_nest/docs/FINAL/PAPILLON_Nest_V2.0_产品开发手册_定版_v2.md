# PAPILLON Nest V2.0 产品开发手册

## 页面功能、交互与技术架构冻结版

> 状态：**FROZEN / 定版基线**
>
> 用途：本文件作为 PAPILLON Nest 后续产品设计、UI、软件架构、Firmware Coding、测试验收的**唯一产品开发手册**。
>
> 原则：**已确认内容固定；未确认内容明确标记，不允许自行推断。**
>
> 工程基线：ESP32-S3R8 / ESP-IDF 6.0.2 / LVGL 9.2.2 / 360×360 圆形 QSPI LCD / CST816 Touch / PCF85063 RTC / QMI8658 IMU / 16 MB Flash / 8 MB PSRAM / 纯 C。

---

# 1. 文档治理规则

## 1.1 唯一依据

后续开发只允许以本文件及本文件明确引用的**技术事实源**为依据。

本阶段软件架构草案见：

```text
docs/FINAL/PAPILLON_Nest_V2.0_Software_Architecture_Draft.md
```

该草案只负责细化本文件的软件模块边界与 Coding 批次，不得覆盖本文件已经冻结的产品功能、交互和世界语义。

优先级：

1. 本文件中已经确认的产品功能
2. 本文件中已经确认的交互
3. 本文件中已经冻结的技术架构
4. 对应硬件原理图 / PCB / 代码真实实现
5. Espressif 官方文档
6. Espressif 官方 GitHub / 官方组件
7. 其他可靠网络资料

任何旧文档与本文件冲突时：

> **本文件优先，旧文档不得作为产品决策依据。**

## 1.2 严禁事项

- 不从旧文档恢复已经废弃的功能。
- 不因为代码当前已经存在，就把旧功能自动视为产品需求。
- 不因为某个技术方案“看起来合理”，就自动写入产品定版。
- 未验证的 GPIO、Codec 数据线、协议字段、时序不得猜测。
- COSMOS 已进入 1–9 蝴蝶统一空间交互设计；以 Planet↔Butterfly 为核心，不再采用设备列表式交互。
- 不把 Screen 1 的 TIME 与 RHYTHM 的连接/编号/聆听功能混在一起。

---

# 2. 产品世界结构

## 2.1 固定页面

| 编号 | 页面     | 类型   | 核心功能                                      |
| -- | ------ | ---- | ----------------------------------------- |
| 0  | BOOT   | 开机流程 | 白蝶进入、节气元素、彩蝶飞出                            |
| 1  | TIME   | 世界   | **只负责时间**                                 |
| 2  | COSMOS | 世界   | 星空空间 / Planet↔Butterfly 一一对应 / 1–9 蝴蝶空间关系 |
| 3  | NATURE | 世界   | 24 节气 / 72 候 / 自然生命状态                     |
| 4  | MUSIC  | 世界   | Nest 播放音乐                                 |
| 5  | RHYTHM | 世界   | 外界声音监听 + Beat + Butterfly 连接/数量/编号/共同律动   |

## 2.2 世界顺序

```text
BOOT
  ↓
TIME
  ↔
COSMOS
  ↔
NATURE
  ↔
MUSIC
  ↔
RHYTHM
```

Butterfly Response System 属于全局生命响应层，不构成独立页面。

---

# 3. Screen 0 — BOOT

## 3.1 功能

固定：

1. 白色蝴蝶飞入
2. 中央停留 / 呼吸
3. 彩色蝴蝶飞出
4. 当前节气可作为开机视觉元素
5. 结束进入 TIME

BOOT 不是世界页面。

## 3.2 交互

- 自动播放
- 默认不接受主动页面交互
- 不参与左右滑世界切换

“触摸跳过”当前不是定版需求。

## 3.3 技术

依赖：

- LCD / LVGL
- RTC / Time
- Solar Term 数据模块
- Butterfly 静态/动画资源

节气数据必须在 BOOT 动画需要使用之前准备完成。

---

# 4. Screen 1 — TIME

## 4.1 产品功能【严格冻结】

> **TIME 只负责时间。**

主信息：

- 当前时间

状态信息：

- Wi-Fi 状态图标

生命感：

- 极低振幅 Life Breath

### 明确排除

TIME 不负责：

- Butterfly 数量
- Butterfly 连接
- Butterfly 编号
- Butterfly 配对列表
- MIC
- Beat
- Rhythm
- 外界声音监听
- 多蝶管理

这些全部属于 Screen 5 RHYTHM。

## 4.2 交互

### TAP

- Wi-Fi 区域：进入 Wi-Fi / 配网流程
- 其他区域：不产生新的产品功能

### SWIPE

- 左右滑：世界页面移动
- TIME 本身不增加其他垂直功能

### HOLD

全局 HOLD 状态机由交互层统一实现。

TIME 不定义独立的设备管理 HOLD 行为。

## 4.3 时间技术链路

```text
PCF85063 RTC
     ↓
nest_rtc
     ↓
nest_time
     ↓
TIME World
     ↑
SNTP / Wi-Fi 校时
```

原则：

- RTC 是本地显示主源
- Wi-Fi / SNTP 用于校时
- 断网情况下 TIME 仍然可运行

## 4.4 屏保态：一只入睡的彩蝶

### 定义

空闲 5 分钟后，TIME 页入睡：一层黑幕 `sleep_layer` 盖住整个表盘（刻度、数字、指针、Wi-Fi、日期全部隐去），屏幕上只剩一只**居中的彩蝶**，缓慢呼吸。触摸立即唤醒，黑幕淡出，表盘原位恢复到入睡前的时刻。

它不是"表盘没了"，也不是"表盘坏掉"——是 Nest 睡着了。

### 规则

- 只在 TIME 页生效；在其他世界入睡黑幕不与页面内容叠加
- 睡梦中 `update_clock_page()` 照常运行，指针在黑幕下继续走时，唤醒瞬间位置就是准确的
- 入睡 / 唤醒各 400 ms 淡入淡出
- 呼吸是一次 `lv_anim` + playback（吸气 = 呼气），三者共享同一相位：**缩放**、**墨色**、**翅展**永不脱拍

### 调参位置

全部常量集中在 `papillon_nest/main/nest_ui.c` 的顶部（约 85–94 行），改动后重新编译烧录即可，不涉及其他文件。

| 常量                             | 当前值  | 作用                                   | 怎么调                                                     |
| ------------------------------ | ---- | ------------------------------------ | ------------------------------------------------------- |
| `NEST_UI_SLEEP_BUTTERFLY_ZOOM` | 256  | 彩蝶**静止尺寸**（256 = 源图 1.0 倍，源图 200 px） | 想大改 280，想小改 224；±32 ≈ 屏幕上 ±25 px                        |
| `NEST_UI_SLEEP_BREATH_ZOOM`    | 272  | **吸气时的尺寸**（整体呼吸幅度）                   | 向 `NEST_UI_SLEEP_BUTTERFLY_ZOOM` 靠拢＝呼吸更轻，远离＝更明显。当前 +6%  |
| `NEST_UI_SLEEP_WING_ZOOM`      | 266  | 吸气时的**翅展**（横向单独张开）                   | 同上；与差值拉开可让"吸气"更像展翅而非整只放大                                |
| `NEST_UI_SLEEP_OPA_MIN`        | 120  | 呼气到底时的**墨色**（透明度）                    | 调低调暗、调高提亮；不建议超过 `OPA_MAX`                               |
| `NEST_UI_SLEEP_OPA_MAX`        | 200  | 吸气到顶时的墨色                             | 上限 255；睡着的东西不到满墨，>230 会失去睡意                             |
| `NEST_UI_SLEEP_BREATH_MS`      | 2600 | 单次**吸气时长**                           | 一轮 = 2 倍该值（playback 使呼气等长），当前约 5.2 s。想更慢调 3200，更快调 2000 |
| `NEST_UI_SCREENSAVER_FADE_MS`  | 400  | 黑幕与彩蝶的**淡入淡出时长**                     | 过渡更柔改 600，更快改 250                                       |

另有两处不在该文件：

| 常量                         | 位置                                                | 作用                                                   |
| -------------------------- | ------------------------------------------------- | ---------------------------------------------------- |
| `NEST_SCREENSAVER_IDLE_MS` | `main/app_main.c`（约 67 行）                         | **多久无操作入睡**，当前 `5 * 60 * 1000`（5 分钟）                 |
| 彩蝶素材                       | `main/assets/butterfly_color.c`（200×200 ARGB8888） | 换素材时同步改 `lv_image_set_pivot()` 的 `100, 100`（源图半宽/半高） |

一句话记法：**改大小看 `BUTTERFLY_ZOOM`，改呼吸轻重看 `BREATH_ZOOM` 与它的差值，改快慢看 `BREATH_MS`。**

---

# 5. Screen 2 — COSMOS

## 5.1 产品寓意：蝴蝶所在的宇宙

COSMOS 不是设备列表，也不是传统的灯效选择器。

它首先是一个**空间**。

当 Nest 身边没有蝴蝶时，这里是一片安静的宇宙；第一只蝴蝶出现，宇宙里有了一颗属于它的星；第二只蝴蝶到来，第二颗星被唤醒；直到九只蝴蝶同时存在，九颗星彼此形成一个完整的星系。

**一颗行星对应一只真实存在的电子蝴蝶。**

技术上的“设备连接”，在这里被转换成用户能够感知的“空间关系”。

> **我不知道它是怎么做到的，但我知道怎么和它相处。**

## 5.2 0 → 1 → 2 → 9：宇宙随着生命数量生长

| 蝴蝶数量 | COSMOS     | 寓意         |
| ---: | ---------- | ---------- |
|    0 | 空宇宙 / 微弱星尘 | 等待生命       |
|    1 | 单星         | 一个生命来到身边   |
|    2 | 双星         | 两个生命开始共享空间 |
|    3 | 三星         | 空间开始形成结构   |
|  4–8 | 星群         | 关系逐渐丰富     |
|    9 | 完整星系       | 九个生命共同存在   |

第九只蝴蝶加入时，不是简单显示一个“+1”。新的行星从远处被唤醒、进入轨道，原有行星缓慢重新寻找平衡，整个星系完成一次自然的重构。

**技术上是连接事件，产品上是一次宇宙事件。**

## 5.3 行星不是按钮

COSMOS 中的行星代表 **Presence / 存在**，不是传统 UI 控件。

不采用九宫格、圆形菜单或九个固定按钮。行星的大小、光晕、运动、呼吸和位置都是空间语言。

正常状态下，即使九颗行星同时存在，它们也保持低视觉噪声：像夜空中的星体，有生命，但不争夺注意力。

## 5.4 行星与蝴蝶：隐藏的一一对应

系统建立稳定映射：

```text
Butterfly 01 ↔ Planet 01
Butterfly 02 ↔ Planet 02
...
Butterfly 09 ↔ Planet 09
```

01–09 是系统身份，不是默认 UI 信息。用户主动关注某颗星时，系统通过极轻的身份反馈建立对应关系：

**触碰 Planet 04 → Planet 04 被唤醒 → Butterfly 04 同步回应 → 两者恢复各自的呼吸。**

用户不需要阅读设备名称、协议、连接状态等技术信息，就能逐渐记住“这颗星就是那只蝴蝶”。

## 5.5 TAP：不是选择，而是呼应

全局 TAP = **Attention**。因此在 COSMOS 中，TAP 不打开菜单，也不弹出 Device Card。

一次轻触：

1. 行星轻微放大 / 聚焦；
2. 周围星场产生极轻微扰动；
3. 对应电子蝴蝶同步回应；
4. 短暂保持关注；
5. 自然回归宇宙原本的呼吸。

用户得到的不是一条设备信息，而是一次**关系反馈**。

## 5.6 Focus：空间在告诉用户“我知道你正在看谁”

Focus 不是跳转页面，而是空间本身改变注意力：

- 当前 Planet 尺寸略增；
- 光晕略增强；
- 局部运动略减速；
- 其它星体降低一点运动幅度；
- 对应 Butterfly 的呼吸 / 灯效得到轻微增强。

Focus 结束后自动回归，不留下复杂 UI 状态。

## 5.7 Circular Drag：推动整个宇宙

圆形屏幕天然适合圆周方向的连续拖动。用户沿圆周方向拖动时，不是翻列表，也不是切换下一颗行星，而是**推动整个星系旋转**。

行星连续移动，星场产生轻微空间关系变化；手指释放后，根据拖动速度自然减速并 settle。手势可中断、可反向，并保留速度带来的惯性感。

用户感受到的不是“我在浏览第 4 个设备”，而是：

> **我推动了这个宇宙。**

## 5.8 Focus 后 Vertical Swipe：改变生命状态

当某颗行星处于 Focus 状态时，上下滑动用于改变其对应蝴蝶的灯效状态。

这里不出现传统“灯效列表”。变化通过行星自身的视觉 morph 完成：

**颜色变化 → 光晕变化 → 呼吸节奏变化 → 对应蝴蝶同步变化。**

概念上严格区分：

- **Planet = 空间身份**
- **Light Effect = 生命状态**

## 5.9 九颗行星：一个主注意力，八个背景生命

九只蝴蝶同时存在时，不能让九颗星同时强烈运动，否则 COSMOS 会退化成屏保。

正常状态：九颗星都存在、都有低幅度生命运动，但没有一颗持续抢夺注意力。

触碰 Planet 04 后：

**Planet 04 成为 Attention Core。**

其它八颗行星降低一点运动幅度，但不会消失。Focus 结束后，整个星系重新恢复平衡。

这样 1、2、3、9 只蝴蝶使用的是同一套空间语法，而不是四套 UI。

## 5.10 新蝴蝶进入：宇宙事件

新的蝴蝶连接成功时，COSMOS 不突然增加一个静态图标。推荐的空间事件：

**远处出现微弱星光 → 新行星被唤醒 → 向星系靠近 → 找到自己的轨道 → 整个星系缓慢重新平衡。**

用户看到的是：

> **一个新的生命加入了共同空间。**

## 5.11 断开：星星离开，而不是删除设备

短暂断连不应立即让行星从画面消失。行星先失去回应，光晕减弱，轨道关系松开，并逐渐远离 / 淡出；如果连接恢复，则重新回到自己的空间位置。

因此，“断开”不是一个红色错误提示，而是一个生命离开空间的过程。

## 5.12 COSMOS 与灯效：身份与状态分离

COSMOS 不再承担“9 个行星 = 9 种灯效”的传统控制器逻辑。

正确关系为：

```text
Planet = Butterfly 的空间身份
Planet 的视觉状态 = Butterfly 灯效的空间投影
```

Nest 表达空间关系和灯效状态；电子蝴蝶执行真实的 24-LED 光。

## 5.13 交互最小集合

| 手势                     | 意义               | 结果              |
| ---------------------- | ---------------- | --------------- |
| TAP Planet             | Attention        | 星与对应蝴蝶呼应        |
| Circular Drag          | Explore Space    | 推动整个星系          |
| Focus 后 Vertical Swipe | Change State     | 改变对应蝴蝶灯效状态      |
| HOLD                   | 全局 Ritual / Exit | 不承担普通 Cosmos 操作 |

COSMOS 不需要教程。用户第一次触碰它，就应该能够理解它。

## 5.14 COSMOS 的产品语言

COSMOS 不是“看设备”，也不是“控制灯”。

它表达的是：

> **蝴蝶来到这里以后，它们拥有了自己的星辰。**

一只蝴蝶，是一颗星。

两只蝴蝶，是两颗星开始共享一个天空。

九只蝴蝶，不再只是九个设备，而是一个完整的小宇宙。

用户触碰星星，远处的蝴蝶回应；用户推动星空，整个关系网络随之移动；用户改变一颗星的状态，那只蝴蝶也随之改变。

最终，Nest 不需要告诉用户“这里连接了 9 台设备”。

它只需要让用户看见：

> **这里有九个生命，正在一起生活。**

## 5.15 工程边界

COSMOS 的空间编排属于产品层 / UI 世界层。不得在页面代码中直接操作 BLE / ESP-NOW；由 Effect / Radio Domain 负责下发。

Butterfly ID 与 Planet ID 必须有稳定映射；单蝶与多蝶的实际传输策略遵循全局 Butterfly Radio 架构。

本章节定义的是产品体验与交互契约；具体轨道布局、动画曲线、Focus 阈值、连接 / 断连状态机参数进入 COSMOS Prototype 阶段后再冻结。

---

# 6. Screen 3 — NATURE

## 6.1 产品功能【已确认】

NATURE 不是节气日历，也不是节气灯效播放器。

NATURE 的核心定义是：

> **Seasonal Life / 季节生命**

它不向用户解释自然，而是让自然通过 Nest 与 Butterfly 发生。

用户不需要看到“今天是白露”才理解页面含义；用户应该先感到：

> **空气好像变了。**

然后看到蝴蝶也随之变了。

NATURE 的系统关系：

```text
24 Solar Terms
  ↓
72 Microseasons
  ↓
Continuous Nature State
  ↓
Life Response
  ↓
Butterfly
```

其中：

- 24 节气负责“太阳与季节的时间轴”。
- 72 候负责“生命正在发生什么”。
- 连续自然状态负责节气之间的缓慢过渡。
- 蝴蝶负责把这种变化变成可感知的生命反应。

## 6.2 内容结构

### Layer A — Nature Field

环境场，不显示为信息面板，而是以空间状态存在：

- 光
- 色温
- Breath


- 粒子密度
- 清澈度
- 湿润感
- 生命密度
- 静止感

### Layer B — Life Motion

自然生命运动不是具体图标，而是光的行为：

```text
seed
 ↓
sprout
 ↓
growth
 ↓
bloom
 ↓
fade
 ↓
return
```

### Layer C — Microseason Event

72 候不是 72 个页面，也不是列表。

每一候只作为一个很小的生命事件：

```text
静止
  ↓
微弱变化
  ↓
被偶然发现
  ↓
回到自然状态
```

例：

- 惊蛰「蛰虫始振」：静止中第一次出现轻微、不规则的微动。
- 清明「虹始见」：空间出现极淡光谱偏移，蝴蝶边缘光短暂色散。
- 谷雨「萍始生」：粒子从空气感转为水感，向下沉降后向上生长。
- 白露「白露凝结」：光变薄、清澈、凝聚，再慢慢消散。
- 霜降「草木黄落」：生命密度下降，光从翅尖向身体收回。
- 冬至：空间近乎停止，蝴蝶进入更长周期的深呼吸。

### Layer D — Information Hint

节气 / 候名属于信息提示层：

- 节气
- 第几候
- 候名

默认隐藏，仅在 Attention、每日首次进入、或特定微事件完成后短暂浮现。

例：

```text
惊蛰三候 · 鹰化为鸠
```

## 6.3 自然感知模型

NATURE 不做真实气象模拟，而是抽象为一组生命参数：

```text
SUN
  ├── Light
  ├── Temperature
  └── Day Length
  ↓
SEASON
  ├── Growth
  ├── Moisture
  ├── Activity
  ├── Stillness
  └── Life Density
  ↓
PHENOLOGY
  ├── Bud
  ├── Bloom
  ├── Rain
  ├── Insect
  ├── Bird
  ├── Fruit
  ├── Falling
  └── Dormancy
  ↓
PAPILLON
  ├── Breath
  ├── Wing Light
  ├── Color
  ├── Movement
  └── Spatial Presence
```

基础参数：

| 参数            | 含义         |
| ------------- | ---------- |
| warmth        | 温度感        |
| clarity       | 清澈度        |
| moisture      | 湿润感        |
| growth        | 生长性        |
| activity      | 活动性        |
| density       | 生命密度       |
| stillness     | 静止感        |
| breath_period | 呼吸周期       |
| spread        | 光扩散范围      |
| coherence     | 多只蝴蝶的相位一致性 |


## 6.4 24 节气与连续状态

24 节气只作为季节锚点，不作为 24 个离散主题。

错误方向：

```text
9月7日 → 白露 → 立刻切换白露主题
```

正确方向：

```text
夏
  ↓
丰盛逐渐收敛
  ↓
光变轻、变薄、变清澈
  ↓
白露
  ↓
继续向寒露过渡
```

节气之间必须连续插值，避免变成 24 档灯效播放器。

连续状态链路：

```text
当前时间
  ↓
当前节气区间
  ↓
当前候
  ↓
节气锚点参数
  ↓
候事件参数
  ↓
连续 Nature State
  ↓
Nest Screen + Butterfly
```

## 6.5 72 候生命事件类型

72 候的价值不是“更多日期”，而是把自然现象转译为生命行为。

第一版事件类型收敛为 8 类：

| 类型       | 候象来源  | Nest 转译         | Butterfly 转译 |
| -------- | ----- | --------------- | ------------ |
| Wake     | 惊蛰、春生 | 静止中出现第一次微动      | 呼吸里出现一次轻微醒动  |
| Bud      | 萌动、始生 | 光从中心向外生长        | 身体光向翅根扩散     |
| Bloom    | 花开、虹见 | 光展开，边缘出现淡色散     | 翅缘产生短暂透明光    |
| Rain     | 雨水、谷雨 | 粒子密度增加、下沉、汇聚    | 光从翅缘向身体聚拢再扩散 |
| Fullness | 夏至、盛夏 | 空间范围、密度、活动性达到峰值 | 呼吸幅度最大，但亮度受控 |
| Clear    | 白露、寒露 | 光变薄、清澈、凝聚       | 翅缘露光向身体慢慢收束  |
| Falling  | 霜降、黄落 | 粒子减少，生命密度下降     | 光从翅尖开始回收     |
| Dormant  | 冬至、大寒 | 低活动、长停顿、接近静止    | 深呼吸，周期拉长     |

重要约束：

- 不做“惊蛰 = 虫子动画”。
- 不做“白露 = 水滴动画”。
- 不做“春绿夏红秋黄冬蓝”。
- 不把 72 候做成列表或可点击菜单。
- 72 候只表现为偶尔被发现的生命迹象。

## 6.6 Butterfly 响应

Butterfly 是 NATURE 的生命响应器。

它不显示节气名，而是表现环境变化对生命的影响。

四季生命节奏：

| 季节 | Butterfly 状态  |
| -- | ------------- |
| 春  | 醒来 → 展翅 → 活跃  |
| 夏  | 饱满 → 扩张 → 共振  |
| 秋  | 收敛 → 变轻 → 慢下来 |
| 冬  | 安静 → 深呼吸 → 休眠 |

24 LED 响应维度：

- 色温：冷暖缓慢变化，不做直白主题色。
- 透明感：秋冬增加轻薄感，夏季增加饱满感。
- 呼吸周期：春夏较活跃，秋冬逐渐拉长。
- 呼吸幅度：夏至附近最大，但不等于最高亮度。
- 光流方向：春由内向外，秋由外向内，冬保留身体附近低光。
- 相位一致性：多蝶状态下用于表达季节高潮或静止。

夏至不是亮度 100%，而是：

```text
生命密度高
呼吸幅度大
空间范围广
群体相位更一致
亮度仍然受控
```

冬至不是最暗，而是：

```text
世界进入深呼吸
空间接近静止
呼吸周期拉长
两次呼吸之间有明显停顿
生命没有消失，只是低活动
```

## 6.7 Nest Screen 响应

360×360 屏幕不是自然插画，而是自然场。

屏幕响应维度：

- particle density：微粒密度
- particle motion：漂浮 / 下沉 / 凝聚 / 扩散
- background tone：空气感与清澈度
- spatial rhythm：整体呼吸节奏
- micro event：短暂、轻微、可错过的生命迹象

自然现象必须转译为光的行为：

| 自然现象 | 不建议 | PAPILLON 表达 |
| ---- | --- | ----------- |
| 萌芽   | 画植物 | 光从内向外生长     |
| 雨水   | 画雨  | 光密度增加、向下沉降  |
| 惊蛰   | 画虫  | 静止中产生第一次微动  |
| 开花   | 画花  | 光向外展开       |
| 盛夏   | 红色  | 生命密度达到峰值    |
| 白露   | 水滴  | 光变得清澈、凝聚    |
| 秋落   | 落叶  | 光从外向内收敛     |
| 冬至   | 蓝色  | 呼吸周期拉长      |
| 大寒   | 冰   | 空间趋于静止      |

## 6.8 1 只 / 2 只 / 9 只 Butterfly

NATURE 必须支持从单体生命到群体生命场。

| 数量  | 自然表达                     |
| --- | ------------------------ |
| 1 只 | 个体生命响应，重点是呼吸、翅缘光、身体低光    |
| 2 只 | 相位关系，表现同步、错位、靠近与回落       |
| 9 只 | 生态场，重点是群体生命密度、空间呼吸与相位一致性 |

多蝶状态下，不需要每只蝴蝶都不同。季节变化优先表现为：

- 群体是否更同步
- 光是否向外扩展
- 生命密度是否增加或下降
- 呼吸是否更深、更慢或更活跃

## 6.9 技术基础

当前研究已经形成：

```text
运行期
  ↓
Solar Term Table
  ↓
当前节气
  ↓
当前候
  ↓
Nature State
  ↓
Visual Parameters
```

研究文档明确建议：

- 运行期查表
- 主机侧用 Meeus 公式生成数据
- 1900–2200 表
- 边界年份使用公式兜底
- 相邻节气之间做连续插值

以上均已落地。详见 `nature_screen_research.md`。

### 字库覆盖【已闭环】

24 节气名、72 候名、农历干支用字，必须在两个中文字库里都有字，否则 Layer D
信息提示会渲染成空白或方框。

现状（2026-10-02 实测）：

| 字库             | 用于                | 实际收字 | 需覆盖         | 缺失 |
| -------------- | ----------------- | ---- | ----------- | -- |
| `nest_font_16` | 候名、农历日期、节气副行      | 3876 | 213         | 0  |
| `nest_font_32` | 中央放大的节气名          | 140  | 27（24 节气名）  | 0  |

校验方式已脚本化，改字集、改候名表后可一键复验：

```bash
python3 scripts/check_font_coverage.py
```

它直接从生成物 `main/assets/nest_font_*.c` 的 `/* U+xxxx "字" */` 注释反推真实字符集（而不是读字集源文件），再对照 `scripts/microseason_72.txt` 与内置节气 / 农历用字，缺字时以非 0 退出。唯一数据源仍是 `scripts/nest_font_16_symbols.txt` / `nest_font_32_symbols.txt`，补字后重跑 `gen_nest_font_16.sh` 等生成脚本，不要手改字库资源里的数组。

## 6.10 交互

### TAP

Touch Nature：

```text
Touch
 ↓
Disturbance
 ↓
Field Response
 ↓
Return
```

Tap 不打开节气详情页。Tap 只产生扰动，让自然场与蝴蝶响应后回到当前状态。

### SWIPE

左右移动世界。

### 不做

- 固定节气按钮
- 72 候列表
- 节气详情页
- 每日强制播放一次节气动画
- 传统“春绿夏红秋黄冬蓝”的直接 UI
- 把 NATURE 做成季节播放器
- 把自然现象画成科普图标

## 6.11 核心文案

NATURE 的产品语言：

> **A year that breathes.**

中文表达：

> **季节在呼吸。**

更接近 PAPILLON 的表达：

> **时间经过这里，生命会知道。**

---

# 7. Screen 4 — MUSIC

## 7.1 核心定义【已确认】

MUSIC 不是传统播放器页，也不是频谱仪。

MUSIC 的核心定义是：

> **A song becomes a habitat.**

中文表达：

> **一首歌，变成一个可以生活的地方。**

MUSIC 不把音乐可视化成频谱，而是让一首 SD 卡里的歌成为蝴蝶短暂进入的声音环境。

它回答的不是：

> 现在播放哪首歌？

而是：

> 这首歌让蝴蝶进入了什么生命节奏？

与 RHYTHM 的边界：

| 页面     | 核心                           |
| ------ | ---------------------------- |
| MUSIC  | Nest 播放 SD 卡音乐，蝴蝶回应这首歌       |
| RHYTHM | 外界声音进入 Nest，Nest 与蝴蝶共同跟随环境律动 |

MUSIC 不负责外界声音监听。

## 7.2 系统链路

MUSIC 的产品链路：

```text
SD Music
  ↓
Song Profile
  ↓
Sound Field
  ↓
Butterfly Listening State
  ↓
Multi-Butterfly Ensemble
```

:codex-annotation{index="1"}

音源：

```text
AUDIO_SD
```

## 7.3 Song Profile / 音乐指纹

每首 SD 卡音乐在 MUSIC 中不只是文件名，而是一份轻量音乐指纹。

第一版音乐指纹参数：

```text
tempo        速度
energy       能量
brightness   明亮度
density      声音密度
dynamic      起伏
section      段落结构
```

:codex-annotation{index="2"}

这些参数不直接显示给用户，而是驱动屏幕与蝴蝶。

参数映射方向：

```text
tempo
  → breath_period

energy
  → wing_spread

brightness
  → LED color / clarity

density
  → particle_density

dynamic
  → LED_flow_direction / spread

section
  → scene phase
```

MUSIC 不采用“音量越大，灯越亮”的单一规则。

## 7.4 Sound Field / 声音场

屏幕不是播放器 Dashboard，而是声音场。

基础屏幕结构：

```text
中心
  = 当前音乐的声源

中层
  = 随音乐流动、扩散、聚合的声音场

外圈
  = 蝴蝶群体响应的节奏边界
```

声音场驱动参数：

```text
breath_period
wing_spread
LED_flow_direction
particle_density
group_sync
```

:codex-annotation{index="3"}

这些参数同时影响 Nest Screen 与 Butterfly，不做彼此割裂的两套效果。

## 7.5 Song Journey / 歌曲旅程

MUSIC 需要表现一首歌的结构，而不是持续播放同一种灯效。

基础段落模型：

```text
Intro    声场出现
Build    粒子开始聚集
Peak     蝴蝶群体同步
Break    光突然变薄
Outro    呼吸回落
```

:codex-annotation{index="4"}

段落不是必须精确识别音乐理论结构；第一版可以根据能量、动态变化、播放进度与节奏密度估算。

对应体验：

- Intro：声场从中心出现，蝴蝶谨慎跟随。
- Build：粒子密度增加，翅根光开始扩张。
- Peak：多蝶相位趋同，空间范围扩大，亮度仍然受控。
- Break：声音场变薄，光短暂抽离，不做突兀黑屏。
- Outro：呼吸逐渐变慢，声音场散去。

## 7.6 Butterfly Listening State

蝴蝶不是被音乐“控制”的灯，而是进入不同聆听状态的生命体。

| 状态         | 含义      | 蝴蝶表现         |
| ---------- | ------- | ------------ |
| Resting    | 安静段落    | 身体低光，呼吸变慢    |
| Following  | 节奏出现    | 翅根开始轻微跟随     |
| Resonating | 高能段落    | 多蝶相位趋同，光向外扩展 |
| Drifting   | 暂停 / 尾声 | 光慢慢散开，不立刻熄灭  |

频段与身体结构映射：

| 音乐频段 | 蝴蝶部位    | 表达       |
| ---- | ------- | -------- |
| Bass | 身体 / 核心 | 深呼吸、低频脉冲 |
| Mid  | 翅根      | 扩张、跟随旋律  |
| High | 翅尖      | 微光、细节闪动  |

## 7.7 Multi-Butterfly Ensemble / 多蝶合奏

MUSIC 在多只蝴蝶时，不是让所有蝴蝶同时闪。

数量关系：

| 数量  | MUSIC 表达           |
| --- | ------------------ |
| 1 只 | 一只蝴蝶在听歌，重点是呼吸与翅缘光  |
| 2 只 | 两只蝴蝶互相呼应，一个先动，一个跟随 |
| 9 只 | 小型光的合奏，分组响应不同频段    |

9 只蝴蝶的推荐分组：

```text
Core Group    低频，慢而重
Wing Group    中频，扩张与回落
Spark Group   高频，轻微闪动
```

:codex-annotation{index="5"}

多蝶表达优先使用相位关系、扩散方向、组间呼应和空间密度，不优先增加亮度。

## 7.8 Music Memory / 歌曲记忆

MUSIC 可以让 Nest 对同一首歌逐渐熟悉。

基础记忆规则：

```text
第一次播放：蝴蝶谨慎跟随
第二次播放：更快进入同步
多次播放：形成稳定的专属光场
```

:codex-annotation{index="6"}

歌曲记忆不需要联网，不需要识别真实曲名。

可用本地信息建立记忆：

- 文件路径
- 文件大小
- 时长
- 简单音频指纹
- 播放次数
- 最近播放时间

用户感受到的不是“系统记录播放次数”，而是：

> **它好像认识这首歌。**

## 7.9 当前产品范围

当前保持已经存在的 SD 播放器能力：

- 播放
- 暂停
- 上一首
- 下一首
- 曲目
- 播放状态
- 当前播放器视觉

但产品定义升级为：

```text
播放器能力
  ↓
音乐指纹
  ↓
声音场
  ↓
蝴蝶聆听状态
  ↓
多蝶合奏
```

## 7.10 交互

- TAP：播放 / 暂停
- 上下滑：切换歌曲
- 左右滑：世界移动

切歌时可以短暂显示曲名；默认状态不长期显示文件名。

暂停时不应立刻熄灭声音场，而是进入 Drifting：

```text
Play
  ↓
Pause
  ↓
Sound Field slowly fades
  ↓
Butterfly returns to resting breath
```

## 7.11 跨页规则

### MUSIC → TIME / COSMOS / NATURE

**音乐继续播放。**

### MUSIC → RHYTHM

发生音源切换：

```text
AUDIO_SD
   ↓ OFF
MIC
   ↓ ON
AUDIO_MIC
```

因此：

> **SD 与 MIC 永不同时 active。**

### RHYTHM → MUSIC

退出 RHYTHM 后：

```text
MIC OFF
Beat OFF
Radio Rhythm OFF
AUDIO_SD restore
Music resume
```

## 7.12 技术链路

```text
SD Card
  ↓
nest_sd
  ↓
nest_player
  ↓
nest_audio_source
  ↓
I2S TX
  ↓
ES8311
  ↓
NS4150B
  ↓
Speaker
```

---

# 8. Screen 5 — RHYTHM

## 8.1 产品功能【本次最重要冻结】

RHYTHM 是唯一负责：

1. 外界声音监听
2. Beat 分析
3. Butterfly 连接
4. Butterfly 数量管理
5. Butterfly 编号 01–09
6. 连接状态确认
7. Butterfly 随外界声音共同律动
8. 1 → 2 → 多蝶 → 最终 9 蝶的加入过程

因此：

> **连接 / 数量 / 编号 / 监听 / Beat 全部属于 Screen 5。**

Screen 1 不拥有这些功能。

## 8.2 Audio Source

```text
MIC-L
MIC-R
   ↓
ES7210
   ↓
I2S RX
   ↓
nest_audio
   ↓
nest_audio_source
   ↓
nest_beat
```

## 8.3 Beat 数据

统一输出：

```c
typedef struct {
    uint32_t seq;
    uint32_t timestamp_ms;
    float    energy;
    bool     onset;
    float    bpm;
    float    confidence;
    float    phase;
} nest_beat_frame_t;
```

RHYTHM UI 不直接访问 I2S / Codec。

## 8.4 Butterfly 连接

### 1 只 Butterfly

```text
Nest
 ↓
BLE Unicast
 ↓
Butterfly
```

### 2～9 只

```text
Nest
 ↓
ESP-NOW Broadcast
 ↓
Butterfly Group
```

ESP-NOW 官方能力支持 broadcast、one-to-many 等通信模式；因此该方向具备技术基础。citeturn0search9turn0search10

## 8.5 编号

连接的 Butterfly 使用：

```text
01
02
03
...
09
```

编号属于 RHYTHM 的连接管理状态。

具体“编号如何在视觉上呈现”尚未独立冻结，不在本文件中自行发明。

### 8.5.1 视觉呈现候选方案（2026-10-03 提案，待拍板，未冻结）

> 本节由 UI 专家提案，**尚未进入冻结**。它是把 H4（§19.2）的“1/2/9 Butterfly 空间分布”
> 落到一个可实现的静态布局上的**候选**，不是产品规格。每个带 ⚠️ 的数字都是建议值，
> 主理人逐项拍板后才能从本节移除并进入 §8 冻结正文。

**布局理念**：RHYTHM 的“房间 + 蝶群”关系直接画出来，不靠文字旁注。

- **正中一只彩色大蝶** = 房间本身 / 主机（Nest）。它是那个“在听”的主体。
- **周边 9 只白色小蝶** = 9 个蝶位（§8.1 第 4、5 项：数量管理 + 编号 01–09）。
  一只蝶位 = 一个 slot；已连接的蝶位点亮、未连接的保持熄灭灰，连接状态（§8.1 第 6 项）
  因此**直接落在空间位置上**，而不是落在某个计数文字上。

**设计令牌（沿用 nest_ui.c 设备暗色体系，禁绿）**：

- 已点亮 = 白 `0xF1FAEE`；进行中 = 琥珀 `0xFF8C2B`；未点亮 = `0x4A5262`
- 主文本 `0xE8EDF5` / 次文本 `0x8A93A3` / 三文本 `0x4A5262`
- 安全圆 r ≤ 168（玻璃 180，留 12px 余量）；字体仅 montserrat 14/20/24

**候选参数（⚠️ 全部为建议值）**：

| 元素 | 候选值 | 距圆心自检 |
| --- | --- | --- |
| 中央彩蝶 | ⚠️ 缩放 154（200px 资源 → 120px），中心 (180,180) | 最远角 85 ✓ |
| 白蝶分布 | ⚠️ 自然栖息散布（非均匀圆周），有疏密与高低 | — |
| 白蝶尺寸 | ⚠️ 缩放 64（128px 资源 → 32px） | — |
| 白蝶姿态 | ⚠️ 每只独立旋转 -30°~+30°，翅膀朝向各异（栖息态） | — |
| 加入过程 | ⚠️ **飞入动效**：新蝶从屏幕边缘沿曲线轨迹飞入，落到栖息位（非「点亮一格」） | — |
| 已连接 / 未连接 | ⚠️ 半透明白：已连接 `opacity 1`、未连接 `opacity ~0.32` | — |
| 状态呈现 | ⚠️ **不显示任何技术状态文字**（IDLE/LISTENING/BEAT/RESONANCE/EXIT 只存在于状态机与日志，不上屏）；状态由蝴蝶形态与运动表达 | — |
| 编号显示 | ⚠️ §8.5 未冻结，本稿不印数字 | — |

**已定（手册冻结，非本提案发明）**：正中 1 彩蝶 + 9 白蝶的结构、颜色 token、安全圆、字号集合。

**待拍板清单**：① 中央蝶缩放 154；② 白蝶栖息位坐标；③ 白蝶缩放 64；④ 姿态随机范围；⑤ 飞入轨迹与时长；⑥ 已连接/未连接视觉编码；⑦ 编号是否标注。

## 8.6 RHYTHM 页面状态

先冻结技术状态，不扩展产品语义：

```text
IDLE
 ↓
LISTENING
 ↓
BEAT
 ↓
RESONANCE
 ↓
EXIT
```

状态的视觉表现后续逐项验收。

## 8.7 TAP

RHYTHM 内：

```text
TAP
 ↓
当前共振被打断
 ↓
重新聚焦
```

不把 TAP 设计成“执行某个设备命令”。

## 8.8 HOLD

### HOLD 3 秒

中央彩蝶：

```text
HOLD
 ↓
呼吸
 ↓
3 秒
 ↓
退出 RHYTHM
 ↓
Screen 4 MUSIC
```

执行：

```text
MIC OFF
Beat OFF
Rhythm Radio OFF
AUDIO_SD restore
Music resume
```

### HOLD 5 秒

不是普通退出。

进入：

```text
急呼吸
 ↓
Butterfly 散去
 ↓
彩蝶逐渐变成
白色透明 Butterfly
```

这是独立的结束仪式。

**本流程具体动画时序尚未进入 UI 参数冻结。**

## 8.9 音频技术前提【必须先验证】

现有工程文档已经明确：

> 当前 ES7210 record path 尚未接线。

因此在 Coding 前：

**必须根据实际原理图确认 ES7210 → ESP32-S3 的数据线。**

不能使用未经原理图确认的 GPIO。

---

# 9. Butterfly Response System

COLOR 不再作为独立界面、独立 World 或独立 Page 存在。

原有色彩 / 灯效能力升级为 **Butterfly Response System**。

它不是用户主动选择颜色的功能，也不是每个页面各自定义一套灯效。

它是 PAPILLON Nest 的统一生命响应层：

```text
World Intent
  ↓
Response Parameters
  ↓
Nest Screen
  ↓
Butterfly 24-LED Response
```

其中：

- World Intent 表示当前页面想表达的生命关系。
- Response Parameters 是跨页面共享的响应参数。
- Nest Screen 负责呈现环境场。
- Butterfly 负责执行 24-LED 生命响应。

## 9.1 页面响应语义

每个 World 只能通过自己的产品语义驱动 Butterfly，不得把 Butterfly 当作普通灯带。

| World  | Butterfly Response |
| ------ | ------------------ |
| TIME   | 极低振幅生命呼吸           |
| COSMOS | 身份 / 状态 / 关系响应     |
| NATURE | 季节生命响应             |
| MUSIC  | 歌曲栖息地 / 聆听状态       |
| RHYTHM | 外界声音共同律动           |

## 9.2 统一响应参数

Butterfly Response System 使用统一参数语言，避免各页面各自发明灯效字段。

基础参数：

| 参数                | 含义       |
| ----------------- | -------- |
| breath_period     | 呼吸周期     |
| breath_amplitude  | 呼吸幅度     |
| wing_spread       | 翅膀光扩散范围  |
| body_core         | 身体核心光    |
| edge_light        | 翅缘光      |
| color_temperature | 冷暖感      |
| clarity           | 清澈 / 浑浊感 |
| density           | 生命密度     |
| activity          | 活动性      |
| stillness         | 静止感      |
| flow_direction    | 光流方向     |
| group_sync        | 多蝶相位一致性  |

这些参数可以被 NATURE、MUSIC、RHYTHM 复用，但语义来源不同：

```text
NATURE
  → season / microseason / continuous nature state

MUSIC
  → song profile / sound field / listening state

RHYTHM
  → mic input / beat / group rhythm

COSMOS
  → identity / presence / relationship

TIME
  → slow life breath
```

## 9.3 定版规则

- 不提供“色盘”界面。
- 不提供独立 COLOR 页面。
- 不要求用户主动选择颜色。
- 不使用“亮度越高 = 越有生命”的规则。
- 不使用“音量越大 = 灯越亮”的单一规则。
- 不把节气、歌曲、Beat 直接翻译成主题色。
- 不允许页面直接发送无语义的 RGB 闪烁命令。
- 所有 Butterfly 响应必须来自当前 World 的产品语义。
- 跨页面切换时，Butterfly 响应需要有连续过渡，不做突变切换。

## 9.4 与 NATURE 的关系

24 节气 × 72 候仍然是全局环境生命语言的重要来源，但不再被定义为“全局灯效系统”的全部。

NATURE 的链路：

```text
当前时间
  ↓
当前节气 / 当前候
  ↓
Continuous Nature State
  ↓
Seasonal Life Response
  ↓
Nest Screen + Butterfly
```


节气或候发生变化时必须连续过渡。

## 9.5 与 MUSIC 的关系

MUSIC 的链路：

```text
SD Music
  ↓
Song Profile
  ↓
Sound Field
  ↓
Butterfly Listening State
  ↓
Multi-Butterfly Ensemble
```

MUSIC 不做普通频谱灯，不做持续 Dashboard。

## 9.6 与 RHYTHM 的关系

RHYTHM 的链路：

```text
MIC
  ↓
Beat
  ↓
Group Rhythm
  ↓
Butterfly共同律动
```

RHYTHM 是唯一负责外界声音监听与 Beat 驱动的页面。

## 9.7 工程边界

UI / World 层只提交语义化响应目标，不直接操作底层传输。

推荐工程链路：

```text
World
  ↓
Butterfly Response Parameters
  ↓
nest_effect
  ↓
nest_radio
  ↓
Butterfly Firmware
```

`nest_effect` 负责把语义参数转成可下发的 24-LED 效果；`nest_radio` 只负责传输。

BLE / ESP-NOW callback 不得直接操作 LVGL，也不得直接改 UI 世界状态。

# 10. 全局交互架构

## 10.1 Gesture

统一：

```text
TAP
SWIPE
HOLD
DRAG
```

页面不得各自重新解释底层触摸事件。

## 10.2 TAP

基础原则：

```text
TAP
 ↓
Attention
 ↓
Local Response
```

目标本地响应优先。

## 10.3 SWIPE

不能继续使用简单的：

```text
SWIPE
 ↓
next_page()
```

目标技术能力：

- progress
- velocity
- interruption
- reverse
- recovery

因此需要：

```c
transition_context_t
```

统一管理页面转场。

## 10.4 HOLD

统一状态机：

```text
NOTICE
 ↓
INTENT
 ↓
EXIT_ARMED
 ↓
DESTRUCTIVE_ARMED
 ↓
COMMIT
```

具体阈值：

```text
≈1s
≈3s
≈5s
```

RHYTHM 使用其中的 3 秒 / 5 秒语义。

---

# 11. 技术架构

## 11.1 分层

```text
L4 APP
│
├── app_main
├── nest_page_manager
└── global orchestration
│
▼
L3 UI / WORLD
│
├── nest_world_time
├── nest_world_cosmos
├── nest_world_nature
├── nest_music
├── nest_world_rhythm
└── nest_overlay_color
│
▼
L2 SERVICE
│
├── nest_audio_source
├── nest_beat
├── nest_radio
├── nest_pair
├── nest_effect
├── nest_saver
├── nest_weather
└── nest_season
│
▼
L1 DOMAIN
│
├── page state
├── device state
├── butterfly slot
├── audio state
├── beat state
├── season state
└── transition state
│
▼
L0 HAL
│
├── nest_lcd
├── nest_touch
├── nest_audio
├── nest_sd
├── nest_rtc
├── nest_i2c
├── nest_wifi
├── nest_espnow
└── nest_ble_central
```

## 11.2 单向依赖

```text
UI
 ↓
Service
 ↓
Domain
 ↓
HAL
```

禁止：

```text
BLE callback
   ↓
LVGL
```

禁止：

```text
HAL
   ↓
UI
```

禁止：

```text
nest_world_rhythm
   ↓
直接操作 I2S
```

---

# 12. Audio 架构

## 12.1 Audio Source Manager

唯一负责：

```text
AUDIO_OFF
AUDIO_SD
AUDIO_MIC
```

页面只请求音频源。

页面不直接启动/停止 I2S。

## 12.2 MUSIC

```text
AUDIO_SD
```

## 12.3 RHYTHM

```text
AUDIO_MIC
```

## 12.4 Mutual Exclusion

硬约束：

```text
AUDIO_SD XOR AUDIO_MIC
```

不能：

```text
AUDIO_SD + AUDIO_MIC
```

---

# 13. RHYTHM 音频技术架构

ESP32-S3 官方 I2S 支持 Standard / TDM，并支持 TX/RX 全双工；官方示例包含 ES7210 TDM 录音示例。citeturn0search1turn0search2

因此技术方向：

```text
ES7210
 ↓
I2S RX
 ↓
Audio Frame
 ↓
Beat Engine
 ↓
BeatFrame
 ↓
RHYTHM
```

ES8311：

```text
I2S TX
 ↓
ES8311
 ↓
NS4150B
 ↓
Speaker
```

Espressif 当前 `esp_codec_dev` 组件同时提供 ES8311 playback 与 ES7210 record 的统一 Codec Device API；官方 BSP 也存在 ESP32-S3 + ES7210 + ES8311 的实际组合。citeturn2search7turn2search0turn2search1

**但是：Codec API 可行 ≠ 本项目硬件 GPIO 已确认。**

因此 ES7210 数据 GPIO 仍必须以本项目原理图为最终依据。

---

# 14. Beat Engine

第一版只定义数据边界：

```text
PCM
 ↓
Energy
 ↓
Noise Floor
 ↓
Smoothing
 ↓
Onset
 ↓
Interval History
 ↓
BPM
 ↓
Confidence
 ↓
Phase
 ↓
BeatFrame
```

不在本次产品手册中提前锁死第三方 Beat 算法库。

原因：

- 当前需要先确认实际 PCM 输入链路
- 需要真实音频数据测试
- 算法参数必须通过设备实测确定

---

# 15. Butterfly Radio 架构

```text
nest_world_cosmos
        │
nest_world_rhythm
        │
        ▼
   nest_radio
      /    \
    BLE   ESP-NOW
```

页面不能直接：

```text
esp_now_send()
ble_gatt_write()
```

Radio Service 负责：

- transport selection
- connection state
- command serialization
- retry / debounce
- group broadcast

---

# 16. Pair / Device Domain

设备模型支持：

```text
MAX_SLOTS = 9
```

设备状态：

```text
EMPTY
DISCOVERED
CONNECTING
CONNECTED
READY
DISCONNECTED
```

Slot：

```text
01 ... 09
```

但：

> **COSMOS 的多蝶空间交互不因此自动解锁。**

RHYTHM 的 1–9 连接与律动是本期明确需求。

---

# 17. Persistence

需要持久化的内容由 Domain 明确定义，再交给 Storage。

ESP-IDF NVS 适合 key-value 类型的小型持久化数据，并具有 flash wear-leveling 能力。citeturn1search1turn1search3

候选数据：

- Butterfly identity
- Slot
- pairing state
- Wi-Fi configuration
- user configuration
- page state（如产品需求确认）

未确认的数据不写入 NVS。

---

# 18. Timer / Scheduling

一般页面周期任务优先使用：

```text
esp_timer
```

其支持微秒级时间基准、一次性与周期 timer。对于更严格的实时场景再考虑 GPTimer。citeturn1search0

RHYTHM：

```text
Audio processing
    ≠
UI frame rate
    ≠
Radio update rate
```

三者必须解耦。

---

# 19. 技术上已经确认 / 尚未确认

## 19.1 已确认

- 5 世界 + BOOT
- TIME 只负责时间
- COSMOS 支持 0–9 蝴蝶空间语义
- NATURE 24 节气 + 72 候
- MUSIC = Nest 播放
- RHYTHM = 外界 MIC
- MUSIC / RHYTHM 音源互斥
- RHYTHM 1 蝶 BLE
- RHYTHM 2–9 蝶 ESP-NOW
- Butterfly 编号 01–09
- 3 秒返回 MUSIC
- 5 秒结束仪式
- Butterfly Response System 为全局生命响应层，不构成 Overlay 或独立页面
- UI / Service / Domain / HAL 分层
- ESP32-S3 I2S 可支持本项目所需的 Codec 音频架构
- ES7210 / ES8311 可通过 Espressif `esp_codec_dev` 体系管理

## 19.2 必须继续验证，禁止想当然

### H1 — ES7210 实际数据 GPIO

必须从本项目原理图确认：

```text
ES7210 DOUT
     ↓
ESP32-S3 GPIO ?
```

禁止沿用旧代码中的未经验证定义。

### H2 — ES7210 实际 I2S 模式

需要根据：

- 原理图
- Codec 配置
- MCLK/BCLK/WS/DOUT
- 实际采样率
- channel / slot

最终确定 Standard 或 TDM。

### H3 — 1→9 Butterfly 加入流程

产品功能已经确认。

但以下 UI 细节还没有冻结：

- 新 Butterfly 出现位置
- 编号显示位置
- 连接成功反馈
- 加入动画
- 断开动画
- 9 只满位后的视觉状态

这些必须逐项确认，不允许架构阶段自行定义。

### H4 — RHYTHM 视觉参数

已经确定“随外界声音律动”。

但：

- energy → visual 的曲线
- onset 的视觉响应
- BPM / phase 的视觉映射
- 1/2/9 Butterfly 空间分布 ← **已有候选方案，见 §8.5.1（2026-10-03 提案，待拍板）**
- resonance 的具体动画参数

需要原型实测后冻结。

### H5 — TIME 的 Wi-Fi 配网视觉

底层 BLE 配网已经存在。

但最终 UI 动线仍需单独冻结。

### H6 — 天气

TIME 已经确定不显示 Butterfly 温湿度。

天气数据源、城市来源、最终显示方式仍需单独确认。

---

# 20. Coding 前置冻结顺序

严格按照：

```text
1. 产品页面功能
        ↓
2. 页面交互
        ↓
3. Butterfly Response Contract
        ↓
4. 数据模型
        ↓
5. Service API
        ↓
6. HAL / Hardware verification
        ↓
7. Coding
        ↓
8. On-device test
        ↓
9. Freeze
```

禁止反过来：

```text
先写代码
 ↓
再猜产品需求
```

---

# 21. 本阶段开发顺序

## STEP 01 — 页面功能冻结

冻结：

- BOOT
- TIME
- COSMOS
- NATURE
- MUSIC
- RHYTHM
- 取消 COLOR Overlay
- Butterfly Response System 作为全局生命响应层

## STEP 02 — 逐屏交互冻结

逐项确认：

- TAP
- SWIPE
- HOLD
- 页面进入
- 页面退出
- 页面之间的音频关系

## STEP 03 — Butterfly Response Contract 冻结

逐项冻结：

```text
TIME
  → 极低振幅生命呼吸

COSMOS
  → 身份 / 状态 / 关系响应

NATURE
  → 季节生命响应

MUSIC
  → 歌曲栖息地 / 聆听状态

RHYTHM
  → 外界声音共同律动
```

必须先明确：

- 每个 World 允许驱动哪些 Butterfly 参数。
- 哪些参数由 Nest Screen 同步使用。
- 哪些参数需要下发给电子蝴蝶。
- 单蝶 / 双蝶 / 九蝶时如何降级或扩展。
- 页面切换时响应如何连续过渡。

没有这一步，不进入 `nest_effect` / `nest_radio` Coding。

## STEP 04 — NATURE / MUSIC 设计映射冻结

NATURE 冻结：

```text
72候
  ↓
生命事件
  ↓
Nature State
  ↓
Nest Screen Response
  ↓
Butterfly Response
```

MUSIC 冻结：

```text
Song Profile
  ↓
Sound Field
  ↓
Butterfly Listening State
  ↓
Multi-Butterfly Ensemble
```

这一步只冻结映射，不开始写 UI 细节。

## STEP 05 — RHYTHM 专项硬件核验

优先：

```text
ES7210
 ↓
I2S
 ↓
ESP32-S3
```

没有这一步，不进入 RHYTHM Coding。

## STEP 06 — Service / Domain API 冻结

尤其：

```text
nest_audio_source
nest_beat
nest_radio
nest_pair
nest_effect
nest_page_manager
```

新增必须冻结：

```text
butterfly_response_t
nest_effect_apply_response()
nest_radio_send_effect()
```

具体命名可在 Coding 前按现有代码风格调整，但职责边界必须保持：

```text
World 只生成语义响应
nest_effect 负责效果转换
nest_radio 负责传输
Butterfly Firmware 负责执行
```

## STEP 07 — Coding

每个 Batch：

```text
修改
 ↓
Build
 ↓
Flash
 ↓
串口检查
 ↓
实际设备验证
 ↓
记录结果
 ↓
Freeze
```

---

# 22. 本文件的版本纪律

本文件后续如有修改：

```text
V2.0-FROZEN
   ↓
V2.0.x-REVIEW
   ↓
确认
   ↓
重新生成 FROZEN
```

未经过确认的讨论内容：

> **不得写入 FROZEN。**

---

# 23. 当前最终原则

PAPILLON Nest 当前不继续扩展功能。

先完成：

> **页面功能确认 → 交互确认 → 技术架构确认 → 硬件事实确认 → Coding。**

核心产品关系固定为：

```text
TIME
  = 时间

COSMOS
  = 星空 / 单蝶灯效

NATURE
  = 节气 / 自然

MUSIC
  = Nest 播放音乐

RHYTHM
  = 聆听外界声音
  + Butterfly 连接
  + 01–09 编号
  + Beat
  + 共同律动
```

尤其固定：

> **TIME 不管理 Butterfly。**
>
> **RHYTHM 管理 Butterfly 的连接、数量、编号、聆听与律动。**
>
> **MUSIC 是 Nest 的声音。**
>
> **RHYTHM 是外界的声音。**
>
> **SD 与 MIC 不同时工作。**
