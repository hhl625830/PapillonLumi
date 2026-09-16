const DEVICE_NAME = 'PAPILLON'
const SERVICE_UUID = '9f7d0001-3d5a-4f6b-9f8d-8b6f3a2c0001'
const STATUS_UUID = '9f7d0002-3d5a-4f6b-9f8d-8b6f3a2c0001'
const COMMAND_UUID = '9f7d0003-3d5a-4f6b-9f8d-8b6f3a2c0001'
// 命令应答通知：[cmd_id][ack_status][latency_ms u16 LE]
const ACK_UUID = '9f7d0004-3d5a-4f6b-9f8d-8b6f3a2c0001'
// 设备身份只读：[major][minor][patch][hw_model][boot_reason][uptime u32 LE][3 reserved]
const DEVICE_INFO_UUID = '9f7d0005-3d5a-4f6b-9f8d-8b6f3a2c0001'
const WIFI_CRED_UUID = '9f7d0006-3d5a-4f6b-9f8d-8b6f3a2c0001'
// 固件版本只读：[version_code u32 LE][major][minor][patch][build u16 LE][3 reserved]
// version_code 是**发布号**（只在固件 --release 时递增），build 是每次构建都涨的
// 构建序号。判新只比 version_code；build 仅供显示与定位具体产物。两者刻意不同源，
// 所以同一台设备可能出现 build 比 code 大的情况，这是正常的。
const FW_VERSION_UUID = '9f7d0007-3d5a-4f6b-9f8d-8b6f3a2c0001'

// ---------------------------------------------------------------------------
// papillon_nest 终端（Phase 4）· 与蝴蝶同一个 UUID 家族，但序号段不重叠。
// 终端只有一件事与小程序有交集：通过 BLE 配网。它不发 20 字节蝴蝶状态包、
// 没有温湿度 / LED / OTA，所以走独立的服务和独立的页面。
const NEST_PROV_SERVICE_UUID = '9f7d0010-3d5a-4f6b-9f8d-8b6f3a2c0001'
// 凭据写入：[总长]SSID\0PASSWORD（分片）—— 字节格式与蝴蝶 WIFI_CRED_UUID 逐字节相同
const NEST_PROV_CRED_UUID = '9f7d0011-3d5a-4f6b-9f8d-8b6f3a2c0001'
// 配网状态（notify + read）：[state][flags][rssi][reserved]
const NEST_PROV_STATUS_UUID = '9f7d0012-3d5a-4f6b-9f8d-8b6f3a2c0001'
// 当前 SSID（read，UTF-8 变长）
const NEST_PROV_SSID_UUID = '9f7d0013-3d5a-4f6b-9f8d-8b6f3a2c0001'

// 设备按 phase3_3_ota.md 从 CONFIG_PAPILLON_OTA_URL 拉取固件；此处固件 URL 由
// 后台在写入 NVS/构建时注入，小程序侧仅负责触发 0x19。latestVersion 优先从
// 云函数 getFirmwareUrl 的 manifestOnly:true 模式拉（version_code + version_name），
// 仅在云端不可达且无缓存时才回退到下面的保底占位版本。
const OTA_CMD = [0x19]
// 保底值：仅在云函数不可用 + 缓存空时显示给用户，不参与判新。
// 真正版本判新走云端 version_code（单调递增整数），避免 semver 字符串陷阱（1.2.10 < 1.2.9）。
const OTA_FALLBACK_LATEST_VERSION = '1.2.1'
// 云端最新版本信息 24h 缓存时长。重连 BLE 时若缓存未过期，不重复查云端。
const LATEST_FIRMWARE_CACHE_MS = 24 * 3600 * 1000
// Wi-Fi 凭据的字节格式 / 分片协议 / 密码长度规则，统一由 utils/wifi-cred.js 提供 ——
// 电子蝴蝶与 papillon_nest 终端共用同一份（格式分叉会表现成「配网看着成功但连不上」）。
// 单包内容字节数、上限等常量也随之下沉，本文件不再自带一份。
const {
  WIFI_CRED_MAX_LEN,
  canSubmitWifi,
  stringToUtf8Bytes,
  encodeWifiCredentials,
  chunkWifiCredentials
} = require('../../utils/wifi-cred')
// BLE MTU 协商目标：247 是 ATT 协议上限；固件端 NimBLE 已把 CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU
// 调到 247，协商成功时 Wi-Fi 凭据可 1 片下发，配网耗时从 ~1s 压到一次连接事件，
// 射频开启时间显著缩短（同时降低 ESP32-C3 平均电流、减小与固件 OTA 期间的 RF 时分冲突）。
const BLE_TARGET_MTU = 247
// 触发 OTA 后等待设备断 BLE 去连 Wi-Fi 的时长
const OTA_REBOOT_WAIT_MS = 4000
// 整段升级流程的最长等待：真实 OTA 下载/刷写可能超过 90s，尤其在低网速或大固件时。
// 设为 4 分钟，避免小程序在设备后台稳定下载时误判失败。
const OTA_TIMEOUT_MS = 240000
// 日出 / 日落
const SUNRISE_CMD = [0x1b]
const SUNSET_CMD = [0x1c]
const SUN_WINDOW_MINUTES = 45
const SUN_TICK_MS = 60000
const SUN_AUTO_TRIGGER_GRACE_MS = SUN_TICK_MS * 2
const SUN_ARC_MIN_PERCENT = 10
const SUN_ARC_MAX_PERCENT = 90
// sunrise-sunset.org 的兜底经纬度（上海）。仅在**定位不可用**时使用：
// 模糊定位未开通 / 用户拒绝授权 / 基础库过低。界面会同时挂一行提示说明在按哪算。
const SUN_DEFAULT_LOCATION = { name: '上海市', lat: 31.2304, lng: 121.4737 }
// 模糊定位（wx.getFuzzyLocation）—— 用户在 2026-09-14 选定用它取所在地坐标。
// 为什么不用 wx.getLocation：灯具/智能硬件类目在后台申请「精确位置」基本批不下来；
// 模糊定位精度城市级（数 km），对日出日落（同城市差 <1 分钟）完全够用。
// 之所以只声明而不在启动时调用：位置接口须在**用户主动触发**下申请，启动即弹会被审核拦。
const SUN_GEO_CACHE_KEY = 'papillon_sun_geo'
const SUN_GEO_TTL_MS = 12 * 3600 * 1000 // 12h：覆盖一天内的多次连接，隔天自然重新定位
// 日志
const LOG_MAX_LINES = 12
// 提醒类日志的冷却时间：设备读数在阈值附近抖动时「提醒中 ⇄ 已就绪」会频繁跳变，
// 一个冷却窗口内最多落一对提醒日志，避免 12 行日志被刷满。
// 注意：就绪日志不受此冷却约束（一次连接只会发生一次），否则会被提醒对吞掉。
// 5s 的含义：一对提醒落盘后 5s 内不再记新的提醒对，超过 5s 的真实「平息后再次超限」如实记下。
// 状态包约 2s 一次，5s ≈ 跨过 2~3 个上报周期，足以滤掉同一轮抖动。
// 权衡：若读数持续在阈值上反复横跳，最坏情况约 30s 写满 12 行日志。
const ALERT_LOG_COOLDOWN_MS = 5000
const SUN_CLOUD_FUNCTION_NAME = 'getSunTimes'

// 城市名缓存：同一城市只逆地址解析一次，命中缓存就跳过高德逆地址解析（省每日配额）
const SUN_CITY_CACHE_KEY = 'papillon_sun_city_cache'
const SUN_CITY_CACHE_TOLERANCE_DEG = 0.25 // 约 28km 视作同一座城市——用户在整个城区内移动都不会再调高德

// 城市名逆地址解析开关：现降级为「备用」——日出日落时间直接按手机所在地的经纬度获取，
// 界面已不再展示城市名，故默认不再调用高德/腾讯逆地址解析（省每日配额）。
// 若日后需要恢复城市名展示/解析，把 SUN_RESOLVE_CITY 改回 true 即可。
const SUN_RESOLVE_CITY = false

function getCachedSunCity(lat, lng) {
  try {
    const cache = wx.getStorageSync(SUN_CITY_CACHE_KEY)
    if (!cache || typeof cache !== 'object' || !cache.name) {
      return ''
    }
    const dLat = Math.abs(Number(cache.lat) - lat)
    const dLng = Math.abs(Number(cache.lng) - lng)
    if (dLat <= SUN_CITY_CACHE_TOLERANCE_DEG && dLng <= SUN_CITY_CACHE_TOLERANCE_DEG) {
      return cache.name
    }
    return ''
  } catch (e) {
    return ''
  }
}

function setCachedSunCity(name, lat, lng) {
  try {
    wx.setStorageSync(SUN_CITY_CACHE_KEY, { name, lat, lng, ts: Date.now() })
  } catch (e) {
    // 写入失败不影响主流程
  }
}

// ---------------------------------------------------------------------------
// 日出日落按「天 + 区域」缓存（2026-09-13）：
//   一天之内、同一区域，无论连多少只蝴蝶都只请求一次云函数，其余全走本地缓存；
//   隔天（dateKey 变化）或跨区域（超出容差）自动失效重取。
//   容差沿用城市缓存的 0.25 度（≈28km）：在城区内移动不会重复请求。
// ---------------------------------------------------------------------------
const SUN_TIMES_CACHE_KEY = 'papillon_sun_times_cache'

// 缓存分两个槽位：'today' 存当日时间（卡片显示用），'booking' 存「预约明日」的明日时间。
// 分槽是为了让预约明日写入的明日时间不会覆盖今日缓存（今日缓存仍可命中）。
function readSunCacheSlot(slot, dateKey, lat, lng) {
  try {
    const store = wx.getStorageSync(SUN_TIMES_CACHE_KEY)
    if (!store || typeof store !== 'object' || Array.isArray(store)) {
      return null
    }
    const cache = store[slot]
    if (!cache || typeof cache !== 'object') {
      return null
    }
    if (cache.dateKey !== dateKey) {
      return null // 换日 → 失效
    }
    if (!cache.sunriseIso || !cache.sunsetIso) {
      return null
    }
    const dLat = Math.abs(Number(cache.lat) - lat)
    const dLng = Math.abs(Number(cache.lng) - lng)
    if (!(dLat <= SUN_CITY_CACHE_TOLERANCE_DEG) || !(dLng <= SUN_CITY_CACHE_TOLERANCE_DEG)) {
      return null // 跨区域 → 失效
    }
    return cache
  } catch (e) {
    return null
  }
}

function writeSunCacheSlot(slot, payload) {
  try {
    const store = wx.getStorageSync(SUN_TIMES_CACHE_KEY)
    const next = (store && typeof store === 'object' && !Array.isArray(store)) ? store : {}
    next[slot] = payload
    wx.setStorageSync(SUN_TIMES_CACHE_KEY, next)
  } catch (e) {
    // 写入失败不影响主流程
  }
}

function readCachedSunTimes(dateKey, lat, lng) {
  return readSunCacheSlot('today', dateKey, lat, lng)
}

function writeCachedSunTimes(payload) {
  writeSunCacheSlot('today', payload)
}

function readCachedBookingTimes(dateKey, lat, lng) {
  return readSunCacheSlot('booking', dateKey, lat, lng)
}

function writeCachedBookingTimes(payload) {
  writeSunCacheSlot('booking', payload)
}

// ---------------------------------------------------------------------------
// 「最后一次成功下发给蝴蝶的时刻」缓存（2026-09-16）
//   'today' / 'booking' 两个槽位都带 dateKey 与经纬度校验，隔天或换城市就失效。
//   但时钟校准不能受这个限制：蝴蝶每次连上都要拿到 epoch，而此时很可能
//   · 用户没授权定位 → 拿不到经纬度 → 两个槽位都读不出来
//   · 云函数没部署 / 没网络 → 当天缓存尚未写入
//   所以单独存一份不带任何校验的 lastKnown：哪怕过期一天，也比"连时钟都不发"
//   强——固件对 0x23 的处理是「时刻变了才重排日程，epoch 每次都前进校准」，
//   拿旧时刻配新 epoch 是安全组合。
// ---------------------------------------------------------------------------
function readLastKnownSunTimes() {
  try {
    const store = wx.getStorageSync(SUN_TIMES_CACHE_KEY)
    if (!store || typeof store !== 'object' || Array.isArray(store)) {
      return null
    }
    const cache = store.lastKnown
    if (!cache || typeof cache !== 'object' || !cache.sunriseIso || !cache.sunsetIso) {
      return null
    }
    return cache
  } catch (e) {
    return null
  }
}

function writeLastKnownSunTimes(payload) {
  try {
    const store = wx.getStorageSync(SUN_TIMES_CACHE_KEY)
    const next = (store && typeof store === 'object' && !Array.isArray(store)) ? store : {}
    next.lastKnown = {
      sunriseIso: payload.sunriseIso,
      sunsetIso: payload.sunsetIso,
      ts: payload.ts || Date.now()
    }
    wx.setStorageSync(SUN_TIMES_CACHE_KEY, next)
  } catch (e) {
    // 写入失败不影响主流程
  }
}

// ---------------------------------------------------------------------------
// 模糊定位坐标缓存与申请（2026-09-14）
//   ignoreTtl=true 用于**降级**：授权被拒 / 定位失败时宁可用稍旧的坐标，
//   也别退回默认城市（默认城市可能差上千公里，日出日落会明显错）。
// ---------------------------------------------------------------------------
function readCachedGeo(ignoreTtl) {
  try {
    const cache = wx.getStorageSync(SUN_GEO_CACHE_KEY)
    if (!cache || typeof cache !== 'object') {
      return null
    }
    const lat = Number(cache.lat)
    const lng = Number(cache.lng)
    const ts = Number(cache.ts)
    if (!Number.isFinite(lat) || !Number.isFinite(lng) || !Number.isFinite(ts)) {
      return null
    }
    if (!ignoreTtl && Date.now() - ts > SUN_GEO_TTL_MS) {
      return null
    }
    return { lat, lng, ts }
  } catch (e) {
    return null
  }
}

function writeCachedGeo(lat, lng) {
  try {
    wx.setStorageSync(SUN_GEO_CACHE_KEY, { lat, lng, ts: Date.now() })
  } catch (e) {
    // 写入失败不影响主流程
  }
}

// 读 scope.userFuzzyLocation 的授权态：granted / denied / unasked。
// 区分「没问过」与「明确拒绝」很关键：没问过可以在用户手势内弹窗，
// 明确拒绝后调用只会立刻失败，必须先走 wx.openSetting 引导。
function getLocationAuthState() {
  return new Promise(resolve => {
    if (typeof wx === 'undefined' || typeof wx.getSetting !== 'function') {
      resolve('unasked')
      return
    }
    wx.getSetting({
      success: res => {
        const setting = res && res.authSetting ? res.authSetting['scope.userFuzzyLocation'] : undefined
        if (setting === true) {
          resolve('granted')
          return
        }
        resolve(setting === false ? 'denied' : 'unasked')
      },
      fail: () => resolve('unasked')
    })
  })
}

function requestFuzzyLocation() {
  return new Promise((resolve, reject) => {
    if (typeof wx === 'undefined' || typeof wx.getFuzzyLocation !== 'function') {
      reject({ errMsg: '当前基础库不支持模糊定位', reason: 'unsupported' })
      return
    }
    wx.getFuzzyLocation({
      // 取 wgs84：消费方 sunrise-sunset.org 要的就是 WGS84。
      // （若日后恢复城市名逆地址解析，高德要 gcj02 —— 届时两者差 ~500m，对日出日落无影响。）
      type: 'wgs84',
      success: res => {
        const lat = Number(res && res.latitude)
        const lng = Number(res && res.longitude)
        if (!Number.isFinite(lat) || !Number.isFinite(lng) || lat < -90 || lat > 90 || lng < -180 || lng > 180) {
          reject({ errMsg: '定位返回坐标无效', reason: 'bad_coord' })
          return
        }
        resolve({ lat, lng })
      },
      fail: err => {
        const raw = (err && (err.errMsg || err.message)) || '定位失败'
        reject({ errMsg: raw, reason: classifyLocationError(raw), raw })
      }
    })
  })
}

// 错误归类只按 errMsg 关键字，不赌具体 errno —— 各基础库版本的码值不稳定。
function classifyLocationError(raw) {
  const text = String(raw || '')
  if (/auth deny|authorize:fail|permission denied|user deny/i.test(text)) {
    return 'denied'
  }
  if (/requiredPrivateInfos/i.test(text)) {
    return 'undeclared'
  }
  if (/not authorized|is not authorized|no permission|接口权限|600001/i.test(text)) {
    return 'not_opened'
  }
  if (/system permission|gps|定位服务|system denied/i.test(text)) {
    return 'system_denied'
  }
  if (/unsupported|not supported|not a function/i.test(text)) {
    return 'unsupported'
  }
  return 'fail'
}

function locationErrorText(reason, raw) {
  switch (reason) {
    case 'denied':
      return '未获得定位授权'
    case 'undeclared':
      return '未声明模糊定位接口'
    case 'not_opened':
      return '后台未开通模糊定位接口'
    case 'system_denied':
      return '手机定位服务未开启'
    case 'unsupported':
      return '当前微信版本不支持模糊定位'
    case 'bad_coord':
      return '定位返回坐标无效'
    default:
      return '定位失败'
  }
}

const COMMANDS = {
  off: [0x01],
  full: [0x02],
  scan: [0x03],
  rainbow: [0x04],
  requestStatus: [0x07],
  demo: [0x08],
  default: [0x09],
  planetMercury: [0x0e],
  planetVenus: [0x0f],
  planetEarth: [0x10],
  planetMars: [0x11],
  planetJupiter: [0x12],
  planetSaturn: [0x13],
  planetUranus: [0x14],
  planetNeptune: [0x15],
  planetPluto: [0x16],
  sunrise: [0x1b],
  sunset: [0x1c],
  complementary: [0x1a],
  music: [0x1d],
  wave: [0x1f],
  jellyfish: [0x20],
  aurora: [0x21],
  meteor: [0x22]
}

/* 需要携带参数的命令（固件 papillon_ble_parse_command 对长度有严格校验）。
 * 这里按固件约定集中登记，供带参写入处直接取 cmdId，避免各处散落魔法数字。 */
const PARAM_COMMANDS = {
  0x05: { name: 'setColor', len: 4, desc: '[0x05][r][g][b]' },
  0x06: { name: 'setBrightness', len: 2, desc: '[0x06][value]' },
  0x0a: { name: 'setTemperatureOffset', len: 3, desc: '[0x0a][int16 LE x100]' },
  0x0b: { name: 'setHumidityOffset', len: 3, desc: '[0x0b][int16 LE x100]' },
  0x0c: { name: 'setTemperatureColorStop', len: 7, desc: '[0x0c][index][int16 LE x100][r][g][b]' },
  0x0d: { name: 'setHumidityColorStop', len: 7, desc: '[0x0d][index][int16 LE x100][r][g][b]' },
  0x17: { name: 'setTemperatureWarnC', len: 2, desc: '[0x17][celsius]' },
  0x18: { name: 'setHumidityWarnPercent', len: 2, desc: '[0x18][percent]' },
  0x1e: { name: 'setMusicEnergy', len: 2, desc: '[0x1e][energy 0-255]' }
}

// 固件 papillon_ble_ack_status_t
// 0x06 (电量不足) 在 v1.2.1 固件尚未启用,这里先占位,固件侧后续发码即生效
// 之前 0x05 (设备未就绪) 被部分场景借用来表达"电量低",新码独立后用户文案更清晰
const ACK_STATUS_TEXT = {
  0x00: '执行成功',
  0x01: '长度错误',
  0x02: '取值越界',
  0x03: '无效命令',
  0x04: '被拒绝',
  0x05: '设备未就绪',
  0x06: '电量不足'
}

const MODE_TEXT = {
  0: '全灭',
  1: '全亮',
  2: '逐颗扫描',
  3: '彩虹',
  4: '演示',
  5: '九星呼吸',
  6: '水星',
  7: '金星',
  8: '地球',
  9: '火星',
  10: '木星',
  11: '土星',
  12: '天王星',
  13: '海王星',
  14: '冥王星',
  15: '互补色',
  16: '日出',
  17: '日落',
  18: '音乐',
  19: '波浪',
  20: '海洋水母',
  21: '极光漫游',
  22: '流星回响'
}

const PLANET_GLOW_SEQUENCE = [
  { slug: 'mercury', name: '水星', r: 164, g: 174, b: 188, css: '#a4aebc' },
  { slug: 'venus', name: '金星', r: 255, g: 221, b: 154, css: '#ffdd9a' },
  { slug: 'earth', name: '地球', r: 82, g: 156, b: 255, css: '#529cff' },
  { slug: 'mars', name: '火星', r: 255, g: 111, b: 78, css: '#ff6f4e' },
  { slug: 'jupiter', name: '木星', r: 255, g: 184, b: 111, css: '#ffb86f' },
  { slug: 'saturn', name: '土星', r: 238, g: 206, b: 142, css: '#eece8e' },
  { slug: 'uranus', name: '天王星', r: 104, g: 225, b: 218, css: '#68e1da' },
  { slug: 'neptune', name: '海王星', r: 76, g: 118, b: 255, css: '#4c76ff' },
  { slug: 'pluto', name: '冥王星', r: 190, g: 150, b: 255, css: '#be96ff' }
]

function sceneDot(name, css) {
  return { name, css }
}

// ============================================================================
// 02 BUTTERFLY · 蝶身光感（运行时按状态给辉光的颜色 / 强度）
// ----------------------------------------------------------------------------
// 沿革（重要，别再走回头路）：
//   2026-09-12 定稿过「标本内部透光」方案 —— butterfly-specimen.png（黑墨外轮廓 +
//     暖白雾化内壳，36KB，与 prism 共用 800×729 裁切框）+ butterfly-prism.png
//     （多色玻璃光斑，四翼区各 3 大 + 6 中 + 10 小，145KB）。两份贴图的蝶体几何都由
//     papillon.svg「多源泛洪取外部」反推（该 SVG 无填充区域，1592 条子路径只有 71 条
//     闭合，不能靠 polygon 填充）。
//   2026-09-15：02 由「静态标本图版」改为「银蝶飞入 → 落定显形为彩蝶 → 飞离」的循环场景
//     （见 index.wxml 的 .butterfly-scene），上面两张贴图**退出 02**。
// 为什么光不能沿用 prism：光斑是沿**标本翅膀形状**烘焙的，而 02 现在落定的是一只
//   照片级 3/4 视角的彩蝶（butterfly-color.png），几何与视角都不同，叠上去必然错位；
//   银蝶剪影（butterfly-silver.png）更是另一套轮廓。所以光改为**形状无关的径向辉光**。
// 光的语义原样保住（这是「蝶 + 光」的产品内核，不能因为换素材而丢）：
//   · 色相按 mode 走 —— 原来是四档贴图都指向同一张多色图，色相其实分不开；
//     改成径向渐变后**色相终于能按 mode 分**了。四个颜色写在 WXSS 的 .glow-* 里，
//     本文件只负责把 variant 拼成类名（'glow-' + variant）。
//   · 强度 = lightBase = brightness/255（外层 .butterfly-aura 的 opacity）。
//   · 温湿度告警强制朱砂（variant 直接给 vermilion），且不受亮度影响。
// 零素材、零包体：辉光是 CSS radial-gradient，不再需要任何图片文件。
// ⚠️ 命名注意：不要叫 butterfly-glow —— WXSS 里已有 @keyframes butterfly-glow
//    （封面小蝴蝶标记的发光动画，跟这里是两个东西），同名会让后人困惑。
// TODO(待清): butterfly-line.png(237KB) / butterfly-light-{core,amber,moss,vermilion}.png
//   (~348KB) / butterfly-ink.png(11KB) 早已无引用；本次又新增 butterfly-specimen.png(36KB)
//   与 butterfly-prism.png(145KB) 两份无引用素材（原图备份在 backup_assets_20260915/）。
//   真机验证飞行场景 OK 后一并清理，可回收约 780KB。
// ============================================================================
const BUTTERFLY_LIGHT_BY_MODE = {
  0: '',            // 全灭：不亮
  1: 'core',        // 全亮
  2: 'amber',       // 逐颗扫描
  3: 'amber',       // 彩虹
  4: 'amber',       // 演示
  5: 'core',        // 九星呼吸
  16: 'amber',      // 日出
  17: 'amber',      // 日落
  20: 'moss',       // 海洋水母
  21: 'moss',       // 极光漫游
  22: 'vermilion'   // 流星回响
}
const BUTTERFLY_LIGHT_ALERT = 'vermilion'
const BUTTERFLY_LIGHT_DEFAULT = 'amber'
// 2026-09-15 删：BUTTERFLY_NAME('Papillon') 只喂 butterflyStage.specimenName，
// 而它渲染出来的那一行与 02 的 section-latin「Papilio luminis · 暖光」几乎同名、
// 且紧挨着，读成重复。该行已从 index.wxml 移除，常量与 specimenName 字段一并去掉。

// 该 mode 对应哪一档光感；0（全灭）返回空串 = 不亮
function butterflyLightVariant(mode, alertsActive) {
  if (alertsActive) {
    return BUTTERFLY_LIGHT_ALERT
  }
  const numeric = Number(mode)
  if (Object.prototype.hasOwnProperty.call(BUTTERFLY_LIGHT_BY_MODE, numeric)) {
    return BUTTERFLY_LIGHT_BY_MODE[numeric]
  }
  // 行星 6–14 以及任何未知 mode 都落到暖光
  return BUTTERFLY_LIGHT_DEFAULT
}

// 该档光感对应的辉光类名。颜色值本身写在 WXSS 的 .glow-* 里（那里 rpx 才会被编译），
// 这里只负责拼类名 —— 所以别在这边再维护一份 RGB，两边迟早会漂。
// variant 为空串（mode 0 = 全灭）时返回空类名：没有类就没有 background-image，一点光都不给。
function butterflyGlowClass(variant) {
  return variant ? 'glow-' + variant : ''
}

// 标本号：取设备标识末 6 位十六进制，格式化为 XXXX-XX。
// iOS 给的是系统 UUID、Android 给的是 MAC，两者都能取出稳定后缀；
// 取不到就返回空串，界面不显示标本号（不把整串 UUID 当标本号摊在首页）。
function butterflySpecimenNo(rawId) {
  const hex = String(rawId || '').replace(/[^0-9a-f]/gi, '')
  if (hex.length < 6) {
    return ''
  }
  const tail = hex.slice(-6).toUpperCase()
  return `${tail.slice(0, 4)}-${tail.slice(4)}`
}

function planetIconPath(slug) {
  return `/assets/assets_planet_backup/planet_${slug}.png`
}

const BASIC_EFFECT_OPTIONS = [
  { command: 'off', mode: 0, name: '收翼', desc: '全部熄灭', dots: [sceneDot('暗光', '#cbd5e1')] },
  { command: 'full', mode: 1, name: '展翼', desc: '双翼全亮', dots: [sceneDot('月白', '#ffffff'), sceneDot('银白', '#f7f9fc'), sceneDot('暖白', '#fff8ec')] },
  { command: 'rainbow', mode: 3, name: '流彩', desc: '彩虹流动', dots: [sceneDot('红', '#ff3b4f'), sceneDot('橙', '#ffbe3d'), sceneDot('绿', '#38d66b'), sceneDot('青', '#34d9ef'), sceneDot('蓝', '#426dff'), sceneDot('紫', '#a64cff')] },
  { command: 'demo', mode: 4, name: '飞舞', desc: '演示灯效', dots: [sceneDot('左翼', '#ff6b7a'), sceneDot('右翼', '#2dcdb5'), sceneDot('星光', '#a878ff')] },
  { command: 'scan', mode: 2, name: '巡游', desc: '逐颗编号', dots: [sceneDot('暮蓝', '#172033'), sceneDot('雾灰', '#7b8493'), sceneDot('珊瑚', '#ff6b7a')] },
  { command: 'default', mode: 5, name: '星栖', desc: '九星轻呼吸', dots: PLANET_GLOW_SEQUENCE.map(item => sceneDot(item.name, item.css)) },
  { command: 'jellyfish', mode: 20, name: '海洋水母', desc: '深海轻呼吸', dots: [sceneDot('水母青', '#55e7e0'), sceneDot('深海蓝', '#3154c8'), sceneDot('触须紫', '#a775ff')] },
  { command: 'aurora', mode: 21, name: '极光漫游', desc: '绿青流光', dots: [sceneDot('极光绿', '#66edb0'), sceneDot('冰青', '#58dce8'), sceneDot('玫紫', '#d889ff')] },
  { command: 'meteor', mode: 22, name: '流星回响', desc: '双翼彗尾', dots: [sceneDot('暖彗', '#ff9a4d'), sceneDot('夜空', '#304caa'), sceneDot('冷彗', '#72dcff')] }
]

const PLANET_EFFECT_OPTIONS = [
  { command: 'planetMercury', mode: 6, name: '水星', icon: planetIconPath('mercury') },
  { command: 'planetVenus', mode: 7, name: '金星', icon: planetIconPath('venus') },
  { command: 'planetEarth', mode: 8, name: '地球', icon: planetIconPath('earth') },
  { command: 'planetMars', mode: 9, name: '火星', icon: planetIconPath('mars') },
  { command: 'planetJupiter', mode: 10, name: '木星', icon: planetIconPath('jupiter') },
  { command: 'planetSaturn', mode: 11, name: '土星', icon: planetIconPath('saturn') },
  { command: 'planetUranus', mode: 12, name: '天王星', icon: planetIconPath('uranus') },
  { command: 'planetNeptune', mode: 13, name: '海王星', icon: planetIconPath('neptune') },
  { command: 'planetPluto', mode: 14, name: '冥王星', icon: planetIconPath('pluto') }
]

// 太阳系排布按截图手工摆位，保留九大行星按钮命令不变。
const PLANET_ORBIT_CENTER_X = 351
const PLANET_ORBIT_CENTER_Y = 420
const PLANET_COL = [
  { size: 82,  x:  0.04, y: -0.44 }, // 水星
  { size: 116, x:  0.42, y:  0.33 }, // 金星
  { size: 116, x: -0.54, y: -0.03 }, // 地球
  { size: 112, x:  0.58, y: -0.29 }, // 火星
  { size: 138, x: -0.12, y:  0.63 }, // 木星
  { size: 150, x: -0.44, y: -0.58 }, // 土星
  { size: 116, x:  0.76, y:  0.20 }, // 天王星
  { size: 116, x: -0.77, y:  0.36 }, // 海王星
  { size: 88,  x:  0.40, y: -0.78 }  // 冥王星
]

PLANET_EFFECT_OPTIONS.forEach((item, index) => {
  const p = PLANET_COL[index] || { size: 120, x: 0, y: 0 }
  const x = PLANET_ORBIT_CENTER_X + p.x * 351
  const y = PLANET_ORBIT_CENTER_Y + p.y * 420
  item.orbitStyle = `left: ${Math.round(x)}rpx; top: ${Math.round(y)}rpx; width: ${p.size}rpx; height: ${p.size}rpx;`
  item.iconStyle = `width: ${p.size}rpx; height: ${p.size}rpx;`
  item.color = (PLANET_GLOW_SEQUENCE[index] && PLANET_GLOW_SEQUENCE[index].css) || '#529cff'
})

const MODE_BY_COMMAND = {
  default: 5,
  off: 0,
  full: 1,
  scan: 2,
  rainbow: 3,
  demo: 4,
  jellyfish: 20,
  aurora: 21,
  meteor: 22,
  planetMercury: 6,
  planetVenus: 7,
  planetEarth: 8,
  planetMars: 9,
  planetJupiter: 10,
  planetSaturn: 11,
  planetUranus: 12,
  planetNeptune: 13,
  planetPluto: 14
}

const RAINBOW_FRAME_MS = 60
const DEMO_FRAME_MS = 120
const PLANET_FRAME_MS = 90
const DEFAULT_FRAME_MS = 80
const JELLYFISH_FRAME_MS = 90
const AURORA_FRAME_MS = 100
const METEOR_FRAME_MS = 70
const DEFAULT_BREATH_FRAMES = 96
const DEFAULT_BREATH_HALF_FRAMES = DEFAULT_BREATH_FRAMES / 2
const DEFAULT_BREATH_MIN_VALUE = 10
const DEFAULT_BREATH_MAX_VALUE = 96
const SIMULATION_INTERVAL_MS = 160
const COLOR_WHEEL_MARKER_RADIUS_PERCENT = 44
const COLOR_WHEEL_CENTER_RADIUS_RATIO = 0.42
const BRIGHTNESS_RING_MARKER_RADIUS_PERCENT = 45
const PREVIEW_LED_MIN_VISIBLE_CHANNEL = 150
// 温湿度档位边界（唯一来源，V2.0_design_tokens.md §2.6）：图标切图 + tier 标签 + 告警点共用
// 温度 4 档：<=16 Cold · 16–26 Comfort · 26–30 Warm · >=30 Hot
// 湿度 3 档：<40 Dry · 40–65 Comfort · >65 Humid
const TEMPERATURE_COLD_C = 16
const TEMPERATURE_WARM_C = 26
const TEMPERATURE_WARNING_C = 30
const HUMIDITY_DRY_PERCENT = 40
const HUMIDITY_WARNING_PERCENT = 65

// 状态包第 0 字节（协议版本）从 4 起，固件才理解两件新事：
//   · flags BIT7 = 夜间休眠
//   · 0x23 的 00:00/00:00 = 时刻省略，只校时钟
// 老固件会把 00:00/00:00 当成"日出 = 日落 = 午夜"放行 —— 结果是每天
// 00:00~00:02 命中，半夜放一次日出。所以「时刻省略」帧必须按版本门禁，
// 版本未知时也绝不能发（保守优先：宁可这次不校时钟，也不能配个假时刻）。
const SUN_CLOCK_ONLY_STATUS_VERSION = 4

const STATUS_FLAGS = {
  sensorAvailable: 0x01,
  sensorReadOk: 0x02,
  bleConnected: 0x04,
  notifyEnabled: 0x08,
  filterReady: 0x10,
  temperatureWarning: 0x20,
  humidityWarning: 0x40,
  // 状态标志字节最后一位。固件 V45 昼夜作息：夜间静置满 1 小时后灭灯待机，
  // 期间 BLE 仍在线、手机随时可连，连上即苏醒。老固件该位恒 0，按未知位
  // 忽略即可，行为不变。
  nightAsleep: 0x80
}

const ENV_ALERT_FLAGS = {
  temperatureActive: 0x01,
  humidityActive: 0x02,
  fastFlash: 0x04
}

// 状态包第 15 字节的 Wi-Fi 配置反馈位（固件 papillon_ble.c 写入）。
// 让小程序无需看串口日志，也能知道"电子蝴蝶的网络是否配置成功"。
const WIFI_STATUS = {
  credReceived: 0x01,
  connected: 0x02,
  credSaved: 0x04,
  error: 0x08
}

const TEMPERATURE_ALERT_COLORS = [
  { upper: 33, color: { r: 255, g: 180, b: 142 } },
  { upper: 35, color: { r: 255, g: 122, b: 102 } },
  { upper: Infinity, color: { r: 255, g: 88, b: 71 } }
]

const HUMIDITY_ALERT_COLORS = [
  { upper: 70, color: { r: 127, g: 223, b: 196 } },
  { upper: 80, color: { r: 43, g: 196, b: 164 } },
  { upper: Infinity, color: { r: 26, g: 159, b: 132 } }
]

const PLANET_BREATH_MIN = [18, 24, 20, 22, 18, 16, 18, 16, 14]
const PLANET_BREATH_MAX = [108, 142, 132, 148, 120, 112, 126, 118, 104]
const PLANET_SPEED = [5, 4, 3, 4, 2, 2, 3, 2, 1]
const PLANET_TAIL = [2, 3, 4, 3, 5, 5, 4, 5, 3]

const CONTROL_SCOPES = {
  active: 'active',
  all: 'all'
}

const QUICK_COLORS = [
  { name: '珊瑚', r: 255, g: 107, b: 122, css: '#ff6b7a' },
  { name: '蜜桃', r: 255, g: 179, b: 128, css: '#ffb380' },
  { name: '薄荷', r: 56, g: 198, b: 167, css: '#38c6a7' },
  { name: '湖蓝', r: 76, g: 154, b: 255, css: '#4c9aff' },
  { name: '紫藤', r: 168, g: 120, b: 255, css: '#a878ff' },
  { name: '月白', r: 255, g: 255, b: 255, css: '#ffffff' }
]

const LED_COUNT_PER_WING = 12
const BOARD_LED_POSITIONS = {
  A: [
    { ref: 'U2', x: 39.0, y: 43.2, rotation: 180 },
    { ref: 'U3', x: 30.7, y: 55.7, rotation: 270 },
    { ref: 'U7', x: 41.9, y: 61.9, rotation: 270 },
    { ref: 'U8', x: 29.8, y: 68.9, rotation: 90 },
    { ref: 'U11', x: 22.9, y: 56.8, rotation: 90 },
    { ref: 'U12', x: 26.1, y: 43.6, rotation: 180 },
    { ref: 'U16', x: 16.4, y: 27.5, rotation: 90 },
    { ref: 'U17', x: 18.6, y: 15.9, rotation: 90 },
    { ref: 'U20', x: 16.8, y: 5.7, rotation: 90 },
    { ref: 'U21', x: 29.3, y: 15.9, rotation: 270 },
    { ref: 'U25', x: 37.8, y: 28.2, rotation: 270 },
    { ref: 'U26', x: 27.4, y: 31.8, rotation: 0 }
  ],
  B: [
    { ref: 'U1', x: 61.0, y: 43.2, rotation: 0 },
    { ref: 'U4', x: 69.3, y: 55.7, rotation: 270 },
    { ref: 'U5', x: 58.1, y: 61.9, rotation: 270 },
    { ref: 'U6', x: 68.5, y: 68.9, rotation: 0 },
    { ref: 'U9', x: 77.1, y: 56.8, rotation: 90 },
    { ref: 'U10', x: 73.3, y: 44.5, rotation: 90 },
    { ref: 'U14', x: 83.6, y: 28.2, rotation: 90 },
    { ref: 'U15', x: 81.4, y: 15.9, rotation: 90 },
    { ref: 'U18', x: 83.2, y: 6.1, rotation: 180 },
    { ref: 'U19', x: 70.7, y: 15.9, rotation: 270 },
    { ref: 'U23', x: 62.2, y: 28.2, rotation: 270 },
    { ref: 'U24', x: 72.6, y: 31.8, rotation: 0 }
  ]
}

function normalizeUuid(uuid) {
  return (uuid || '').toLowerCase()
}

function looksLikePapillonName(name) {
  return name === DEVICE_NAME || name.indexOf(`${DEVICE_NAME}-`) === 0 || name.indexOf(`${DEVICE_NAME}_`) === 0
}

function bytesToBuffer(bytes) {
  return new Uint8Array(bytes).buffer
}

function bufferToHex(buffer) {
  return Array.prototype.map.call(new Uint8Array(buffer), item => {
    return item.toString(16).padStart(2, '0').toUpperCase()
  }).join(' ')
}

function formatLed(value) {
  if (value === 0xff) {
    return '-'
  }
  return `No.${value + 1}`
}

function formatSigned(value) {
  if (!Number.isFinite(value)) {
    return '--'
  }
  return `${value >= 0 ? '+' : ''}${value.toFixed(2)}`
}

function parseDecimal(value) {
  const text = String(value || '').trim()
  if (!text) {
    return null
  }

  const number = Number(text)
  return Number.isFinite(number) ? number : null
}

function clampOffset(offset) {
  const scaled = Math.round(offset * 100)
  return Math.max(-32768, Math.min(32767, scaled))
}

function clampNumber(value, min, max) {
  const number = Number(value)
  if (!Number.isFinite(number)) {
    return min
  }
  return Math.max(min, Math.min(max, number))
}

function toSignedOffsetBytes(offsetX100) {
  return [offsetX100 & 0xff, (offsetX100 >> 8) & 0xff]
}

function offsetTextFromX100(valueX100, unit) {
  return `${formatSigned(valueX100 / 100)} ${unit}`
}

function temperatureStateText(value, ready) {
  if (!ready || !Number.isFinite(value)) {
    return '等待'
  }
  if (value <= TEMPERATURE_COLD_C) {
    return '偏冷'
  }
  if (value >= TEMPERATURE_WARNING_C) {
    return '高温'
  }
  if (value > TEMPERATURE_WARM_C) {
    return '偏暖'
  }
  return '舒适'
}

function temperatureStateTone(value, ready) {
  if (!ready || !Number.isFinite(value)) {
    return 'waiting'
  }
  if (value <= TEMPERATURE_COLD_C) {
    return 'cold'
  }
  if (value >= TEMPERATURE_WARNING_C) {
    return 'hot'
  }
  if (value > TEMPERATURE_WARM_C) {
    return 'warm'
  }
  return 'comfort'
}

function humidityStateText(value, ready) {
  if (!ready || !Number.isFinite(value)) {
    return '等待'
  }
  if (value < HUMIDITY_DRY_PERCENT) {
    return '偏干'
  }
  if (value > HUMIDITY_WARNING_PERCENT) {
    return '高湿'
  }
  return '舒适'
}

function humidityStateTone(value, ready) {
  if (!ready || !Number.isFinite(value)) {
    return 'waiting'
  }
  if (value < HUMIDITY_DRY_PERCENT) {
    return 'dry'
  }
  if (value > HUMIDITY_WARNING_PERCENT) {
    return 'humid'
  }
  return 'comfort'
}

// tier 拉丁标签：由 tone 派生（单一档位源，不另开阈值表）。
// 未读数用 em dash，图鉴里表示「本格无记录」，不新造词、不撒谎。
// ⚠️ 2026-09-15（用户定）：值是**首字母大写**（Cold/Comfort/Warm/Hot/Dry/Humid），
//    与 02 的 Specimen No.、07 的 Sunset/Sunrise 同一套「图版标注」语汇 ——
//    全大写读起来像技术标志，首字母大写才像图鉴上的普通名词。
//    这里只改**显示文本**；逻辑侧一律认 `tone`（小写 cold/comfort/…），
//    所以改大小写不影响任何判断。同时 `.env-readout-tier-text` 的
//    `text-transform: uppercase` 必须删掉，否则样式会把文字又顶成全大写。
const READING_TIER_TEXT = {
  cold: 'Cold',
  comfort: 'Comfort',
  warm: 'Warm',
  hot: 'Hot',
  dry: 'Dry',
  humid: 'Humid',
  waiting: '—'
}

function readingTierText(tone) {
  return READING_TIER_TEXT[tone] || READING_TIER_TEXT.waiting
}

// 05 ENVIRONMENT 读数（V2.0_design_tokens.md §2.6 tier + §5.7 Readout，2026-09-13 按冻结稿落地）：
// tone 是唯一档位源 —— 图标切图（assets/icons/{temperature,humidity}-{tone}.svg）、
// tier 拉丁标签、tier 方点、告警线全部从它派生，不再各写一套阈值
// （历史 bug：图标档用 18/26、感受词用 18/30，两套漂移）。
// 变色点 = 档位边界（温度 16/26/30°C，湿度 40/65%），不会出现"图标已变色却没告警"的错位。
// 素材色 = V2 令牌（icon fill 已固化，换皮不用改 JS）：
//   waiting ink-32 #ABA393 · cold ink-48 #898275 · comfort moss #66755A ·
//   warm/dry ochre #C28A3B · hot vermilion #B5394A · humid ink-80 #453F38
// 全部是为 PAPER 底设计的墨/赭/苔色，不引入蓝、不引入青色。

function environmentStateText(temperatureText, humidityText, ready) {
  if (!ready) {
    return '等待温湿度'
  }
  if (temperatureText === '舒适' && humidityText === '舒适') {
    return '环境舒适'
  }
  return `${temperatureText} · ${humidityText}`
}

function gaugeStyle(percent) {
  const value = clampNumber(percent, 0, 100)
  return `width: ${Math.round(value)}%;`
}

function gaugeMarkerStyle(percent) {
  const value = clampNumber(percent, 0, 100)
  return `left: ${Math.round(value)}%;`
}

function temperatureGaugePercent(value, ready) {
  if (!ready || !Number.isFinite(value)) {
    return 0
  }
  return clampNumber(((value - 10) / 30) * 100, 0, 100)
}

function humidityGaugePercent(value, ready) {
  if (!ready || !Number.isFinite(value)) {
    return 0
  }
  return clampNumber(value, 0, 100)
}

function boardLightSummaryText(flags, hasStatus) {
  if (!hasStatus) {
    return '等待状态'
  }

  if (flags.temperatureAlertActive && flags.humidityAlertActive) {
    return '左翼温度 · 右翼湿度'
  }
  if (flags.humidityAlertActive) {
    return '全翼高湿提示'
  }
  if (flags.temperatureAlertActive) {
    return '全翼高温提示'
  }

  return '室内环境正常'
}

function boardLightItemText(active, hasStatus, activeText) {
  if (!hasStatus) {
    return '等待'
  }
  return active ? activeText : '正常'
}

function alertStageText(flags) {
  if (flags.envAlertFastFlash) {
    return '快闪提示'
  }
  if (flags.temperatureAlertActive || flags.humidityAlertActive) {
    return '轻呼吸'
  }
  return '原灯效'
}

function bytesToHex(bytes) {
  return bytes.map(item => item.toString(16).padStart(2, '0').toUpperCase()).join(' ')
}

function componentToHex(value) {
  return clampNumber(Math.round(value), 0, 255).toString(16).padStart(2, '0').toUpperCase()
}

function rgbToHex(color) {
  return `#${componentToHex(color.r)}${componentToHex(color.g)}${componentToHex(color.b)}`
}

function rgbToCss(color) {
  return `rgb(${Math.round(color.r)}, ${Math.round(color.g)}, ${Math.round(color.b)})`
}

function hsvToRgb(hue, saturation, value) {
  const h = ((clampNumber(hue, 0, 360) % 360) + 360) % 360
  const s = clampNumber(saturation, 0, 100) / 100
  const v = clampNumber(value, 0, 100) / 100
  const c = v * s
  const x = c * (1 - Math.abs((h / 60) % 2 - 1))
  const m = v - c
  let r1 = 0
  let g1 = 0
  let b1 = 0

  if (h < 60) {
    r1 = c
    g1 = x
  } else if (h < 120) {
    r1 = x
    g1 = c
  } else if (h < 180) {
    g1 = c
    b1 = x
  } else if (h < 240) {
    g1 = x
    b1 = c
  } else if (h < 300) {
    r1 = x
    b1 = c
  } else {
    r1 = c
    b1 = x
  }

  return {
    r: Math.round((r1 + m) * 255),
    g: Math.round((g1 + m) * 255),
    b: Math.round((b1 + m) * 255)
  }
}

function rgbToHsv(color) {
  const r = clampNumber(color.r, 0, 255) / 255
  const g = clampNumber(color.g, 0, 255) / 255
  const b = clampNumber(color.b, 0, 255) / 255
  const max = Math.max(r, g, b)
  const min = Math.min(r, g, b)
  const delta = max - min
  let hue = 0

  if (delta !== 0) {
    if (max === r) {
      hue = 60 * (((g - b) / delta) % 6)
    } else if (max === g) {
      hue = 60 * ((b - r) / delta + 2)
    } else {
      hue = 60 * ((r - g) / delta + 4)
    }
  }

  if (hue < 0) {
    hue += 360
  }

  return {
    h: Math.round(hue),
    s: max === 0 ? 0 : Math.round((delta / max) * 100),
    v: Math.round(max * 100)
  }
}

function scaleRgb(color, brightness) {
  const factor = clampNumber(brightness, 0, 255) / 255
  return {
    r: Math.round(color.r * factor),
    g: Math.round(color.g * factor),
    b: Math.round(color.b * factor)
  }
}

function scaleRgbValue(color, value) {
  const factor = clampNumber(value, 0, 255) / 255
  return {
    r: Math.round(color.r * factor),
    g: Math.round(color.g * factor),
    b: Math.round(color.b * factor)
  }
}

function triangleWave(frame, frames) {
  const safeFrames = Math.max(2, frames)
  const half = safeFrames / 2
  let phase = frame % safeFrames
  if (phase > half) {
    phase = safeFrames - phase
  }
  return Math.round(phase * 255 / half)
}

function alertIntensity(frame, fastFlash) {
  if (fastFlash) {
    return frame % 2 === 0 ? 255 : 18
  }
  return 36 + Math.round(triangleWave(frame, 96) * 112 / 255)
}

function colorForStops(stops, value) {
  const matched = stops.find(item => value <= item.upper) || stops[stops.length - 1]
  return matched.color
}

function temperatureAlertColor(value) {
  return colorForStops(TEMPERATURE_ALERT_COLORS, value)
}

function humidityAlertColor(value) {
  return colorForStops(HUMIDITY_ALERT_COLORS, value)
}

function defaultBreathState(frame) {
  const colorIndex = Math.floor(frame / DEFAULT_BREATH_FRAMES) % PLANET_GLOW_SEQUENCE.length
  let phase = frame % DEFAULT_BREATH_FRAMES
  if (phase > DEFAULT_BREATH_HALF_FRAMES) {
    phase = DEFAULT_BREATH_FRAMES - phase
  }
  const value = DEFAULT_BREATH_MIN_VALUE +
    (DEFAULT_BREATH_MAX_VALUE - DEFAULT_BREATH_MIN_VALUE) * phase / DEFAULT_BREATH_HALF_FRAMES
  const planet = PLANET_GLOW_SEQUENCE[colorIndex]

  return {
    colorIndex,
    planet,
    breathValue: value,
    color: scaleRgbValue(planet, value)
  }
}

function planetIndexFromMode(mode) {
  return mode >= 6 && mode <= 14 ? mode - 6 : -1
}

function planetLedState(mode, side, index, frame, brightness) {
  const planetIndex = planetIndexFromMode(mode)
  const planet = PLANET_GLOW_SEQUENCE[planetIndex]
  const wave = triangleWave(frame + planetIndex * 7, 64)
  const baseValue = PLANET_BREATH_MIN[planetIndex] +
    Math.round((PLANET_BREATH_MAX[planetIndex] - PLANET_BREATH_MIN[planetIndex]) * wave / 255)
  let color = scaleRgbValue(planet, baseValue)

  const headA = (frame * PLANET_SPEED[planetIndex] + planetIndex) % LED_COUNT_PER_WING
  const headB = (LED_COUNT_PER_WING - 1) -
    ((frame * PLANET_SPEED[planetIndex] + planetIndex * 2) % LED_COUNT_PER_WING)
  const tail = PLANET_TAIL[planetIndex]

  for (let i = 0; i <= tail; i += 1) {
    const value = 255 - Math.round(i * 150 / (tail + 1))
    const indexA = (headA + LED_COUNT_PER_WING - i) % LED_COUNT_PER_WING
    const indexB = (headB + i) % LED_COUNT_PER_WING
    if ((side === 'A' && index === indexA) || (side === 'B' && index === indexB)) {
      color = scaleRgbValue(planet, value)
      break
    }
  }

  return { color: scaleRgb(color, brightness), active: true }
}

function jellyfishLedState(side, index, frame, brightness) {
  const breath = triangleWave(frame, 96)
  const tentacle = (index + Math.floor(frame / 8)) % 4 === 0
  const ripple = triangleWave(frame * 2 + index * 11, 64)
  const value = tentacle
    ? 10 + breath * 19 / 255 + ripple * 13 / 255
    : 2 + breath * 3 / 255
  const violet = index % 4 >= 2
  const hue = violet ? (side === 'A' ? 272 : 292) : (side === 'A' ? 184 : 202)
  const color = hsvToRgb(hue, 100, value)
  return { color: scaleRgb(color, brightness), active: true }
}

function auroraLedState(side, index, frame, brightness) {
  const sideIndex = side === 'A' ? index : LED_COUNT_PER_WING - index
  const wave = triangleWave(frame + sideIndex * 13, 72)
  const breath = triangleWave(frame, 128)
  const value = 3 + breath * 6 / 255 + wave * 19 / 255
  const hue = side === 'A'
    ? 142 + ((Math.floor(frame / 4) + index * 10) % 92)
    : 158 + ((Math.floor(frame / 5) + sideIndex * 10) % 82)
  return { color: scaleRgb(hsvToRgb(hue, 100, value), brightness), active: true }
}

function meteorLedState(side, index, frame, brightness) {
  const head = side === 'A'
    ? frame % LED_COUNT_PER_WING
    : (LED_COUNT_PER_WING - 1) - (frame % LED_COUNT_PER_WING)
  const distance = side === 'A'
    ? (head + LED_COUNT_PER_WING - index) % LED_COUNT_PER_WING
    : (index + LED_COUNT_PER_WING - head) % LED_COUNT_PER_WING
  if (distance <= 4) {
    const value = 100 - distance * 34
    const color = side === 'A' ? { r: 255, g: 154, b: 76 } : { r: 100, g: 210, b: 255 }
    return { color: scaleRgbValue(color, value * brightness / 255), active: true }
  }
  return { color: scaleRgb({ r: 18, g: 30, b: 76 }, brightness * 90 / 255), active: true }
}

function ledPackageStyle(position) {
  return [
    `left:${position.x}%`,
    `top:${position.y}%`,
    `transform:rotate(${position.rotation || 0}deg)`
  ].join(';')
}

function ledGlowStyle(color, active) {
  const maxChannel = Math.max(color.r, color.g, color.b)
  const factor = active && maxChannel > 0 && maxChannel < PREVIEW_LED_MIN_VISIBLE_CHANNEL
    ? PREVIEW_LED_MIN_VISIBLE_CHANNEL / maxChannel
    : 1
  const previewColor = {
    r: clampNumber(Math.round(color.r * factor), 0, 255),
    g: clampNumber(Math.round(color.g * factor), 0, 255),
    b: clampNumber(Math.round(color.b * factor), 0, 255)
  }
  const glow = active ? 48 : 8
  const alpha = active ? 0.92 : 0.18
  const softAlpha = active ? 0.42 : 0.08
  const opacity = active ? 1 : 0.18
  return [
    `background:rgb(${previewColor.r}, ${previewColor.g}, ${previewColor.b})`,
    `box-shadow:0 0 14rpx rgba(${previewColor.r}, ${previewColor.g}, ${previewColor.b}, ${alpha}), 0 0 ${glow}rpx rgba(${previewColor.r}, ${previewColor.g}, ${previewColor.b}, ${softAlpha})`,
    `opacity:${opacity}`
  ].join(';')
}

function colorWheelMarkerStyle(hue, saturation) {
  const radius = clampNumber(saturation, 0, 100) / 100 * COLOR_WHEEL_MARKER_RADIUS_PERCENT
  const radians = clampNumber(hue, 0, 360) * Math.PI / 180
  const left = 50 + Math.cos(radians) * radius
  const top = 50 + Math.sin(radians) * radius
  return `left:${left.toFixed(2)}%;top:${top.toFixed(2)}%;`
}

function brightnessDegrees(value) {
  return Math.round(clampNumber(value, 0, 255) * 360 / 255)
}

function brightnessRingMarkerStyle(value) {
  const degrees = brightnessDegrees(value)
  const radians = degrees * Math.PI / 180
  const left = 50 + Math.sin(radians) * BRIGHTNESS_RING_MARKER_RADIUS_PERCENT
  const top = 50 - Math.cos(radians) * BRIGHTNESS_RING_MARKER_RADIUS_PERCENT
  return `left:${left.toFixed(2)}%;top:${top.toFixed(2)}%;`
}

function brightnessRingStyle(value) {
  const degrees = brightnessDegrees(value)
  return [
    'background:',
    `conic-gradient(rgba(255,255,255,0) 0deg, rgba(255,255,255,0) ${degrees}deg, #e4eaf2 ${degrees}deg, #e4eaf2 360deg),`,
    'conic-gradient(#05070a 0deg, #ffffff 360deg)'
  ].join('')
}

function brightnessControlState(value) {
  const nextValue = clampNumber(Math.round(value), 0, 255)
  return {
    brightnessDraft: nextValue,
    brightnessDegrees: brightnessDegrees(nextValue),
    brightnessRingStyle: brightnessRingStyle(nextValue),
    brightnessRingMarkerStyle: brightnessRingMarkerStyle(nextValue)
  }
}

function colorControlState(color) {
  const hsv = rgbToHsv(color)
  return {
    selectedColor: color,
    selectedColorCss: rgbToCss(color),
    selectedColorText: rgbToHex(color),
    paletteHue: hsv.h,
    paletteSaturation: hsv.s,
    paletteValue: hsv.v,
    colorWheelMarkerStyle: colorWheelMarkerStyle(hsv.h, hsv.s)
  }
}

function touchPointFromEvent(event) {
  const touch = (event.touches && event.touches[0]) || (event.changedTouches && event.changedTouches[0])
  if (!touch) {
    return null
  }
  return {
    x: touch.clientX,
    y: touch.clientY
  }
}

function frameFromElapsed(startedAt, frameMs) {
  const now = Date.now()
  const start = Number(startedAt) || now
  return Math.max(0, Math.floor((now - start) / frameMs))
}

function describeProperties(properties) {
  const names = []
  if (properties.read) {
    names.push('read')
  }
  if (properties.write) {
    names.push('write')
  }
  if (properties.writeNoResponse) {
    names.push('writeNoResponse')
  }
  if (properties.notify) {
    names.push('notify')
  }
  if (properties.indicate) {
    names.push('indicate')
  }
  return names.length ? names.join(' / ') : '未知'
}

function createDefaultOtaState() {
  return {
    capable: false,
    unsupported: false,
    busy: false,
    state: 'idle',
    // 章头两态：headLive=有可用更新（整行反白）；canExpand=可展开下拉。
    // 两者都由 outdated / busy 派生，见 buildOtaViewState。
    headLive: false,
    canExpand: false,
    // 凭据就绪 = NVS 已存（上次升级存过）或本次已下发到 BLE 缓冲。
    // 就绪时 update 只发 0x19，不需要再走配网。
    directUpgrade: false,
    canSubmit: false,
    // latestVersion 显示用字符串：默认填 fallback，每次 buildOtaViewState 会按云端
    // 缓存覆盖。云端不可达且缓存空时一直保持 fallback 不变。
    latestVersion: OTA_FALLBACK_LATEST_VERSION,
    // 强制升级提示：true 时即便 version_code 一致也视为 outdated
    forceUpdate: false,
    // 更新说明：云端 manifest.release_notes，UI 可选显示
    releaseNotes: '',
    deviceVersion: '未知',
    outdated: false,
    progressPercent: 0,
    progressTitle: '准备升级',
    progressFillClass: '',
    detail: '升级时会临时连接 Wi-Fi'
  }
}

// Wi-Fi 配置（08 章独立折叠区）视图状态。
// 2026-09-13 从 ota 状态里拆出来：配网是 OTA 的上游能力，不是 OTA 的一部分。
// 草稿（ssid/password）来自 this._wifiInput，设备侧事实来自 session.flags。
function createDefaultWifiState() {
  return {
    ssid: '',
    password: '',
    passwordVisible: false,
    statusText: '未配置',
    statusTone: 'idle',
    canSubmit: false,
    // 凭据就绪：设备已存 NVS 或本次已下发（update 可直接点）
    credReady: false,
    busy: false,
    errorText: ''
  }
}

function createDefaultSunState() {
  return {
    lat: String(SUN_DEFAULT_LOCATION.lat),
    lng: String(SUN_DEFAULT_LOCATION.lng),
    locationName: SUN_DEFAULT_LOCATION.name,
    fetching: false,
    fetched: false,
    errorText: '',
    sunriseText: '--:--',
    sunsetText: '--:--',
    sunriseIso: '',
    sunsetIso: '',
    sunDateKey: '',
    // 定位提示行：「点击获取所在位置…」/「未获得定位授权 · 当前按上海市计算 · 点击重试」。
    // 只在定位不可用时才非空 —— 正常路径（已授权、定位成功）这一行不渲染，等于零新增 UI。
    locateHintText: '',
    geoReady: false,
    dayLengthText: '',
    dayLengthSeconds: 0,
    windowLabel: '未在日出日落窗口',
    windowKey: 'none',
    inSunriseWindow: false,
    inSunsetWindow: false,
    minutesToSunrise: null,
    minutesToSunset: null,
    cloudAvailable: typeof wx !== 'undefined' && !!wx.cloud,
    lastFetchedAt: 0,
    isManual: false,
    // 预约明日：booking=请求中；bookedOnKey=预约当天的日期（用于「一天只能点一次」）；
    // bookedDateKey=已预约的目标日期（明日）；tomorrow*Iso=明日时间
    booking: false,
    bookedOnKey: '',
    bookedDateKey: '',
    tomorrowSunriseIso: '',
    tomorrowSunsetIso: ''
  }
}

function pad(n) {
  return String(n).padStart(2, '0')
}

function formatUptime(seconds) {
  const total = Math.max(0, Math.floor(Number(seconds) || 0))
  const days = Math.floor(total / 86400)
  const hours = Math.floor((total % 86400) / 3600)
  const minutes = Math.floor((total % 3600) / 60)
  const secs = total % 60
  if (days > 0) {
    return `${days} 天 ${hours} 小时`
  }
  if (hours > 0) {
    return `${hours} 小时 ${pad(minutes)} 分`
  }
  if (minutes > 0) {
    return `${minutes} 分 ${pad(secs)} 秒`
  }
  return `${secs} 秒`
}

// 把状态包里的 Wi-Fi 配置位翻译成一句话，给用户在 OTA 面板直接看到结果。
function buildWifiStatusText(credReceived, connected, credSaved, error) {
  if (error && !credReceived) {
    return '凭据无效，请检查 SSID / 密码'
  }
  if (error) {
    return 'Wi-Fi 连接失败，请检查密码或信号'
  }
  if (connected) {
    return credSaved ? '本次升级已联网，凭据已保存' : '本次升级已联网'
  }
  if (credSaved) {
    return '凭据已保存'
  }
  if (credReceived) {
    return '已收到 Wi-Fi 凭据'
  }
  return '未配置'
}

function buildWifiStatusTone(credReceived, connected, credSaved, error) {
  // 失败优先，但「已收到凭据」为真时说明配网其实成了（固件那几位是 OR 累加，
  // 先报 err、后收到合法凭据时会同时为真）—— 与 buildWifiStatusText 判据对齐。
  if (error && !credReceived) {
    return 'err'
  }
  // ⚠️ 「配网成功」= credReceived 就够，**不是** credSaved。
  //    固件里 CRED_SAVED 位只在 OTA 任务内置位（papillon-wing/main/app_main.c:801，
  //    papillon_wifi_save_credentials() 之后），**配网流程本身不写 NVS** —— 只要用户
  //    不发起升级，credSaved 恒为 0。曾把它当成成功的前置，导致这盏灯永远停在琥珀档
  //    （2026-09-15 真机反馈：「Wi-Fi 状态一直是琥珀色」）。
  //    口径与 09 的 credReady = wifiCredSaved || wifiCredReceived 对齐（那里用的就是 ||）。
  //    「已收到」与「已保存」的差别交给右边 chip 的文字说，灯不重复承担。
  // ⚠️ 这个 tone 同时驱动 08 配网状态行的设备侧 chip **和**左边那颗配网指示灯
  //    （.wifi-pilot），两者必须始终同色：绿 = 成功 / 灰 = 未配 / 朱砂 = 失败。
  if (credReceived || credSaved || connected) {
    return 'ok'
  }
  return 'idle'
}

function formatTimeOfDay(date) {
  if (!(date instanceof Date) || Number.isNaN(date.getTime())) {
    return '--:--'
  }
  return `${pad(date.getHours())}:${pad(date.getMinutes())}`
}

function formatDateKey(date) {
  if (!(date instanceof Date) || Number.isNaN(date.getTime())) {
    return ''
  }
  return `${date.getFullYear()}-${pad(date.getMonth() + 1)}-${pad(date.getDate())}`
}

function addDaysToDateKey(dateKey, days) {
  if (!dateKey || typeof dateKey !== 'string' || !Number.isFinite(days)) {
    return ''
  }
  const parts = dateKey.split('-').map(item => Number(item))
  if (parts.length !== 3 || parts.some(item => !Number.isFinite(item))) {
    return ''
  }
  const date = new Date(parts[0], parts[1] - 1, parts[2])
  if (Number.isNaN(date.getTime())) {
    return ''
  }
  date.setDate(date.getDate() + days)
  return formatDateKey(date)
}

function parseSunIso(iso) {
  if (!iso || typeof iso !== 'string') {
    return null
  }
  const date = new Date(iso)
  if (Number.isNaN(date.getTime())) {
    return null
  }
  return date
}

function formatDayLength(seconds) {
  if (!Number.isFinite(seconds) || seconds <= 0) {
    return ''
  }
  const totalMinutes = Math.round(seconds / 60)
  const hours = Math.floor(totalMinutes / 60)
  const minutes = totalMinutes % 60
  return `${hours} 小时 ${pad(minutes)} 分`
}

function sunWaitText(minutes) {
  if (!Number.isFinite(minutes)) {
    return '等待时间'
  }
  if (minutes < 0) {
    return '今天已过'
  }
  if (minutes < 60) {
    return `${minutes} 分钟后`
  }
  const hours = Math.floor(minutes / 60)
  const rest = minutes % 60
  return rest ? `${hours} 小时 ${rest} 分后` : `${hours} 小时后`
}

function resolveSunFetchDateKey(state, now) {
  const todayKey = formatDateKey(now)
  const sourceDateKey = state && typeof state.sunDateKey === 'string' ? state.sunDateKey : ''
  if (!todayKey) {
    return ''
  }
  if (!sourceDateKey) {
    return todayKey
  }
  if (sourceDateKey < todayKey) {
    return todayKey
  }
  if (sourceDateKey > todayKey) {
    return sourceDateKey
  }
  const sunrise = parseSunIso(state.sunriseIso)
  const sunset = parseSunIso(state.sunsetIso)
  if (sunrise && sunset && now.getTime() >= sunset.getTime()) {
    return addDaysToDateKey(todayKey, 1) || todayKey
  }
  return todayKey
}

function buildSunViewState(state, now, canControl = false) {
  const sunrise = parseSunIso(state.sunriseIso)
  const sunset = parseSunIso(state.sunsetIso)
  const todayKey = formatDateKey(now)
  const sourceDateKey = typeof state.sunDateKey === 'string' ? state.sunDateKey : ''
  const dataStale = !!sourceDateKey && !!todayKey && sourceDateKey < todayKey
  let windowKey = 'none'
  let windowLabel = '未在日出日落窗口'
  let inSunriseWindow = false
  let inSunsetWindow = false
  let minutesToSunrise = null
  let minutesToSunset = null
  let primaryEvent = 'sunrise'
  let primaryEventText = '日出'
  let primaryTimeText = '--:--'
  let companionEvent = 'sunset'
  let companionTimeText = '日落：--:--'
  let arcPercent = 88
  let arcTop = 137
  let dayEnded = false

  if (sunrise && sunset) {
    const diff = (target) => Math.round((target.getTime() - now.getTime()) / 60000)
    const nowMs = now.getTime()
    const winMs = SUN_WINDOW_MINUTES * 60000
    inSunriseWindow = nowMs >= sunrise.getTime() && nowMs < sunrise.getTime() + winMs
    inSunsetWindow = nowMs >= sunset.getTime() && nowMs < sunset.getTime() + winMs
    if (inSunriseWindow && inSunsetWindow) {
      windowKey = 'both'
      windowLabel = '日出 + 日落窗口重叠'
    } else if (inSunriseWindow) {
      windowKey = 'sunrise'
      windowLabel = `日出 ${SUN_WINDOW_MINUTES} 分钟播放窗口`
    } else if (inSunsetWindow) {
      windowKey = 'sunset'
      windowLabel = `日落 ${SUN_WINDOW_MINUTES} 分钟播放窗口`
    } else {
      windowLabel = `距日出 ${diff(sunrise)} 分钟，距日落 ${diff(sunset)} 分钟`
    }
    minutesToSunrise = diff(sunrise)
    minutesToSunset = diff(sunset)
    const candidates = [
      { event: 'sunrise', label: '日出', date: sunrise, minutes: minutesToSunrise },
      { event: 'sunset', label: '日落', date: sunset, minutes: minutesToSunset }
    ].filter(item => item.minutes >= 0)
    if (candidates.length) {
      const next = candidates.sort((a, b) => a.minutes - b.minutes)[0]
      primaryEvent = next.event
      primaryEventText = next.label
      primaryTimeText = formatTimeOfDay(next.date)
    } else {
      dayEnded = true
      primaryEvent = 'sunrise'
      primaryEventText = '日出'
      primaryTimeText = formatTimeOfDay(sunrise)
    }
    companionEvent = primaryEvent === 'sunrise' ? 'sunset' : 'sunrise'
    companionTimeText = primaryEvent === 'sunrise'
      ? `日落：${formatTimeOfDay(sunset)}`
      : `日出：${formatTimeOfDay(sunrise)}`
    if (sunset.getTime() > sunrise.getTime()) {
      const dayProgress = ((nowMs - sunrise.getTime()) / (sunset.getTime() - sunrise.getTime())) * 100
      arcPercent = clampNumber(dayProgress, SUN_ARC_MIN_PERCENT, SUN_ARC_MAX_PERCENT)
      const curve = Math.sin((arcPercent / 100) * Math.PI)
      arcTop = dayProgress >= 0 && dayProgress <= 100
        ? Math.round(132 - curve * 88)
        : Math.round(118 + curve * 62)
    } else {
      arcPercent = primaryEvent === 'sunrise' ? SUN_ARC_MIN_PERCENT : SUN_ARC_MAX_PERCENT
      const curve = Math.sin((arcPercent / 100) * Math.PI)
      arcTop = Math.round(132 - curve * 88)
    }
  }

  // ── 预约明日（2026-09-13）──
  // 今日日出日落都结束后（即日落已过）才可预约明日；日落后 resolveSunFetchDateKey
  // 会把 sunDateKey 推到明日，此时同样视为「今日已结束」。一天只能点一次（bookedOnKey）。
  const tomorrowKey = addDaysToDateKey(todayKey, 1) || ''
  const todaySunDone = !!sunset && now.getTime() >= sunset.getTime()
  const dayAdvanced = !!sourceDateKey && !!todayKey && sourceDateKey > todayKey
  const bookEnabled = !!(tomorrowKey && (todaySunDone || dayAdvanced))
  const bookedToday = !!todayKey && state.bookedOnKey === todayKey
  const tomorrowSunrise = parseSunIso(state.tomorrowSunriseIso)
  const tomorrowSunset = parseSunIso(state.tomorrowSunsetIso)
  let bookHintText = ''
  if (!bookEnabled) {
    bookHintText = state.fetched ? '今日日落后方可预约明日' : '待蝴蝶连接后获取今日时间'
  }

  return {
    lat: state.lat,
    lng: state.lng,
    locationName: state.locationName,
    locateHintText: state.locateHintText || '',
    fetching: !!state.fetching,
    fetched: !!state.fetched,
    errorText: state.errorText || '',
    sunriseText: sunrise ? formatTimeOfDay(sunrise) : '--:--',
    sunsetText: sunset ? formatTimeOfDay(sunset) : '--:--',
    sSunset: sunset ? formatTimeOfDay(sunset) : '--:--',
    dayLengthText: state.dayLengthText || (state.dayLengthSeconds ? formatDayLength(state.dayLengthSeconds) : ''),
    dayLengthSeconds: state.dayLengthSeconds || 0,
    windowKey,
    windowLabel,
    inSunriseWindow,
    inSunsetWindow,
    minutesToSunrise,
    minutesToSunset,
    sunDateKey: sourceDateKey,
    cloudAvailable: !!state.cloudAvailable,
    lastFetchedAt: state.lastFetchedAt || 0,
    isManual: !!state.isManual,
    bookEnabled,
    booking: !!state.booking,
    bookedToday,
    bookPillText: '明日',
    bookHintText,
    tomorrowSunriseText: tomorrowSunrise ? formatTimeOfDay(tomorrowSunrise) : '--:--',
    tomorrowSunsetText: tomorrowSunset ? formatTimeOfDay(tomorrowSunset) : '--:--',
    primaryEvent,
    primaryEventText,
    primaryTimeText,
    companionEvent,
    companionTimeText,
    dayEnded,
    arcDotStyle: `left: ${Math.round(arcPercent)}%; top: ${arcTop}rpx;`
  }
}

function fetchSunTimesViaCloud(lat, lng, dateKey, resolveCity) {
  return new Promise((resolve, reject) => {
    if (typeof wx === 'undefined' || !wx.cloud || typeof wx.cloud.callFunction !== 'function') {
      reject({
        errMsg: '当前基础库不支持云函数',
        reason: 'cloud_unavailable'
      })
      return
    }
    wx.cloud.callFunction({
      name: SUN_CLOUD_FUNCTION_NAME,
      data: { lat, lng, date: dateKey || '', resolveCity: !!resolveCity },
      success: res => {
        const payload = res && res.result ? res.result : null
        if (!payload || !payload.sunrise || !payload.sunset) {
          reject({ errMsg: '云函数未返回日出日落数据' })
          return
        }
        resolve({
          sunrise: payload.sunrise,
          sunset: payload.sunset,
          dayLength: typeof payload.day_length === 'string' ? payload.day_length : '',
          locationName: typeof payload.locationName === 'string' ? payload.locationName : '',
          locationDebug: typeof payload.locationDebug === 'string' ? payload.locationDebug : ''
        })
      },
      fail: err => {
        const raw = (err && (err.errMsg || err.message)) || '云函数调用失败'
        const notFound = raw.indexOf('FUNCTION_NOT_FOUND') >= 0 ||
          raw.indexOf('FunctionName parameter could not be found') >= 0
        reject({
          errMsg: raw,
          reason: notFound ? 'function_not_found' : 'cloud_call_failed'
        })
      }
    })
  })
}

function sunFetchErrorText(err) {
  const reason = err && err.reason
  if (reason === 'function_not_found') {
    return '云函数 getSunTimes 还没部署'
  }
  if (reason === 'cloud_unavailable') {
    return '当前基础库不支持云函数'
  }
  return '日出日落时间获取失败'
}

function computeDayLengthSeconds(sunriseIso, sunsetIso, now) {
  const sunrise = parseSunIso(sunriseIso)
  const sunset = parseSunIso(sunsetIso)
  if (!sunrise || !sunset) {
    return 0
  }
  if (sunset.getTime() < sunrise.getTime()) {
    // 跨越 0 点的极昼极夜地区：sunset 加 1 天
    return Math.round((sunset.getTime() + 24 * 3600 * 1000 - sunrise.getTime()) / 1000)
  }
  return Math.round((sunset.getTime() - sunrise.getTime()) / 1000)
}

function compareSemver(a, b) {
  const pa = String(a || '0.0.0').split('.').map(item => Number(item) || 0)
  const pb = String(b || '0.0.0').split('.').map(item => Number(item) || 0)
  for (let i = 0; i < 3; i += 1) {
    const diff = (pa[i] || 0) - (pb[i] || 0)
    if (diff !== 0) {
      return diff
    }
  }
  return 0
}

// 2026-09-13：原 buildOtaBadge / classifyFirmwareVersion 已删。
// 章头右侧的「可升级 / 已是最新」胶囊被「整行反白 + +/−」取代 ——
// 状态不再用文字徽章复述，而由 headLive 的明暗直接承载，版本对照进下拉看。

function buildOtaViewState(session, latestFirmware) {
  const capable = !!(session && session.otaCapable)
  const unsupported = !!(session && session.otaUnsupported)
  const deviceVersion = session && session.status ? session.status.deviceVersion : '未知'
  const flags = (session && session.flags) || createDefaultFlags()
  const state = (session && session.otaState) || 'idle'
  const busy = !!(session && session.otaBusy)

  // 优先用云端 version_code 判新（单调整数），规避 semver 字符串陷阱。
  // 只有在云端拿不到 code 且 fallback 还没读到设备 semver 时,才退回字符串比较。
  //
  // fwCode 的两种「0」必须区分开：
  //   null  = 还没读到 FW_VERSION 特征 → 无从判新，什么都不说
  //   0     = 读到了，但固件没带发布号（裸 idf.py 构建 / firmware_version_code 丢失）
  // 把它们混为一谈会让后者静默落到下面的 else 分支、outdated 保持 false，
  // 于是这台设备永远看不到升级提示——比显示错版本号更有害。
  const fwVersionRead = !!(session && Number.isFinite(session.fwVersionCode))
  const fwCode = Number.isFinite(session && session.fwVersionCode) ? session.fwVersionCode : 0
  const latest = latestFirmware || {}
  const latestCode = Number(latest.version_code) || 0
  const latestVersionName = (typeof latest.version_name === 'string' && latest.version_name)
    || OTA_FALLBACK_LATEST_VERSION
  const forceUpdate = !!(latest && latest.force_update)
  const latestVersionDisplay = formatVersionDisplay(latestVersionName, latestCode)
  // 与 08 的 FIRMWARE 行共用 deviceFirmwareText（带 codenum），读不到才退回「待读取」
  const deviceVersionDisplay = deviceFirmwareText(session) || '待读取'
  let outdated = false
  if (fwCode > 0 && latestCode > 0) {
    // 有云端版本号:严格按整数比,force_update 时也视为可升级
    outdated = fwCode < latestCode || forceUpdate
  } else if (fwVersionRead && fwCode === 0 && latestCode > 0) {
    // 读到版本包但发布号为 0 = 固件没有发布号，不是「已是最新」
    outdated = true
  } else if (latestCode === 0 && isValidSemver(deviceVersion)) {
    // 离线降级:云端没拉到,fallback 到本地 semver 字符串比对
    outdated = compareSemver(deviceVersion, OTA_FALLBACK_LATEST_VERSION) < 0
  }
  // release_notes:有缓存就传,UI 决定要不要展示
  const releaseNotes = typeof latest.release_notes === 'string' ? latest.release_notes : ''

  // 凭据就绪：NVS 已存（上次升级存过）或本次已下发进 BLE 缓冲。
  // 固件在 OTA 任务里的取值顺序是 take_wifi_credentials()（本次缓冲）||
  // load_credentials(NVS) —— 两种情况都只需发 0x19，「连接 Wi-Fi 即可直接升级」。
  const directUpgrade = !!(flags.wifiCredSaved || flags.wifiCredReceived)
  // 升级进行中（busy）也要可展开，否则进度条会中途消失；
  // 升级成功后 outdated 归 false、busy 归零 → 下拉自动收起、章头退回灰字 = 「已是最新」。
  const canExpand = capable && (outdated || busy)
  const headLive = capable && outdated
  const canSubmit = capable && !busy && state !== 'success' && directUpgrade

  return {
    capable,
    unsupported,
    busy,
    state,
    headLive,
    canExpand,
    directUpgrade,
    canSubmit,
    latestVersion: latestVersionDisplay,
    forceUpdate,
    releaseNotes,
    deviceVersion,
    deviceVersionText: deviceVersionDisplay,
    // 版本未知（未读到 FW_VERSION 特征）时不能判定为"可升级"，避免误导
    outdated,
    progressPercent: (session && Number.isFinite(session.otaProgress)) ? session.otaProgress : 0,
    progressTitle: (session && session.otaProgressTitle) || '准备升级',
    progressFillClass: (session && session.otaProgressFillClass) || '',
    detail: (session && session.otaProgressDetail) || '升级时设备会临时连接 Wi-Fi'
  }
}

// canSubmitWifi / encodeWifiCredentials / stringToUtf8Bytes / chunkWifiCredentials
// 已下沉到 utils/wifi-cred.js（与 papillon_nest 配网页共用同一份实现）。

// Wi-Fi 配置（08 章独立折叠区）视图状态 = 设备侧事实（flags）+ 手机侧草稿（_wifiInput）。
// 状态文案 / 色调复用 buildWifiStatusText / buildWifiStatusTone，与诊断里的 WI-FI 行同源。
function buildWifiViewState(session, input) {
  const flags = (session && session.flags) || createDefaultFlags()
  const ssid = (input && input.ssid) || ''
  const password = (input && input.password) || ''
  return {
    ssid,
    password,
    passwordVisible: !!(input && input.passwordVisible),
    statusText: buildWifiStatusText(flags.wifiCredReceived, flags.wifiConnected, flags.wifiCredSaved, flags.wifiError),
    statusTone: buildWifiStatusTone(flags.wifiCredReceived, flags.wifiConnected, flags.wifiCredSaved, flags.wifiError),
    canSubmit: canSubmitWifi(ssid, password),
    credReady: !!(flags.wifiCredSaved || flags.wifiCredReceived),
    busy: !!(session && session.wifiBusy),
    errorText: (session && session.wifiErrorText) || '',
    // 手机侧下发进度 —— 与上面三项设备侧事实**并排**显示在配网状态行里
    deliverState: (session && session.wifiDeliverState) || 'idle',
    deliverText: (session && session.wifiDeliverText) || ''
  }
}

function createDefaultFlags() {
  return {
    sensorAvailable: false,
    sensorReadOk: false,
    bleConnected: false,
    notifyEnabled: false,
    filterReady: false,
    temperatureWarning: false,
    humidityWarning: false,
    temperatureAlertActive: false,
    humidityAlertActive: false,
    envAlertFastFlash: false,
    nightAsleep: false,
    wifiCredReceived: false,
    wifiConnected: false,
    wifiCredSaved: false,
    wifiError: false,
    // 派生状态：MAINTENANCE → 诊断 的「WI-FI」行使用，避免 WXML 写复杂三元
    wifiReady: false
  }
}

function createDefaultStatus() {
  return {
    version: 0,
    mode: 5,
    modeText: '等待状态',
    brightness: 255,
    ledA: 0xff,
    ledB: 0xff,
    ledAText: '-',
    ledBText: '-',
    temperature: null,
    humidity: null,
    temperatureText: '--.-°C',
    humidityText: '--%',
    temperatureStateText: '等待',
    humidityStateText: '等待',
    temperatureStateTone: 'waiting',
    humidityStateTone: 'waiting',
    temperatureReading: '--.-',
    humidityReading: '--',
    temperatureStateTier: '—',
    humidityStateTier: '—',
    temperatureGaugeStyle: 'width: 0%;',
    temperatureGaugeMarkerStyle: 'left: 0%;',
    humidityGaugeStyle: 'width: 0%;',
    humidityGaugeMarkerStyle: 'left: 0%;',
    environmentStateText: '等待温湿度',
    boardLightText: '等待状态',
    blueLed1Text: '等待',
    blueLed2Text: '等待',
    alertStageText: '原灯效',
    temperatureThresholdText: `>=${TEMPERATURE_WARNING_C}°C`,
    humidityThresholdText: `>=${HUMIDITY_WARNING_PERCENT}%`,
    flags: 0,
    filterReady: false,
    temperatureOffset: 0,
    humidityOffset: 0,
    deviceVersion: '未知',
    wifiStatusText: '未配置'
  }
}

function isValidSemver(text) {
  return /^\d+(\.\d+){1,2}$/.test(String(text || '').trim())
}

function formatVersionDisplay(versionName, versionCode) {
  const text = String(versionName || '').trim()
  const code = Number(versionCode)
  if (text && Number.isFinite(code) && code > 0) {
    return `${text}.${code}`
  }
  return text || '未知'
}

// 2026-09-15：08 的 FIRMWARE 行与 09 的「当前固件版本」共用这一个口径 —— 设备 semver 后面
// 拼上 codenum（**发布号**，来自 FW_VERSION 特征的 version_code），显示成 x.y.z.N。
// 注意显示的是发布号而不是 [7..8] 的 build 序号：发布号是「是否正式发布版」的依据，
// build 号只在对串口日志时才有用（09 的版本日志两个都打）。
// 两处各写一套格式化迟早会漂；判新始终走 fwVersionCode 整数比较，这里只管显示。
function deviceFirmwareText(session) {
  if (!session) {
    return ''
  }
  const version = session.status ? session.status.deviceVersion : ''
  // ⚠️ 全 0 的 semver 必须当成「没读到」。isValidSemver('0.0.0') 为**真**，
  //    而 parseFirmwareVersion 是无条件写 `${major}.${minor}.${patch}` 的 ——
  //    固件那三个字节没填时 deviceVersion 就是 '0.0.0'，配上一个真实的
  //    fwVersionCode=31，FIRMWARE 行会显示「0.0.0.31」：一个看着很真的假版本号，
  //    比显示 '--' 更有害（用户会拿它去比对云端版本判该不该升级）。
  if (isValidSemver(version) && !/^0(\.0)+$/.test(String(version).trim())) {
    return formatVersionDisplay(version, session.fwVersionCode)
  }
  // 状态包没带 semver（老固件）：退到设备信息特征里的 x.y.z。deviceInfoText 形如
  // "v1.3.0 · 机型 1 · ..."，抽出后去掉前导 v，与上面保持同一写法。
  const match = String(session.deviceInfoText || '').match(/v?\d+(\.\d+){1,3}/)
  return match ? formatVersionDisplay(match[0].replace(/^v/, ''), session.fwVersionCode) : ''
}

function formatDeviceVersion(version) {
  if (!Number.isFinite(version) || version <= 0) {
    return '未知'
  }
  const major = Math.floor(version / 10000)
  const minor = Math.floor((version % 10000) / 100)
  const patch = version % 100
  return `${major}.${minor}.${patch}`
}

function cloneColor(color) {
  return {
    r: clampNumber(Math.round(color.r), 0, 255),
    g: clampNumber(Math.round(color.g), 0, 255),
    b: clampNumber(Math.round(color.b), 0, 255)
  }
}

function createDeviceSession(device = {}) {
    return {
      deviceId: device.deviceId || '',
      name: device.name || DEVICE_NAME,
      RSSI: device.RSSI || 0,
      connected: false,
      connecting: false,
      ready: false,
      serviceId: '',
      statusCharacteristicId: '',
      commandCharacteristicId: '',
      commandWriteType: 'write',
      commandSupportsWrite: false,
      commandSupportsNoResponse: false,
      commandPropertiesText: '--',
      wifiCredCharacteristicId: '',
      wifiCredWriteType: '',
      ackCharacteristicId: '',
      ackSupported: false,
      ackEnabled: false,
      deviceInfoCharacteristicId: '',
      fwVersionCharacteristicId: '',
      // null = 还没读到 FW_VERSION 特征（区别于「读到了但发布号为 0」——
      // 后者是裸 idf.py 构建，必须提示升级而不是静默显示「已是最新」）。
      fwVersionCode: null,
      fwBuild: 0,
      deviceInfoText: '',
      deviceUptimeSeconds: 0,
      otaCapable: false,
      otaUnsupported: false,
      temperature: null,
      humidity: null,
      otaState: 'idle',
      otaProgress: 0,
      otaProgressTitle: '',
      otaProgressDetail: '',
      otaProgressFillClass: '',
      otaBaselineVersion: 0,
      otaBaselineFwCode: 0,
      // 08 · Wi-Fi 配置的会话态（与 ota* 分开：配网不是升级的一部分）
      wifiBusy: false,
      wifiErrorText: '',
      // 手机侧的「凭据下发」进度（2026-09-15，用户定）：与**设备侧事实**
      // （wifiCredReceived / wifiCredSaved → wifi.statusText）分开放。
      // 这两个字段原先不存在 —— 进度被塞进 lightSyncState/lightSyncText，
      // 而那条同步提示（.sync-pill）的 DOM 在 **06 色盘尾部**，
      // 于是「Wi-Fi 凭据已下发」显示在了色盘下面。现在回到 08 配网状态行。
      wifiDeliverState: 'idle',
      wifiDeliverText: '',
      status: createDefaultStatus(),
      flags: createDefaultFlags(),
      brightnessDraft: 255,
      selectedColor: { r: 255, g: 255, b: 255 },
      temperatureOffset: 0,
      humidityOffset: 0,
      temperatureOffsetText: '--',
      humidityOffsetText: '--',
      offsetSyncText: '等待设备状态',
      effectStartedAt: Date.now(),
      lastSeenAt: Date.now()
    }
  }

function resetSessionConnection(session) {
  session.connected = false
  session.connecting = false
  session.ready = false
  session.serviceId = ''
  session.statusCharacteristicId = ''
  session.commandCharacteristicId = ''
  session.commandWriteType = 'write'
  session.commandSupportsWrite = false
  session.commandSupportsNoResponse = false
  session.commandPropertiesText = '--'
  session.wifiCredCharacteristicId = ''
  session.wifiCredWriteType = ''
  session.ackCharacteristicId = ''
  session.ackSupported = false
  session.ackEnabled = false
  session.deviceInfoCharacteristicId = ''
  session.fwVersionCharacteristicId = ''
  session.fwVersionCode = null
  session.fwBuild = 0
  session.deviceInfoText = ''
  session.deviceUptimeSeconds = 0
  session.otaCapable = false
  session.otaUnsupported = false
  // 「凭据已下发」是**本次连接**的会话事实，换一只蝴蝶 / 重连不该继承
  // （否则 08 会挂着上一只蝶的下发记录）。
  session.wifiDeliverState = 'idle'
  session.wifiDeliverText = ''
}

function sessionStateText(session) {
  if (session.ready) {
    return session.flags.temperatureAlertActive || session.flags.humidityAlertActive ? '提醒中' : '已就绪'
  }
  if (session.connecting) {
    return '连接中'
  }
  if (session.connected) {
    return '发现服务'
  }
  return '可连接'
}

function deviceRowFromSession(session, activeDeviceId) {
  return {
    deviceId: session.deviceId,
    name: session.name || DEVICE_NAME,
    RSSI: session.RSSI || 0,
    connected: !!session.connected,
    connecting: !!session.connecting,
    ready: !!session.ready,
    connectDisabled: !!(session.connected || session.connecting || session.ready),
    active: session.deviceId === activeDeviceId,
    alertActive: !!(session.flags.temperatureAlertActive || session.flags.humidityAlertActive),
    stateText: sessionStateText(session),
    temperatureText: session.status.temperatureText,
    humidityText: session.status.humidityText
  }
}

function computeCurrentPlanetColor(mode) {
  if (typeof mode !== 'number') return '#2369b4'
  const idx = mode - 6
  if (idx < 0 || idx >= PLANET_EFFECT_OPTIONS.length) return '#2369b4'
  return PLANET_EFFECT_OPTIONS[idx].color || '#2369b4'
}

// 06 的同步提示文案。只在「已连接」时才有意义 —— WXML 侧用 wx:if="{{ready}}"
// 整块不渲染，所以这里不再需要未连接的兜底文案（2026-09-14：未连接状态全站
// 只由 01 封面蝴蝶承载，银蝶=待连接 / 彩蝶=已连接，不再出第二处文字）。
function syncIdleText(scope, readyCount) {
  return scope === CONTROL_SCOPES.all && readyCount > 1 ? '可同步到全部' : '可同步到光翼'
}

Page({
  data: {
    busy: false,
    scanning: false,
    connected: false,
    ready: false,
    canControl: false,
    readyDeviceCount: 0,
    connectedDeviceCount: 0,
    controlScope: CONTROL_SCOPES.active,
    scanButtonText: '扫描 PAPILLON',
    // 扫描结果面板：点了「扫描 PAPILLON」才展开；连接就绪后自动收起。
    // 设备列表不再常驻 DEVICE 章节（2026-09-13 用户要求：发现设备并入扫描流程）。
    scanListVisible: false,
    devices: [],
    activeDeviceId: '',
    activeDeviceName: DEVICE_NAME,
    deviceId: '',
    serviceId: '',
    statusCharacteristicId: '',
    commandCharacteristicId: '',
    commandWriteType: 'write',
    commandSupportsWrite: false,
    commandSupportsNoResponse: false,
    commandPropertiesText: '--',
    brightnessDraft: 255,
    selectedColor: { r: 255, g: 255, b: 255 },
    selectedColorCss: 'rgb(255, 255, 255)',
    selectedColorText: '#FFFFFF',
    lightSyncState: 'idle',
    // 06 同步提示：未连接时整块不渲染（wx:if="{{ready}}"），故初始留空，
    // 不再用「待连接」占位 —— 连接状态只由封面蝴蝶承载（2026-09-14）。
    lightSyncText: '',
    deviceRecordExpanded: false,
    // 09 MAINTENANCE 的工程信息折叠区 · 默认折叠。
    // 2026-09-14：校准 / 诊断 / 日志原本是三个与 OTA 同级的折叠头（各有 .section-head），
    // 视觉上像三个独立章节。这三块只有开发阶段会看、普通用户看不懂，故收拢进一个折叠区，
    // 展开后三段平铺。原属校准 / 诊断 / 日志 的三个 Expanded 字段已删，改由本字段统一控制。
    engineeringExpanded: false,
    // 设备记录 = 只读身份快照（DEVICE ID / RSSI / FIRMWARE / SENSOR）。
    // 连接与否不在这里 —— 2026-09-14 起全站只由 01 封面蝴蝶承载（银=待连接 / 彩=已连接），
    // 原来的 connected / ready 两个字段随 02 的圆点状态位一起删除。
    // stateText 保留但**不再渲染**，只喂 stateTransitionLog() 判「已就绪 / 提醒中」跃迁。
    deviceRecord: {
      name: DEVICE_NAME,
      deviceId: '',
      stateText: '离线',
      rssi: 0,
      rssiText: '--',
      firmware: '--',
      sensor: '--'
    },
    basicEffectOptions: BASIC_EFFECT_OPTIONS,
    planetEffectOptions: PLANET_EFFECT_OPTIONS,
    pendingCommand: '',
    quickColors: QUICK_COLORS,
    paletteHue: 0,
    paletteSaturation: 0,
    paletteValue: 100,
    colorWheelMarkerStyle: colorWheelMarkerStyle(0, 0),
    brightnessDegrees: brightnessDegrees(255),
    brightnessRingStyle: brightnessRingStyle(255),
    brightnessRingMarkerStyle: brightnessRingMarkerStyle(255),
    effectStartedAt: 0,
    // 02 BUTTERFLY 图版（状态级呼应，非逐颗 LED 镜像）
    butterflyStage: {
      presence: 'OFFLINE',
      visualState: 'RESTING',
      specimenNo: '',
      glowClass: butterflyGlowClass(BUTTERFLY_LIGHT_DEFAULT),
      lightBase: '0'
    },
    actualTemperature: '',
    actualHumidity: '',
    temperatureOffset: 0,
    humidityOffset: 0,
    temperatureOffsetText: '--',
    humidityOffsetText: '--',
    offsetSyncText: '等待设备状态',
    status: {
      ...createDefaultStatus()
    },
    flags: createDefaultFlags(),
    logs: [],
    ota: createDefaultOtaState(),
    // 09 OTA 下拉 / 08 Wi-Fi 配置 的展开态，默认都折叠。
    // 注意放在顶层而不是 ota.* / wifi.* 里：buildViewState 会整对象替换 ota / wifi，
    // 展开态若挂在那两个对象上会被每次 setData 冲掉。
    otaExpanded: false,
    wifiConfigExpanded: false,
    wifi: createDefaultWifiState(),
    sun: createDefaultSunState()
  },

  onShareAppMessage() {
    return {
      title: 'PAPILLON 智能灯板 · 用手机控制你的蝴蝶灯',
      path: '/pages/index/index?from=share',
      imageUrl: '/assets/papillon_board.png'
    }
  },

  onShareTimeline() {
    return {
      title: 'PAPILLON 智能灯板 · 蓝牙控制灯效与温湿度',
      query: 'from=timeline',
      imageUrl: '/assets/papillon_board.png'
    }
  },

  track(event, data) {
    if (typeof wx.reportEvent === 'function') {
      try {
        wx.reportEvent(event, data || {})
      } catch (e) {
        // 埋点异常不影响主流程
      }
    }
  },

  onLoad() {
    // 构建标记：用于在 Console 确认工具里跑的是最新代码包
    console.log('[PAPILLON] UI build 2026-09-04-r20 (温湿度区间已合并至蝴蝶下方仪表)')
    // 会话数据仅逻辑层使用，不放入 data，避免每次 setData 向视图层传输大对象
    this.sessions = {}
    // Wi-Fi 配置草稿（手机侧）：08 章配网块独占，与 OTA 无关
    this._wifiInput = { ssid: '', password: '' }
    // 云端最新固件缓存：每 24h 拉一次 manifest,优先按 version_code 判新
    this._latestFirmwareInfo = null
    this._latestFirmwareQueriedAt = 0
    this._latestFirmwareInflight = false
    this._sunState = createDefaultSunState()
    // 连接后挂起、等状态包带协议版本回来再发的时钟校准（见 flushPendingClockSync）
    this._pendingClockSync = null
    this._safeRun('restore sun booking', () => this.restoreSunBooking())
    this._sunTickTimer = null
    this._pageVisible = true
    this._pageVisibleSince = Date.now()
    // 日出日落视图记忆化缓存：稳态下 buildViewState 不重算/重发 sun
    this._sunView = null
    this._sunViewCanControl = null

    // 防御性 try/catch：任何一个 throw 不会击穿 onLoad，且能精确定位到出错的调用
    this._safeRun('register BLE listeners', () => {
      wx.onBLECharacteristicValueChange(this.handleBleValueChange.bind(this))
      wx.onBluetoothAdapterStateChange(this.handleAdapterStateChange.bind(this))
      wx.onBLEConnectionStateChange(this.handleConnectionStateChange.bind(this))
    })
    this._safeRun('maybeInitCloud', () => this.maybeInitCloud())
    this._safeRun('initial setData', () => {
      this.setData({
        effectStartedAt: Date.now(),
        sun: this.recomputeSunView(this.data.canControl)
      }, () => {
        this._safeRun('refreshSimulation', () => this.refreshSimulation())
      })
    })
    this._safeRun('startSimulationTimer', () => this.startSimulationTimer())
    this._safeRun('startSunTickTimer', () => this.startSunTickTimer())
  },

  // 日出日落视图记忆化：buildSunViewState 含日期运算，稳态（canControl 未变）下不重算，
  // 仅在设备连接/断开导致 canControl 变化时由 buildViewState 重算一次。
  recomputeSunView(canControl, overrideState) {
    const cc = (typeof canControl === 'boolean') ? canControl : this.data.canControl
    const state = overrideState || this._sunState || createDefaultSunState()
    const next = buildSunViewState(state, new Date(), cc)
    this._sunView = next
    this._sunViewCanControl = cc
    return next
  },

  // 调试辅助：把异常打 addLog（会出现在开发者工具 Console + 真机 vConsole）
  _safeRun(label, fn) {
    try {
      fn()
    } catch (err) {
      const detail = (err && (err.stack || err.message || err.errMsg)) || String(err)
      console.error(`[onLoad] ${label} failed:`, err)
      this.addLog(`[${label}] 出错：${detail}`)
      try {
        wx.showToast({ title: `${label} 出错`, icon: 'none' })
      } catch (e) {}
    }
  },

  maybeInitCloud() {
    if (typeof wx === 'undefined' || !wx.cloud || typeof wx.cloud.init !== 'function') {
      this.addLog('当前基础库不支持 wx.cloud，日出日落需手动输入或走后台接口')
      return
    }
    try {
      wx.cloud.init({ traceUser: true })
      this._sunState.cloudAvailable = true
      this.setData({ 'sun.cloudAvailable': true })
      this.addLog('云开发已初始化，使用 getSunTimes 获取日出日落')
    } catch (err) {
      this._sunState.cloudAvailable = false
      this.setData({ 'sun.cloudAvailable': false })
      this.addLog(`云开发初始化失败：${(err && err.errMsg) || '未知错误'}`)
    }
  },

  startSunTickTimer() {
    if (this._sunTickTimer || this._unloaded) {
      return
    }
    this._sunTickTimer = setInterval(() => {
      if (this._pageVisible) {
        this.tickSunWindow()
      }
    }, SUN_TICK_MS)
  },

  stopSunTickTimer() {
    if (this._sunTickTimer) {
      clearInterval(this._sunTickTimer)
      this._sunTickTimer = null
    }
  },

  tickSunWindow() {
    if (!this._sunState) {
      return
    }
    const next = this.recomputeSunView(this.data.canControl)
    this.setData({ sun: next })
  },

  onShow() {
    this._pageVisible = true
    this._pageVisibleSince = Date.now()
    this.refreshSimulation()
    this.startSimulationTimer()
    this.startSunTickTimer()
    this.tickSunWindow()
  },

  onHide() {
    this._pageVisible = false
    this._pageVisibleSince = 0
    this.stopSimulationTimer()
    this.stopSunTickTimer()
  },

  startSimulationTimer() {
    if (this.simulationTimer || this._unloaded) {
      return
    }
    this.simulationTimer = setInterval(() => {
      this.refreshSimulation()
    }, SIMULATION_INTERVAL_MS)
  },

  stopSimulationTimer() {
    if (this.simulationTimer) {
      clearInterval(this.simulationTimer)
      this.simulationTimer = null
    }
  },

  onWifiSsidInput(event) {
    if (!this._wifiInput) {
      this._wifiInput = { ssid: '', password: '' }
    }
    this._wifiInput.ssid = event.detail.value
    this.setData({
      'wifi.ssid': this._wifiInput.ssid,
      'wifi.canSubmit': canSubmitWifi(this._wifiInput.ssid, this._wifiInput.password)
    })
  },

  onWifiPasswordInput(event) {
    if (!this._wifiInput) {
      this._wifiInput = { ssid: '', password: '', passwordVisible: false }
    }
    this._wifiInput.password = event.detail.value
    this.setData({
      'wifi.password': this._wifiInput.password,
      'wifi.canSubmit': canSubmitWifi(this._wifiInput.ssid, this._wifiInput.password)
    })
  },

  // 切换 Wi-Fi 密码输入框的明文/密文显示
  onWifiPasswordToggle() {
    const next = !this.data.wifi.passwordVisible
    this.setData({ 'wifi.passwordVisible': next })
    if (!this._wifiInput) {
      this._wifiInput = { ssid: '', password: '', passwordVisible: next }
    } else {
      this._wifiInput.passwordVisible = next
    }
  },

  // 08 · Wi-Fi 配置折叠区开合
  toggleWifiConfig() {
    this.setData({ wifiConfigExpanded: !this.data.wifiConfigExpanded })
  },

  // 09 · OTA 下拉开合。无可用更新（canExpand=false）时章头不可点，
  // 这里再挡一道，避免状态竞态下凭空展开一个空面板。
  toggleOtaPanel() {
    if (!this.data.ota.canExpand) {
      return
    }
    this.setData({ otaExpanded: !this.data.otaExpanded })
  },

  // 09 的「尚未连接 Wi-Fi」指路条 → 跳到 08 的配网块。
  // id="wifi-config" 只在展开后才存在，所以必须等 setData 落地再滚动。
  gotoWifiConfig() {
    this.setData({ wifiConfigExpanded: true }, () => {
      if (wx.pageScrollTo) {
        wx.pageScrollTo({ selector: '#wifi-config', duration: 320 })
      }
    })
  },

  // 08 配网块底部的「为终端设备配网」入口 → papillon_nest 独立配网页。
  // 不在这里做任何前置判断（比如「没连蝴蝶不给进」）：终端配网与蝴蝶完全独立，
  // 用户完全可以一台蝴蝶都没连就先把终端配好，而且那页自带自己的扫描与连接。
  gotoNestProvision() {
    wx.navigateTo({
      url: '/pages/nest-provision/index',
      fail: () => {
        wx.showToast({ title: '配网页打不开', icon: 'none' })
      }
    })
  },

  // 02 章末尾的购买入口（WXML 里 connectedDeviceCount === 0 才渲染）→ 跳小程序内购买页。
  // 入口本身也在 index.wxml 的注释里写明了：它是营销入口，不是连接状态提示，
  // 所以这里不做任何「未连接」相关的判断或文案，跟着 WXML 的显隐走即可。
  gotoPurchase() {
    this.track('purchase_entry_tap', { source: 'section_02' })
    wx.navigateTo({
      url: '/pages/purchase/purchase',
      fail: () => {
        wx.showToast({ title: '购买页暂未开放', icon: 'none' })
      }
    })
  },

  syncSunCityName(locationName) {
    const nextName = typeof locationName === 'string' && locationName.trim() ? locationName.trim() : ''
    if (!nextName) {
      return
    }
    this._sunState.locationName = nextName
    this.setData({ 'sun.locationName': nextName })
  },

  // ---------------------------------------------------------------------------
  // 定位（模糊定位）→ 日出日落坐标（2026-09-14）
  //   之前坐标写死上海，全国用户都拿上海时间。现在改为：
  //   用户手势（点扫描）内申请模糊定位 → 坐标落 storage（TTL 12h）→ 喂给云函数。
  //   失败三级降级：TTL 内缓存 → 忽略 TTL 的旧缓存 → 默认城市，并挂一行可点提示。
  // ---------------------------------------------------------------------------
  // 把坐标落到 _sunState 并同步视图。hintText 非空时显示提示行（定位不可用的解释）。
  applySunGeo(lat, lng, hintText) {
    const state = this._sunState
    if (!state) {
      return
    }
    state.lat = String(lat)
    state.lng = String(lng)
    state.geoReady = true
    state.locateHintText = hintText || ''
    // 必须让 sun 视图记忆化失效：buildViewState 在 canControl 未变时会直接复用
    // this._sunView 旧对象并把整个 sun 重新 setData，会把这里刚写的坐标/提示行冲回旧值。
    // 坐标变更只在定位成功/降级时发生（一天至多几次），重算一次日期运算的代价可忽略。
    this._sunView = null
    this.setData({
      'sun.lat': state.lat,
      'sun.lng': state.lng,
      'sun.locateHintText': state.locateHintText
    })
  },

  // 定位不可用时的降级：优先用旧缓存坐标（再差也比默认城市准），最后才退到默认城市。
  fallbackSunGeo(reasonText) {
    const stale = readCachedGeo(true)
    const lat = stale ? stale.lat : SUN_DEFAULT_LOCATION.lat
    const lng = stale ? stale.lng : SUN_DEFAULT_LOCATION.lng
    const suffix = stale ? '沿用上次位置' : `当前按${SUN_DEFAULT_LOCATION.name}计算`
    const hint = reasonText ? `${reasonText} · ${suffix} · 点击重试` : '点击获取所在位置，按当地计算日出日落'
    this.applySunGeo(lat, lng, hint)
    if (reasonText) {
      this.addLog(`${reasonText}，${suffix}`)
    }
    return false
  },

  // 取得可用坐标。userTriggered=true 表示处于用户手势内（可弹授权框）。
  // 返回 Promise<boolean>：true=拿到了真实定位坐标，false=走的降级。
  resolveSunGeo(userTriggered) {
    if (this._sunGeoPromise) {
      return this._sunGeoPromise // 已有在飞请求，复用，避免连点/并发重复弹窗
    }
    const cached = readCachedGeo(false)
    if (cached) {
      this.applySunGeo(cached.lat, cached.lng, '')
      return Promise.resolve(true)
    }
    this._sunGeoPromise = getLocationAuthState()
      .then(state => {
        if (state === 'denied') {
          // 明确拒绝过：此时调用必然立刻失败，不浪费一次调用，交给提示行 + openSetting 恢复。
          return this.fallbackSunGeo('未获得定位授权')
        }
        if (state === 'unasked' && !userTriggered) {
          // 合规：非用户手势内不弹授权框。先用降级坐标出数，提示行等用户来点。
          return this.fallbackSunGeo('')
        }
        return requestFuzzyLocation()
          .then(res => {
            writeCachedGeo(res.lat, res.lng)
            this.applySunGeo(res.lat, res.lng, '')
            this.addLog(`已定位 ${res.lat.toFixed(2)}, ${res.lng.toFixed(2)}`)
            return true
          })
          .catch(err => this.fallbackSunGeo(locationErrorText(err && err.reason, err && err.errMsg)))
      })
      .then(ok => {
        this._sunGeoPromise = null
        return ok
      })
    return this._sunGeoPromise
  },

  // 点提示行 → 重新定位。已明确拒绝过时先引导到设置页（openSetting 必须在点击手势内调用）。
  retrySunLocate() {
    if (this._sunGeoPromise) {
      return
    }
    const proceed = () => {
      this._sunView = null // 同上：避免记忆化的 sun 对象把提示行冲回旧值
      this.setData({ 'sun.locateHintText': '正在获取位置…' })
      this.resolveSunGeo(true).then(() => {
        if (this.data.connectedDeviceCount > 0) {
          // 坐标可能变了 → 重取时间（内部按 0.25° 容差命中缓存则不会真请求云函数）
          this.fetchSunTimesNow({ silent: true, deviceId: this.data.activeDeviceId })
        } else {
          // 未连蝴蝶：只把提示行按新坐标刷新（此时没有时间可取）
          this.setData({ sun: this.recomputeSunView(this.data.canControl) })
        }
      })
    }
    getLocationAuthState().then(state => {
      if (state !== 'denied') {
        proceed()
        return
      }
      wx.openSetting({
        success: res => {
          const granted = !!(res && res.authSetting && res.authSetting['scope.userFuzzyLocation'])
          if (granted) {
            proceed()
            return
          }
          wx.showToast({ title: '仍未获得定位授权', icon: 'none', duration: 1500 })
        },
        fail: () => wx.showToast({ title: '请在设置中开启定位权限', icon: 'none', duration: 1500 })
      })
    })
  },

  // 蝴蝶接入小程序时自动确保当日同区域日出日落已就绪：
  // 未获取过（或仅占位）就取一次；命中区域缓存则只读缓存、不请求云函数。
  // 「首只接入→拉取并缓存，后续同区域接入→读缓存」由 fetchSunTimesNow 内部的
  // readCachedSunTimes / writeCachedSunTimes（按 dateKey + 经纬度 0.25° 容差）保证。
  // 已用云函数取到今日同区域时间则跳过，避免每次连接都刷日志。
  ensureSunTimesOnConnect(deviceId) {
    if (!this._sunState) {
      return
    }
    if (this._sunState.fetched && !this._sunState.isManual) {
      // 已取得当日时间：直接下发给这只刚接入的蝴蝶（帧里带新 epoch，时钟一起校准）。
      // 完整帧带的是真时刻，老固件也吃得下，不需要版本门禁。
      this._pendingClockSync = null
      this.pushSunScheduleToButterfly(deviceId)
      return
    }
    // 时刻还没就绪，但时钟不能等 —— 这一步是"每次连接都校准一次时钟"的真正落点：
    // 定位可能被拒、云函数可能没部署、也可能没网，任何一步失败都不能让蝴蝶的
    // 软时钟停在出厂值，否则日出日落全部算错。
    // 但此刻还没收到过状态包，不知道固件协议版本，而「时刻省略」帧必须按版本
    // 门禁（见 canSendClockOnlyFrame）—— 所以先挂起，由 parseStatus 拿到版本后
    // 呼叫 flushPendingClockSync 补发。
    this._pendingClockSync = { deviceId, at: Date.now() }
    // 坐标没定下来就先定坐标再取时间 —— 否则会拿默认城市算出别处的日出日落。
    // 这里不是用户手势（BLE 事件回调），所以绝不会弹授权框，只会走降级 + 提示行。
    this.resolveSunGeo(false).then(() => {
      this.fetchSunTimesNow({ silent: true, deviceId })
    })
  },

  fetchSunTimesNow(options = {}) {
    if (!this._sunState) {
      return
    }
    const deviceId = options.deviceId
    const lat = Number(this._sunState.lat)
    const lng = Number(this._sunState.lng)
    const now = new Date()
    const dateKey = resolveSunFetchDateKey(this._sunState, now) || formatDateKey(now)
    if (!Number.isFinite(lat) || !Number.isFinite(lng) || lat < -90 || lat > 90 || lng < -180 || lng > 180) {
      this._sunState.errorText = '经纬度格式无效'
      this.setData({ 'sun.errorText': this._sunState.errorText })
      wx.showToast({ title: '经纬度格式无效', icon: 'none', duration: 1200 })
      return
    }

    // 同一天 + 同一区域 → 直接用缓存，不再请求云函数（每天每区域只请求一次）。
    // 这样一天之内连多少只蝴蝶都只有首次真正发请求，隔天 dateKey 变化自动失效重取。
    const cachedSun = readCachedSunTimes(dateKey, lat, lng)
    if (cachedSun) {
      this._sunState.fetching = false
      this._sunState.fetched = true
      this._sunState.isManual = false
      this._sunState.sunDateKey = dateKey
      this._sunState.sunriseIso = cachedSun.sunriseIso
      this._sunState.sunsetIso = cachedSun.sunsetIso
      if (cachedSun.locationName) {
        this._sunState.locationName = cachedSun.locationName
      }
      this._sunState.dayLengthSeconds = computeDayLengthSeconds(cachedSun.sunriseIso, cachedSun.sunsetIso, now)
      this._sunState.dayLengthText = cachedSun.dayLengthText || formatDayLength(this._sunState.dayLengthSeconds)
      this._sunState.lastFetchedAt = cachedSun.ts || Date.now()
      this._sunState.errorText = ''
      this.addLog(`日出日落取自当日缓存（${dateKey}）`)
      const cachedView = this.recomputeSunView(this.data.canControl)
      this.setData({ sun: { ...cachedView, fetching: false, fetched: true, errorText: '' } })
      if (deviceId) {
        this.pushSunScheduleToButterfly(deviceId)
      }
      return
    }

    this._sunState.fetching = true
    this._sunState.errorText = ''
    this.setData({
      'sun.fetching': true,
      'sun.errorText': ''
    })

    // 城市名逆地址解析已降级为「备用」：日出日落时间直接按手机所在地的经纬度获取，
    // 界面不再展示城市名，故默认不再调用高德/腾讯逆地址解析（省每日配额）。
    const cachedCity = SUN_RESOLVE_CITY ? getCachedSunCity(lat, lng) : ''
    const resolveCity = SUN_RESOLVE_CITY && !cachedCity
    if (cachedCity) {
      this._sunState.locationName = cachedCity
    }

    fetchSunTimesViaCloud(lat, lng, dateKey, resolveCity)
      .then(res => {
        this._sunState.fetching = false
        this._sunState.fetched = true
        this._sunState.isManual = false
        this._sunState.sunDateKey = dateKey
        this._sunState.sunriseIso = res.sunrise
        this._sunState.sunsetIso = res.sunset
        this.syncSunCityName(cachedCity || res.locationName)
        if (res.locationName) {
          setCachedSunCity(res.locationName, lat, lng)
        }
        if (!cachedCity && !res.locationName && this._sunState.locationName === '城市识别中') {
          this._sunState.locationName = '已定位'
          this.setData({ 'sun.locationName': this._sunState.locationName })
          if (res.locationDebug) {
            this.addLog(`城市名解析失败：${res.locationDebug}`)
          }
        }
        this._sunState.dayLengthText = res.dayLength || formatDayLength(computeDayLengthSeconds(res.sunrise, res.sunset, new Date()))
        this._sunState.dayLengthSeconds = computeDayLengthSeconds(res.sunrise, res.sunset, new Date())
        this._sunState.lastFetchedAt = Date.now()
        this._sunState.errorText = ''
        // 写入当日缓存：之后同区域再连接任何蝴蝶都直接命中，不再请求云函数；
        // 隔天 dateKey 变化即失效，自动重新获取。
        writeCachedSunTimes({
          dateKey,
          lat,
          lng,
          sunriseIso: res.sunrise,
          sunsetIso: res.sunset,
          dayLengthText: this._sunState.dayLengthText,
          locationName: this._sunState.locationName,
          ts: Date.now()
        })
        this.addLog(`日出 ${this._sunState.sunriseIso} · 日落 ${this._sunState.sunsetIso}${dateKey ? ` · ${dateKey}` : ''}`)
        const next = this.recomputeSunView(this.data.canControl)
        this.setData({ sun: { ...next, fetching: false, fetched: true, errorText: '' } })
        if (deviceId) {
          this.pushSunScheduleToButterfly(deviceId)
        }
      })
      .catch(err => {
        this._sunState.fetching = false
        this._sunState.errorText = sunFetchErrorText(err)
        this.addLog(`获取日出日落失败：${(err && err.errMsg) || this._sunState.errorText}`)
        this.setData({
          sun: this.recomputeSunView(this.data.canControl, { ...this._sunState, fetching: false })
        })
        if (!options.silent) {
          wx.showModal({
            title: this._sunState.errorText,
            content: '请先在微信开发者工具里上传部署 getSunTimes 云函数后再试。',
            confirmText: '我知道了',
            showCancel: false
          })
        }
      })
  },

  // 点击卡片内的日出 / 日落文字（大时间、SUNSET / SUNRISE 标注）→ 立即播放对应灯效。
  // 原「立即日出 / 立即日落」两个按钮已并入此处。
  onSunEventTap(event) {
    const dataset = (event && event.currentTarget && event.currentTarget.dataset) || {}
    const which = dataset.event || ''
    if (which === 'sunrise') {
      this.triggerSunriseEffect()
    } else if (which === 'sunset') {
      this.triggerSunsetEffect()
    }
  },

  triggerSunriseEffect() {
    this.sendSunEffectCmd(SUNRISE_CMD, '日出灯效', 'sunrise', {})
  },

  triggerSunsetEffect() {
    this.sendSunEffectCmd(SUNSET_CMD, '日落灯效', 'sunset', {})
  },

  // 组 0x23 帧：[0x23][sr_h][sr_m][ss_h][ss_m][epoch ×4 LE]。
  // 时刻未知时四个时刻字节全发 0 —— 固件把「全 0」读作**时刻省略**标记，
  // 只校准软时钟、不排日程（见 papillon_sun_schedule.c 的 clock-only 分支）。
  // 这一个约定同时保住了两件事：没定位也要能把时钟送过去，以及绝不拿
  // 一个假时刻去排日程（假时刻会让设备在大白天熄灯）。
  buildSunTimesFrame(sunriseIso, sunsetIso) {
    const sunrise = parseSunIso(sunriseIso)
    const sunset = parseSunIso(sunsetIso)
    const hasTimes = !!(sunrise && sunset)
    const srH = hasTimes ? sunrise.getHours() : 0
    const srM = hasTimes ? sunrise.getMinutes() : 0
    const ssH = hasTimes ? sunset.getHours() : 0
    const ssM = hasTimes ? sunset.getMinutes() : 0
    const epoch = Math.floor(Date.now() / 1000)
    return {
      hasTimes,
      srH,
      srM,
      ssH,
      ssM,
      frame: [
        0x23,
        srH, srM, ssH, ssM,
        epoch & 0xff, (epoch >> 8) & 0xff, (epoch >> 16) & 0xff, (epoch >> 24) & 0xff
      ]
    }
  },

  // 蝴蝶连接就绪后立刻校准一次软时钟（"每次连接都校准"的快路径）。
  // 刻意不等定位、不等云函数：这两步都可能失败（未授权定位 / 云函数没部署 /
  // 没网），而时钟是昼夜作息唯一的输入，拿不到等于整套作息失效。
  // 时刻取 lastKnown；一份都没有就发纯时钟帧（时刻字节全 0）。
  // 这台设备能不能接受「时刻省略」帧（0x23 四个时刻字节全 0）？
  // 判据是状态包第 0 字节的协议版本 —— 它比 semver 更早可用（10 字节包就有，
  // semver 要 19 字节），且语义上就是为能力协商准备的。
  canSendClockOnlyFrame(deviceId, knownVersion) {
    const session = this.sessions[deviceId]
    const fromSession = session && session.status ? Number(session.status.version) : 0
    const version = typeof knownVersion === 'number' ? knownVersion : fromSession
    return version >= SUN_CLOCK_ONLY_STATUS_VERSION
  },

  // 连接就绪那一刻还不知道固件协议版本（状态包要等第一次 notify / read 才到），
  // 但「时刻省略」帧必须按版本门禁，又不能干等 —— 所以先挂起，等第一个状态包
  // 把版本带回来再决定发不发。状态轮询每 2 秒一次，最坏延迟 2 秒。
  flushPendingClockSync(deviceId, statusVersion) {
    const pending = this._pendingClockSync
    if (!pending || pending.deviceId !== deviceId) {
      return
    }
    // 超过 1 分钟才回来的状态包就不认了：那已经不是"连接后的第一个包"，
    // 期间可能断连重连过，设备还是不是同一台都说不清。
    if (Date.now() - pending.at > 60000) {
      this._pendingClockSync = null
      return
    }
    this._pendingClockSync = null
    this.syncClockToButterfly(deviceId, statusVersion)
  },

  syncClockToButterfly(deviceId, knownVersion) {
    if (!deviceId) {
      return
    }
    const last = readLastKnownSunTimes()
    const built = this.buildSunTimesFrame(last && last.sunriseIso, last && last.sunsetIso)
    if (!built.hasTimes && !this.canSendClockOnlyFrame(deviceId, knownVersion)) {
      // 老固件会把全 0 时刻当成"日出 = 日落 = 午夜"，每天半夜放一次日出。
      // 宁可这一次不校时钟，也不能配一个假时刻上去。
      this.addLog('固件不支持「时刻省略」时钟帧，已跳过；请升级到 1.4.0 以上')
      return
    }
    this.addLog(built.hasTimes
      ? `校准蝴蝶时钟（沿用上次时刻 ${pad(built.srH)}:${pad(built.srM)} / ${pad(built.ssH)}:${pad(built.ssM)}）`
      : '校准蝴蝶时钟（尚未取得日出日落时刻，昼夜作息暂不可用）')
    this.writeCommandToTargets([deviceId], built.frame, '时钟校准')
  },

  // 把指定日出/日落本地时间 + 当前 Unix epoch 组帧下发给单只蝴蝶，
  // 蝴蝶据此维护软时钟并在到点时自主播放（见固件 papillon_sun_schedule）。
  // 缺时刻时不再直接 return：退回 lastKnown 补上时刻，仍把新 epoch 送过去。
  pushSunTimesToButterfly(deviceId, sunriseIso, sunsetIso, label) {
    if (!deviceId) {
      return
    }
    let srIso = sunriseIso
    let ssIso = sunsetIso
    if (!parseSunIso(srIso) || !parseSunIso(ssIso)) {
      const last = readLastKnownSunTimes()
      srIso = (last && last.sunriseIso) || ''
      ssIso = (last && last.sunsetIso) || ''
    }
    const built = this.buildSunTimesFrame(srIso, ssIso)
    const tag = label || '日出日落'
    if (built.hasTimes) {
      // 记下这次真正下发成功的时刻，供以后无网 / 未授权定位时兜底带时钟。
      writeLastKnownSunTimes({ sunriseIso: srIso, sunsetIso: ssIso, ts: Date.now() })
    } else if (!this.canSendClockOnlyFrame(deviceId)) {
      this.addLog('固件不支持「时刻省略」时钟帧，已跳过；请升级到 1.4.0 以上')
      return
    }
    this.writeCommandToTargets([deviceId], built.frame, `下发${tag}时间`, {
      onComplete: () => {
        this.addLog(built.hasTimes
          ? `已下发${tag}时间至蝴蝶（${pad(built.srH)}:${pad(built.srM)} / ${pad(built.ssH)}:${pad(built.ssM)}）`
          : `已下发${tag}时间至蝴蝶（时刻缺失，仅校准时钟）`)
      }
    })
  },

  // 蝴蝶连接就绪后自动下发：若已预约明日则优先下发明日时间，否则下发当日时间。
  pushSunScheduleToButterfly(deviceId) {
    const s = this._sunState
    if (!s || !s.fetched || !deviceId) {
      return
    }
    const todayKey = formatDateKey(new Date())
    if (s.bookedDateKey && todayKey && s.bookedDateKey > todayKey &&
        s.tomorrowSunriseIso && s.tomorrowSunsetIso) {
      this.pushSunTimesToButterfly(deviceId, s.tomorrowSunriseIso, s.tomorrowSunsetIso, '明日日出日落')
      return
    }
    this.pushSunTimesToButterfly(deviceId, s.sunriseIso, s.sunsetIso, '日出日落')
  },

  // 启动时从缓存恢复「明日已预约」状态，使「一天只能点一次」跨重启仍然生效。
  restoreSunBooking() {
    const s = this._sunState
    if (!s) {
      return
    }
    try {
      const store = wx.getStorageSync(SUN_TIMES_CACHE_KEY)
      if (!store || typeof store !== 'object' || Array.isArray(store)) {
        return
      }
      const cache = store.booking
      if (!cache || typeof cache !== 'object') {
        return
      }
      const todayKey = formatDateKey(new Date())
      if (!todayKey || cache.bookedOnKey !== todayKey) {
        return
      }
      if (!cache.sunriseIso || !cache.sunsetIso) {
        return
      }
      s.bookedOnKey = todayKey
      s.bookedDateKey = cache.dateKey || ''
      s.tomorrowSunriseIso = cache.sunriseIso
      s.tomorrowSunsetIso = cache.sunsetIso
    } catch (e) {
      // 读取失败不影响主流程
    }
  },

  // 「预约明日」：今日日出日落都结束后（日落已过）才可用；一天只能点一次。
  // 取明日日出日落（缓存优先，未命中再走云函数）→ 下发给已连接的蝴蝶，并在卡片下方显示明日时间。
  bookTomorrowSun() {
    const s = this._sunState
    if (!s) {
      return
    }
    const now = new Date()
    const todayKey = formatDateKey(now)
    const tomorrowKey = addDaysToDateKey(todayKey, 1)
    const sunset = parseSunIso(s.sunsetIso)
    const dayAdvanced = !!s.sunDateKey && !!todayKey && s.sunDateKey > todayKey
    const todaySunDone = !!sunset && now.getTime() >= sunset.getTime()
    if (!tomorrowKey || !(todaySunDone || dayAdvanced)) {
      wx.showToast({ title: '今日日落后方可预约明日', icon: 'none', duration: 1500 })
      return
    }
    // 一天只能点一次：当日已预约过则直接忽略
    if (s.bookedOnKey && todayKey && s.bookedOnKey === todayKey) {
      wx.showToast({ title: '今日已预约明日', icon: 'none', duration: 1200 })
      return
    }
    const lat = Number(s.lat)
    const lng = Number(s.lng)
    if (!Number.isFinite(lat) || !Number.isFinite(lng)) {
      wx.showToast({ title: '经纬度格式无效', icon: 'none', duration: 1200 })
      return
    }

    const finalize = (sunriseIso, sunsetIso, fromCache) => {
      s.tomorrowSunriseIso = sunriseIso
      s.tomorrowSunsetIso = sunsetIso
      s.bookedOnKey = todayKey
      s.bookedDateKey = tomorrowKey
      s.booking = false
      this.setData({ sun: { ...this.recomputeSunView(this.data.canControl), booking: false } })
      const ids = this.controlTargetIds()
      if (!ids.length) {
        wx.showToast({ title: '已取到明日时间，连接蝴蝶后自动下发', icon: 'none', duration: 1800 })
        this.addLog('预约明日：已取到明日时间，但蝴蝶未连接，未下发')
        return
      }
      ids.forEach(id => this.pushSunTimesToButterfly(id, sunriseIso, sunsetIso, '明日日出日落'))
      wx.showToast({ title: '明日时间已下发至蝴蝶', icon: 'success', duration: 1500 })
      const sr = parseSunIso(sunriseIso)
      const ss = parseSunIso(sunsetIso)
      this.addLog(`预约明日：日出 ${sr ? formatTimeOfDay(sr) : '--:--'} · 日落 ${ss ? formatTimeOfDay(ss) : '--:--'}${fromCache ? '（缓存）' : ''}`)
    }

    // 日落后自动获取的「当日」槽位可能已经是明日时间（resolveSunFetchDateKey 会把日期推到明日），
    // 这种情况直接复用，避免为同一份明日时间重复请求云函数。
    if (s.sunDateKey === tomorrowKey && s.sunriseIso && s.sunsetIso) {
      finalize(s.sunriseIso, s.sunsetIso, true)
      return
    }

    const cached = readCachedBookingTimes(tomorrowKey, lat, lng)
    if (cached) {
      finalize(cached.sunriseIso, cached.sunsetIso, true)
      return
    }

    s.booking = true
    this.setData({ 'sun.booking': true })
    fetchSunTimesViaCloud(lat, lng, tomorrowKey, false)
      .then(res => {
        writeCachedBookingTimes({
          dateKey: tomorrowKey,
          lat,
          lng,
          sunriseIso: res.sunrise,
          sunsetIso: res.sunset,
          dayLengthText: res.dayLength || '',
          locationName: s.locationName || '',
          bookedOnKey: todayKey,
          ts: Date.now()
        })
        finalize(res.sunrise, res.sunset, false)
      })
      .catch(err => {
        s.booking = false
        const msg = sunFetchErrorText(err)
        this.setData({ sun: { ...this.recomputeSunView(this.data.canControl), booking: false } })
        wx.showToast({ title: msg, icon: 'none', duration: 1500 })
        this.addLog(`预约明日失败：${(err && err.errMsg) || msg}`)
      })
  },

  sendSunEffectCmd(bytes, label, mode, options = {}) {
    const targetIds = this.controlTargetIds()
    if (!targetIds.length) {
      this.addLog('设备还未准备好，无法下发日出/日落灯效')
      wx.showToast({ title: '请先连接电子蝴蝶', icon: 'none', duration: 1200 })
      return
    }
    this.track('sun_effect_trigger', { mode })
    const sessions = { ...this.sessions }
    targetIds.forEach(deviceId => {
      const session = sessions[deviceId]
      if (session && session.status) {
        session.status = {
          ...session.status,
          mode: mode === 'sunrise' ? 16 : 17,
          modeText: mode === 'sunrise' ? '日出' : '日落'
        }
      }
    })
    this.syncSessionsToView(sessions, this.data.activeDeviceId, {
      pendingCommand: mode,
      lightSyncState: 'syncing',
      lightSyncText: `${label}下发中`
    })
    this.writeCommandToTargets(targetIds, bytes, label, {
      onComplete: result => {
        this.setData({
          pendingCommand: '',
          lightSyncState: result.failed ? 'fail' : 'success',
          lightSyncText: result.failed ? `${label}失败` : `${label}已启动`
        })
        this.clearLightSyncSoon()
        wx.showToast({
          title: result.failed ? `${mode === 'sunrise' ? '日出' : '日落'}灯效失败` : `${mode === 'sunrise' ? '日出' : '日落'}灯效已启动`,
          icon: result.failed ? 'none' : 'success',
          duration: 1500
        })
      }
    })
  },

  fillCurrentWifi() {
    const fallback = () => {
      wx.showToast({ title: '请手动填写 Wi-Fi 信息', icon: 'none', duration: 1200 })
    }
    if (!wx.getConnectedWifi) {
      fallback()
      return
    }
    // 运行时必须先初始化 Wi-Fi 模块，否则 getConnectedWifi 报 12000 not init。
    // getConnectedWifi 不在 requiredPrivateInfos 中声明（该字段仅接受 8 个定位接口），
    // 它依赖 scope.userLocation 授权（app.json 已声明 permission.scope.userLocation）。
    const fetchWifi = () => {
      wx.getConnectedWifi({
        success: res => {
          const ssid = (res && res.wifi && res.wifi.SSID) || (res && res.SSID) || ''
          if (!ssid) {
            fallback()
            return
          }
          if (!this._wifiInput) {
            this._wifiInput = { ssid: '', password: '' }
          }
          this._wifiInput.ssid = ssid
          this.setData({
            'wifi.ssid': ssid,
            'wifi.canSubmit': canSubmitWifi(ssid, this._wifiInput.password)
          })
          this.addLog(`自动填入手机当前 Wi-Fi：${ssid}`)
          // 密码不会自动带入（微信拿不到），所以这里只提示已填 SSID
          wx.showToast({ title: '已填入 SSID，请补全密码', icon: 'none', duration: 1500 })
        },
        fail: err => {
          this.addLog(`获取当前 Wi-Fi 失败：${(err && err.errMsg) || (err && err.errCode) || '未知错误'}`)
          fallback()
        }
      })
    }
    if (wx.startWifi) {
      wx.startWifi({ success: fetchWifi, fail: fetchWifi })
    } else {
      fetchWifi()
    }
  },

  // ===== 08 · Wi-Fi 配置：只下发凭据，不触发升级（2026-09-13 与 OTA 解耦）=====
  // 固件在 OTA 任务里按 take_wifi_credentials()（本次 BLE 缓冲）|| load_credentials(NVS)
  // 取凭据，所以「先配网、再升级」两段式不需要任何固件改动：凭据会留在缓冲里，
  // 直到 0x19 触发升级时才被取走并写进 NVS。
  // 也因为没有进度可言（1~3 片，每片 50ms），这里不占用 ota 的进度通道，
  // 失败只落在 wifi.errorText + 日志，不污染 otaState。
  writeWifiCredentials() {
    const session = this.sessions[this.data.activeDeviceId]
    if (!session || !session.wifiCredCharacteristicId) {
      this.addLog('当前固件未提供 Wi-Fi 凭据特征，无法配置')
      wx.showToast({ title: '当前固件不支持配网', icon: 'none', duration: 1500 })
      return
    }
    const ssid = (this._wifiInput && this._wifiInput.ssid) || ''
    const password = (this._wifiInput && this._wifiInput.password) || ''
    if (!ssid || !password) {
      wx.showToast({ title: '请补全 Wi-Fi 名称和密码', icon: 'none', duration: 1200 })
      return
    }
    if (password.length < 8) {
      wx.showToast({ title: '密码至少 8 位', icon: 'none', duration: 1200 })
      return
    }

    const buffer = encodeWifiCredentials(ssid, password)
    if (!buffer) {
      const usedBytes = stringToUtf8Bytes(ssid).length + 1 + stringToUtf8Bytes(password).length
      this.addLog(`Wi-Fi 信息超长：${usedBytes} 字节，设备上限 ${WIFI_CRED_MAX_LEN} 字节（中文按 UTF-8 计 3 字节/字）`)
      wx.showToast({ title: 'Wi-Fi 信息过长', icon: 'none', duration: 1500 })
      return
    }

    const chunks = chunkWifiCredentials(buffer)
    const sessions = { ...this.sessions }
    const deviceId = session.deviceId
    const target = sessions[deviceId]
    target.wifiBusy = true
    target.wifiErrorText = ''
    // 2026-09-15：进度写进 wifi 自己的字段（显示在 08 配网状态行），
    // 不再借 06 的 lightSync 同步条 —— 那条是灯效/颜色/亮度的。
    target.wifiDeliverState = 'syncing'
    target.wifiDeliverText = '正在下发 Wi-Fi 凭据'
    this.syncSessionsToView(sessions, deviceId, {
      pendingCommand: 'wifi'
    })
    this.writeWifiCredChunks(deviceId, target, chunks)
  },

  writeWifiCredChunks(deviceId, session, chunks, index = 0) {
    if (index >= chunks.length) {
      const sessions = { ...this.sessions }
      const target = sessions[deviceId]
      if (target) {
        target.wifiBusy = false
        target.wifiDeliverState = 'done'
        target.wifiDeliverText = 'Wi-Fi 凭据已下发'
      }
      this.addLog('Wi-Fi 凭据已下发，等待设备回报')
      this.syncSessionsToView(sessions, deviceId, {
        pendingCommand: ''
      })
      wx.showToast({ title: '凭据已下发', icon: 'success', duration: 1200 })
      return
    }

    wx.writeBLECharacteristicValue({
      deviceId,
      serviceId: session.serviceId,
      characteristicId: session.wifiCredCharacteristicId,
      value: chunks[index],
      writeType: session.wifiCredWriteType || 'write',
      success: () => {
        setTimeout(() => {
          this.writeWifiCredChunks(deviceId, session, chunks, index + 1)
        }, 50)
      },
      fail: err => {
        const message = `凭据写入失败：${(err && err.errMsg) || (err && err.errCode) || '未知错误'}`
        const sessions = { ...this.sessions }
        const target = sessions[deviceId]
        if (target) {
          target.wifiBusy = false
          target.wifiErrorText = message
          target.wifiDeliverState = 'fail'
          target.wifiDeliverText = 'Wi-Fi 凭据下发失败'
        }
        this.addLog(message)
        this.syncSessionsToView(sessions, deviceId, {
          pendingCommand: ''
        })
        wx.showToast({ title: 'Wi-Fi 凭据下发失败', icon: 'none', duration: 1500 })
      }
    })
  },

  // ===== 09 · OTA：只发 0x19（START_OTA），凭据由固件在 OTA 任务里自取 =====
  // 前置条件 = ota.directUpgrade（NVS 存过 / 本次已在缓冲里）。
  startOta() {
    const session = this.sessions[this.data.activeDeviceId]
    if (!session || !session.otaCapable) {
      this.addLog('当前固件不支持 OTA，请升级到最新版固件')
      wx.showToast({ title: '当前固件不支持 OTA', icon: 'none', duration: 1500 })
      return
    }
    if (session.otaBusy) {
      return
    }
    const ota = buildOtaViewState(session, this._latestFirmwareInfo)
    if (!ota.directUpgrade) {
      this.addLog('尚无 Wi-Fi 凭据：请先在 08 DEVICE → Wi-Fi 配置 下发凭据')
      wx.showToast({ title: '请先完成 Wi-Fi 配置', icon: 'none', duration: 1500 })
      this.gotoWifiConfig()
      return
    }

    const sessions = { ...this.sessions }
    const deviceId = session.deviceId
    const target = sessions[deviceId]
    target.otaBusy = true
    target.otaState = 'ota'
    target.otaProgress = 55
    target.otaProgressTitle = '触发 OTA 下载'
    target.otaProgressDetail = '等待设备连接 Wi-Fi'
    target.otaProgressFillClass = ''
    // 记录升级前的固件版本，升级后重连读到新版本即可判定成功
    target.otaBaselineFwCode = target.fwVersionCode || 0
    this.syncSessionsToView(sessions, deviceId, {
      pendingCommand: 'ota',
      lightSyncState: 'syncing',
      lightSyncText: 'OTA 升级准备中'
    })
    this.triggerOta(deviceId)
  },

  // 只负责发 0x19 并开始守候；配网与之无关，见 writeWifiCredentials。
  triggerOta(deviceId) {
    const target = this.sessions[deviceId]
    if (!target) {
      return
    }
    wx.writeBLECharacteristicValue({
      deviceId,
      serviceId: target.serviceId,
      characteristicId: target.commandCharacteristicId,
      value: new Uint8Array(OTA_CMD).buffer,
      writeType: target.commandWriteType || 'write',
      success: () => {
        this.addLog('已发送 OTA 触发命令（0x19）')
        this.markOtaProgress(deviceId, 65, '等待设备连接 Wi-Fi', `触发指令已发送，预计 ${Math.floor(OTA_REBOOT_WAIT_MS / 1000)} 秒后会断 BLE`)
        this.monitorOtaConnection(deviceId)
      },
      fail: err => {
        this.markOtaFailed(deviceId, `触发 OTA 失败：${(err && err.errMsg) || (err && err.errCode) || '未知错误'}`)
      }
    })
  },

  monitorOtaConnection(deviceId) {
    this._otaWaitTimer && clearTimeout(this._otaWaitTimer)
    this._otaWaitTimer = setTimeout(() => {
      const sessions = { ...this.sessions }
      const target = sessions[deviceId]
      if (!target || !target.otaBusy) {
        return
      }
      if (target.connected && target.ready) {
        this.addLog('设备仍在连接态，请确认 Wi-Fi 是否错误')
      } else {
        this.markOtaProgress(deviceId, 82, '升级进行中', '设备已离开 BLE，可能正在下载与刷写')
      }
    }, OTA_REBOOT_WAIT_MS)

    this._otaSuccessTimer && clearTimeout(this._otaSuccessTimer)
    this._otaSuccessTimer = setTimeout(() => {
      const sessions = { ...this.sessions }
      const target = sessions[deviceId]
      if (!target || !target.otaBusy) {
        return
      }
      if (target.fwVersionCode && target.fwVersionCode !== target.otaBaselineFwCode) {
        this.markOtaSuccess(deviceId)
        return
      }
      if (target.flags && target.flags.wifiError) {
        this.markOtaFailed(deviceId, 'Wi‑Fi 连接失败：请检查 SSID / 密码或信号强度后重试')
        return
      }
      this.markOtaProgress(
        deviceId,
        90,
        'OTA 超时待确认',
        `设备仍未上报新版本，已等待 ${Math.floor(OTA_TIMEOUT_MS / 1000)} 秒；请等待再次重连后确认版本是否已切换`
      )
    }, OTA_TIMEOUT_MS)
  },

  markOtaProgress(deviceId, percent, title, detail) {
    const sessions = { ...this.sessions }
    const target = sessions[deviceId]
    if (!target) {
      return
    }
    target.otaProgress = percent
    target.otaProgressTitle = title
    target.otaProgressDetail = detail
    this.syncSessionsToView(sessions, deviceId)
  },

  markOtaSuccess(deviceId) {
    const sessions = { ...this.sessions }
    const target = sessions[deviceId]
    if (!target) {
      return
    }
    target.otaBusy = false
    target.otaState = 'success'
    target.otaProgress = 100
    target.otaProgressTitle = '升级完成'
    target.otaProgressDetail = '设备已重启，正在校验版本'
    target.otaProgressFillClass = 'ota-progress-bar-fill-success'
    this._otaSuccessTimer && clearTimeout(this._otaSuccessTimer)
    this._otaSuccessTimer = null
    this._otaWaitTimer && clearTimeout(this._otaWaitTimer)
    this._otaWaitTimer = null
    this.addLog('OTA 升级流程已结束，等待设备在状态包上报新版本号')
    this.syncSessionsToView(sessions, deviceId, {
      pendingCommand: '',
      lightSyncState: 'success',
      lightSyncText: 'OTA 已完成'
    })
    wx.showToast({ title: '升级完成，等待设备重启', icon: 'success', duration: 1500 })
  },

  markOtaFailed(deviceId, message) {
    const sessions = { ...this.sessions }
    const target = sessions[deviceId]
    if (!target) {
      return
    }
    target.otaBusy = false
    target.otaState = 'failed'
    target.otaProgress = target.otaProgress || 30
    target.otaProgressTitle = 'OTA 失败'
    target.otaProgressFillClass = 'ota-progress-bar-fill-fail'
    target.otaProgressDetail = message
    this._otaWaitTimer && clearTimeout(this._otaWaitTimer)
    this._otaWaitTimer = null
    this._otaSuccessTimer && clearTimeout(this._otaSuccessTimer)
    this._otaSuccessTimer = null
    this.addLog(message)
    this.syncSessionsToView(sessions, deviceId, {
      pendingCommand: '',
      lightSyncState: 'fail',
      lightSyncText: 'OTA 失败'
    })
    wx.showToast({ title: 'OTA 升级失败', icon: 'none', duration: 1500 })
  },

  onUnload() {
    this._unloaded = true
    this._pageVisible = false
    this.stopSimulationTimer()
    this.stopSunTickTimer()
    if (this._statusPollTimer) {
      clearInterval(this._statusPollTimer)
      this._statusPollTimer = null
    }
    if (this.lightSyncTimer) {
      clearTimeout(this.lightSyncTimer)
      this.lightSyncTimer = null
    }
    this.disconnectAll()
    wx.closeBluetoothAdapter()
    wx.offBLECharacteristicValueChange()
    wx.offBluetoothAdapterStateChange()
    wx.offBLEConnectionStateChange()
    wx.offBluetoothDeviceFound()
  },

  buildViewState(sessions, activeDeviceId = this.data.activeDeviceId, controlScope = this.data.controlScope) {
    const sessionList = Object.values(sessions)
    const fallbackSession = sessionList.find(item => item.ready) ||
      sessionList.find(item => item.connected) ||
      sessionList[0] ||
      null
    const activeSession = (activeDeviceId && sessions[activeDeviceId]) || fallbackSession
    const nextActiveDeviceId = activeSession ? activeSession.deviceId : ''
    const readyCount = sessionList.filter(item => item.ready).length
    const connectedCount = sessionList.filter(item => item.connected).length
    const effectiveScope = controlScope === CONTROL_SCOPES.all && readyCount > 1
      ? CONTROL_SCOPES.all
      : CONTROL_SCOPES.active
    const canControl = effectiveScope === CONTROL_SCOPES.all
      ? readyCount > 0
      : !!(activeSession && activeSession.ready)
    const status = activeSession ? activeSession.status : createDefaultStatus()
    const flags = activeSession ? activeSession.flags : createDefaultFlags()
    const brightness = activeSession ? activeSession.brightnessDraft : 255
    const color = activeSession ? activeSession.selectedColor : { r: 255, g: 255, b: 255 }
    const connected = connectedCount > 0
    const ready = !!(activeSession && activeSession.ready)
    const activeName = activeSession ? activeSession.name : DEVICE_NAME

    const deviceRecord = {
      name: activeName,
      deviceId: nextActiveDeviceId,
      stateText: activeSession ? sessionStateText(activeSession) : '离线',
      rssi: activeSession ? (activeSession.RSSI || 0) : 0,
      rssiText: activeSession && activeSession.RSSI ? `${activeSession.RSSI} dBm` : '--',
      // 带 codenum（1.3.0.64），与 09 OTA 的「当前固件版本」同一口径，见 deviceFirmwareText
      firmware: deviceFirmwareText(activeSession) || '--',
      sensor: flags.sensorAvailable ? 'SHT40 · Temp / Humidity' : '--'
    }

    const ota = buildOtaViewState(activeSession, this._latestFirmwareInfo)
    // 配网与 OTA 各自独立的视图对象：一个是"设备侧凭据状态 + 手机侧草稿"，
    // 一个是"版本对照 + 升级进度"，互不污染。
    const wifi = buildWifiViewState(activeSession, this._wifiInput)
    // 日出日落视图记忆化：稳态（canControl 未变化）下跳过 buildSunViewState 日期运算与 sun 重发，
    // 只在设备连接/断开导致 canControl 变化时重算一次。sun 的子字段仍由各 sun.* setData 直接更新。
    const sunDirty = !this._sunView || this._sunViewCanControl !== canControl
    const sun = sunDirty ? this.recomputeSunView(canControl) : this._sunView
    // 夜间休眠（状态包 BIT7）优先于窗口文案：休眠时灯是灭的，
    // 这时再显示"日出窗口"会让人以为设备坏了。老固件 BIT7 恒 0，走原逻辑。
    const sunBadgeText = flags.nightAsleep
      ? '夜间休眠'
      : sun.windowKey === 'sunrise' ? '日出窗口'
      : sun.windowKey === 'sunset' ? '日落窗口'
      : sun.windowKey === 'both' ? '日出+日落'
      : (sun.fetched ? '今日已知' : '等待获取')

    const viewState = {
      devices: sessionList.map(item => deviceRowFromSession(item, nextActiveDeviceId)),
      activeDeviceId: nextActiveDeviceId,
      activeDeviceName: activeName,
      deviceId: nextActiveDeviceId,
      serviceId: activeSession ? activeSession.serviceId : '',
      statusCharacteristicId: activeSession ? activeSession.statusCharacteristicId : '',
      commandCharacteristicId: activeSession ? activeSession.commandCharacteristicId : '',
      commandWriteType: activeSession ? activeSession.commandWriteType : 'write',
      commandSupportsWrite: !!(activeSession && activeSession.commandSupportsWrite),
      commandSupportsNoResponse: !!(activeSession && activeSession.commandSupportsNoResponse),
      commandPropertiesText: activeSession ? activeSession.commandPropertiesText : '--',
      connected,
      ready,
      canControl,
      readyDeviceCount: readyCount,
      connectedDeviceCount: connectedCount,
      controlScope: effectiveScope,
      deviceRecord,
      lightSyncText: syncIdleText(effectiveScope, readyCount),
      status,
      flags,
      brightnessDraft: brightness,
      effectStartedAt: activeSession ? activeSession.effectStartedAt : this.data.effectStartedAt,
      temperatureOffset: activeSession ? activeSession.temperatureOffset : 0,
      humidityOffset: activeSession ? activeSession.humidityOffset : 0,
      temperatureOffsetText: activeSession ? activeSession.temperatureOffsetText : '--',
      humidityOffsetText: activeSession ? activeSession.humidityOffsetText : '--',
      offsetSyncText: activeSession ? activeSession.offsetSyncText : '等待设备状态',
      currentPlanetColor: computeCurrentPlanetColor(status && status.mode),
      ota,
      wifi,
      sunWindowMinutes: SUN_WINDOW_MINUTES,
      sunBadgeText,
      ...brightnessControlState(brightness),
      ...colorControlState(color)
    }
    if (sunDirty) {
      viewState.sun = sun
    }
    return viewState
  },

  syncSessionsToView(sessions, activeDeviceId = this.data.activeDeviceId, extra = {}, callback) {
    this.sessions = sessions
    if (this._unloaded) {
      return
    }
    const controlScope = extra.controlScope || this.data.controlScope
    const viewState = this.buildViewState(sessions, activeDeviceId, controlScope)
    const nextLightSyncState = typeof extra.lightSyncState === 'string' ? extra.lightSyncState : this.data.lightSyncState
    const extraData = { ...extra }
    delete extraData.controlScope

    if (nextLightSyncState !== 'idle' && typeof extra.lightSyncText === 'undefined') {
      viewState.lightSyncText = this.data.lightSyncText
    }

    // 连接状态跃迁并入同一次 setData，避免多跨一次逻辑层↔渲染层通道
    const transitionMessage = this.stateTransitionLog(viewState.deviceRecord.stateText, viewState.activeDeviceName)
    if (transitionMessage) {
      viewState.logs = [`${this.logTimeLabel()} ${transitionMessage}`].concat(this.data.logs).slice(0, LOG_MAX_LINES)
    }

    this.setData({
      ...viewState,
      ...extraData
    }, () => {
      this.refreshSimulation()
      if (typeof callback === 'function') {
        callback()
      }
    })
  },

  refreshDeviceRows(sessions, callback) {
    this.sessions = sessions
    if (this._unloaded) {
      return
    }
    const sessionList = Object.values(sessions)
    const activeDeviceId = this.data.activeDeviceId
    const readyCount = sessionList.filter(item => item.ready).length
    const connectedCount = sessionList.filter(item => item.connected).length

    this.setData({
      devices: sessionList.map(item => deviceRowFromSession(item, activeDeviceId)),
      readyDeviceCount: readyCount,
      connectedDeviceCount: connectedCount
    }, () => {
      if (typeof callback === 'function') {
        callback()
      }
    })
  },

  updateSession(deviceId, updater, callback) {
    if (!deviceId) {
      return
    }

    const sessions = { ...this.sessions }
    const session = sessions[deviceId] || createDeviceSession({ deviceId })
    updater(session)
    sessions[deviceId] = session
    this.syncSessionsToView(sessions, this.data.activeDeviceId || deviceId, {}, callback)
  },

  updateTargetSessions(deviceIds, updater, callback) {
    const sessions = { ...this.sessions }
    deviceIds.forEach(deviceId => {
      const session = sessions[deviceId]
      if (session) {
        updater(session)
      }
    })
    this.syncSessionsToView(sessions, this.data.activeDeviceId, {}, callback)
  },

  // 受控目标解析。
  // ⚠️ 2026-09-13 起 WXML 的「当前 / 全部」切换行已删除（一次只连一只蝴蝶，
  //    「全部」恒 disabled），controlScope 现在恒为 'active'；下面的 all 分支
  //    **保留但休眠**——若日后恢复多设备并存，把切换 UI 加回来即可，逻辑无需重写。
  controlTargetIds() {
    const sessions = Object.values(this.sessions)
    if (this.data.controlScope === CONTROL_SCOPES.all && this.data.readyDeviceCount > 1) {
      return sessions.filter(item => item.ready).map(item => item.deviceId)
    }
    return this.data.activeDeviceId && this.data.ready ? [this.data.activeDeviceId] : []
  },

  // 切换「当前受控设备」。
  // ⚠️ 2026-09-13 起 WXML 不再调用（设备列表搬到封面扫描面板后，行点击被移除，
  // 只保留「连接」按钮）。保留实现是因为：连接流程里 syncSessionsToView(_, deviceId)
  // 已顺带切换了当前设备，这个方法本身没错，未来多设备场景下「点名字切换控制对象」
  // 仍是最直接的入口。若要彻底清理，先确认多设备切换不需要它。
  activateDevice(event) {
    const deviceId = event.currentTarget.dataset.deviceId
    if (!deviceId || !this.sessions[deviceId]) {
      return
    }
    this.syncSessionsToView(this.sessions, deviceId)
  },

  // 蓝牙属于隐私接口：先确认用户已同意隐私协议，否则 openBluetoothAdapter 会被平台拦截
  ensurePrivacyAuthorized(callback) {
    if (!wx.getPrivacySetting) {
      if (typeof callback === 'function') {
        callback(true)
      }
      return
    }

    wx.getPrivacySetting({
      success: res => {
        if (!res.needAuthorization) {
          if (typeof callback === 'function') {
            callback(true)
          }
          return
        }

        wx.requirePrivacyAuthorize({
          success: () => {
            if (typeof callback === 'function') {
              callback(true)
            }
          },
          fail: () => {
            this.addLog('未同意隐私协议，无法使用蓝牙')
            if (typeof callback === 'function') {
              callback(false)
            }
          }
        })
      },
      fail: () => {
        // 低版本基础库无隐私授权逻辑，直接放行
        if (typeof callback === 'function') {
          callback(true)
        }
      }
    })
  },

  // 手动收起扫描结果面板：只折起列表，不停止扫描本身
  // （想彻底停扫描用「断开」或连接设备，连接时 connectDevice 会 stopBluetoothDevicesDiscovery）
  closeScanList() {
    this.setData({ scanListVisible: false })
  },

  startScan() {
    // 一次只连一只蝴蝶（2026-09-13 产品定调）：
    // 已连接时不允许再扫描换蝶 —— 必须先「断开」，断开后按钮自动恢复。
    if (this.data.connected) {
      wx.showToast({ title: '请先断开当前蝴蝶', icon: 'none' })
      return
    }
    this.track('scan_start')
    // 借这次用户手势顺手申请模糊定位（位置接口须在用户主动触发下申请）。
    // 不 await：定位失败/被拒都不该拖住扫描。坐标就绪后，蝴蝶连上时会用它取日出日落。
    this.resolveSunGeo(true)
    this.setData({
      busy: true,
      // 扫描结果就地展开在按钮下方，不再需要滚到 DEVICE 章节去看列表
      scanListVisible: true,
      scanButtonText: '正在扫描...'
    })

    this.ensurePrivacyAuthorized(granted => {
      if (!granted) {
        this.setData({
          busy: false,
          scanning: false,
          scanButtonText: '扫描 PAPILLON'
        })
        return
      }

      wx.openBluetoothAdapter({
        success: () => {
          this.addLog('手机蓝牙已打开')
          this.scanDevices()
        },
        fail: err => {
          this.setData({
            busy: false,
            scanning: false,
            scanButtonText: '重新扫描'
          })
          this.addLog(`蓝牙初始化失败：${err.errMsg || err.errCode}`)
        }
      })
    })
  },

  scanDevices() {
    wx.offBluetoothDeviceFound()
    wx.onBluetoothDeviceFound(this.handleDeviceFound.bind(this))

    wx.startBluetoothDevicesDiscovery({
      allowDuplicatesKey: false,
      services: [SERVICE_UUID],
      success: () => {
        const sessions = { ...this.sessions }
        Object.keys(sessions).forEach(deviceId => {
          sessions[deviceId].lastSeenAt = 0
        })
        this.syncSessionsToView(sessions, this.data.activeDeviceId, {
          busy: false,
          scanning: true,
          scanButtonText: '继续扫描'
        })
        this.addLog('开始扫描 PAPILLON')
      },
      fail: err => {
        this.setData({
          busy: false,
          scanning: false,
          scanButtonText: '重新扫描'
        })
        this.addLog(`扫描失败：${err.errMsg || err.errCode}`)
      }
    })
  },

  handleDeviceFound(res) {
    const foundDevices = res.devices || []
    const sessions = { ...this.sessions }
    const newDeviceNames = []
    let firstNewDeviceId = ''
    let changed = false

    foundDevices.forEach(device => {
      const name = device.name || device.localName || ''
      const serviceUuids = (device.advertisServiceUUIDs || []).map(normalizeUuid)
      // 终端也广播 PAPILLON-NEST-xxxxxx，会被名字判据 `PAPILLON-` 前缀误认成蝴蝶，
      // 然后以「蝴蝶」身份进 session 列表 —— 所有蝴蝶逻辑（状态包解析 / OTA /
      // 温湿度）会跑在一个根本没有状态包的设备上。名字给人看，UUID 给程序分流。
      const isNest = serviceUuids.indexOf(NEST_PROV_SERVICE_UUID) >= 0
      const looksLikePapillon = !isNest && (looksLikePapillonName(name) || serviceUuids.indexOf(SERVICE_UUID) >= 0)

      if (!looksLikePapillon || !device.deviceId) {
        return
      }

      const isNew = !sessions[device.deviceId]
      const session = sessions[device.deviceId] || createDeviceSession({
        deviceId: device.deviceId,
        name: name || DEVICE_NAME,
        RSSI: device.RSSI || 0
      })

      session.name = name || session.name || DEVICE_NAME
      session.RSSI = device.RSSI || session.RSSI || 0
      session.lastSeenAt = Date.now()
      sessions[device.deviceId] = session

      if (isNew) {
        newDeviceNames.push(session.name)
        if (!firstNewDeviceId) {
          firstNewDeviceId = device.deviceId
        }
      }
      changed = true
    })

    if (!changed) {
      return
    }

    if (newDeviceNames.length) {
      this.addLog(`发现 ${newDeviceNames.join('、')}`)
    }

    this.syncSessionsToView(sessions, this.data.activeDeviceId || firstNewDeviceId)
  },

  connectDevice(event) {
    const deviceId = event.currentTarget.dataset.deviceId
    const device = this.sessions[deviceId] || this.data.devices.find(item => item.deviceId === deviceId)

    if (!deviceId) {
      return
    }

    const sessions = { ...this.sessions }
    const session = sessions[deviceId] || createDeviceSession({
      deviceId,
      name: device ? device.name : DEVICE_NAME
    })
    if (session.ready) {
      this.syncSessionsToView(sessions, deviceId)
      return
    }
    // 一次只连一只蝴蝶（2026-09-13 产品定调）：
    // 连新的之前先把其它已连接的会话全部断掉，杜绝两台并存。
    // 放在这里而不是只靠 UI 禁用扫描，是为了任何入口（含后续加的快捷入口）都生效。
    const staleIds = Object.keys(sessions).filter(id => id !== deviceId && sessions[id].connected)
    if (staleIds.length) {
      staleIds.forEach(id => {
        wx.closeBLEConnection({ deviceId: id })
        resetSessionConnection(sessions[id])
      })
      this.addLog(`已断开先前的 ${staleIds.length} 台连接，改为连接 ${session.name}`)
    }
    session.connecting = true
    sessions[deviceId] = session
    this.syncSessionsToView(sessions, deviceId, {
      busy: true
    })

    if (this.data.scanning) {
      wx.stopBluetoothDevicesDiscovery()
    }
    wx.createBLEConnection({
      deviceId,
      timeout: 10000,
      success: () => {
        this.updateSession(deviceId, item => {
          item.connected = true
          item.connecting = false
        }, () => {
          this.setData({
            busy: false,
            scanning: false,
            scanButtonText: '重新扫描'
          })
        })
        this.addLog(`${session.name} 已连接`)
        this.track('device_connect', { deviceId })
        // MTU 协商：固件侧 NimBLE 的 PREFERRED_MTU 已配 247，协商成功时 Wi-Fi 凭据可 1 片下发。
        // 必须在订阅 notify 之前发起，协商失败时安静回退到默认 23，不影响后续流程。
        // 部分 iOS 微信版本不支持 setBLEMTU，需 fail 兜底。
        if (typeof wx.setBLEMTU === 'function') {
          wx.setBLEMTU({
            deviceId,
            mtu: BLE_TARGET_MTU,
            success: res => {
              const finalMtu = (res && res.mtu) || BLE_TARGET_MTU
              this.addLog(`MTU 已协商到 ${finalMtu}`)
            },
            fail: err => {
              this.addLog(`MTU 协商失败，沿用默认 23：${(err && err.errMsg) || (err && err.errCode) || '未知'}`)
            }
          })
        }
        setTimeout(() => {
          this.discoverServices(deviceId)
        }, 500)
      },
      fail: err => {
        this.updateSession(deviceId, item => {
          resetSessionConnection(item)
        }, () => {
          this.setData({
            busy: false
          })
        })
        this.addLog(`${session.name} 连接失败：${err.errMsg || err.errCode}`)
      }
    })
  },

  discoverServices(deviceId) {
    wx.getBLEDeviceServices({
      deviceId,
      success: res => {
        const service = (res.services || []).find(item => normalizeUuid(item.uuid) === SERVICE_UUID)
        if (!service) {
          this.updateSession(deviceId, item => {
            resetSessionConnection(item)
          }, () => {
            this.setData({
              busy: false
            })
          })
          this.addLog('未找到 PAPILLON 服务')
          return
        }

        this.updateSession(deviceId, item => {
          item.serviceId = service.uuid
        })
        this.addLog('已找到 PAPILLON 服务')
        this.discoverCharacteristics(deviceId, service.uuid)
      },
      fail: err => {
        this.updateSession(deviceId, item => {
          resetSessionConnection(item)
        }, () => {
          this.setData({
            busy: false
          })
        })
        this.addLog(`服务发现失败：${err.errMsg || err.errCode}`)
      }
    })
  },

  discoverCharacteristics(deviceId, serviceId) {
    wx.getBLEDeviceCharacteristics({
      deviceId,
      serviceId,
      success: res => {
        const characteristics = res.characteristics || []
        const statusChar = characteristics.find(item => normalizeUuid(item.uuid) === STATUS_UUID)
        const commandChar = characteristics.find(item => normalizeUuid(item.uuid) === COMMAND_UUID)
        const wifiCredChar = characteristics.find(item => normalizeUuid(item.uuid) === WIFI_CRED_UUID)
        const ackChar = characteristics.find(item => normalizeUuid(item.uuid) === ACK_UUID)
        const deviceInfoChar = characteristics.find(item => normalizeUuid(item.uuid) === DEVICE_INFO_UUID)
        const fwVersionChar = characteristics.find(item => normalizeUuid(item.uuid) === FW_VERSION_UUID)

        if (!statusChar || !commandChar) {
          this.updateSession(deviceId, item => {
            resetSessionConnection(item)
          }, () => {
            this.setData({
              busy: false
            })
          })
          this.addLog('未找到状态通知或命令写入通道')
          return
        }

        const commandSupportsWrite = !!(commandChar.properties && commandChar.properties.write)
        const commandSupportsNoResponse = !!(commandChar.properties && commandChar.properties.writeNoResponse)
        const wifiCredWrite = !!(wifiCredChar && wifiCredChar.properties && wifiCredChar.properties.write)
        const wifiCredWriteNoResponse = !!(wifiCredChar && wifiCredChar.properties && wifiCredChar.properties.writeNoResponse)
        const otaCapable = !!wifiCredChar && (wifiCredWrite || wifiCredWriteNoResponse)

        this.updateSession(deviceId, item => {
          item.statusCharacteristicId = statusChar.uuid
          item.commandCharacteristicId = commandChar.uuid
          item.commandWriteType = commandSupportsNoResponse ? 'writeNoResponse' : 'write'
          item.commandSupportsWrite = commandSupportsWrite
          item.commandSupportsNoResponse = commandSupportsNoResponse
          item.commandPropertiesText = describeProperties(commandChar.properties || {})
          item.wifiCredCharacteristicId = wifiCredChar ? wifiCredChar.uuid : ''
          item.wifiCredWriteType = wifiCredWriteNoResponse ? 'writeNoResponse' : (wifiCredWrite ? 'write' : '')
          item.otaCapable = otaCapable
          item.otaUnsupported = !wifiCredChar
          item.ackCharacteristicId = ackChar ? ackChar.uuid : ''
          item.ackSupported = !!(ackChar && ackChar.properties && ackChar.properties.notify)
          item.deviceInfoCharacteristicId = deviceInfoChar ? deviceInfoChar.uuid : ''
          item.fwVersionCharacteristicId = fwVersionChar ? fwVersionChar.uuid : ''
        }, () => {
          if (!otaCapable) {
            this.addLog(`当前固件未提供 OTA 通道，需升级到 v${OTA_FALLBACK_LATEST_VERSION} 才能远程升级`)
          } else {
            this.addLog('已识别 Wi-Fi 凭据通道，可发起空中升级')
          }
        })
        this.addLog(`命令通道 ${describeProperties(commandChar.properties || {})}`)
        this.enableNotify(deviceId, serviceId, statusChar.uuid, () => {
          // 状态通道就绪后再挂 ACK 通知与只读信息；错开 250ms 避免连续订阅失败
          if (ackChar && ackChar.properties && ackChar.properties.notify) {
            setTimeout(() => {
              this.enableAckNotify(deviceId, serviceId, ackChar.uuid)
            }, 250)
          } else {
            this.addLog('当前固件未提供 ACK 通道，命令结果以状态包为准')
          }
          if (fwVersionChar) {
            setTimeout(() => {
              this.readFirmwareVersion(deviceId, serviceId, fwVersionChar.uuid)
            }, 400)
          }
          if (deviceInfoChar) {
            setTimeout(() => {
              this.readDeviceInfo(deviceId, serviceId, deviceInfoChar.uuid)
            }, 700)
          }
        })
      },
      fail: err => {
        this.updateSession(deviceId, item => {
          resetSessionConnection(item)
        }, () => {
          this.setData({
            busy: false
          })
        })
        this.addLog(`通道发现失败：${err.errMsg || err.errCode}`)
      }
    })
  },

  enableNotify(deviceId, serviceId, characteristicId, done) {
    wx.notifyBLECharacteristicValueChange({
      deviceId,
      serviceId,
      characteristicId,
      state: true,
      success: () => {
        // 部分 iOS 微信基础库在蓝牙适配器开启前注册全局回调后不会派发通知；
        // 状态通道真正订阅成功后重新挂载，确保状态包能进入解析器。
        wx.offBLECharacteristicValueChange()
        wx.onBLECharacteristicValueChange(this.handleBleValueChange.bind(this))
        this.updateSession(deviceId, item => {
          item.ready = true
          item.connected = true
          item.connecting = false
        }, () => {
          this.setData({
            busy: false,
            lightSyncState: 'idle',
            // 连接真正就绪（notify 订阅成功）→ 收起扫描列表。
            // 此刻封面银蝶已变彩蝶（connectedDeviceCount > 0），
            // 列表消失 + 蝴蝶变色是同一个动作，用户不用再点一次。
            scanListVisible: false
          })
        })
        this.addLog('状态通知已开启')
        // 蝴蝶接入即自动确保当日同区域日出日落已就绪，并把时间下发给这只蝴蝶
        // （命中缓存只读、未命中才请求云函数）。
        this.ensureSunTimesOnConnect(deviceId)
        // iOS 微信 BLE 兼容：订阅后先 read 一次特征值，强制 CCCD 写入确认，
        // 避免连续订阅时第一个 notify 通道静默失效（ACK 正常但 STATUS 收不到）。
        // 同时直接检查 success 回调里的 res.value——部分微信版本在 success 里直接返回数据。
        wx.readBLECharacteristicValue({
          deviceId,
          serviceId,
          characteristicId,
          success: (res) => {
            this.addLog('已读取状态特征值（CCCD 确认）')
            if (res && res.value && res.value.byteLength >= 10) {
              this.addLog(`状态特征值 read 直接返回数据（len=${res.value.byteLength}）`)
              this.parseStatus(res.value, deviceId)
            }
          },
          fail: err => {
            this.addLog(`读取状态特征值失败：${err.errMsg || err.errCode}`)
          }
        })
        // 启动状态轮询：每 2 秒 read 一次 STATUS，作为 notify 的备份通道。
        // 即使 notify 因微信 BLE 兼容问题不触发，轮询 read 也能保证温湿度更新。
        this._statusPollTimer = setInterval(() => {
          if (!this.data.connected || !this.data.ready) {
            return
          }
          wx.readBLECharacteristicValue({
            deviceId,
            serviceId,
            characteristicId,
            success: (res) => {
              if (res && res.value && res.value.byteLength >= 10) {
                this.parseStatus(res.value, deviceId)
              }
            },
            fail: () => {}
          })
        }, 2000)
        setTimeout(() => {
          this.writeCommandToDevice(deviceId, COMMANDS.requestStatus, '请求状态')
        }, 300)
        if (typeof done === 'function') {
          done()
        }
      },
      fail: err => {
        this.updateSession(deviceId, item => {
          item.ready = false
          item.connecting = false
        }, () => {
          this.setData({
            busy: false
          })
        })
        this.addLog(`通知开启失败：${err.errMsg || err.errCode}`)
      }
    })
  },

  enableAckNotify(deviceId, serviceId, characteristicId) {
    wx.notifyBLECharacteristicValueChange({
      deviceId,
      serviceId,
      characteristicId,
      state: true,
      success: () => {
        this.updateSession(deviceId, item => {
          item.ackEnabled = true
        })
        this.addLog('命令应答(ACK)通知已开启')
      },
      fail: err => {
        this.updateSession(deviceId, item => {
          item.ackEnabled = false
        })
        this.addLog(`ACK 通知开启失败：${err.errMsg || err.errCode}`)
      }
    })
  },

  readFirmwareVersion(deviceId, serviceId, characteristicId) {
    wx.readBLECharacteristicValue({
      deviceId,
      serviceId,
      characteristicId,
      success: () => {
        // 结果由 wx.onBLECharacteristicValueChange 回调回来
        this.addLog('已请求读取固件版本')
        // iOS 对"只读且无 notify 属性"的特征，read 结果可能不上报，
        // 这里做一次兜底提示，方便在开发者工具里判断是否是平台限制
        setTimeout(() => {
          const session = this.sessions[deviceId]
          if (session && !session.fwVersionCode) {
            this.addLog('未收到固件版本回包（部分 iOS 版本对只读特征不回传），将按状态包判断')
          }
        }, 3000)
      },
      fail: err => {
        this.addLog(`读取固件版本失败：${err.errMsg || err.errCode}`)
      }
    })
  },

  readDeviceInfo(deviceId, serviceId, characteristicId) {
    wx.readBLECharacteristicValue({
      deviceId,
      serviceId,
      characteristicId,
      success: () => {
        this.addLog('已请求读取设备信息')
      },
      fail: err => {
        this.addLog(`读取设备信息失败：${err.errMsg || err.errCode}`)
      }
    })
  },

  handleBleValueChange(res) {
    const uuid = normalizeUuid(res.characteristicId)
    if (uuid === ACK_UUID) {
      this.parseAck(res.value, res.deviceId)
      return
    }
    if (uuid === FW_VERSION_UUID) {
      this.parseFirmwareVersion(res.value, res.deviceId)
      return
    }
    if (uuid === DEVICE_INFO_UUID) {
      this.parseDeviceInfo(res.value, res.deviceId)
      return
    }
    if (uuid !== STATUS_UUID) {
      // 诊断：未知特征值的 notify/read 结果到达，记录 uuid 便于排查
      this.addLog(`BLE 数据到达（未知特征 ${uuid}，len=${res.value ? res.value.byteLength : 0}）`)
      return
    }
    this.parseStatus(res.value, res.deviceId)
  },

  /* 固件 ACK 包前 4 字节：[cmd_id][ack_status][latency_ms u16 LE]；
   * 新版 ACK 后附 10 字节状态前缀，作为 STATUS 通知的兼容兜底。 */
  parseAck(buffer, deviceId = this.data.activeDeviceId) {
    if (!buffer || buffer.byteLength < 4) {
      return
    }
    const view = new DataView(buffer)
    const commandId = view.getUint8(0)
    const ackStatus = view.getUint8(1)
    const latency = view.getUint16(2, true)
    const ok = ackStatus === 0x00
    const statusText = ACK_STATUS_TEXT[ackStatus] || `未知状态 ${ackStatus}`
    const cmdHex = `0x${commandId.toString(16).padStart(2, '0')}`
    this.addLog(`ACK ${cmdHex} ${statusText}（${latency} ms，len=${buffer.byteLength}）`)
    if (commandId === COMMANDS.requestStatus[0] && buffer.byteLength >= 14) {
      const statusBuffer = buffer instanceof ArrayBuffer
        ? buffer.slice(4, 14)
        : buffer.buffer.slice(buffer.byteOffset + 4, buffer.byteOffset + 14)
      this.addLog(`ACK 附带状态：v${new DataView(statusBuffer).getUint8(0)}，开始解析`)
      try {
        this.parseStatus(statusBuffer, deviceId)
        this.addLog('已从 ACK 状态回包更新温湿度')
      } catch (err) {
        const detail = err && (err.message || err.errMsg || String(err))
        console.error('[PAPILLON] ACK status parse failed:', err)
        this.addLog(`ACK 状态解析失败：${detail}`)
        const fallbackView = new DataView(statusBuffer)
        const fallbackTemperature = fallbackView.getInt16(5, true) / 100
        const fallbackHumidity = fallbackView.getUint16(7, true) / 100
        const fallbackTemperatureTone = temperatureStateTone(fallbackTemperature, true)
        const fallbackHumidityTone = humidityStateTone(fallbackHumidity, true)
        this.setData({
          'status.temperature': fallbackTemperature,
          'status.humidity': fallbackHumidity,
          'status.temperatureText': `${fallbackTemperature.toFixed(1)}°C`,
          'status.humidityText': `${Math.round(fallbackHumidity)}%`,
          'status.temperatureReading': fallbackTemperature.toFixed(1),
          'status.humidityReading': `${Math.round(fallbackHumidity)}`,
          'status.temperatureStateTone': fallbackTemperatureTone,
          'status.humidityStateTone': fallbackHumidityTone,
          'status.temperatureStateTier': readingTierText(fallbackTemperatureTone),
          'status.humidityStateTier': readingTierText(fallbackHumidityTone),
          'status.filterReady': true,
          'status.temperatureStateText': '已读取',
          'status.humidityStateText': '已读取',
          'temperature': fallbackTemperature,
          'humidity': fallbackHumidity
        })
        this.addLog(`已用 ACK 原始数据显示：${fallbackTemperature.toFixed(1)}°C / ${Math.round(fallbackHumidity)}%`)
      }
    }
    if (!ok) {
      if (commandId === OTA_CMD[0]) {
        this.markOtaFailed(deviceId, `设备拒绝升级：${statusText}`)
        return
      }
      wx.showToast({
        title: `命令 ${cmdHex} ${statusText}`,
        icon: 'none',
        duration: 1200
      })
    }
  },

  /* 固件版本包 12 字节：[version_code u32 LE][major][minor][patch][build u16 LE][3 reserved]。
   * 读到后写回 session.status.deviceVersion，OTA 区域即可自动判定"落后可升/已是最新"。 */
  parseFirmwareVersion(buffer, deviceId = this.data.activeDeviceId) {
    // 完整包 12 字节：[version_code u32 LE][major][minor][patch][build u16 LE][3 reserved]
    // 至少要 9 字节才能读到 build（u16 占 offset 7-8）
    if (!buffer || buffer.byteLength < 9) {
      this.addLog('固件版本包长度异常')
      return
    }
    const view = new DataView(buffer)
    const versionCode = view.getUint32(0, true)
    const major = view.getUint8(4)
    const minor = view.getUint8(5)
    const patch = view.getUint8(6)
    const build = view.getUint16(7, true)
    const versionText = `${major}.${minor}.${patch}`
    let otaCompleted = false

    this.updateSession(deviceId, item => {
      // OTA 期间重连：真实固件版本号发生变化即判定升级完成
      const baseline = item.otaBaselineFwCode || 0
      if (item.otaBusy && item.otaState !== 'success' && baseline > 0 && versionCode !== baseline) {
        otaCompleted = true
      }
      item.fwVersionCode = versionCode
      item.fwBuild = build
      item.status = {
        ...item.status,
        deviceVersion: versionText
      }
    }, () => {
      // syncSessionsToView 已按 session.status.deviceVersion 重建 ota 视图
      // 这里仅记一次"读到版本"日志；outdated/outdated=可见性 走 buildOtaViewState 用 version_code 判定
      const cachedLatest = this._latestFirmwareInfo || {}
      const latestCode = Number(cachedLatest.version_code) || 0
      let logSuffix = ''
      let versionTag = '未知'
      if (latestCode > 0) {
        if (versionCode < latestCode) {
          logSuffix = `，云端最新 v${cachedLatest.version_name}（code ${latestCode}），可升级`
          versionTag = '旧版'
        } else if (cachedLatest.force_update) {
          logSuffix = '，云端标记为强制升级'
          versionTag = versionCode > latestCode ? '新版' : '同版'
        } else {
          logSuffix = '，已是最新'
          versionTag = versionCode >= latestCode ? '新版' : '旧版'
        }
      } else {
        logSuffix = `（云端未拉到，使用 fallback v${OTA_FALLBACK_LATEST_VERSION}）`
        versionTag = '未比对云端'
      }
      this.addLog(`设备固件 ${versionTag} · v${versionText}（build ${build}，code ${versionCode}）${logSuffix}`)
      if (otaCompleted) {
        this.markOtaSuccess(deviceId)
      }
      // 触发云端最新版本拉取（缓存未过期则直接复用）
      this.refreshLatestFromCloud(versionCode)
    })
  },

  // 查询云端最新固件清单：manifestOnly:true 模式只读 manifest,省去 getTempFileURL 配额
  // 缓存策略：24h 内命中缓存;升级完成后重连会再触发一次(可能云端又发新版)
  // 降级策略：云函数失败/不可用 → 缓存空 + fallback 版本,不打扰用户
  refreshLatestFromCloud(currentVersionCode) {
    if (this._unloaded) {
      return
    }
    const now = Date.now()
    if (this._latestFirmwareInfo
      && (now - this._latestFirmwareQueriedAt) < LATEST_FIRMWARE_CACHE_MS) {
      return
    }
    if (this._latestFirmwareInflight) {
      return
    }
    if (typeof wx === 'undefined' || !wx.cloud || typeof wx.cloud.callFunction !== 'function') {
      this.addLog('当前基础库不支持 wx.cloud，沿用本地 fallback 版本号')
      return
    }
    this._latestFirmwareInflight = true
    wx.cloud.callFunction({
      name: 'getFirmwareUrl',
      data: {
        currentVersionCode: Number(currentVersionCode) || 0,
        manifestOnly: true
      },
      success: res => {
        this._latestFirmwareInflight = false
        const payload = res && res.result
        if (!payload || payload.code !== 0 || !payload.version_code) {
          this.addLog(`云端版本拉取失败：${(payload && payload.errMsg) || '返回异常'}`)
          return
        }
        // 缓存并标记查询时间
        this._latestFirmwareInfo = {
          version_code: Number(payload.version_code) || 0,
          version_name: typeof payload.version_name === 'string' ? payload.version_name : '',
          release_notes: typeof payload.release_notes === 'string' ? payload.release_notes : '',
          force_update: !!payload.force_update,
          build_date: typeof payload.build_date === 'string' ? payload.build_date : '',
          git_sha: typeof payload.git_sha === 'string' ? payload.git_sha : '',
          size_bytes: Number(payload.size_bytes) || 0
        }
        this._latestFirmwareQueriedAt = now
        this.addLog(`云端最新 v${this._latestFirmwareInfo.version_name}（code ${this._latestFirmwareInfo.version_code}${this._latestFirmwareInfo.force_update ? '，强制升级' : ''}）`)
        // 触发一次视图刷新,让 OTA 区的最新版本号与"可升级"红字按新数据回算
        if (this.sessions) {
          this.syncSessionsToView(this.sessions, this.data.activeDeviceId)
        }
      },
      fail: err => {
        this._latestFirmwareInflight = false
        const detail = (err && err.errMsg) || (err && err.errCode) || '未知错误'
        this.addLog(`云端版本查询失败：${detail}，沿用 fallback v${OTA_FALLBACK_LATEST_VERSION}`)
      }
    })
  },

  /* 设备信息包 12 字节：[major][minor][patch][hw_model][boot_reason][uptime u32 LE][3 reserved] */
  parseDeviceInfo(buffer, deviceId = this.data.activeDeviceId) {
    if (!buffer || buffer.byteLength < 10) {
      return
    }
    const view = new DataView(buffer)
    const major = view.getUint8(0)
    const minor = view.getUint8(1)
    const patch = view.getUint8(2)
    const hardwareModel = view.getUint8(3)
    const bootReason = view.getUint8(4)
    const uptimeSeconds = view.getUint32(5, true)

    this.updateSession(deviceId, item => {
      item.deviceInfoText = `v${major}.${minor}.${patch} · 机型 ${hardwareModel} · 启动原因 ${bootReason} · 运行 ${formatUptime(uptimeSeconds)}`
      item.deviceUptimeSeconds = uptimeSeconds
    }, () => {
      this.addLog(`设备信息：v${major}.${minor}.${patch}，已运行 ${formatUptime(uptimeSeconds)}`)
    })
  },

  parseStatus(buffer, deviceId = this.data.activeDeviceId) {
    if (!buffer || buffer.byteLength < 10) {
      this.addLog('收到状态包长度异常')
      return
    }

    const activeId = this.data.activeDeviceId || deviceId || ''
    if (!this.sessions || typeof this.sessions !== 'object') {
      this.sessions = {}
    }
    if (activeId && this.sessions[activeId]) {
      deviceId = activeId
    }
    let session = this.sessions[deviceId]
    if (!session) {
      // 诊断：deviceId 不匹配时记录，并回退到 activeDeviceId，不再静默丢弃
      this.addLog(`状态包到达但 session 未找到（deviceId=${deviceId}，activeId=${activeId}，len=${buffer.byteLength}）`)
      if (activeId && activeId !== deviceId) {
        session = this.sessions[activeId]
      }
      if (!session) {
        // 最后兜底：创建临时 session，确保数据能被解析和渲染
        const sessions = { ...this.sessions }
        session = createDeviceSession({ deviceId: deviceId || activeId, name: DEVICE_NAME })
        sessions[session.deviceId] = session
        this.sessions = sessions
        deviceId = session.deviceId
      } else {
        deviceId = activeId
      }
    }

    session.status = session.status || createDefaultStatus()
    session.flags = session.flags || createDefaultFlags()
    session.temperatureOffset = Number(session.temperatureOffset) || 0
    session.humidityOffset = Number(session.humidityOffset) || 0

    const view = new DataView(buffer)
    const version = view.getUint8(0)
    const mode = view.getUint8(1)
    const brightness = view.getUint8(2)
    const ledA = view.getUint8(3)
    const ledB = view.getUint8(4)
    const temperature = view.getInt16(5, true) / 100
    const humidity = view.getUint16(7, true) / 100
    const flags = view.getUint8(9)
    const hasOffsets = buffer.byteLength >= 14 && version >= 2
    const temperatureOffsetX100 = hasOffsets ? view.getInt16(10, true) : Math.round(session.temperatureOffset * 100)
    const humidityOffsetX100 = hasOffsets ? view.getInt16(12, true) : Math.round(session.humidityOffset * 100)
    const temperatureOffset = temperatureOffsetX100 / 100
    const humidityOffset = humidityOffsetX100 / 100
    const hasEnvAlertFlags = buffer.byteLength >= 15 && version >= 3
    const envAlertFlags = hasEnvAlertFlags ? view.getUint8(14) : 0
    // 第 15 字节：Wi-Fi 配置反馈位（固件写入）。旧固件只发 15 字节，这里按长度兜底。
    const hasWifiStatus = buffer.byteLength >= 16
    const wifiStatusByte = hasWifiStatus ? view.getUint8(15) : 0
    const wifiCredReceived = !!(wifiStatusByte & WIFI_STATUS.credReceived)
    const wifiConnected = !!(wifiStatusByte & WIFI_STATUS.connected)
    const wifiCredSaved = !!(wifiStatusByte & WIFI_STATUS.credSaved)
    const wifiError = !!(wifiStatusByte & WIFI_STATUS.error)
    // 第 16~18 字节：固件 semver。状态通知在 iOS/Android 都可靠送达，因此优先用它
    // 作为设备当前固件版本，规避"只读特征 read 在 iOS 不上报"的坑。
    const hasFwVersion = buffer.byteLength >= 19
    const statusFwMajor = hasFwVersion ? view.getUint8(16) : 0
    const statusFwMinor = hasFwVersion ? view.getUint8(17) : 0
    const statusFwPatch = hasFwVersion ? view.getUint8(18) : 0
    const statusFwVersion = hasFwVersion ? `${statusFwMajor}.${statusFwMinor}.${statusFwPatch}` : ''
    const temperatureWarning = (flags & STATUS_FLAGS.temperatureWarning) !== 0
    const humidityWarning = (flags & STATUS_FLAGS.humidityWarning) !== 0
    // BIT7（V45 昼夜作息）：夜间静置满 1 小时后设备灭灯待机。注意它是**待机**
    // 不是**离线** —— BLE 广播一直在，手机随时能连上，连上即苏醒。
    // 老固件该位恒 0，所以这里只会读到 false，等价于"不支持"。
    const nightAsleep = (flags & STATUS_FLAGS.nightAsleep) !== 0
    const temperatureAlertActive = hasEnvAlertFlags
      ? (envAlertFlags & ENV_ALERT_FLAGS.temperatureActive) !== 0
      : temperatureWarning
    const humidityAlertActive = hasEnvAlertFlags
      ? (envAlertFlags & ENV_ALERT_FLAGS.humidityActive) !== 0
      : humidityWarning
    const parsedFlags = {
      sensorAvailable: (flags & STATUS_FLAGS.sensorAvailable) !== 0,
      sensorReadOk: (flags & STATUS_FLAGS.sensorReadOk) !== 0,
      bleConnected: (flags & STATUS_FLAGS.bleConnected) !== 0,
      notifyEnabled: (flags & STATUS_FLAGS.notifyEnabled) !== 0,
      filterReady: (flags & STATUS_FLAGS.filterReady) !== 0,
      temperatureWarning,
      humidityWarning,
      temperatureAlertActive,
      humidityAlertActive,
      envAlertFastFlash: (envAlertFlags & ENV_ALERT_FLAGS.fastFlash) !== 0,
      wifiCredReceived,
      wifiConnected,
      wifiCredSaved,
      wifiError,
      wifiReady: wifiCredSaved && wifiConnected
    }
    const sensorDataReady = parsedFlags.filterReady ||
      (parsedFlags.sensorAvailable && parsedFlags.sensorReadOk)
    const temperatureStatusText = temperatureStateText(temperature, sensorDataReady)
    const humidityStatusText = humidityStateText(humidity, sensorDataReady)
    const temperatureTone = temperatureStateTone(temperature, sensorDataReady)
    const humidityTone = humidityStateTone(humidity, sensorDataReady)
    const temperatureGauge = temperatureGaugePercent(temperature, sensorDataReady)
    const humidityGauge = humidityGaugePercent(humidity, sensorDataReady)
    const shouldResetEffectClock = session.status.mode !== mode || !session.effectStartedAt
    // 状态包第 0 字节是"状态协议版本"，不是固件版本。固件版本优先级：
    //   1) 状态包自带的 semver（第 16~18 字节，iOS/Android 都可靠送达）
    //   2) **保留**上一次解析出的有效版本（FW_VERSION 特征回包写回的也是这个字段）
    //   3) 兜底"未知"
    // ⚠️ 第 2 级必须是「保留」而不是重算。parseStatus 有两条入口：完整 20 字节 notify，
    //    和 parseAck() 切出的 10 字节状态前缀兜底（那条路 hasFwVersion 恒为 false）。
    //    少了这级保留，一次「请求状态」的 ACK 回包就会把上一条完整包解析出的 `1.3.0`
    //    覆盖成字符串 '未知' —— 表现为「FIRMWARE 一行间歇性什么都不显示」。
    // ⚠️ 保留时同样要校验：全 0 的 semver（固件那三字节没填）不是有效版本号，
    //    否则会把「0.0.0」当成真实版本一路带下去。
    const prevDeviceVersion = String((session.status && session.status.deviceVersion) || '')
    const validPrevVersion = isValidSemver(prevDeviceVersion) && !/^0(\.0)+$/.test(prevDeviceVersion.trim())
      ? prevDeviceVersion
      : ''
    const deviceVersion = statusFwVersion || validPrevVersion || '未知'
    const wifiStatusText = buildWifiStatusText(wifiCredReceived, wifiConnected, wifiCredSaved, wifiError)
    const nextStatus = {
      version,
      mode,
      modeText: MODE_TEXT[mode] || `未知 ${mode}`,
      brightness,
      ledA,
      ledB,
      ledAText: formatLed(ledA),
      ledBText: formatLed(ledB),
      temperature,
      humidity,
      temperatureText: sensorDataReady ? `${temperature.toFixed(1)}°C` : '--.-°C',
      humidityText: sensorDataReady ? `${Math.round(humidity)}%` : '--%',
      temperatureReading: sensorDataReady ? temperature.toFixed(1) : '--.-',
      humidityReading: sensorDataReady ? `${Math.round(humidity)}` : '--',
      temperatureStateText: temperatureStatusText,
      humidityStateText: humidityStatusText,
      temperatureStateTone: temperatureTone,
      humidityStateTone: humidityTone,
      temperatureStateTier: readingTierText(temperatureTone),
      humidityStateTier: readingTierText(humidityTone),
      temperatureGaugeStyle: gaugeStyle(temperatureGauge),
      temperatureGaugeMarkerStyle: gaugeMarkerStyle(temperatureGauge),
      humidityGaugeStyle: gaugeStyle(humidityGauge),
      humidityGaugeMarkerStyle: gaugeMarkerStyle(humidityGauge),
      environmentStateText: environmentStateText(temperatureStatusText, humidityStatusText, sensorDataReady),
      boardLightText: boardLightSummaryText(parsedFlags, version > 0),
      blueLed1Text: boardLightItemText(parsedFlags.temperatureAlertActive, version > 0, '粉红到红'),
      blueLed2Text: boardLightItemText(parsedFlags.humidityAlertActive, version > 0, '浅蓝到深蓝'),
      alertStageText: alertStageText(parsedFlags),
      temperatureThresholdText: `>=${TEMPERATURE_WARNING_C}°C`,
      humidityThresholdText: `>=${HUMIDITY_WARNING_PERCENT}%`,
      flags,
      filterReady: sensorDataReady,
      temperatureOffset,
      humidityOffset,
      deviceVersion,
      wifiStatusText
    }

    const sessions = { ...this.sessions }
    const nextSession = sessions[deviceId] || createDeviceSession({ deviceId })
    nextSession.status = nextStatus
    nextSession.flags = parsedFlags
    nextSession.brightnessDraft = brightness
    nextSession.temperatureOffset = temperatureOffset
    nextSession.humidityOffset = humidityOffset
    nextSession.temperatureOffsetText = offsetTextFromX100(temperatureOffsetX100, '°C')
    nextSession.humidityOffsetText = offsetTextFromX100(humidityOffsetX100, '%RH')
    nextSession.offsetSyncText = hasOffsets ? '已从设备同步' : '固件未上报偏移'
    nextSession.effectStartedAt = shouldResetEffectClock ? Date.now() : nextSession.effectStartedAt
    if (nextSession.otaBusy && nextSession.otaState !== 'success') {
      if (parsedFlags.wifiError) {
        this.markOtaFailed(deviceId, 'Wi‑Fi 连接失败：请检查 SSID / 密码或信号强度后重试')
        return
      }
      if (parsedFlags.wifiConnected) {
        nextSession.otaProgress = Math.max(nextSession.otaProgress || 0, 92)
        nextSession.otaProgressTitle = '设备已恢复 BLE'
        nextSession.otaProgressDetail = '正在读取新固件版本'
      }
    }
    sessions[deviceId] = nextSession

    // 凭据接收状态首次翻转时给一次 Toast，让用户当场知道网络是否配置成功
    const prevFlags = session.flags || createDefaultFlags()
    if (!prevFlags.wifiCredReceived && wifiCredReceived) {
      wx.showToast({ title: '已收到 Wi-Fi 凭据', icon: 'success', duration: 1500 })
    } else if (!prevFlags.wifiError && wifiError) {
      wx.showToast({ title: 'Wi-Fi 凭据无效', icon: 'none', duration: 1800 })
    }
    // 昼夜作息状态翻转只写日志、不弹 Toast：它每小时最多发生两次，且在夜间
    // 无人值守时发生，弹窗只会吵到用户。留痕是为了定位"为什么灯自己灭了"。
    if (prevFlags.nightAsleep !== nightAsleep) {
      this.addLog(nightAsleep
        ? '蝴蝶进入夜间休眠（灯已灭，BLE 仍可连接）'
        : '蝴蝶已苏醒')
    }

    const activeDeviceId = this.data.activeDeviceId || deviceId
    if (deviceId === activeDeviceId) {
      this.syncSessionsToView(sessions, activeDeviceId)
    } else {
      this.refreshDeviceRows(sessions)
    }

    // 连接后挂起的时钟校准在这里收口：此刻才知道协议版本，能安全判断
    // 这台设备吃不吃得下「时刻省略」帧。
    this.flushPendingClockSync(deviceId, version)

    this.addLog(`${session.name} 状态 ${bufferToHex(buffer)}`)

    // 一次性固件版本探针：把状态包里与版本有关的形状摊平成一行人话。
    // 08 的 FIRMWARE 行有三个数据源（状态包 semver / FW_VERSION 特征 / 设备信息特征），
    // 只显示 '--' 时无法区分是哪一条断了 —— 这条日志直接给出分诊结论：
    //   「状态包固件 未携带」        → 设备跑的是老固件（第 16~18 字节是后加的）→ 需 OTA
    //   「状态包固件 1.3.0」但行仍 '--' → 渲染层问题，查 deviceRecord 的刷新时机
    if (!nextSession.versionProbeLogged) {
      nextSession.versionProbeLogged = true
      const fwBytes = hasFwVersion ? `${statusFwMajor}.${statusFwMinor}.${statusFwPatch}` : '未携带'
      // code 为 null 才是「未读到」；0 是「读到了但固件没带发布号」，两者的
      // 排障含义完全不同，所以用 Number.isFinite 而不是 `|| '未读到'`。
      const probeCode = Number.isFinite(nextSession.fwVersionCode) ? nextSession.fwVersionCode : '未读到'
      this.addLog(`固件版本探针：包长 ${buffer.byteLength} / 协议 v${version} / 状态包固件 ${fwBytes} / FW_VERSION 特征 code ${probeCode}（build ${nextSession.fwBuild || '—'}） / 设备信息特征 ${nextSession.deviceInfoText ? '有' : '无'}`)
    }
  },

  sendSimpleCommand(event) {
    const commandName = event.currentTarget.dataset.command
    const command = COMMANDS[commandName]
    if (!command) {
      return
    }

    const targetIds = this.controlTargetIds()
    if (!targetIds.length) {
      this.addLog('设备还未准备好')
      return
    }

    const mode = MODE_BY_COMMAND[commandName]
    const nextColor = commandName === 'full' ? { r: 255, g: 255, b: 255 } : null

    this.track('effect_apply', { command: commandName })

    this.updateTargetSessions(targetIds, item => {
      if (nextColor) {
        item.selectedColor = cloneColor(nextColor)
      }
      if (typeof mode !== 'undefined') {
        item.effectStartedAt = Date.now()
        item.status = {
          ...item.status,
          mode,
          modeText: MODE_TEXT[mode] || item.status.modeText,
          ledA: 0xff,
          ledB: 0xff,
          ledAText: '-',
          ledBText: '-'
        }
      }
    }, () => {
      this.clearLightSyncTimer()
      if (commandName === 'default') {
        this._simFrame = 0
      }
      this.setData({
        pendingCommand: commandName,
        lightSyncState: 'syncing',
        lightSyncText: this.data.controlScope === CONTROL_SCOPES.all && targetIds.length > 1 ? '同步全部灯效中' : '同步灯效中',
        ...(nextColor ? colorControlState(nextColor) : {})
      }, () => {
        this.refreshSimulation()
      })
    })

    wx.showToast({
      title: MODE_TEXT_BY_COMMAND[commandName] || '已发送',
      icon: 'none',
      duration: 600
    })
    this.writeCommandToTargets(targetIds, command, MODE_TEXT_BY_COMMAND[commandName] || '发送命令', {
      onComplete: result => {
        this.setData({
          pendingCommand: '',
          lightSyncState: result.failed ? 'fail' : 'success',
          lightSyncText: result.failed ? '灯效同步失败' : '灯效已同步'
        })
        this.clearLightSyncSoon()
      }
    })
    setTimeout(() => {
      if (this.data.pendingCommand === commandName) {
        this.setData({ pendingCommand: '' })
      }
    }, 1200)
  },

  sendColor(event) {
    const { r, g, b } = event.currentTarget.dataset
    const color = { r: Number(r), g: Number(g), b: Number(b) }
    this.updateSelectedColor(color, () => {
      this.sendSelectedColor()
    })
  },

  sendSelectedColor() {
    const targetIds = this.controlTargetIds()
    if (!targetIds.length) {
      this.addLog('设备还未准备好')
      return
    }

    const color = cloneColor(this.data.selectedColor)
    const selectedColorText = rgbToHex(color)
    this.clearLightSyncTimer()
    this.updateTargetSessions(targetIds, item => {
      item.selectedColor = cloneColor(color)
      item.effectStartedAt = Date.now()
      item.status = {
        ...item.status,
        mode: 1,
        modeText: MODE_TEXT[1],
        ledA: 0xff,
        ledB: 0xff,
        ledAText: '-',
        ledBText: '-'
      }
    }, () => {
      this.setData({
        lightSyncState: 'syncing',
        lightSyncText: this.data.controlScope === CONTROL_SCOPES.all && targetIds.length > 1 ? '同步全部颜色中' : '同步颜色中'
      }, () => {
        this.refreshSimulation()
      })
    })
    this.writeCommandToTargets(targetIds, [0x05, color.r, color.g, color.b], `设置颜色 ${selectedColorText}`, {
      allowFallback: true,
      onComplete: result => {
        this.setData({
          lightSyncState: result.failed ? 'fail' : 'success',
          lightSyncText: result.failed ? '颜色同步失败' : '颜色已同步'
        })
        wx.showToast({
          title: result.failed ? '颜色同步失败' : '颜色已同步',
          icon: 'none',
          duration: result.failed ? 800 : 600
        })
        this.clearLightSyncSoon()
        setTimeout(() => {
          this.writeCommandToTargets(targetIds, COMMANDS.requestStatus, '请求状态')
        }, 260)
      }
    })
  },

  clearLightSyncTimer() {
    if (this.lightSyncTimer) {
      clearTimeout(this.lightSyncTimer)
      this.lightSyncTimer = null
    }
  },

  clearLightSyncSoon() {
    this.clearLightSyncTimer()
    this.lightSyncTimer = setTimeout(() => {
      this.setData({
        lightSyncState: 'idle',
        lightSyncText: syncIdleText(this.data.controlScope, this.data.readyDeviceCount)
      })
      this.lightSyncTimer = null
    }, 1400)
  },

  updateSelectedColor(color, callback) {
    const nextColor = cloneColor(color)
    const activeSession = this.sessions[this.data.activeDeviceId]
    if (activeSession) {
      activeSession.selectedColor = cloneColor(nextColor)
    }

    this.setData({
      ...colorControlState(nextColor)
    }, () => {
      this.refreshSimulation()
      if (typeof callback === 'function') {
        callback()
      }
    })
  },

  updatePaletteColor(hue, saturation, value, callback) {
    const nextHue = clampNumber(hue, 0, 360)
    const nextSaturation = clampNumber(saturation, 0, 100)
    const nextValue = clampNumber(value, 0, 100)
    const nextColor = hsvToRgb(nextHue, nextSaturation, nextValue)
    const activeSession = this.sessions[this.data.activeDeviceId]
    if (activeSession) {
      activeSession.selectedColor = cloneColor(nextColor)
    }

    this.setData({
      ...colorControlState(nextColor)
    }, () => {
      this.refreshSimulation()
      if (typeof callback === 'function') {
        callback()
      }
    })
  },

  updateColorFromWheelPoint(point, callback) {
    if (!point) {
      return
    }

    wx.createSelectorQuery()
      .in(this)
      .select('#colorWheel')
      .boundingClientRect(rect => {
        if (!rect || !rect.width || !rect.height) {
          return
        }

        const centerX = rect.left + rect.width / 2
        const centerY = rect.top + rect.height / 2
        const dx = point.x - centerX
        const dy = point.y - centerY
        const radius = Math.min(rect.width, rect.height) / 2
        const distance = Math.min(Math.sqrt(dx * dx + dy * dy), radius)
        if (distance <= radius * COLOR_WHEEL_CENTER_RADIUS_RATIO) {
          if (typeof callback === 'function') {
            callback(false)
          }
          return
        }

        const hue = (Math.atan2(dy, dx) * 180 / Math.PI + 360) % 360
        const saturation = distance / radius * 100
        this.updatePaletteColor(hue, saturation, this.data.paletteValue, () => {
          if (typeof callback === 'function') {
            callback(true)
          }
        })
      })
      .exec()
  },

  onColorWheelTouch(event) {
    this.updateColorFromWheelPoint(touchPointFromEvent(event))
  },

  onColorWheelEnd(event) {
    this.updateColorFromWheelPoint(touchPointFromEvent(event), changed => {
      if (changed) {
        this.sendSelectedColor()
      }
    })
  },

  onBrightnessRingTouch(event) {
    const point = touchPointFromEvent(event)
    if (!point) {
      return
    }

    wx.createSelectorQuery()
      .in(this)
      .select('#brightnessRing')
      .boundingClientRect(rect => {
        if (!rect || !rect.width || !rect.height) {
          return
        }

        const centerX = rect.left + rect.width / 2
        const centerY = rect.top + rect.height / 2
        const dx = point.x - centerX
        const dy = point.y - centerY
        const degrees = (Math.atan2(dx, -dy) * 180 / Math.PI + 360) % 360
        const value = Math.round(degrees / 360 * 255)
        const activeSession = this.sessions[this.data.activeDeviceId]
        if (activeSession) {
          activeSession.brightnessDraft = value
        }
        this.setData({
          ...brightnessControlState(value)
        }, () => {
          this.refreshSimulation()
        })
      })
      .exec()
  },

  onBrightnessRingEnd() {
    const targetIds = this.controlTargetIds()
    if (!targetIds.length) {
      this.addLog('设备还未准备好')
      return
    }

    const value = this.data.brightnessDraft
    this.clearLightSyncTimer()
    this.updateTargetSessions(targetIds, item => {
      item.brightnessDraft = value
      item.status = {
        ...item.status,
        brightness: value
      }
    }, () => {
      this.setData({
        lightSyncState: 'syncing',
        lightSyncText: this.data.controlScope === CONTROL_SCOPES.all && targetIds.length > 1 ? '同步全部亮度中' : '同步亮度中'
      })
    })
    this.writeCommandToTargets(targetIds, [0x06, value], `设置亮度 ${value}`, {
      onComplete: result => {
        this.setData({
          lightSyncState: result.failed ? 'fail' : 'success',
          lightSyncText: result.failed ? '亮度同步失败' : '亮度已同步'
        })
        this.clearLightSyncSoon()
      }
    })
  },

  effectFrameFor(mode) {
    if (mode === 3) {
      return frameFromElapsed(this.data.effectStartedAt, RAINBOW_FRAME_MS)
    }
    if (mode === 4) {
      return frameFromElapsed(this.data.effectStartedAt, DEMO_FRAME_MS)
    }
    if (mode === 5) {
      return frameFromElapsed(this.data.effectStartedAt, DEFAULT_FRAME_MS)
    }
    if (mode === 20) {
      return frameFromElapsed(this.data.effectStartedAt, JELLYFISH_FRAME_MS)
    }
    if (mode === 21) {
      return frameFromElapsed(this.data.effectStartedAt, AURORA_FRAME_MS)
    }
    if (mode === 22) {
      return frameFromElapsed(this.data.effectStartedAt, METEOR_FRAME_MS)
    }
    if (planetIndexFromMode(mode) >= 0) {
      return frameFromElapsed(this.data.effectStartedAt, PLANET_FRAME_MS)
    }
    return this._simFrame || 0
  },

  simulationStateFor(side, index, effectFrame) {
    const mode = this.data.status.mode
    const frame = typeof effectFrame === 'number' ? effectFrame : this.effectFrameFor(mode)
    const brightness = this.data.brightnessDraft
    const selected = this.data.selectedColor
    const offColor = { r: 24, g: 30, b: 34 }
    const temperatureWarning = this.data.flags.temperatureAlertActive
    const humidityWarning = this.data.flags.humidityAlertActive

    if (temperatureWarning || humidityWarning) {
      const intensity = alertIntensity(this._simFrame || 0, this.data.flags.envAlertFastFlash)
      let color

      if (temperatureWarning && humidityWarning) {
        color = side === 'A'
          ? temperatureAlertColor(this.data.status.temperature)
          : humidityAlertColor(this.data.status.humidity)
      } else if (temperatureWarning) {
        color = temperatureAlertColor(this.data.status.temperature)
      } else {
        color = humidityAlertColor(this.data.status.humidity)
      }

      return { color: scaleRgbValue(scaleRgb(color, Math.max(brightness, 96)), intensity), active: true }
    }

    if (mode === 0) {
      return { color: offColor, active: false }
    }

    if (mode === 1) {
      return { color: scaleRgb(selected, brightness), active: true }
    }

    if (mode === 2) {
      const current = side === 'A' ? this.data.status.ledA : this.data.status.ledB
      const active = current === index
      return { color: scaleRgb(active ? selected : offColor, active ? brightness : 80), active }
    }

    if (mode === 3) {
      const sideShift = side === 'A' ? 0 : 180
      return { color: scaleRgb(hsvToRgb((frame * 4 + index * 30 + sideShift) % 360, 100, 100), brightness), active: true }
    }

    if (mode === 4) {
      const active = (index + frame) % 3 === 0
      const sideShift = side === 'A' ? 0 : 180
      return { color: scaleRgb(active ? hsvToRgb((frame * 6 + index * 12 + sideShift) % 360, 100, 100) : offColor, active ? brightness : 70), active }
    }

    if (mode === 20) {
      return jellyfishLedState(side, index, frame, brightness)
    }

    if (mode === 21) {
      return auroraLedState(side, index, frame, brightness)
    }

    if (mode === 22) {
      return meteorLedState(side, index, frame, brightness)
    }

    if (planetIndexFromMode(mode) >= 0) {
      return planetLedState(mode, side, index, frame, brightness)
    }

    const color = defaultBreathState(frame).color
    return { color: scaleRgb(color, brightness), active: true }
  },

  // 【保留】逐颗灯位构建 —— 02 章已不再渲染它（Freeze §6：Butterfly 不是 LED preview）。
  // 留作 MAINTENANCE → 诊断 里「灯板工程视图」的能力储备，届时直接复用即可。
  buildBoardDots(effectFrame) {
    const sides = ['A', 'B']
    return sides.reduce((dots, side) => {
      const positions = BOARD_LED_POSITIONS[side].slice(0, LED_COUNT_PER_WING)
      positions.forEach((position, index) => {
        const state = this.simulationStateFor(side, index, effectFrame)
        dots.push({
          id: `${side}${index}`,
          number: index + 1,
          ref: position.ref,
          side,
          active: state.active,
          style: ledPackageStyle(position),
          glowStyle: ledGlowStyle(state.color, state.active)
        })
      })
      return dots
    }, [])
  },

  // 02 BUTTERFLY 图版：蝶身光感
  //   mode       → 辉光的色相（core / amber / moss / vermilion）
  //   brightness → 辉光强度（.butterfly-aura 的 opacity 基底）
  //   连接态      → 亮 / 只剩极弱一层
  //   温湿度告警   → 强制朱砂，且不受亮度影响
  //
  // 蝴蝶贴图（银→彩的显形）不再经过这里 —— 它是纯 CSS 关键帧（.butterfly-swap-*），
  // 与飞行 / 振翅共用同一根 11s 轴。走 data 反而会因为刷新时机不同步而漂。
  //
  // 呼吸不用 JS 驱动：官方《渲染性能优化》明确「避免通过连续 setData 改变界面的形式来实现动画」，
  // 而呼吸就是一条纯正弦 opacity 曲线 —— 交给 CSS animation（.butterfly-lit 的 butterfly-breathe，
  // 8000ms 8 段不规则节奏，FREEZE §9.2）。
  // 亮度用「嵌套 opacity」表达：外层 .butterfly-aura 给基底（亮度/告警），
  // 中间 .butterfly-aura-rise 给「何时起光」，内层 animation 走 0.55→0.95，三者相乘。
  // 于是 JS 只在 mode / brightness / 连接态 / 告警变化时 setData 一次。
  buildButterflyStage(alertsActive) {
    const connected = !!this.data.connected
    const brightness = clampNumber(this.data.brightnessDraft, 0, 255)
    const alerting = !!alertsActive
    const variant = butterflyLightVariant(this.data.status.mode, alerting)
    // 色相随 mode / 告警换；mode 0（全灭）时 variant 为空串 → 空类名，不亮
    const glowClass = butterflyGlowClass(variant)

    let lightBase = 0
    if (alerting) {
      lightBase = 1
    } else if (connected && variant) {
      lightBase = brightness / 255
    } else if (!connected) {
      // OFFLINE · 等待呼吸：没通电也要"活着" —— 留一层弱辉光，跟着 CSS
      // butterfly-breathe 曲线脉动（有效光 0.30×0.55~0.95 = 0.17~0.29），
      // CONNECTED 时同档是 0.29~0.51，区分清晰。
      // ⚠️ 禁止把 OFFLINE 做成灰纸板 —— 蝶永远在呼吸。
      lightBase = 0.30
    }

    return {
      presence: connected ? 'CONNECTED' : 'OFFLINE',
      visualState: connected ? 'BREATHING' : 'RESTING',
      specimenNo: butterflySpecimenNo(this.data.deviceRecord.deviceId || this.data.activeDeviceName),
      glowClass,
      lightBase: lightBase.toFixed(3)
    }
  },

  refreshSimulation() {
    if (!this._pageVisible || this._unloaded) {
      return
    }

    // 帧计数仍然推进：ENVIRONMENT 的环境卡告警闪烁（v1 遗留）还在用它，
    // 等 05 章换皮时一并改为 CSS 动画。蝶身光感已不依赖它。
    this._simFrame = ((this._simFrame || 0) + 1) % 720

    const alertsActive = !!(this.data.flags.temperatureAlertActive || this.data.flags.humidityAlertActive)
    // 只在状态真的变了才 setData —— 静止时一个字节都不发
    const signature = [
      this.data.status.mode,
      this.data.brightnessDraft,
      this.data.connected,
      this.data.activeDeviceName,
      this.data.deviceRecord.deviceId,
      alertsActive ? 1 : 0
    ].join('|')
    if (signature === this._staticSignature) {
      return
    }
    this._staticSignature = signature

    this.setData({
      butterflyStage: this.buildButterflyStage(alertsActive)
    })
  },

  onTemperatureInput(event) {
    this.setData({ actualTemperature: event.detail.value })
  },

  onHumidityInput(event) {
    this.setData({ actualHumidity: event.detail.value })
  },

  applyTemperatureCalibration() {
    const actual = parseDecimal(this.data.actualTemperature)
    const current = this.data.status.temperature

    if (!this.data.ready || actual === null || !Number.isFinite(current) || !this.data.status.filterReady) {
      this.addLog('请输入实际温度')
      return
    }

    const offsetX100 = clampOffset(this.data.temperatureOffset + actual - current)
    const offset = offsetX100 / 100
    const [low, high] = toSignedOffsetBytes(offsetX100)
    const deviceId = this.data.activeDeviceId
    this.writeCommandToDevice(deviceId, [0x0a, low, high], `温度偏移 ${formatSigned(offset)} °C`, {
      allowFallback: true,
      onSuccess: () => {
        this.updateSession(deviceId, item => {
          item.temperatureOffset = offset
          item.temperatureOffsetText = `${formatSigned(offset)} °C`
          item.offsetSyncText = '等待设备确认'
        })
        setTimeout(() => {
          this.writeCommandToDevice(deviceId, COMMANDS.requestStatus, '请求状态')
        }, 300)
      }
    })
  },

  applyHumidityCalibration() {
    const actual = parseDecimal(this.data.actualHumidity)
    const current = this.data.status.humidity

    if (!this.data.ready || actual === null || !Number.isFinite(current) || !this.data.status.filterReady) {
      this.addLog('请输入实际湿度')
      return
    }

    const offsetX100 = clampOffset(this.data.humidityOffset + actual - current)
    const offset = offsetX100 / 100
    const [low, high] = toSignedOffsetBytes(offsetX100)
    const deviceId = this.data.activeDeviceId
    this.writeCommandToDevice(deviceId, [0x0b, low, high], `湿度偏移 ${formatSigned(offset)} %RH`, {
      allowFallback: true,
      onSuccess: () => {
        this.updateSession(deviceId, item => {
          item.humidityOffset = offset
          item.humidityOffsetText = `${formatSigned(offset)} %RH`
          item.offsetSyncText = '等待设备确认'
        })
        setTimeout(() => {
          this.writeCommandToDevice(deviceId, COMMANDS.requestStatus, '请求状态')
        }, 300)
      }
    })
  },

  resetCalibration() {
    const deviceId = this.data.activeDeviceId
    this.writeCommandToDevice(deviceId, [0x0a, 0x00, 0x00], '温度偏移清零', {
      allowFallback: true,
      onSuccess: () => {
        this.updateSession(deviceId, item => {
          item.temperatureOffset = 0
          item.temperatureOffsetText = '+0.00 °C'
          item.offsetSyncText = '等待设备确认'
        })
        setTimeout(() => {
          this.writeCommandToDevice(deviceId, [0x0b, 0x00, 0x00], '湿度偏移清零', {
            allowFallback: true,
            onSuccess: () => {
              this.updateSession(deviceId, item => {
                item.humidityOffset = 0
                item.humidityOffsetText = '+0.00 %RH'
                item.offsetSyncText = '等待设备确认'
              })
              setTimeout(() => {
                this.writeCommandToDevice(deviceId, COMMANDS.requestStatus, '请求状态')
              }, 300)
            }
          })
        }, 300)
      }
    })
  },

  requestStatus() {
    const targetIds = this.controlTargetIds()
    if (!targetIds.length) {
      this.addLog('设备还未准备好')
      return
    }
    this.writeCommandToTargets(targetIds, COMMANDS.requestStatus, '请求状态')
  },

  writeCommandToDevice(deviceId, bytes, label, options = {}) {
    const session = this.sessions[deviceId]
    if (!session || !session.ready || !session.serviceId || !session.commandCharacteristicId) {
      this.addLog('设备还未准备好')
      if (typeof options.onFail === 'function') {
        options.onFail({ errMsg: '设备还未准备好' })
      }
      return
    }

    // 带参命令按固件 papillon_ble_parse_command 的长度约定做前置校验，
    // 长度不符固件会直接回 INVALID_ATTR_VALUE_LEN，这里提前拦下并给出可读提示
    const spec = PARAM_COMMANDS[bytes[0]]
    if (spec && bytes.length !== spec.len) {
      const message = `命令 ${spec.name} 载荷长度应为 ${spec.len}（${spec.desc}），实际 ${bytes.length}`
      this.addLog(`${message}，已拦截`)
      if (typeof options.onFail === 'function') {
        options.onFail({ errMsg: message })
      }
      return
    }

    const hex = bytesToHex(bytes)
    const writeType = options.writeType || session.commandWriteType || 'write'
    const writeOptions = {
      deviceId,
      serviceId: session.serviceId,
      characteristicId: session.commandCharacteristicId,
      value: bytesToBuffer(bytes),
      writeType,
      success: () => {
        this.addLog(`${session.name} ${label}：${hex} ${writeType}`)
        if (typeof options.onSuccess === 'function') {
          options.onSuccess()
        }
      },
      fail: err => {
        const errCode = err && typeof err.errCode !== 'undefined' ? err.errCode : 'unknown'
        const errMsg = err && err.errMsg ? err.errMsg : ''
        this.addLog(`${session.name} ${label}失败：${hex} code=${errCode} ${errMsg}`)

        const fallbackWriteType = writeType === 'writeNoResponse' && session.commandSupportsWrite
          ? 'write'
          : session.commandSupportsNoResponse && writeType !== 'writeNoResponse'
            ? 'writeNoResponse'
            : ''

        if (options.allowFallback && fallbackWriteType) {
          this.addLog(`${label}改用${fallbackWriteType === 'writeNoResponse' ? '无回复写' : '普通写'}重试`)
          setTimeout(() => {
            this.writeCommandToDevice(deviceId, bytes, label, {
              ...options,
              writeType: fallbackWriteType,
              allowFallback: false
            })
          }, 250)
          return
        }

        if (typeof options.onFail === 'function') {
          options.onFail(err)
        }
      }
    }

    wx.writeBLECharacteristicValue(writeOptions)
  },

  writeCommandToTargets(deviceIds, bytes, label, options = {}) {
    const targets = (deviceIds || []).filter(deviceId => {
      const session = this.sessions[deviceId]
      return session && session.ready
    })
    const result = {
      success: 0,
      failed: 0
    }

    const writeNext = index => {
      if (index >= targets.length) {
        if (typeof options.onComplete === 'function') {
          options.onComplete(result)
        }
        return
      }

      const deviceId = targets[index]
      this.writeCommandToDevice(deviceId, bytes, label, {
        ...options,
        onSuccess: () => {
          result.success += 1
          if (typeof options.onSuccess === 'function') {
            options.onSuccess(deviceId)
          }
          setTimeout(() => {
            writeNext(index + 1)
          }, 90)
        },
        onFail: err => {
          result.failed += 1
          if (typeof options.onFail === 'function') {
            options.onFail(err, deviceId)
          }
          setTimeout(() => {
            writeNext(index + 1)
          }, 90)
        }
      })
    }

    if (!targets.length) {
      this.addLog('设备还未准备好')
      if (typeof options.onComplete === 'function') {
        options.onComplete({ success: 0, failed: 1 })
      }
      return
    }

    writeNext(0)
  },

  writeCommand(bytes, label, options = {}) {
    this.writeCommandToDevice(this.data.activeDeviceId, bytes, label, options)
  },

  disconnectTargets(targetIds) {
    if (this.data.scanning) {
      wx.stopBluetoothDevicesDiscovery()
    }

    targetIds.forEach(deviceId => {
      wx.closeBLEConnection({ deviceId })
    })

    const sessions = { ...this.sessions }
    targetIds.forEach(deviceId => {
      if (sessions[deviceId]) {
        resetSessionConnection(sessions[deviceId])
      }
    })

    this.syncSessionsToView(sessions, this.data.activeDeviceId, {
      busy: false,
      scanning: false,
      lightSyncState: 'idle',
      scanButtonText: '扫描 PAPILLON'
    })
  },

  disconnect() {
    const targetIds = this.data.activeDeviceId
      ? [this.data.activeDeviceId]
      : Object.values(this.sessions).filter(item => item.connected).map(item => item.deviceId)
    this.disconnectTargets(targetIds)
  },

  disconnectAll() {
    const targetIds = Object.values(this.sessions).filter(item => item.connected).map(item => item.deviceId)
    this.disconnectTargets(targetIds)
  },

  toggleDeviceRecord() {
    this.setData({ deviceRecordExpanded: !this.data.deviceRecordExpanded })
  },

  // 09 工程信息折叠区（校准 / 诊断 / 日志 三段平铺）· 默认折叠
  toggleEngineering() {
    this.setData({ engineeringExpanded: !this.data.engineeringExpanded })
  },

  handleAdapterStateChange(res) {
    if (!res.available) {
      const sessions = { ...this.sessions }
      Object.keys(sessions).forEach(deviceId => {
        resetSessionConnection(sessions[deviceId])
      })
      this.syncSessionsToView(sessions, this.data.activeDeviceId, {
        busy: false,
        scanning: false,
        lightSyncState: 'idle',
        lightSyncText: ''
      })
      this.addLog('手机蓝牙不可用')
    }
  },

  handleConnectionStateChange(res) {
    if (!this.sessions[res.deviceId]) {
      return
    }

    if (!res.connected) {
      const target = this.sessions[res.deviceId]
      if (target && target.otaBusy) {
        this.markOtaProgress(res.deviceId, 88, '升级进行中', '设备已断 BLE，正在连 Wi-Fi 升级')
        return
      }
      this.updateSession(res.deviceId, item => {
        resetSessionConnection(item)
      }, () => {
        this.setData({
          lightSyncState: 'idle'
        })
      })
      this.addLog(`${this.sessions[res.deviceId].name} 连接已断开`)
    }
  },

  logTimeLabel() {
    const now = new Date()
    return `${String(now.getHours()).padStart(2, '0')}:${String(now.getMinutes()).padStart(2, '0')}:${String(now.getSeconds()).padStart(2, '0')}`
  },

  // 连接状态跃迁 → 日志。只记「已就绪 / 进入提醒 / 提醒解除」三类：
  // 可连接 / 连接中 / 发现服务 属中间态太碎，且连接与断开各自已有日志，重复记会刷屏。
  // 提醒日志成对出现：进入与恢复要么都记、要么都不记——否则日志里会留下一条孤立的「超限」。
  // 冷却只作用于提醒对，且窗口内最多落一对；就绪日志不受冷却约束。
  stateTransitionLog(stateText, deviceName) {
    const previous = this._lastStateText
    if (stateText === previous) {
      return ''
    }
    this._lastStateText = stateText

    const label = deviceName || DEVICE_NAME
    const now = Date.now()

    if (stateText === '提醒中') {
      if (now < (this._alertLogCooldownUntil || 0)) {
        // 冷却中：这一轮提醒整对都不记，避免出现无配对的「超限」
        this._alertEpisodeLogged = false
        return ''
      }
      this._alertEpisodeLogged = true
      this._alertLogCooldownUntil = now + ALERT_LOG_COOLDOWN_MS
      return `${label} 温湿度超限，进入提醒`
    }

    if (previous === '提醒中') {
      if (!this._alertEpisodeLogged) {
        // 进入时就被冷却挡掉了，恢复也不记，保持成对
        return ''
      }
      this._alertEpisodeLogged = false
      this._alertLogCooldownUntil = now + ALERT_LOG_COOLDOWN_MS
      return `${label} 温湿度恢复正常`
    }

    if (stateText === '已就绪') {
      return `${label} 已就绪，可以调它的光`
    }
    return ''
  },

  addLog(message) {
    if (this._unloaded) {
      return
    }
    const logs = [`${this.logTimeLabel()} ${message}`].concat(this.data.logs).slice(0, LOG_MAX_LINES)
    this.setData({ logs })
  }
})

const MODE_TEXT_BY_COMMAND = {
  default: '星栖',
  off: '全灭',
  full: '白光全亮',
  scan: '逐颗扫描',
  rainbow: '彩虹',
  demo: '演示灯效',
  planetMercury: '水星',
  planetVenus: '金星',
  planetEarth: '地球',
  planetMars: '火星',
  planetJupiter: '木星',
  planetSaturn: '土星',
  planetUranus: '天王星',
  planetNeptune: '海王星',
  planetPluto: '冥王星',
  complementary: '互补色',
  music: '音乐律动',
  wave: '波浪',
  jellyfish: '海洋水母',
  aurora: '极光漫游',
  meteor: '流星回响',
  sunrise: '日出',
  sunset: '日落'
}
