# 温湿度显示模块配色重做（向光翼主题靠拢）

## 背景
PAPILLON 光翼是左珊瑚 / 右薄荷的双翼品牌色，旧温湿度模块使用通用蓝+橙+红的「告警感」配色，和品牌断开。本次按用户「向光翼主题靠拢（珊瑚橙 + 薄荷绿）」对齐整块区域。

## 范围
- 蝴蝶仿真下方的 `.env-card-temp` / `.env-card-humidity` 两张仪表卡
- 卡片角光 glow（`.env-card-temp::before / .env-card-humidity::before`）
- 进度条渐变（`.env-gauge-temp / .env-gauge-humidity`）
- 告警边框 / 阴影（`.env-card-alert`）
- 设备状态区的「温度超标 / 湿度超标」 flag（新增 `flag-on-coral / flag-on-mint`）
- 屏幕 LED 仿真色阶（`TEMPERATURE_ALERT_COLORS / HUMIDITY_ALERT_COLORS`）

## 关键改动

| 文件 | 改动 |
| --- | --- |
| `miniprogram/pages/index/index.wxss` | 卡片角光升级为双层径向（coral: `#FF8A6E + #FFC8A8` / mint: `#7FDFC4 + #C7F0E6`）；`.env-gauge-temp` 改用 `冷蓝 → 薄荷过渡 → 珊瑚 → 深珊瑚`；`.env-gauge-humidity` 改用 `淡珊瑚 → 薄荷 → 深薄荷`；`.env-card-alert` 温/湿两种覆写；新增 `.flag-on-coral / .flag-on-mint` 两类 flag 颜色 |
| `miniprogram/pages/index/index.wxml` | 「温度超标」flag 用 `flag-on-coral`、「湿度超标」flag 用 `flag-on-mint`，不再共用 `flag-on-blue` |
| `miniprogram/pages/index/index.js` | `TEMPERATURE_ALERT_COLORS` 改为珊瑚三档；`HUMIDITY_ALERT_COLORS` 改为薄荷三档 |

## 风险
JS 颜色仅在 `simulationStateFor()` 里用于屏幕 LED 仿真，不下发到硬件。改色零协议风险。

## 验证
- `node --check miniprogram/pages/index/index.js` 通过。
- `python3` 校验 `app.json` / `project.config.json` OK。
- 待真机验证：连接设备后温湿度双卡的渐变和告警边框颜色与设计系统吻合。

## 后续
- v2 可考虑把温湿度卡抽成独立组件，复用到太阳系模式的「环境预警卡」。
- 配色 token 化（如 `--papillon-coral / --papillon-mint`）有助于减少后续散落值。
