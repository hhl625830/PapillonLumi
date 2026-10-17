# getSunTimes — 已归档（2026-10-18）

## 为什么归档

日出日落已改为**小程序端本地天文计算**（`miniprogram/utils/sun-times.js` 的
`computeSunTimesLocal()`，NOAA 太阳方程，与云端 sunrise-sunset.org 同源量级，实测偏差 ±1~3 分钟）。
本函数自 2026-10-18 起在小程序侧**零调用**，故从 `cloudfunctions/` 移出，避免被 CloudBase CLI 重新部署。

- 保留原因：本项目**没有 git**，删除不可逆，故只归档不硬删。确认不再需要后可自行删除本目录。
- 仍在使用的云函数：**`cloudfunctions/getFirmwareUrl`**（OTA 拉云端固件 manifest，`mixins/page-ota.js` 调用）—— 不要动。

## ⚠️ 需要你手动注销的外部 key

本函数用到的第三方凭据**全部走环境变量，代码里没有硬编码**（这是好消息，没泄露）。
函数停用后，下面这些 key 已无任何调用方，建议去对应控制台注销 / 轮换：

| 环境变量 | 服务 | 用途（已废弃） | 处置 |
|---|---|---|---|
| `AMAP_WEB_KEY` / `AMAP_KEY` | 高德地图 Web 服务 | 逆地址解析取中文城市名 | 去高德控制台 → 应用管理 → 删除该 Web 服务 key（或先解绑再观察） |
| `TENCENT_MAP_KEY` / `TENCENT_LBS_KEY` | 腾讯位置服务 | 逆地址解析兜底 | 去腾讯位置服务控制台 → 配额与 key → 删除 |
| （无） | sunrise-sunset.org | 日出日落数据源 | 公共 API 无 key，停用即可，无需处理 |

顺带一提：城市名显示早在 `SUN_RESOLVE_CITY = false`（`utils/sun-times.js`）时就已关闭，
这两个 key 在那之后一直是死重量 —— 注销不会影响任何线上行为。

## 云端那份部署

微信云开发控制台里的 `getSunTimes` 函数可以选择删除；留着也不产生费用，
但上面的第三方 key 建议无论如何都注销掉。

## 如需回滚

把本目录移回 `cloudfunctions/getSunTimes`，并在 `utils/sun-times.js` 恢复
`fetchSunTimesViaCloud()`（该函数已删除，需从本目录的 README 或历史版本找回调用约定）。
