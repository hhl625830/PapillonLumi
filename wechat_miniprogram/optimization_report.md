# PAPILLON 小程序性能与审核优化报告

日期：2026-09-04
项目：papillon-ble（appid: wxa9e73e3802d80ca7）
改动范围：miniprogram/pages/index/index.js、miniprogram/app.json、miniprogram/app.js、project.config.json

## 一、性能优化

### 1. deviceSessions 移出视图层（最大收益）
- 问题：`deviceSessions`（全部设备完整状态对象）随每次 setData 传到渲染层，但 WXML 完全不使用；BLE 状态包、扫描、连接事件均触发。
- 方案：会话数据存逻辑层 `this.sessions`，由 `syncSessionsToView` / `refreshDeviceRows` 统一写回；所有 setData 不再携带该大对象。
- 复查结论：全部 19 处变更路径均经过两个统一入口持久化，无遗漏写回。

### 2. 动画定时器生命周期
- `onShow`/`onHide` 暂停/恢复 160ms 模拟定时器，页面隐藏零渲染开销。
- `onUnload` 注销全部 BLE 全局监听（offBLECharacteristicValueChange / offBluetoothAdapterStateChange / offBLEConnectionStateChange / offBluetoothDeviceFound），修复监听泄漏。
- `onUnload` 后 syncSessionsToView / refreshDeviceRows / addLog 直接短路，避免卸载后 setData 告警。

### 3. 静态灯效跳过重绘
- 全灭(0)/全亮(1)/扫描(2) 等静态模式（无环境告警时）以状态签名（mode+亮度+颜色+连接态+ledA/ledB）去重，签名不变不 setData。
- 彩虹(3)/演示(4)/星栖(5)/行星(6-14)与环境告警保持 160ms 动画重绘。

### 4. 扫描回调批量化
- `handleDeviceFound` 一次回调内多设备合并处理，只触发一次视图同步；新设备日志合并输出。

### 5. 启动与包体配置
- app.json：`lazyCodeLoading: "requiredComponents"` 按需注入。
- project.config.json：`minified: true`（上传 JS 压缩）、`uglifyFileName: true`、`enhance: true`、`uploadWithSourceMap: false` 保持。
- packOptions.ignore 排除 `.DS_Store`，文件已删除（当前包体 ≈ 470KB，远低于 2MB 限制）。

### 6. 隐私授权前置（审核合规 + 体验）
- 新增 `ensurePrivacyAuthorized`：`wx.getPrivacySetting` 检查 → 必要时 `wx.requirePrivacyAuthorize` 拉起官方隐私弹窗 → 同意后才 `openBluetoothAdapter`；拒绝时提示"需同意隐私协议后使用"；低版本基础库自动放行。

## 二、审核通过率（后台操作清单）

| 项目 | 位置 | 填法 |
|---|---|---|
| 用户隐私保护指引 | 设置 → 用户隐私保护指引（先发布《隐私保护指引》，再在「基本设置 → 服务内容声明」勾选对应接口） | 必须**同时声明代码里已用到的三个隐私接口**，口径与 `app.json` 的 `requiredPrivateInfos` / `permission` 一致，否则提审会被拦截：① 蓝牙：「用于扫描、连接 PAPILLON 智能灯板设备，并通过蓝牙向设备发送灯光控制指令、读取设备温度/湿度状态」；② 位置信息（getLocation）：「用于获取所在城市并计算当地日出/日落时间，以驱动日出/日落守候灯效」；③ Wi-Fi 信息（getConnectedWifi）：「仅在 OTA 升级时读取手机当前连接的 Wi-Fi 名称，方便用户一键填入，不作其他用途」。第三方共享选"不涉及"。 |
| 服务类目 | 设置 → 基本设置 → 服务类目 | 个人主体：「工具」类；企业主体：物联网/智能硬件类 |
| 提审信息 | 版本管理 → 提交审核 | 功能描述写明需配合硬件；附 30-60s 演示视频链接（扫码→扫描→连接→切灯效） |

注：隐私指引与版本绑定，后续新增隐私接口需回来更新，否则提审被拦截。

## 三、验证

- `node --check` 语法校验：index.js / app.js 通过
- JSON 校验：project.config.json / app.json 通过
- grep 复查：`deviceSessions` 在 data/setData 中零残留；所有 sessions 变更路径均持久化

## 四、建议的验证步骤（开发者工具）

1. 基础库切 3.16.2，重新编译，真机预览
2. 首次点「扫描」确认隐私弹窗流程
3. 切换各灯效模式，确认动画正常（彩虹/星栖/行星）
4. 切后台再回来，确认动画恢复；断开连接后确认状态文案正常

---

# 五、第二轮优化与审核提交清单（2026-09-06）

## 5.1 本轮新增：日出日落视图记忆化（性能）

**问题**：`buildViewState` 在**每一次 BLE 状态包**到达时都会调用 `buildSunViewState(...)`（含 `parseSunIso` / 日期数学 / arc 计算 / 字符串拼接），并把整个 `sun` 大对象随 `setData` 下发到渲染层。设备连接后状态包约 1Hz，等于每秒白算一次与当前连接状态无关的日出日落视图。

**改动（仅 `miniprogram/pages/index/index.js`）**：
- `onLoad` 初始化 `this._sunView = null` / `this._sunViewCanControl = null`。
- 新增 `recomputeSunView(canControl, overrideState)`：唯一真正调用 `buildSunViewState` 的入口，结果缓存到 `this._sunView` 并记住当时的 `canControl`。
- `buildViewState` 改为：`sunDirty = !this._sunView || this._sunViewCanControl !== canControl`；**只有 `canControl` 变化（设备连接/断开）时才重算并下发 `sun`**，稳态下直接复用缓存、跳过日期运算、且 `setData` 不再携带 `sun`。
- 所有专用 `sun` setData 路径（onLoad / `tickSunWindow` / `toggleSunGuard` / `fetchSunTimesNow` / `setSunTimesManually` / `triggerSunriseEffect` / `triggerSunsetEffect`）统一走 `recomputeSunView`，保证缓存与视图始终一致。

**安全性**：`sun` 的子字段（定位中、城市名、设置面板开合、错误文案、fetching 等）仍由各 `sun.*` 子字段 `setData` 直接更新，与稳态"不下发 sun"互不冲突，不存在旧缓存覆盖新子字段的回退 bug。`canControl` 变化必然触发一次重算，守候（日出/日落）按钮的 disabled 态不会卡住。

**收益**：设备连接态下，每个 BLE 状态包省掉一次 `buildSunViewState` 计算与一次 `sun` 大对象下发。

**验证**：`node --check pages/index/index.js` 通过（`JS_SYNTAX_OK`）；建议开发者工具真机验证"连接设备后切后台/回前台灯效与日出日落面板正常、守候按钮可点"。

> 说明：首轮（2026-09-04）的 `deviceSessions` 移出视图层、静态灯效签名去重、动画定时器生命周期、扫描批量化、`lazyCodeLoading`/压缩配置、隐私授权前置等优化仍然有效，本轮是在其基础上的增量。

## 5.2 审核通过率：功能模块对照（给审核员看什么）

小程序共 10 个功能模块，提审演示视频与功能描述必须**逐模块可体验**，否则审核员找不到功能易驳回：

| # | 模块 | 页面区域 | 演示要点 |
|---|---|---|---|
| 1 | 仿真蝴蝶灯效 | `simulation-section`（板载 LED 仿真） | 板载 WS2812 灯珠随灯效实时点亮 |
| 2 | 电子蝴蝶同步 | 顶部 `lightSync` 同步胶囊 | 蓝牙连接后"可同步到光翼/全部" |
| 3 | 温湿度同步 | `status-section` 旗标 + `env-card` | 连接设备后温湿度卡片出值 |
| 4 | 温湿度区间→图标变色 | `env-card-icon` 的 `src` 取 `status.*StateTone` | 偏冷/舒适/高温、偏干/舒适/高湿 **只由图标颜色承载**（tone 直通切图，与告警同源）|
| 5 | 灯效切换 + 色盘颜色同步 | `palette-panel` / `scope-toggle` | 拖动色环/亮度环即时下发 |
| 6 | 九大行星灯效 | `planet-orbit-grid` | 点水星…冥王星切对应色 |
| 7 | OTA 升级 | 09 章头 `ota-head` + `ota-panel`；配网在 08 `wifi-*` | **两段式**：08 Wi-Fi 配置「下发 Wi-Fi 凭据」→ 09 点 `update` 只发 0x19。有可用更新时 09 章头整行反白，无更新则灰字且无下拉 |
| 8 | 日出日落体验 | `sun-section` | 获取今日时间 → 开启守候 |
| 9 | 温湿度调节 | `calibration-section` | 输入实测值校准偏移 |
| 10 | 日志区 | `log-section` | 实时滚动运行日志 |

## 5.3 审核提交三件套（后台操作，逐字可用）

**① 隐私保护指引**（口径见上表"用户隐私保护指引"行）——蓝牙 / 位置信息(`getFuzzyLocation`) / Wi-Fi 信息(`getConnectedWifi`) 三接口必齐。**注意**：`getConnectedWifi`（Wi-Fi）**不写进 `app.json` 的 `requiredPrivateInfos`**（该字段微信仅接受 8 个定位类接口，写 Wi-Fi 会直接编译报错）；Wi-Fi 在「用户隐私保护指引」后台声明即可，运行时依赖 `app.json` 已声明的 `permission.scope.userLocation` 授权。位置接口则必须同时写 `requiredPrivateInfos` 与后台指引，否则提审报 61040。

> **2026-09-14 变更：位置接口由 `getLocation`（精确）改为 `getFuzzyLocation`（模糊）**，用途 = 按用户所在地计算日出日落。
> - 理由：灯具/智能硬件类目申请「精确位置」基本批不下来；模糊定位精度城市级（数 km），对日出日落（同城市差 <1 分钟）完全够用。
> - `app.json` 现为 `requiredPrivateInfos: ["getFuzzyLocation"]`，授权 scope 是 `scope.userFuzzyLocation`（注意：**不是** `scope.userLocation`——后者仍保留给 Wi-Fi 取 SSID 用，desc 已改写为配网用途）。
> - 后台还需在「开发管理 → 接口设置」自助开通「获取模糊的地理位置」，申请时的使用场景就写「按用户所在城市计算当地日出日落时间，用于灯具的日出日落自动灯效」。
> - **必须在用户主动触发下申请**：代码把定位申请挂在「扫描 PAPILLON」按钮（用户手势）内，启动即弹会被审核拦。

**② 服务类目**：个人主体选「工具」；企业主体选「物联网 / 智能硬件」。**切勿**选与功能无关的资讯/游戏类目。

**③ 提审信息 → 功能描述（直接复制）**：
> 本小程序用于配合 PAPILLON 电子蝴蝶智能灯板（蓝牙硬件）使用。核心功能：蓝牙扫描并连接灯板；在手机上实时预览并控制蝴蝶灯效（收翼/展翼/流彩/飞舞/巡游/星栖）、九大行星主题灯效、色盘与亮度；同步并显示设备温湿度，并按区间自动切换温湿度图标颜色；按实测值校准温湿度偏移；日出/日落守候灯效（需获取所在城市计算当地日出日落时间）；远程 OTA 固件升级（升级时读取手机当前 Wi-Fi 名称以便一键填写）。所有功能需配合 PAPILLON 电子蝴蝶硬件使用，演示视频已展示"扫码→扫描→连接→切灯效→温湿度→日出日落→OTA"完整链路。

## 5.4 演示视频脚本（30–60s，逐模块覆盖）

1. 打开小程序，顶部点「扫描 PAPILLON」→ 出现设备列表（模块 2 电子蝴蝶同步入口）。
2. 点「连接」→ 板载 LED 仿真灯效亮起（模块 1）。
3. 切基础灯效：收翼 / 展翼 / 流彩 / 飞舞 / 巡游 / 星栖（模块 1、5）。
4. 拖色盘 + 亮度环，灯效实时变化（模块 5）。
5. 点九大行星按钮逐个切色（模块 6）。
6. 温湿度卡片出值，图标随区间变色（模块 3、4）。
7. 日出日落区点"获取今日时间"，开启守候（模块 8）。
8. 08 DEVICE → Wi-Fi 配置 → 填（或一键带入）Wi-Fi 名称/密码 → 点「下发 Wi-Fi 凭据」；再滚到 09 OTA 固件升级 → 点 update（模块 7）。
9. 温湿度调节区输入实测值校准（模块 9）。
10. 底部日志区实时滚动（模块 10）。
> 无真机时可用"占位 06:00/18:30"演示守候交互；视频需能看清每一步结果。

## 5.5 常见驳回原因 Top 10 与对策（本类 BLE 硬件小程序专用）

| # | 驳回原因 | 对策 |
|---|---|---|
| 1 | 隐私保护指引缺失/口径不符 | 见 5.3①，三接口齐备且口径一致 |
| 2 | 类目选错 | 个人=工具；企业=物联网/智能硬件 |
| 3 | 功能无法体验（无硬件） | 必附演示视频 + 说明需配合硬件 |
| 4 | 类目与功能不符 | 不要选资讯/游戏等无关类目 |
| 5 | 蓝牙未做隐私授权 | 已实现 `requirePrivacyAuthorize`（首轮） |
| 6 | 提审描述过于简单/与功能不符 | 用 5.3③ 模板 |
| 7 | 云函数未部署导致报错 | 部署 `getSunTimes` / `getFirmwareUrl` 并确认云环境一致 |
| 8 | 主体与类目/功能冲突 | 核对账号主体类型 |
| 9 | 演示视频无关键路径/模糊 | 按 5.4 脚本拍摄 |
| 10 | 违规收集用户信息 | 本程序不取昵称/头像，已规避 `getUserProfile`/`open-data` |

## 5.6 待核对项（不影响代码，但影响提审）

- **appid 已确认**：用户确认正确 appid 为 `wxa9e73e3802d80ca7`（与 `project.config.json` 一致），报告头部旧值 `wx1c2445ba5d1c1835` 已更正为笔误。提审账号须与此一致。
- **云函数环境已确认一致**：`getSunTimes` / `getFirmwareUrl` 已上传部署、小程序云环境 ID 与后台一致。未部署时日出日落/版本判新仍会走占位降级（功能不崩），但当前已确认，审核员不会看到报错提示。

## 5.7 验证步骤（开发者工具）

1. 基础库 3.16.2，编译，真机预览。
2. 首次「扫描」确认隐私弹窗；连接设备。
3. 逐一切换 10 个模块功能，确认均可用、动画正常。
4. 切后台再回前台，确认动画/日出日落面板恢复；守候按钮在连接后可点。
5. 断开连接后状态文案与图标正常（无崩溃、无 setData 越界告警）。
6. 上传代码 → 按 5.3 填写提审信息 → 附 5.4 演示视频。

---

# 六、05 ENVIRONMENT 按 V2.0 冻结稿落色（2026-09-13）

## 6.1 背景

用户裁决：**「现在就按冻结稿改成 4 档 + V2 令牌」**。此前的实现是 v1 深蓝卡片皮肤（`#223355` 渐变 + 白字 + 14rpx 圆角 + 投影），温湿图标用为深蓝底挑的饱和色（`#82b8ff` / `#ff5847` / `#4c8dff`），档位也只有 3 档（18/30、40/60）。本轮按 `V2.0_design_tokens.md` §2.6 + §5.7 一次性落到位。

## 6.2 改动清单

| 文件 | 改动 |
|---|---|
| `miniprogram/app.wxss` | **新增 60 个 V2.0 令牌变量**（基色 / INK 阶梯 / glow / 状态 / 字体栈 / 字号 / 间距 / breath / 动效 / 阴影）。只定义不改值，对未迁移章节零影响 |
| `pages/index/index.js` | 档位常量收敛为 5 个（`TEMPERATURE_COLD_C=16` / `TEMPERATURE_WARM_C=26` / `TEMPERATURE_WARNING_C=30` / `HUMIDITY_DRY_PERCENT=40` / `HUMIDITY_WARNING_PERCENT=65`）；`temperatureStateTone` 增 `warm/hot` 分档、`humidityStateTone` 的 `wet` 改 `humid`；新增 `READING_TIER_TEXT` + `readingTierText()`（tier 拉丁标签由 tone 派生）；新增 `status.temperatureReading/humidityReading/StateTier` 字段（含默认值、状态解析、ACK 兜底三条路径） |
| `pages/index/index.wxml` | 05 章 `.metrics-console`/`.env-card*` → `.env-readout*`：图标 + mono 大数（数值与单位分离，单位上标）+ tier 小注（方点 + 大字标签）；告警由卡片描边改为该列顶规线 `env-readout-alert` |
| `pages/index/index.wxss` | 删 `.metrics-console` / `.env-card*` / `::before` 角光共 13 个规则（含深蓝渐变、投影、14rpx 圆角）；新增 `.env-readout*` 10 个 + `.env-tier-*` 7 个，全部走 `var(--*)` |
| `assets/icons/` | 9 个 tone 图标按令牌重着色（新增 `temperature-hot.svg`；`humidity-wet.svg` → `humidity-humid.svg`）；旧色 8 个备份至 `/tmp/pap_icons_retired/v1_deepblue_tone/` |
| `V2.0_design_tokens.md` | §2.6 表格标注为**已落地**，补两条落地裁决 |
| `V2.0_design_brief_summary.md` | §机制注记补「已按 V2 令牌落地」 |

## 6.3 两条落地裁决（需知悉）

1. **湿度仍为 3 档**（DRY / COMFORT / HUMID）；「4 档」指温度（COLD / COMFORT / WARM / HOT）。冻结稿本身即此口径。
2. **tier 字样统一 `--ink-64`，语义色只落图形**（图标 fill + tier 方点）。若按原表把 11px 字样的 tier 直接染成 OCHRE / MOSS，会同时违反 §2.7（OCHRE 2.4:1 永不作小号文字；MOSS 3.9:1 仅限大字号/图标/圆点）与 §8-12。故色留在图标与方点上，同时满足色彩语义与小字可读性。

## 6.4 与冻结稿的一致性自检（§8 NEVER DO）

深蓝卡片 chrome ✅移除 · 彩色状态灯 ✅无 · SaaS 卡片语言 ✅无（圆角/描边/投影/底块全去） · Dashboard 语言 ✅无 · 蓝色任何东西 ✅清零（含 `#4c8dff`） · 圆角 >2px ✅无 · 彩色渐变 ✅无 · 粗黑字重 ✅无（数值 500） · OCHRE 小号文字 ✅未用 · 对中文用 text-transform ✅未用（仅拉丁 tier）。

## 6.5 验证结果

- `node --check index.js` 通过。
- WXML 标签平衡 218/218（view）、64/64（text）、11/11（button）；WXSS 花括号 287/287；`app.wxss` 3/3。
- 类名双向核对：05 区块 WXML 用到的类**缺失定义 0**、WXSS 侧**孤儿类 0**。
- 旧类/旧素材残留：`env-card*` / `metrics-console` / `humidity-wet` / `'wet'` / `temperatureIconTier` 全部 **0 处**。
- tone 集合 ←→ SVG 素材一一对应（温度 5 个、湿度 4 个），无多余素材。
- 令牌变量：index.wxss 引用的 20 个 `var(--*)` 在 app.wxss 均有定义，未定义 0。
- **行为断言 27/27 全绿**：温度 4 档边界（15.9/16/16.1/26/26.1/29.9/30/35、未就绪、null）、湿度 3 档边界（36/39.9/40/65/65.1/70、未就绪）、7 个 tier 映射 + 兜底、brief 自洽性（`23.6°C → COMFORT` 且 `36% → DRY` 同时成立）。

## 6.6 待真机核对

- tier 方点 12rpx 与图标 44rpx 的视觉配重（无真机时按冻结稿比例推定）。
- `--font-mono-data` 在 iOS/Android 分别回落到 `SF Mono` / 无等宽字体时的数字宽度，确认 `23.6` + `°C` 不会换行（列宽约 279rpx 可用）。
- 告警态下顶规线变色是否足够醒目（朱砂 1rpx 线）——若偏弱，备选改为该列数值下加 4rpx 朱砂短线。
