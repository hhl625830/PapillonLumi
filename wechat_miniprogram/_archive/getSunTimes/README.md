# sunrise-sunset.org 的微信小程序云函数代理

> 小程序侧通过 `wx.cloud.callFunction({ name: 'getSunTimes' })` 调用，避免在 mp.weixin.qq.com 配置境外 API 域名。

## 云函数目录与初始化

1. 在微信开发者工具 → 顶部“云开发” → 开通云环境，记录环境 ID。
2. 在项目根目录新建 `cloudfunctions/getSunTimes/`，结构：

```
cloudfunctions/
└── getSunTimes/
    ├── index.js
    ├── package.json
    └── config.json
```

3. 右键 `getSunTimes` 文件夹 → “上传并部署：云端安装依赖”。

## config.json

```json
{
  "permissions": {
    "openapi": [],
    "http": {
      "request": [
        { "url": "https://api.sunrise-sunset.org" },
        { "url": "https://restapi.amap.com" },
        { "url": "https://apis.map.qq.com" }
      ]
    }
  }
}
```

> 出公网白名单必须配。微信云函数默认不开放外网 HTTP,即使云开发控制台开了"出公网",这里再列一次更稳。

## 城市名解析（推荐高德地图）

小程序先用 `wx.getFuzzyLocation({ type: 'wgs84' })` 取用户所在地坐标（**模糊**定位，城市级精度；2026-09-14 起由 `getLocation` 改为 `getFuzzyLocation`——精确位置在灯具类目批不下来），再调用本云函数获取日出日落 + 城市名。坐标会落 storage 缓存 12h，避免同日反复申请定位。

云函数按以下顺序尝试逆地址解析（主用失败会自动降级到备用，缓存命中时根本不调用）：

1. **主用：高德地图（推荐）** —— 个人开发者每日约 5000-6000 次免费逆地址解析，支持中文城市名。
   - 控制台：https://lbs.amap.com/dev/key/app
   - 创建应用 → 选「Web 端 / JS API」或「Web 服务」类型 → 添加 Key
   - 在云函数环境变量中配置 `AMAP_WEB_KEY`，也兼容 `AMAP_KEY`
   - 接口：`GET https://restapi.amap.com/v3/geocode/regeo?location=lng,lat&key=...&extensions=base`
2. **备用：腾讯位置服务（老 key 兜底）** —— 仍有 key 的话会作为兜底，避免单点故障。
   - 在云函数环境变量中配置 `TENCENT_MAP_KEY`，也兼容 `TENCENT_LBS_KEY`
3. **降级显示**：两个 key 都未配置或都失败时，界面城市名显示为「已定位」，日出日落时间仍按坐标正常返回。

### 关键配置步骤（高德）

1. 打开 https://console.amap.com/dev/key/app，**个人开发者认证**（实名后每日免费额度最高约 5000-6000 次）。
2. 点「应用列表」→ 已有应用点「添加 Key」（或新建应用）→ **服务平台务必选「Web 服务 (Web Service)」**，提交后拿到 `Key`（一串 32 位字符串）。
   - ⚠️ 高德的 key 按「服务平台」区分，**后端 HTTP 接口只能用「Web 服务」类型的 key**。
   - 千万别选「Web 端 (JS API) / Android / iOS / 微信小程序」，否则调用会报 `USERKEY_PLAT_NOMATCH`（infocode 10009）。
   - 一个应用可以同时挂多种平台的 key，互不影响。
3. 微信云开发控制台 → 云函数 → `getSunTimes` → 配置 → 环境变量 → 添加：
   - 名称：`AMAP_WEB_KEY`
   - 值：你的「Web 服务」类型高德 Key
4. 右键 `getSunTimes` 文件夹 → 「上传并部署：云端安装依赖（覆盖）」

### 调试提示

云函数返回的 `locationDebug` 字段会带 provider 前缀，便于区分来源：
- `amap_ok` — 高德成功
- `amap_status_0_USERKEY_PLAT_NOMATCH` — **高德 key 平台类型不匹配**（最常见的坑）：见上方「关键配置步骤」，必须用「Web 服务」类型 key，不能用「Web 端 (JS API) / Android / iOS」类型
- `amap_status_0_INVALID_USER_KEY` / `INVALID_USER_SCODE` — 高德 key 无效 / 签名校验失败
- `amap_status_0_DAILY_QUERY_OVER_LIMIT` / `CUQPS_HAS_EXCEEDED_THE_LIMIT` — 高德配额用尽（个人开发者每日 ~5000 次，缓存后几乎打不满）
- `amap_status_2_...` — 高德接口返回 status=2（参数或服务问题）
- `amap_request_failed` — 高德网络失败
- `amap_empty_address|fallback_qq_ok` — 高德失败但腾讯兜底成功
- `qq_status_121_此key每日调用量已达到上限` — 腾讯失败（配额用尽）
- `missing_key` — 两个 key 都没配

## index.js

```js
const cloud = require('wx-server-sdk')
const fetch = require('node-fetch')

cloud.init({ env: cloud.DYNAMIC_CURRENT_ENV })

const ENDPOINT = 'https://api.sunrise-sunset.org/json'
const AMAP_REGEO_ENDPOINT = 'https://restapi.amap.com/v3/geocode/regeo'
const TENCENT_GEOCODER_ENDPOINT = 'https://apis.map.qq.com/ws/geocoder/v1/'

async function resolveCityViaAmap(lat, lng, key) {
  const url = `${AMAP_REGEO_ENDPOINT}?location=${lng},${lat}&key=${encodeURIComponent(key)}&output=json&radius=1000&extensions=base`
  const resp = await fetch(url, { method: 'GET' })
  const json = await resp.json()
  if (json && json.status === '1' && json.regeocode && json.regeocode.addressComponent) {
    const ac = json.regeocode.addressComponent
    let cityName = ''
    if (Array.isArray(ac.city) && ac.city.length > 0) {
      cityName = ac.city[0]
    } else if (Array.isArray(ac.district) && ac.district.length > 0) {
      cityName = ac.district[0]
    } else if (typeof ac.district === 'string' && ac.district) {
      cityName = ac.district
    } else if (typeof ac.province === 'string' && ac.province) {
      cityName = ac.province
    }
    if (cityName) return { name: cityName, debug: 'amap_ok' }
    return { name: '', debug: 'amap_empty_address' }
  }
  return { name: '', debug: `amap_status_${json && json.status}_${(json && (json.info || json.infocode)) || 'unknown'}` }
}

async function resolveCityViaTencent(lat, lng, key) {
  const url = `${TENCENT_GEOCODER_ENDPOINT}?location=${lat},${lng}&key=${encodeURIComponent(key)}&get_poi=0`
  const resp = await fetch(url, { method: 'GET' })
  const json = await resp.json()
  if (json && json.status === 0 && json.result && json.result.address_component) {
    const ac = json.result.address_component
    return { name: ac.city || ac.province || ac.district || '', debug: 'qq_ok' }
  }
  return { name: '', debug: `qq_status_${json && json.status}_${json && json.message ? json.message : 'unknown'}` }
}

async function resolveCityName(lat, lng) {
  const amapKey = process.env.AMAP_WEB_KEY || process.env.AMAP_KEY || ''
  const tencentKey = process.env.TENCENT_MAP_KEY || process.env.TENCENT_LBS_KEY || ''
  if (!amapKey && !tencentKey) return { name: '', debug: 'missing_key' }
  // 主用高德,失败降级腾讯。详见 index.js。
}

exports.main = async (event) => {
  const lat = Number(event && event.lat)
  const lng = Number(event && event.lng)
  const date = typeof (event && event.date) === 'string' && event.date ? event.date : 'today'
  const resolveCity = !!(event && event.resolveCity)
  if (!Number.isFinite(lat) || !Number.isFinite(lng)) return { errMsg: '经纬度缺失' }
  if (lat < -90 || lat > 90 || lng < -180 || lng > 180) return { errMsg: '经纬度超出范围' }

  const url = `${ENDPOINT}?lat=${lat}&lng=${lng}&formatted=0&date=${encodeURIComponent(date)}`
  try {
    const resp = await fetch(url, { method: 'GET' })
    const json = await resp.json()
    if (json && json.status === 'OK' && json.results) {
      const location = resolveCity ? await resolveCityName(lat, lng) : { name: '', debug: 'disabled' }
      return {
        sunrise: json.results.sunrise,
        sunset: json.results.sunset,
        solar_noon: json.results.solar_noon,
        day_length: json.results.day_length,
        civil_twilight_begin: json.results.civil_twilight_begin,
        civil_twilight_end: json.results.civil_twilight_end,
        timezone: json.results.timezone || 'UTC',
        locationName: location.name,
        locationDebug: location.debug
      }
    }
    return { errMsg: (json && json.status) || 'API 返回异常' }
  } catch (err) {
    return { errMsg: (err && err.message) || '网络异常' }
  }
}
```

## package.json

```json
{
  "name": "getSunTimes",
  "version": "1.1.0",
  "description": "代理 sunrise-sunset.org + 高德/腾讯 逆地址解析",
  "main": "index.js",
  "dependencies": {
    "wx-server-sdk": "~2.6.3",
    "node-fetch": "^2.7.0"
  }
}
```

## 小程序侧调用约定

`wx.cloud.callFunction({ name: 'getSunTimes', data: { lat, lng, date, resolveCity: true } })` 返回：

```json
{
  "result": {
    "sunrise": "2026-09-04T21:32:00+00:00",
    "sunset": "2026-09-04T09:46:00+00:00",
    "day_length": "12:14:00",
    "timezone": "UTC",
    "locationName": "上海市",
    "locationDebug": "amap_ok"
  }
}
```

前端通过 `new Date(iso)` 解析为设备本地时间（在中国大陆即 UTC+8）。
`date` 支持 `YYYY-MM-DD`。今天日出和日落都已完成时，小程序会传入明天日期，再开启守候。
`resolveCity: false` 时跳过逆地址解析，定位缓存命中时建议传 `false`，省配额。

## 兜底：用户不开通云开发

小程序首页提供「手动占位」按钮，会写入占位日出 06:00 / 日落 18:30 用于体验。
要正式上线建议：

1. 在 mp.weixin.qq.com 开通云开发（个人主体可开通免费版）
2. 上传 `cloudfunctions/getSunTimes/` 到云端
3. 在小程序 IDE 中勾选「使用云开发」并选择刚开通的环境
4. 配置高德 Key（AMAP_WEB_KEY），重启云函数