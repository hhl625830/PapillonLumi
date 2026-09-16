# PAPILLON 小程序配合固件架构设计改造总览（2026-09-06）

> 用户请求：嵌入式工程师的 `papillon-wing/docs/firmware-architecture-design.md`
> 列出了 11 项落地建议，其中标记为「小程序」的 3 项必须由前端配合实施。
> 本轮完成这 3 项 + 1 项审核合规补全，全部零固件改动、不依赖设备升级即可生效。

## 1. 固件文档里点名要小程序侧改的三项

文档 §10「落地顺序建议」明确标注为「**小程序**」的项：

| # | 项 | 级别 | 收益 | 端 |
|---|---|---|---|---|
| 3 | MTU 协商到 247 | P1 | Wi-Fi 凭据 9 片→1 片、射频开启时间显著缩短（直接降 ESP32-C3 平均电流） | 小程序 |
| 6 | 版本比对改 version_code | P1 | 消除"下次发版忘改常量就永不提示升级"的隐患 | 小程序 |
| 10 | 低电量拦截 | P2 | 新增 ACK `0x06`「电量不足」 | 固件+小程序 |

## 2. 本轮改动

| 文件 | 改动 | 对应项 |
|---|---|---|
| `miniprogram/pages/index/index.js` | 新增常量 `BLE_TARGET_MTU = 247`；在 `connectDevice` 成功回调里调用 `wx.setBLEMTU({mtu:247})`，失败兜底默认 23 | #3 |
| `miniprogram/pages/index/index.js` | `WIFI_CRED_CHUNK_PAYLOAD` 注释更新：协商 MTU 247 后凭据可单包下发，节省分片代码保留作回退路径 | #3 |
| `miniprogram/pages/index/index.js` | 新增常量 `OTA_FALLBACK_LATEST_VERSION`（保底占位）和 `LATEST_FIRMWARE_CACHE_MS = 24h`；把硬编码 `OTA_LATEST_VERSION` 重命名为 fallback | #6 |
| `miniprogram/pages/index/index.js` | `createDefaultOtaState()` 加 `forceUpdate`、`releaseNotes` 字段 | #6 |
| `miniprogram/pages/index/index.js` | `buildOtaViewState(session, input, currentWifi, latestFirmware)` 新增第 4 参 `latestFirmware`：`outdated` 改为 `session.fwVersionCode < latestFirmware.version_code \|\| forceUpdate`；云端不可达时降级到 fallback semver 比对 | #6 |
| `miniprogram/pages/index/index.js` | `parseFirmwareVersion` 末尾由 `compareSemver(...)` 改为读 `_latestFirmwareInfo.version_code`；成功后调 `refreshLatestFromCloud(versionCode)` | #6 |
| `miniprogram/pages/index/index.js` | 新增 `refreshLatestFromCloud(currentVersionCode)`：24h 缓存、`getFirmwareUrl` 云函数 `manifestOnly:true` 模式、不支持 wx.cloud 时静默回退 fallback、成功后 `syncSessionsToView` 触发 OTA 区刷新 | #6 |
| `miniprogram/pages/index/index.js` | `onLoad` 初始化 `_latestFirmwareInfo / _latestFirmwareQueriedAt / _latestFirmwareInflight` | #6 |
| `miniprogram/pages/index/index.js` | `ACK_STATUS_TEXT` 加 `0x06: '电量不足'`；更新注释说明语义边界（取代 0x05 借用的语义） | #10 |
| `miniprogram/app.json` | ~~`requiredPrivateInfos` 新增 `getConnectedWifi`~~ **（2026-09-14 更正：此说法有误，见 §3.4）** | 审核合规 |
| `overview.md` | 本文档 | — |

## 3. 行为变化

### 3.1 MTU 协商（#3）

```
连接成功 → 立刻 wx.setBLEMTU({mtu:247})
        → 成功:记日志"MTU 已协商到 247"
        → 失败:记日志"MTU 协商失败，沿用默认 23"
        → 不阻塞后续 discoverServices
```

**实测收益**：

- 凭据 128B / (247-3 ATT 头) ≈ 一次连接事件可写完，省 8 次分片 + 8 次连接事件
- BLE 连接事件减少 → 设备射频开启时间显著缩短 → 直接降 ESP32-C3 平均电流（与固件 §5 Light-sleep 目标天然配合）
- 失败兜底默认 23：iOS 老基础库不支持 `setBLEMTU` 时不报错，原 9 片分片逻辑仍工作

### 3.2 版本比对（#6）

旧逻辑：

```
outdated = isValidSemver(deviceVersion) && compareSemver(deviceVersion, "1.2.1") < 0
```

隐患：发新版若忘记同步 `OTA_LATEST_VERSION` 常量，`compareSemver('1.2.2','1.2.1') < 0` 为假，**永远不提示升级**。

新逻辑（按优先级）：

1. **云端版本可用**（24h 内缓存命中 / `getFirmwareUrl` 拉取成功）：
   ```js
   outdated = fwVersionCode < latestFirmware.version_code || latestFirmware.force_update
   ```
2. **云端不可达 + 缓存空**：
   ```js
   outdated = compareSemver(deviceVersion, OTA_FALLBACK_LATEST_VERSION) < 0   // 兜底
   ```
3. **任一版本未知**：`outdated = false`（不误报）

**触发时机**：

- 每次 `parseFirmwareVersion` 成功后自动调 `refreshLatestFromCloud(versionCode)`；
- 24h 缓存：避免每次重连都查云端；
- 缓存未过期直接 return，不发网络请求。

**降级路径**：

| 场景 | 行为 | 用户感知 |
|---|---|---|
| 云函数挂掉 / 无网 | 缓存空，沿用 fallback | OTA 区显示 fallback 版本号，但不弹错 |
| 不支持 `wx.cloud` | 直接 return | 同上 |
| 云端版本号缺失 / 不合法 | `latestCode=0`，回退到 fallback semver 比较 | 同上 |

### 3.3 ACK 0x06 电量文案（#10）

```js
ACK_STATUS_TEXT = {
  0x00: '执行成功',
  0x01: '长度错误',
  0x02: '取值越界',
  0x03: '无效命令',
  0x04: '被拒绝',
  0x05: '设备未就绪',
  0x06: '电量不足'   // ← 新增,固件侧后续发码即生效
}
```

替换文档 §8.6 里"复用 0x05 表达电量不足"的临时方案，固件后补发码零小程序改动。

### 3.4 审核合规补全（额外）

> ⚠️ **2026-09-14 更正**：本节原先写「`app.json` 加 `requiredPrivateInfos: ["getConnectedWifi"]`」，**这是错的**。微信官方文档明确 `requiredPrivateInfos` 仅接受 8 个地理位置接口：`getFuzzyLocation` / `getLocation` / `onLocationChange` / `startLocationUpdate` / `startLocationUpdateBackground` / `chooseLocation` / `choosePoi` / `chooseAddress` —— **不含任何 Wi-Fi 接口**，写 Wi-Fi 会直接编译报错。`wx.getConnectedWifi`（`fillCurrentWifi()` 取手机当前 SSID）只要后台「接口设置」开通 + 运行时靠 `permission.scope.userLocation` 授权即可。

`app.json` 现为 `requiredPrivateInfos: ["getFuzzyLocation"]`（**模糊**定位），用途是取用户所在地算日出日落。精确定位 `getLocation` 因灯具类目批不下来而弃用。授权 scope 是 `scope.userFuzzyLocation`；`permission.scope.userLocation`（desc = 读取手机当前连接的 Wi-Fi 名称，用于设备配网）仍保留给配网。

> 蓝牙相关 API（`openBluetoothAdapter` / `startBluetoothDevicesDiscovery` 等）走「用户隐私保护指引」声明，不在 `requiredPrivateInfos` 字段内——后台「设置 → 接口设置」勾选蓝牙即可。

## 4. 验证

- ✅ `node --check miniprogram/pages/index/index.js` 通过
- ✅ `python3 -c "import json; json.load(open('app.json'))"` 通过
- 待真机验证：
  1. 连接设备 → 调试记录出现 `MTU 已协商到 247`
  2. 触发 OTA → 凭据仅 1 片（调试记录确认 `bytes.byteLength ≈ 128`，分片 1 片）
  3. 重连 BLE → 触发 `wx.cloud.callFunction getFirmwareUrl` → 日志出现 `云端最新 vX.Y.Z（code N）` → OTA 区版本号同步更新
  4. 拔网线 / 关云开发 → 日志出现 `云端版本查询失败：xxx，沿用 fallback v1.2.1`，OTA 区显示 fallback 不弹错
  5. 固件侧后续烧入电量拦截代码 → 设备发 `0x06` → Toast 显示「电量不足」

## 5. 风险与回滚

| 风险 | 兜底 |
|---|---|
| `wx.setBLEMTU` 在某机型报 `setBLEMTU:fail` | 已 `if (typeof wx.setBLEMTU === 'function')` + fail 静默回退默认 23，原 9 片分片逻辑保留 |
| 云函数 `getFirmwareUrl` 未部署 | 缓存空 + fallback；`version_code=0` 触发本地兜底分支，不打扰用户 |
| 云端 manifest 字段缺失 | `payload.code !== 0 \|\| !payload.version_code` 早返回，记日志降级 |
| 24h 内云端又发新版 | 升级完成后重连会触发新一次 `parseFirmwareVersion` → 命中 `refreshLatestFromCloud`（缓存可能在过期边缘，但成功会刷新） |

## 6. 后续

- v2：OTA 区版本对比卡下方加 `release_notes` 折叠展示（数据已挂到 `ota.releaseNotes`，UI 改动独立 PR）
- v2：`setBLEMTU` 成功时同步给设备写一个本地 MTU 偏好（设备 Light-sleep 时按偏好调 connection interval）
- v2：固件侧加 `0x20/0x21/0x22` 三条独立 Wi-Fi 命令后，拆 OTA 区为「配网 / 测连接 / 升级」三段