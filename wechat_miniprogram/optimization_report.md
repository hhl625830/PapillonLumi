# PAPILLON 小程序性能与审核优化报告

日期：2026-09-04
项目：papillon-ble（appid: wx1c2445ba5d1c1835）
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
| 用户隐私保护指引 | 设置 → 基本设置 → 服务内容声明 | 勾选「蓝牙」，用途："用于扫描、连接 PAPILLON 智能灯板设备，并通过蓝牙向设备发送灯光控制指令及读取设备温度、湿度状态"；第三方共享选"不涉及" |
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
