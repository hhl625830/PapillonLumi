# PAPILLON Lumi 小程序 · 发布就绪度解析与优化清单

> 目标：为「第一个正式版本」发布做准备 —— 先做全面解析，再据此对 UI / 功能 / 交互做优化。
> 解析基准：已通读 `app.*` + `pages/index/*` + `mixins/page-ble.js` + `mixins/page-light.js` + 项目档案 / 工作记忆。
> 未逐行展开（仅据 wxml 概览）：`page-ota / page-sun / page-wifi` 与 `utils/*` 细节，详见各文件。

## 0. 结论速览

- **架构成熟度：高**。分层清晰（data + 5 mixin + 10 utils），会话态与视图态分离，`buildViewState` 单点聚合，`setData` 节流（signature 比对），BLE 写有 write↔writeNoResponse 兜底。
- **发布最大风险：审核员无硬件 → 主流程跑不通**（P0-2）。这是提审结构性矛盾，非代码能解，需演示视频 + 干净降级体验。
- **视觉一致性隐患：V2 设计令牌仅 05 章落地**，整站仍大量硬编码字面值 → 影响「正式版」质感，但不阻塞功能。
- **主流程修复已就绪，缺真机复验**（P0-1）：九宫格无响应根因已于 2026-10-09 修复。

## 1. 架构与数据流解析

### 现状（已读事实）
- `app.js`：仅做版本更新提示（`getUpdateManager`），无业务逻辑。
- `app.json`：3 页；`requiredPrivateInfos: getFuzzyLocation`；`permission.scope.userFuzzyLocation`（已修正为模糊定位，对应 `wx.getFuzzyLocation`）。
- `app.wxss`：V2 设计令牌唯一真相源（paper/ink/vermilion/ochre/moss/glow/字号阶梯/间距/动效/阴影）。
- `pages/index/index.js`：保留 `data` + 生命周期 + 跨模块视图同步；`buildViewState()` 是视图聚合单点；`_safeRun()` 防御；`onLoad` 注册全局 BLE 监听并启动模拟/日出计时器。
- `mixins/`：`page-ble`（连接/读写/状态解析）、`page-light`（调色/亮度/灯效模拟/校准）、`page-ota`、`page-sun`、`page-wifi`。
- `utils/`：ble-protocol / device-session / led-scene / environment / sun-times / color / ui-control / numeric / wifi-cred / nest-ota。

### 优势
- 多设备 `sessions` 字典驱动，单设备 `activeDeviceId` 聚焦。
- `syncSessionsToView` 统一收口 setData + 日志跃迁并入同一次渲染通道。
- `refreshSimulation` 用 `signature` 比对，静止时零字节下发。

### 风险
- `index.js` 仍有 586 行（含大量设计决策注释，非纯逻辑）。
- 休眠分支保留未清：`controlTargetIds` 的 `all` 多设备分支、`activateDevice` 已不被调用（注释说明保留）。属「未来扩展预留」，慎动。

## 2. 功能链路解析

### 2.1 连接链路（已读）
`startScan`（顺手申请模糊定位）→ `openBluetoothAdapter` → `startBluetoothDevicesDiscovery` → `connectDevice`（10s 超时）→ 停扫描（**800ms 无回调兜底建链**）→ `finalizeConnectedSession`（MTU 协商）→ `discoverServices` → `discoverCharacteristics` → `enableNotify` → 250ms 后 `enableAckNotify` → 读 FW_VERSION / DEVICE_INFO → 启动 **2s 状态轮询** + 请求状态。
**健壮性亮点**：once 守卫防双建链；stop 失败清 busy；notify 成功后重挂全局回调；read 特征值强制 CCCD 确认（iOS 兼容）。

### 2.2 命令下发
九宫格 / 基础灯效 / 调色 / 亮度 / 校准 → `writeCommandToTargets`（逐台 + 90ms 间隔 + `allowFallback` 换档 + `onComplete` 汇总）。
**已修复根因**：
- 2026-10-09 `MODE_TEXT_BY_COMMAND` 下沉 `utils/ble-protocol`（原放 Page() 之后 → page-ble 不可见 → ReferenceError → 命令从未发出，九宫格「点了没反应」）。
- 2026-10-07 补 `allowFallback`（灯效命令原是唯一漏掉的入口）。
- 无目标时补 Toast + 可执行下一步（不再静默）。

### 2.3 OTA 升级（基于 page-ble 已读逻辑）
进度 88% = **BLE 已让给 Wi-Fi**（非下载进度）；靠设备重启重连 + 读 `FW_VERSION` / 状态包 semver 比对判定成功。含重连兜底 + elapsed tick + 版本基线比对。
**风险点**：重连窗口、iOS read 上报、版本判定三源一致性（`parseStatus` 第 16~18 字节 vs FW_VERSION 特征 vs 设备信息特征）。

### 2.4 终端配网（WIFI_CRED 特征）
凭据编码/分片与蝴蝶 `utils/wifi-cred.js` 共用；手机侧 `deliver*` + 设备侧 `statusTone` 双行并排（先下发、后回报）。
**已修复**：`.wifi-actions` 右列 `auto` 替代固定 220rpx（「填入手机当前 Wi-Fi」真机折行被裁）。
**待验**：真机 BLE 全链路未跑（nest-provision 独立页）。

### 2.5 日出日落（03 章，据 wxml 概览）
模糊定位（getFuzzyLocation） → 小程序端本地 NOAA 计算日出日落（`utils/sun-times.js`） → 本地缓存（经纬度/时刻） → 连接时下发 + 预约明日。**不调用任何云函数**（原 `getSunTimes` 已于 2026-10-18 归档至 `_archive/`，日出日落改本地计算）。
**硬依赖**：后台必须开通「获取模糊的地理位置」接口权限，否则 03 章全挂。

## 3. UI / 设计系统现状

- 九章图鉴编辑风（01 封面 / 02 蝴蝶+9 行星 / 03 基础灯效 / 04 温湿度 / 05 色盘+亮度 / 06 日出日落 / 07 设备记录+Wi-Fi / 08 OTA+信息）。
- **连接状态唯一化**：封面银蝶=待连接 / 彩蝶=已连接。全站禁止任何文字连接状态位（多次纠正）。
- **V2 令牌迁移缺口**：`app.wxss` 已定义全量令牌，但实测 `index.wxss` 仍有 **82 种色值 / 239 处字面值、var() 仅 40 处**，且仅 **05 章**迁到 var()。01–04、06–08 仍 inline style + 硬编码（如 `currentPlanetColor`、`acquire-arrow` 的 `%238a94a6`、`.sync-pill` 等）。整站换皮未完成 → 视觉口径不统一。

## 4. 发布阻塞（P0，必须先清）

| # | 阻塞 | 现状 | 责任方 |
|---|---|---|---|
| **P0-1** | 主流程真机复验（九宫格修复） | 代码已修，未真机跑通 | 用户真机 |
| **P0-2** | 提审降级体验（审核员无硬件） | 未连接态有 acquire 入口；02–08 章连接前呈现代验 | 需真机 + 演示视频 |
| **P0-3** | 后台开通「模糊地理位置」权限 | 代码已配 scope，后台未开通则 03 失效 | 用户后台 |

## 5. UI / 功能 / 交互优化清单（P1 / P2）

| 优先级 | 项 | 现状 | 优化建议 | 可本机自检 |
|---|---|---|---|---|
| **P1** | V2 令牌整站迁移 | 仅 05 章用 var()，239 处硬编码 | 逐章改 + 渲染确认（禁一次性批量替换）；统一色值口径 | 否（需真机/模拟器渲染） |
| **P1** | 首屏连接引导一致性 | 扫描按钮 `scanButtonText`：扫描/重新/继续/正在扫描；面板却写「正在寻找」 | 统一为「正在寻找设备」；按钮 loading 态文案收敛 | 是（文案/逻辑审计） |
| **P1** | 05 色盘触摸手感 | 触摸点用 `createSelectorQuery` 算中心/半径；中心死区 `COLOR_WHEEL_CENTER_RADIUS_RATIO` | 真机验证 marker 跟手、边界；考虑触摸节流 | 否（需真机） |
| **P1** | 06 定位失败链路 | `sun.locateHintText` 仅在定位不可用时渲染，点击重申请/跳设置 | 文案更友好；无权限时给设置页直达 | 是（逻辑审计） |
| **P1** | 扫描中按钮 vs 列表文案分裂 | 按钮「正在扫描...」/ 列表「正在寻找」 | 统一术语，避免双语义 | 是 |
| **P2** | 终端配网真机链路 | nest-provision 已上线，真机 BLE 全链路未跑 | 真机联调 | 否 |
| **P2** | 多蝴蝶组控 | 代码预留 `all` 分支，零调用 | 非首发必须，暂缓 | — |
| **P2** | 休眠方法清理 | `controlTargetIds` all 分支 / `activateDevice` 保留未用 | 非必要，慎动（防多设备回归） | 是（但建议不动） |
| **P2** | 工程信息折叠默认收起 | 校准/诊断/日志已收拢默认折叠 | 已 OK | 是 |

## 6. 验证与分工

- **本机可做**：代码层审查、静态校验（`node --check` / `scripts/verify-split.js` / `scripts/verify-module-symbols.js`）、V2 迁移逐章、文案/术语统一、逻辑审计。
- **需真机**：主流程复验、色盘触摸手感、BLE 全链路、OTA 真升级、V2 渲染确认。
- **需后台/运营**：开通模糊定位权限、提审材料（演示视频 + 审核备注 + 降级体验）、驳回应对。

## 7. 建议首批执行（待确认）

可在本机/代码层立即推进、且不依赖真机的：
1. **P1 文案/术语统一**：扫描按钮与列表「正在寻找」统一；首屏引导措辞收敛。
2. **P1 定位失败链路审计与文案优化**（page-sun 的 locateHintText 路径）。
3. **P1 启动 V2 令牌逐章迁移**（从 01 章开始，逐章渲染确认）—— 这是「正式版质感」最大杠杆。

P0-1 / P0-2 / P0-3 及所有「需真机/后台」项，需你侧配合，我可同步产出提审降级体验评估与演示脚本框架。
