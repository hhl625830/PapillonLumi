# PapillonLumi 智能蝴蝶

PapillonLumi 是“电子蝴蝶硬件 + 微信小程序”的 BLE 交互项目。

## 核心能力

- 扫描、连接和管理电子蝴蝶。
- 控制基础灯效、行星灯效、颜色和亮度。
- 读取温湿度、设备信息和固件版本。
- 执行温湿度校准。
- 根据日出日落时间联动电子蝴蝶灯效。
- 为电子蝴蝶执行 OTA 固件升级。
- 通过独立页面为其他终端设备配置 Wi-Fi。

## 目录

```text
miniprogram/       微信小程序运行代码
cloudfunctions/    CloudBase 云函数
docs/              架构和功能文档
scripts/           项目校验脚本
```

详细说明：

- [软件架构](docs/architecture.md)
- [功能梳理](docs/functional-overview.md)

## 页面

| 页面 | 路径 | 作用 |
| --- | --- | --- |
| 电子蝴蝶控制页 | `pages/index/index` | BLE 控制电子蝴蝶 |
| 终端配网页 | `pages/nest-provision/index` | 通过 BLE 下发 Wi-Fi 凭据 |
| 购买入口 | `pages/purchase/index` | 商品介绍占位页 |

## 导入项目

使用微信开发者工具导入项目根目录：

```text
/Users/huhonglin/Documents/PapillonLumi/wechat_miniprogram
```

项目小程序根目录为 `miniprogram/`，云函数根目录为 `cloudfunctions/`。

## 本地检查

```bash
node --check miniprogram/app.js
node --check miniprogram/pages/index/index.js
node --check miniprogram/pages/nest-provision/index.js
node scripts/verify-split.js
node scripts/verify-ble-connection.js
node scripts/verify-album-ble.js
node scripts/verify-album-ble-connect.js   # 建链状态机时序（含负对照，抓 connected:true 误判）
node scripts/verify-bind-claim.js          # 绑定页认「这一台」：sn 精确匹配 + 基线兜底
```

BLE、定位授权、手机 Wi-Fi 读取和 OTA 必须使用真机或微信开发者工具真机调试。
