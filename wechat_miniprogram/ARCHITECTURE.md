# PAPILLON 小程序架构方案（v1，2026-09-04）

> 目标：**快速上线获取用户** —— 在不动「单页 BLE 控制」核心形态下，补齐电子蝴蝶联网 OTA 升级能力，并把行星/基础灯效压成紧凑九宫格，确保手机一屏看完。

---

## 1. 形态决策：单页 + 分区

| 备选 | 评估 | 决定 |
| --- | --- | --- |
| 单页（当前） | 470 KB 包、已 5 轮优化、性能 90+；唯一缺 OTA 入口 | **保留** |
| 多页（首页 / 设备 / 灯效 / OTA） | 包小但跳转多，初次上手断链 | 不采用 |
| Tab Bar（首页 / 我的 / 商店） | 适合后续「社区/商城」阶段 | v2+ 考虑 |

判断依据：硬件类小程序首次安装到「能用」的关键路径是 **扫码 → 扫描 → 连接 → 切灯效**，每多一页都是流失点。

## 2. 信息架构（首页 6 大区）

按用户浏览路径自上而下排布，越往下越「高级设置」。

| 区 | 内容 | 上线必备 |
| --- | --- | --- |
| ① 头部 + 连接 | 品牌、双翼配线、连接 Pill、扫描/断开按钮 | 是 |
| ② 设备列表 | 已发现 PAPILLON 设备、激活/连接、温度预警 | 是 |
| ③ 光翼仿真 | papillon_board.png + LED 仿真 + 行星当前态 + 温湿度双卡 | 是 |
| ④ **灯效紧凑九宫格** | 基础 6 项 3×2 + 行星 9 项 3×3，去 desc、横滑 | **新增/改造** |
| ⑤ 调色盘 + 亮度环 + 快捷色 | ColorWheel + BrightnessRing + 6 粒快速色 | 是 |
| ⑥ **OTA 升级** | 固件版本、Wi-Fi 凭据、固件 URL、升级按钮、状态 | **新增** |

放在 ⑥（页底）的原因是 OTA 是「固化配置」环节，常用度低于灯效；但靠近日志与状态让用户能在升级后看反馈。

## 3. 灯效紧凑九宫格设计

### 3.1 现状问题
- 行星灯效横向 scroll-view：在 320px 窄屏上每 chip 约 78px，9 个需横滑才能找到
- 基础灯效 3×2：高度 120rpx、内含 scene-dots + name + desc，整体视觉松散

### 3.2 新设计
- **基础灯效** 3×2 紧凑：
  - 单格 96rpx 高，CSS Grid `grid-template-columns: repeat(3, 1fr)`，gap 10rpx
  - 内容：`scene-dots`（icon 抽象）+ `name` 居中，去掉 desc（信息冗余）
  - 长按 desc 看 hint（v2）
- **行星灯效** 3×3 九宫格：
  - `grid-template-columns: repeat(3, 1fr)`，3 行 3 列
  - 单格 116rpx 高：`planet-icon` 56rpx + `planet-name` 居中
  - 当前激活态用内阴影 + scale(1.04)
- **统一性**：两种 grid 用同一份 `.scene-tile` 基类，靠 modifier `.scene-tile-basic` / `.scene-tile-planet` 区分
- **可见性保证**：6+9=15 个 cell 在 375×667 (iPhone 8) 上约 580rpx 高，无需滑动即可全部看到

### 3.3 状态/激活态
- 当前 mode 匹配 → 边框 + 背景 + 微 scale
- pending → 按现有 `command-btn-pending` 样式（同色调），保证点击反馈

## 4. OTA 升级区

> 本节专注**小程序侧**的协议契约、UI 状态机、流程时序、固件分发链路。固件侧的 OTA 任务实现、版本管理、BLE 协议详见**固件项目文档**。两边通过 FW_VERSION characteristic + `firmware_manifest.json` 字段对齐。

### 4.A 文档对应关系（先读这节）

| 你想知道什么 | 看这里 |
|---|---|
| **OTA 触发命令 / 凭据格式 / 状态包布局** | 本节 §4.1 |
| **OTA 流程 6 阶段时序** | 本节 §4.2 |
| **小程序 UI 文案 / stepper / 禁止用法** | 本节 §4.3 |
| **升级成功/失败判定** | 本节 §4.4 |
| **固件分发链路（云存储 + 云函数）** | 本节 §4.7 |
| **FW_VERSION 12 字节布局细节 / Kconfig 版本宏** | [`papillon/docs/firmware_versioning.md`](../papillon/docs/firmware_versioning.md) §3 + §4 |
| **OTA 任务实现 / Wi-Fi 连接 / 回滚机制** | [`papillon/docs/phase3_3_ota.md`](../papillon/docs/phase3_3_ota.md) §2 + §3 |
| **发版流程 / 版本号生成 / 上传到云存储** | `papillon/scripts/build_v6_0_2.sh` + `papillon/scripts/upload_to_cloud.sh` |
| **发版历史（每次版本/日期/git SHA/变更）** | [`papillon/docs/FIRMWARE_RELEASES.md`](../papillon/docs/FIRMWARE_RELEASES.md) |
| **OTA 任务完整链路伪代码** | `papillon/docs/phase3_3_ota.md` §2 |
| **云函数 `getFirmwareUrl` 字段/API/部署** | [`cloudfunctions/getFirmwareUrl/README.md`](cloudfunctions/getFirmwareUrl/README.md) |
| **v2 待办（固件新增 `0x20/0x21/0x22` 命令）** | 本节 §4.5 |

### 4.0 设计约束（v1）

本版本**不动固件协议**——保留现有的单条命令流（写凭据 → 发 `0x19` → 设备拉起 OTA 任务）。固件层不区分「保存 Wi-Fi」「测试 Wi-Fi」「连接 Wi-Fi」三条命令，Wi-Fi **仅在 OTA 流程里被使用**。这意味着：

- 设备**不会长期保持 Wi-Fi 在线**；OTA 完成后或失败后固件会自动断开，下次重连需重新走 OTA 流程。
- 小程序 UI 必须如实告知用户「本次操作是临时配网 + 一次性升级」，避免被误解成「配网成功后设备就常驻 Wi-Fi 了」。

> 如未来要做常驻 Wi-Fi 控制，需要固件新增独立命令（详见 §4.5 v2 待办）。

### 4.1 协议不变集（与固件同步）

| 端 | UUID / 命令 | 用途 |
| --- | --- | --- |
| COMMAND | `9f7d0003-3d5a-4f6b-9f8d-8b6f3a2c0001`（写） | 发命令：OTA `0x19` / 日出 `0x1b` / 日落 `0x1c` |
| WIFI_CRED | `9f7d0006-3d5a-4f6b-9f8d-8b6f3a2c0001`（写） | 分片写入 Wi-Fi 凭据 |
| FW_VERSION | `9f7d0007-3d5a-4f6b-9f8d-8b6f3a2c0001`（读） | 升级前后判定成功的依据 |
| STATUS | `9f7d0002-3d5a-4f6b-9f8d-8b6f3a2c0001`（订阅） | 设备状态包，第 15 字节是 `WIFI_STATUS` |

| 项 | 协议 |
| --- | --- |
| OTA 触发 | `0x19 PAPILLON_BLE_CMD_START_OTA` |
| 日出 | `0x1b`（设备进入日出灯效，固件 45 min 后回默认模式） |
| 日落 | `0x1c`（设备进入日落灯效，固件 45 min 后回默认模式） |
| 凭据格式 | `[total][SSID\0PASSWORD...]`，`total` = SSID+PWD 总字节数；设备按 `\0` 切分；上限 128 字节 |
| 状态包长度 | 19 字节 |
| WIFI_STATUS 位 | 第 15 字节：`cred_received` / `cred_saved` / `connected` / `error` |
| 升级 URL 来源 | 编译期常量 `CONFIG_PAPILLON_OTA_URL` 指向云函数 `getFirmwareUrl`；设备先 GET 该函数拿 JSON（含 `url`/`sha256`/`size_bytes`），再用返回的 `url` 拉固件（详见 §4.7） |

参考：`papillon/docs/phase3_3_ota.md`、`main/papillon_ble.c::handle_wifi_cred_write`、`main/papillon_ble.h::PAPILLON_BLE_CMD_START_OTA`。

### 4.2 实际流程时序（用户视角）

按 `startOta()` → `writeWifiCredChunks()` → `finalizeWifiCredWrite()` 的真实执行顺序：

| 阶段 | 小程序动作 | 设备动作 | UI 反馈 |
| --- | --- | --- | --- |
| 1. 输入校验 | SSID + PWD ≥ 8 位 ≤ 128 字节 UTF-8 | — | toast「密码至少 8 位 / 信息过长」 |
| 2. 写凭据（多片） | 分片写 `WIFI_CRED`，首片带 `total` 字节 | 收首片 → 按长度收齐 | 进度 12%「写入 Wi-Fi 凭据 · N 片」 |
| 3. 触发 OTA | `COMMAND_WRITE [0x19]` | 解析命令，进入 `ota_task` | 进度 65%「等待设备连接 Wi-Fi」 |
| 4. 设备连 Wi-Fi | — | 用刚写入的凭据连 Wi-Fi；连上后从 `CONFIG_PAPILLON_OTA_URL` 拉固件 | wifi-status pill 从「凭据已保存」→「本次升级已联网」 |
| 5. 设备开始 OTA | — | 写新分区；OTA 期间 BLE **主动断开**（预期行为） | BLE 断开提示「设备正在升级或已重启」 |
| 6. 完成判定 | 用户重连 BLE，读 `FW_VERSION.version_code` | — | 对比升级前记录的 `otaBaselineFwCode`，不一致才算成功 |

> **关键事实**：阶段 3-5 之间，BLE 通常会断开。**这是固件 OTA 流程预期行为，不是异常**；前端文案要引导用户「等几秒后回来重连」。

### 4.3 UI / 状态机对照（避免误解）

| UI 元素 | 当前文案 | 含义（避免误解） |
| --- | --- | --- |
| section 标题 | 「联网升级 / 电子蝴蝶 OTA」 | 让用户知道这里是「联网 → OTA」两步合一 |
| section 副提示 | 「电子蝴蝶仅在升级时临时连接 Wi-Fi，升级/失败后会自动断开，不会长期在线。」 | **核心反误解**：不是「常驻 Wi-Fi 控制」入口 |
| 主按钮 | 「下发 Wi-Fi 并升级」 | 「**并**」字传达「写凭据+触发升级是同一动作」 |
| 副按钮 | 「填入手机当前 Wi-Fi」 | 只把 SSID 自动填进输入框，**不下发** |
| wifi-config 卡标题 | 「升级配网状态」 | 「**升级**配网」强调本次 OTA 专用 |
| 三步 stepper | 凭据下发 → 写入保存 → 联网成功 | 每步绑定到状态包第 15 字节位 |
| wifi-status pill | 「本次升级已联网，凭据已保存」 | 「**本次升级**」前缀明示这是 OTA 配网状态，不是常驻在线 |

**禁止用法**：

- ❌ 不要在顶部 flag-row 的「Wi-Fi」chip 显示成「设备当前 Wi-Fi 在线」——它只是本次 OTA 的配网状态；OTA 完成后固件会自动断 Wi-Fi，chip 也会随状态包消失。
- ❌ 不要把主按钮叫做「开始空中升级」或「连接 Wi-Fi」——会让人误以为有「保存 Wi-Fi 后再升级」的两步流。固件层没这个概念。

### 4.4 升级完成 / 失败判定

| 阶段 | 成功 | 失败 |
| --- | --- | --- |
| 凭据下发 | ACK OK；进度 12% | `wx.writeBLECharacteristicValue` fail → toast |
| 触发命令 | ACK OK；进度 65% | ACK `NOT_READY/REJECTED` → 立刻失败 |
| 设备连 Wi-Fi | 状态包第 15 字节 `connected=1`；pill 变绿 | 超时 / `error=1` → pill 红色感叹号 + 提示「请检查 Wi-Fi 名称/密码或信号」 |
| 设备 OTA | 写完自动重启 → BLE 重连后 `FW_VERSION.version_code` > 基线 | OTA 失败 → 设备回 NVS 旧固件重启；重连读到 `version_code` 未变 |
| 用户侧判断 | 重连后读到新版本 → 「升级成功」toast + 进度 100% | 未变 → 「升级失败，请检查 Wi-Fi 或稍后重试」 |

### 4.5 v2 待办（固件层新增命令）

如未来需要把「配网」与「升级」拆开，可在固件层新增：

| 命令 | 含义 | 小程序对应 UI |
| --- | --- | --- |
| `0x20 PAPILLON_BLE_CMD_WIFI_SAVE` | 保存 Wi-Fi（不升级） | 「保存 Wi-Fi」按钮 |
| `0x21 PAPILLON_BLE_CMD_WIFI_TEST` | 测试连接 Wi-Fi | 「测试连接」按钮（独立验证凭据是否可用） |
| `0x22 PAPILLON_BLE_CMD_WIFI_DISCONNECT` | 主动断开 Wi-Fi | 「断开 Wi-Fi」按钮 |

小程序侧 v2 UI 流程拆为：
1. 下发 Wi-Fi（写凭据 → 发 `0x20`）
2. 测试连接（发 `0x21`，看状态包第 15 字节）
3. 开始 OTA（仅发 `0x19`）

> v1 保持单步流程不动；v2 拆分时需同步更新本节 §4 与 `index.wxml` OTA 区结构。

### 4.6 隐私合规

- Wi-Fi 凭据属于敏感数据，**不写入任何 storage、不上报埋点**；写入后内存即清。
- 固件 URL 经云函数动态签发（2 小时临时链接），不暴露长期 bucket 或 fileID 给前端日志/埋点。

### 4.7 OTA 固件分发链路（云存储 + 云函数）

#### 4.7.1 全链路总览

```
开发者编译产物 (build_v6_0_2/papillon.bin)
    ↓ 上传 (同名覆盖)
云存储 ota-firmware/papillon.bin            ← 固件 bin
云存储 ota-firmware/manifest.json           ← 版本元数据
    ↓ getTempFileURL (2h 临时)
云函数 getFirmwareUrl
    ↓ HTTPS GET
设备 CONFIG_PAPILLON_OTA_URL
    ↓ 解析 JSON, esp_https_ota 下载
ota_0 分区写入完成
    ↓ esp_restart() 从 ota_0 启动新固件
启动失败 → bootloader 自动回滚到 factory 槽
```

#### 4.7.2 存储位置（云开发云存储）

| 路径 | 类型 | 用途 |
|---|---|---|
| `cloud://<env>/ota-firmware/papillon.bin` | 固件 | ESP32 实际拉取的目标 bin，发版时同名覆盖 |
| `cloud://<env>/ota-firmware/manifest.json` | 元数据 | 版本号、SHA256、binFileID、release notes，发版时同名覆盖 |

> 路径**硬编码约定**，改路径必须同步更新 `cloudfunctions/getFirmwareUrl/index.js` 的 `MANIFEST_PATH`。

#### 4.7.3 manifest.json 结构

```json
{
  "product": "papillon-butterfly",
  "version_code": 2,
  "version_name": "1.2.0",
  "build": 2,
  "git_sha": "393c82c9",
  "build_date": "2026-09-04T05:07:35Z",
  "firmware_bin": "ota-firmware/papillon.bin",
  "size_bytes": 1241024,
  "sha256": "6d45f3e9eb94668a75006bd36df0ddf83de42924d49929b79723a2eceda24316",
  "binFileID": "cloud://papillon-env-xxx-1300000000/ota-firmware/papillon.bin",
  "release_notes": "修复日出守候提前触发；温湿度阈值优化",
  "force_update": false
}
```

| 字段 | 必填 | 说明 |
|---|---|---|
| `product` | - | 产品代号，默认 `papillon-butterfly` |
| `version_name` | ✅ | 语义化版本号,显示给用户看（如 "1.2.0"）。**不参与 OTA 判新** |
| `version_code` | ✅ | 单调递增整数（1/2/3...）。**OTA 判新唯一依据** |
| `build` | - | 同 version_code,冗余字段,便于人工识别 |
| `git_sha` | ✅ | `git rev-parse --short=8` |
| `build_date` | ✅ | 编译时 UTC 时间戳,ISO 8601 格式 |
| `firmware_bin` | - | 云端路径,如 `ota-firmware/papillon.bin` |
| `size_bytes` | ✅ | bin 字节数 |
| `sha256` | ✅ | bin 的 SHA256（hex 小写）。设备下载后必须校验 |
| `binFileID` | ✅ | 上传固件时云开发返回的**完整 cloud:// 路径**（`upload_to_cloud.sh` 自动写入） |
| `release_notes` | - | 显示在 OTA 区版本对比卡下方的更新说明 |
| `force_update` | - | 默认 false。设 true 时即使设备版本 ≥ 云端也强制升级 |

#### 4.7.4 云函数 `getFirmwareUrl`

- 部署在 `cloudfunctions/getFirmwareUrl/`（完整源码 + README + config.json 齐全）
- 触发地址：`<env>.tcloudbaseapp.com/getFirmwareUrl`（设备端填这个）
- 工作流：
  1. 读 `ota-firmware/manifest.json`（SDK 内置 `cloud.downloadFile`）
  2. 校验必备字段（`version_name / version_code / size_bytes / sha256 / binFileID / build_date / git_sha`，缺字段直接 `errMsg` 返回，不抛异常）
  3. 比对 `currentVersionCode` 与 `manifest.version_code`
  4. 不需要升级 → 返回 `{need_update:false, version_name, version_code}`
  5. 需要升级 → `cloud.getTempFileURL({fileID: manifest.binFileID, maxAge: 7200})` 拿 2h 临时 HTTPS URL → 返回 `{need_update:true, force_update, url, sha256, size_bytes, version_name, version_code, build_date, git_sha, release_notes}`
- `manifestOnly:true` 模式：不调 `getTempFileURL`，只返回版本元数据（小程序查最新版本号用，省配额）→ 返回 `{need_update, version_name, version_code, build_date, git_sha, size_bytes, sha256, release_notes, force_update}`
- 详细 API 文档见 [`cloudfunctions/getFirmwareUrl/README.md`](cloudfunctions/getFirmwareUrl/README.md)

#### 4.7.5 设备端 OTA 流程（v1 固件层小补丁）

`CONFIG_PAPILLON_OTA_URL` 改为云函数触发地址：
```
CONFIG_PAPILLON_OTA_URL="https://<env>.tcloudbaseapp.com/getFirmwareUrl"
```

OTA 任务伪代码（贴合固件 `docs/phase3_3_ota.md §2`）：
```c
// 1. 取凭据: papillon_ble_take_wifi_credentials() 优先, NVS 兜底
// 2. papillon_wifi_save_credentials() + papillon_wifi_connect()
// 3. papillon_espnow_suspend()    // 暂停信道跳频, 释放射频
// 4. GET CONFIG_PAPILLON_OTA_URL → JSON
// 5. 解析 need_update；若 false → 退出 OTA 任务
// 6. 解析 url / sha256 / size_bytes
// 7. papillon_ota_start(url)    // esp_https_ota 下载,边下边校验 sha256
// 8. 校验失败 → abort, 设备重启, bootloader 自动回滚 factory
// 9. 校验成功 → esp_restart()  // 单 ota_0 槽,无需 set_boot_partition
```

**关键事实**（与 `papillon/docs/phase3_3_ota.md §1 + §3` 一致）：
- 当前分区布局是 `factory + 单 ota_0`，**回滚靠 factory 兜底**
- `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` 已开（`papillon/sdkconfig.defaults`）
- `CONFIG_PARTITION_TABLE_TWO_OTA` 当前**未开**，量产版升级为 ota_0 + ota_1 双槽时再开
- 开发期 `CONFIG_ESP_HTTPS_OTA_ALLOW_HTTP=y` 可临时开（LAN 测试），生产环境**必须关**
- `esp_https_ota` 组件自带分段下载、断点续传、签名校验
- 设备无需关心域名白名单（设备走 HTTPS 不受 mp.weixin.qq.com 域名白名单限制）

#### 4.7.6 版本对比触发（用户视角更优雅的方案）

v1 现状：BLE 连接 → 读 FW_VERSION → 用**本地常量** `OTA_LATEST_VERSION = '1.2.0'` 对比 → `outdated` 字段。

**问题**：发新版必须同步改云函数 + 改小程序常量，**两处人工对齐易漏**。

**优化方案**（小程序侧最小改动）：

| 步骤 | 改动 | 文件 |
|---|---|---|
| 1. 去掉 `OTA_LATEST_VERSION` 常量（或保留作离线兜底默认值） | `index.js:17` |
| 2. 新增 `latestFirmwareInfo` + `latestFirmwareQueriedAt` 缓存字段 | `index.js` data 区 |
| 3. `parseFirmwareVersion` 后自动调 `wx.cloud.callFunction({name:'getFirmwareUrl', data:{currentVersionCode, manifestOnly:true}})` | `index.js:3150` 末尾 |
| 4. 24h 缓存：避免每次重连都查云端 | `index.js` 新增 `refreshLatestFromCloud()` |
| 5. `outdated` 字段重算来源：`isValidSemver(deviceVersion) && parseInt(deviceCode) < latestFirmwareInfo.version_code` | `index.js:1331` |
| 6. OTA 区版本对比卡下方加 release notes 折叠显示 | `index.wxml:226` 之后 |

**触发时机**：
- BLE 连接成功 + FW_VERSION 读到后 → 自动查一次
- 升级完成后重连 → 再次触发（可能云端又发了新版）
- **不查**：扫描中 / 升级进行中 / 设备版本未读到

**降级行为**：
- 无网 / 云函数挂了 → `outdated=false`，UI 显示「已是最新」，不打扰用户
- 缓存命中 → 用缓存数据正常提示
- 没缓存又没设备版本 → 「已是最新」最稳

#### 4.7.7 完整发版流程（开发者侧）

```bash
# 1. 编译
cd ~/esp/papillon_butterfly && idf.py build
# 产出: build/papillon.bin

# 2. 算哈希 + 大小
SHA=$(sha256sum build/papillon.bin | awk '{print $1}')
SIZE=$(stat -c%s build/papillon.bin)

# 3. 上传 bin 到云存储
#    微信开发者工具 → 云开发 → 存储 → 上传文件
#    路径: ota-firmware/papillon.bin
#    拿回完整 fileID: cloud://<env-id>/ota-firmware/papillon.bin

# 4. 写并上传 manifest.json（覆盖同名）
cat > /tmp/manifest.json <<EOF
{ "version_name":"1.2.0", "version_code":120,
  "binFileID":"<粘贴步骤3的 fileID>", "sha256":"$SHA", "size_bytes":$SIZE,
  "release_notes":"修复 X;优化 Y" }
EOF
# 上传路径: ota-firmware/manifest.json

# 5. 完成。下次用户触发 OTA → 自动拿新版本
```

> **可选自动化**：把 3-5 步写成 `tools/release.sh`，跑一行搞定。上传可用 [云开发 CLI](https://developers.weixin.qq.com/miniprogram/dev/wxcloud/reference-cli/)：
> ```bash
> tcb storage upload build/papillon.bin -e <env-id> -p ota-firmware/
> ```

## 5. 性能与上线检查

| 项 | 阈值 | 当前 / 改后 |
| --- | --- | --- |
| 主包大小 | ≤ 2 MB | 256 KB（资源压缩后） |
| JS 语法 | 通过 `node --check` | OK |
| JSON 校验 | 通过 | OK |
| 启动时间（模拟） | < 1.5 s | OK |
| 隐私接口声明 | 后台勾选「蓝牙」 | 已配 |
| 提审材料 | 30-60s 演示视频 | 待录 |

## 6. 上线节奏建议

1. **本 PR**：灯效九宫格 + OTA 区，全部默认隐藏 / OTA 待连入后启用
2. **真机自测**：
   - 灯效切完全部 15 个（确保 grid 不溢出）
   - OTA：故意输错密码 → 设备连接 Wi-Fi 失败 → 重连后能继续控灯
3. **提审**：合并本 PR → 录演示视频（扫码→扫→连→切灯效→OTA 演示）→ 后台上传版本
4. **增长触点**（已实现）：分享卡、朋友圈、扫描/连接/灯效 3 个埋点

## 8. 日出 / 日落守候（v1）

本轮重新设计旧 UI：旧的表单式「日出 / 日落网络灯效区」不再作为主界面展示，改成 iPhone Weather 启发的天象仪表卡。

### 8.1 设计方案

核心信息只保留四层：

| 层级 | 页面表达 | 目的 |
| --- | --- | --- |
| 主视觉 | 大时间 + 日出/日落标签 + 天象弧线 | 用户一眼看到下一次事件 |
| 次信息 | 日出、日落、昼长 | 保留今日完整天象数据 |
| 守候状态 | 未获取时间 / 未开启守候 / 小程序守候中 | 明确是否会自动下发 |
| 折叠设置 | 位置、经纬度、占位时间、立即触发 | 保留能力，但不打断主视图 |

文案必须明确：这是「小程序前台守候」，不是设备离线定时。

### 8.2 开发方案

V1 不改固件、不写 RTC/NVS。设备没有 RTC，自动触发由小程序完成：

1. 小程序通过云函数获取今日日出 / 日落 ISO 时间。
2. 用户点击「开启守候」。
3. 小程序保持前台，且 BLE 连接处于可控状态。
4. 到日出 / 日落时刻后的短宽限期内，小程序自动下发一次 `0x1b` 或 `0x1c`。
5. 设备收到命令后播放约 45 分钟，由固件内部控制灯效持续时间。

如果小程序进入后台、BLE 断开、用户未开启守候，均不会自动下发。小程序从后台回来后不会补发已经错过的时刻，避免用户误以为设备具备离线定时。

### 8.3 协议补充
- `PAPILLON_BLE_CMD_SUNRISE = 0x1b` → 设备播放 45 分钟日出蝴蝶作息灯效
- `PAPILLON_BLE_CMD_SUNSET  = 0x1c` → 设备播放 45 分钟日落蝴蝶作息灯效
- 这两条命令与 OTA 是同一物理接口（COMMAND_WRITE UUID），与「OTA 通道就是联网入口」呼应。

### 8.4 获取日出日落：走云函数代理

为什么不直连 sunrise-sunset.org：该域名不在微信小程序后台的白名单里（境外 API 默认禁）。云函数代理方案：

```
小程序 → wx.cloud.callFunction({ name: 'getSunTimes', data: { lat, lng } })
        → 云函数发起 fetch('https://api.sunrise-sunset.org/json?lat=...&lng=...&formatted=0')
        → 返回 { sunrise, sunset, day_length, ... }
        → 小程序 new Date(iso) 解析成本地时间
```

云函数 stub 已写到 `cloudfunctions/getSunTimes/README.md`（含 `index.js` / `package.json` / `config.json` 全文）。

### 8.5 三档兜底

| 触发路径 | 何时使用 | 用户感知 |
| --- | --- | --- |
| 云函数调用 | 默认，微信后台已开通云开发 | 连上蝴蝶即自动拿时间 |
| `getFuzzyLocation` 模糊定位 | 默认取坐标路径（2026-09-14 起；精确定位在灯具类目批不下来） | 首次点「扫描 PAPILLON」时弹一次授权，之后 12h 内复用缓存 |
| 坐标降级 | 定位被拒 / 后台未开通模糊定位 | 沿用上次定位坐标，无则退到默认城市，并挂一行可点提示说明按哪算 |
| 手动占位 | 云开发未开通 | 无法取时间，卡片显示「未开通云开发」引导部署云函数 |

### 8.6 45 分钟窗口判定

小程序本地逻辑每 60s 刷新一次：
```js
const win = SUN_WINDOW_MINUTES * 60000
inSunriseWindow = now >= sunrise && now < sunrise + win
inSunsetWindow  = now >= sunset  && now < sunset  + win
```

UI 中用 `sun.windowKey` 切换 Pill 颜色：
- `sunrise` → 暖色（#ffb5be）
- `sunset` → 紫色（#534ab7）
- `both` → 翠绿
- `none` → 灰

设备侧的「持续 45 分钟」由固件层控制。小程序侧显示 45 分钟播放窗口，但自动下发只在日出 / 日落到点后的短宽限期执行一次，避免提前 45 分钟播放。

### 8.7 本轮执行记录

已学习和参考：

| 来源 | 用途 |
| --- | --- |
| 用户 iPhone Weather 截图 | 天象弧线、大时间、深色半透明卡片、温湿度数据卡 |
| 微信小程序官方 WXML/WXSS 文档 | 确认 `wx:if`、数据绑定、`rpx`、类选择器等写法 |
| `cloudfunctions/getSunTimes/README.md` | 确认云函数代理和 ISO 时间返回约定 |
| `AI/Design/PapillonMiniProgramUIDesignSystem.md` | 沿用 PAPILLON 珊瑚光、薄荷光、暮蓝、精致硬件感 |

已实施：

| 文件 | 改动 |
| --- | --- |
| `miniprogram/pages/index/index.wxml` | 替换旧日出/日落主 UI；温湿度改为两张仪表卡 |
| `miniprogram/pages/index/index.wxss` | 新增天象卡、弧线、守候状态、温湿度仪表条样式 |
| `miniprogram/pages/index/index.js` | 新增守候开关、前台守候判定、日出弧线位置、温湿度进度条数据 |

验证重点：

1. VS Code / 微信开发者工具编译页面不报 WXML/WXSS/JS 错误。
2. 未获取时间时，「开启守候」禁用。
3. 获取时间后，用户必须点击「开启守候」才会自动触发。
4. 小程序后台后再回来，不补发已经错过的日出 / 日落命令。
5. 已连接设备、前台守候、到点时只自动下发一次 `0x1b` 或 `0x1c`。

### 8.8 FUNCTION_NOT_FOUND 处理

如果页面提示「云函数 getSunTimes 还没部署」，说明小程序已经调用云开发，但当前云环境里没有找到 `getSunTimes`：

1. 确认 `project.config.json` 里有 `cloudfunctionRoot: "cloudfunctions/"`。
2. 微信开发者工具打开 `wechat_miniprogram` 项目。
3. 进入「云开发」，确认已选择正确云环境。
4. 右键 `cloudfunctions/getSunTimes`，选择「上传并部署：云端安装依赖」。
5. 部署后重新编译，再点「获取今日时间」。

小程序侧已做降级：遇到 `FUNCTION_NOT_FOUND` 时只显示短提示，并自动展开「位置与手动控制」。云函数没部署前，可以先用占位时间测试守候交互。

## 7. 后续 v2 待办

- 用户体系：用 unionId + 云函数替代散落的本地状态
- 灯效市场：社区上传的灯效 JSON，下载到设备
- 群组控制：多设备同步灯效（目前 scope=all 已具备雏形）
- dark mode / 字号收敛（v1 不做，避免审核前回归）
