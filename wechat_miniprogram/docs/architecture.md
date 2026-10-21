# PapillonLumi 智能蝴蝶软件架构

更新日期：2026-09-16

## 1. 系统定位

PapillonLumi 是由电子蝴蝶、其他终端设备和微信小程序组成的 BLE 交互系统。

小程序承担三类职责：

1. 通过 BLE 连接并控制电子蝴蝶。
2. 通过 BLE 为其他终端设备配置 Wi-Fi。
3. 通过 CloudBase 云函数提供日出日落数据和 OTA 固件信息。

## 2. 总体架构

```text
微信小程序
├── pages/index/index
│   └── 电子蝴蝶：扫描、连接、灯效、环境、日照、Wi-Fi、OTA
├── pages/nest-provision/index
│   └── 其他终端：扫描、连接、Wi-Fi 凭据下发、联网状态
├── pages/purchase/index
│   └── 购买入口占位页
├── utils
│   └── 协议、计算、会话、缓存和控件状态
└── mixins
    └── 首页 BLE、灯效、Wi-Fi、日照、OTA 行为

        │ BLE
        ├──────────────► PapillonLumi 电子蝴蝶
        └──────────────► 其他终端设备

        │ wx.cloud.callFunction
        └──────────────► CloudBase
                         └── getFirmwareUrl（唯一在用；getSunTimes 已于 2026-10-18 归档至 _archive/，不再部署）
```

## 3. 目录结构

```text
.
├── miniprogram/                 # 微信小程序运行代码
│   ├── app.js
│   ├── app.json                 # 路由、权限、窗口配置
│   ├── app.wxss                 # 全局样式令牌
│   ├── pages/
│   │   ├── index/               # 电子蝴蝶主控制页
│   │   ├── nest-provision/      # 其他终端 BLE 配网
│   │   └── purchase/            # 购买入口占位页
│   ├── mixins/                  # 首页行为模块
│   ├── utils/                   # 协议、计算、会话和缓存模块
│   └── assets/                  # 运行时图片和 SVG
├── cloudfunctions/              # CloudBase 云函数
├── docs/                        # 架构和功能文档
├── scripts/                     # 项目校验脚本
├── project.config.json          # 微信开发者工具配置
└── cloudbaserc.json             # CloudBase CLI 配置
```

命名约定：

- 页面目录使用小写 `kebab-case`。
- 页面文件使用微信小程序标准 `index.js`、`index.json`、`index.wxml`、`index.wxss`。
- JavaScript、脚本和资源文件使用小写 `kebab-case`。
- 云函数目录名保持 `getFirmwareUrl`，因为名称属于 CloudBase 调用契约。（`getSunTimes` 已于 2026-10-18 归档至 `_archive/`，不再部署，其名称仅作历史参考。）
- BLE UUID、命令码和设备广播名保持固件协议定义。

## 4. 页面架构

### 4.1 电子蝴蝶主控制页

路径：`miniprogram/pages/index/index`

核心链路：

```text
扫描 PAPILLON
  → 选择设备
  → 建立 BLE 连接
  → 发现服务和特征
  → 开启状态/ACK 通知
  → 读取设备信息和固件版本
  → 控制灯效或配置设备
```

页面区域：

| 区域 | 作用 |
| --- | --- |
| PAPILLON | 扫描、设备列表、连接状态、断开 |
| BUTTERFLY | 蝴蝶状态动画和行星灯效入口 |
| EXPERIENCE | 基础灯效控制 |
| ENVIRONMENT | 温度、湿度和环境告警 |
| LIGHT | 颜色、亮度和快捷颜色 |
| NATURE | 日出、日落、定位和预约 |
| DEVICE | 设备记录和电子蝴蝶 Wi-Fi 凭据下发 |
| MAINTENANCE | OTA、校准、诊断和日志 |

### 4.2 其他终端配网页

路径：`miniprogram/pages/nest-provision/index`

该页面使用独立的连接状态和生命周期，只负责其他终端的 Wi-Fi 配置：

```text
检查隐私授权
  → 扫描终端服务 UUID
  → 建立 BLE 连接
  → 发现终端服务和特征
  → 开启状态通知并定时读取
  → 输入或填入 SSID
  → 分片下发 SSID/密码
  → 读取终端联网状态
```

| 项目 | 电子蝴蝶 | 其他终端 |
| --- | --- | --- |
| Wi-Fi 用途 | OTA 时临时联网 | 保存凭据并长期联网 |
| BLE 服务 | `9f7d0001` UUID 段 | `9f7d0010` UUID 段 |
| 页面 | `pages/index/index` | `pages/nest-provision/index` |
| 成功判据 | 凭据就绪或 OTA 版本变化 | 终端状态为 `CONNECTED` |

## 5. 小程序模块边界

### 5.1 `utils/ble-protocol.js`

集中维护电子蝴蝶和其他终端的 BLE UUID、命令、状态 flags、ACK 状态、灯效模式、MTU、OTA 和日志常量。

该文件是小程序和固件协议的前端映射层，修改必须同步检查固件协议。

### 5.2 `utils/device-session.js`

维护电子蝴蝶设备会话和视图状态，包括连接、固件版本、OTA、Wi-Fi 凭据、温湿度、告警和设备记录。

### 5.3 `utils/led-scene.js`

负责本地灯效仿真，包括基础灯效、行星灯效、24 颗 LED 布局、动态帧计算和行星图标路径。真实灯效由电子蝴蝶固件执行。

### 5.4 其他工具模块

| 模块 | 职责 |
| --- | --- |
| `color.js` | RGB/HSV、告警色和颜色缩放 |
| `environment.js` | 温湿度分级、校准偏移和状态文案 |
| `numeric.js` | 数值限制和格式化 |
| `sun-times.js` | 定位、缓存、日出日落数据和视图状态 |
| `ui-control.js` | 色盘、亮度环和触摸计算 |
| `wifi-cred.js` | Wi-Fi 校验、UTF-8 编码和 BLE 分片 |

### 5.5 `mixins/`

| 文件 | 职责 |
| --- | --- |
| `page-ble.js` | 扫描、连接、服务发现、通知、状态包、ACK |
| `page-light.js` | 颜色、亮度、灯效仿真、温湿度校准 |
| `page-wifi.js` | 电子蝴蝶 Wi-Fi 凭据下发 |
| `page-sun.js` | 定位、日出日落、时钟同步、预约 |
| `page-ota.js` | 固件版本查询、OTA、断线重连和结果判定 |

`index.js` 主要保留页面 data、生命周期、会话同步和导航。

## 6. BLE 交互架构

### 6.1 电子蝴蝶

基础服务 UUID：

```text
9f7d0001-3d5a-4f6b-9f8d-8b6f3a2c0001
```

主要特征：

| 特征 | 作用 |
| --- | --- |
| `0002` | 状态包 notify |
| `0003` | 命令写入 |
| `0004` | ACK notify |
| `0005` | 设备信息读取 |
| `0006` | Wi-Fi 凭据写入 |
| `0007` | 固件版本读取 |

状态包由固件上报，小程序解析后更新设备会话，再投影到页面。

### 6.2 其他终端

终端服务 UUID：

```text
9f7d0010-3d5a-4f6b-9f8d-8b6f3a2c0001
```

主要特征：

| 特征 | 作用 |
| --- | --- |
| `0011` | Wi-Fi 凭据分片写入 |
| `0012` | 配网状态 notify/read |
| `0013` | 当前 SSID 读取预留 |

终端状态包格式：

```text
[state][flags][rssi][reserved]
```

状态优先级为：失败 → 已联网 → 连接中 → 已收到凭据/已记住网络 → 未配置网络。

## 7. CloudBase 架构

### 7.1 `getSunTimes`（已归档，2026-10-18）

原职责：接收纬度、经度、日期和是否解析城市名，代理 sunrise-sunset.org，并可选调用高德或腾讯逆地址解析。

> 自 2026-10-18 起，日出日落改为小程序端本地 NOAA 计算（`utils/sun-times.js`），不再依赖任何云函数。本函数已移出 `cloudfunctions/`、归档至 `_archive/getSunTimes/`，不再部署、小程序侧零引用。如需恢复境外日出日落 API，可将其移回 `cloudfunctions/` 并恢复 `utils/sun-times.js` 的调用分支。

### 7.2 `getFirmwareUrl`

读取云存储中的 OTA manifest，返回最新固件版本和更新说明；设备下载模式下生成临时固件 URL。

函数名、manifest 字段和存储路径属于部署契约，不应仅为命名风格而修改。

## 8. 状态与数据原则

- BLE 连接状态以设备会话为准，页面展示通过 `setData` 同步。
- Wi-Fi 密码只存在于当前页面运行时内存，不写入 storage，不参与埋点。
- 日出日落和定位结果使用 storage 缓存，降低重复定位和云函数调用。
- OTA 成功以重新连接后读取到不同的 `version_code` 为准。
- 终端配网成功以终端状态包中的 `STATE_CONNECTED` 为准。

## 9. 验证入口

```bash
node --check miniprogram/app.js
node --check miniprogram/pages/index/index.js
node --check miniprogram/pages/nest-provision/index.js
node scripts/verify-split.js
```

BLE、定位授权、Wi-Fi 读取和 OTA 必须使用真机或微信开发者工具真机调试验证。
