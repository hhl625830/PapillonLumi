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
const FW_VERSION_UUID = '9f7d0007-3d5a-4f6b-9f8d-8b6f3a2c0001'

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
// 单包内容字节数。MTU 23（默认）→ ATT 负载 20 字节，首片额外多带 1 字节 total 头；
// 协商 MTU 247 后 Wi-Fi 凭据可一次性塞进单包，省去 8 次分片与 8 次连接事件。
// 协商逻辑在 connectDevice 成功回调里通过 wx.setBLEMTU 发起。
const WIFI_CRED_CHUNK_PAYLOAD = 15
const WIFI_CRED_MAX_LEN = 128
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
// sunrise-sunset.org 经纬度默认上海。wx.cloud 未开通时走手动入口
const SUN_DEFAULT_LOCATION = { name: '上海市', lat: 31.2304, lng: 121.4737 }
const SUN_CLOUD_FUNCTION_NAME = 'getSunTimes'

// 城市名缓存：同一城市只逆地址解析一次，命中缓存就跳过高德逆地址解析（省每日配额）
const SUN_CITY_CACHE_KEY = 'papillon_sun_city_cache'
const SUN_CITY_CACHE_TOLERANCE_DEG = 0.25 // 约 28km 视作同一座城市——用户在整个城区内移动都不会再调高德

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

// AURORA_WANDER V2 复刻（与固件 render_aurora_wander_frame() 对齐）
//   60s 无缝循环：12 个色相/亮度/光带关键帧 + 7 锚点亮度包络 + 10s 呼吸
//   + 双频扰动 + 12s sway + 暖色窗左右错相。空间表 (r,y,zone) 与固件
//   s_aurora_wing_pos[] 一致；buffer index = UI index（PCB 编号图已确认
//   串联顺序 = L1..L12 / R1..R12）。
const AURORA_WANDER_DURATION_MS = 60000
const AURORA_WANDER_PHASE_MS = 700          // 右翼滞后 0.7s
const AURORA_WANDER_WASH_Q8 = 90            // 光带外圈基础亮度 / 峰值亮度 = 35%
const AURORA_WANDER_BAND_MIN = 140          // 光带最小峰值（gamma 2.2 + 48-cap 后 count=12/48 ≈ PWM 25%，肉眼可见的下限）
const AURORA_WANDER_FRONT_RATIO = 2 / 5     // 前缘半宽 = width × 2/5
const AURORA_WANDER_TAIL_RATIO = 6 / 5      // 尾缘半宽 = width × 6/5（拖尾）
const AURORA_WANDER_BREATH_MS = 10000
const AURORA_WANDER_BREATH_PCT = 4
const AURORA_WANDER_JA_MS = 2400
const AURORA_WANDER_JB_MS = 3750
const AURORA_WANDER_JITTER_PCT = 2.5
const AURORA_WANDER_SWAY_MS = 12000
const AURORA_WANDER_SWAY_PCT = 6
const AURORA_WANDER_SWAY_HUE_DEG = 9
const AURORA_WANDER_WARM_HUE_DEG = 18

// 12 个 Spatial ID 的 (r,y,zone)。zone 位掩码决定到达延迟（CENTER 先、OUTER 后）。
const AURORA_WANDER_LED_POS = [
  { r: 8,   y: 110, zone: 0x01 }, // L1  / R1   body
  { r: 62,  y: 60,  zone: 0x06 }, // L2  / R2   inner-low
  { r: 118, y: 25,  zone: 0x0C }, // L3  / R3   middle-low outer
  { r: 175, y: 0,   zone: 0x08 }, // L4  / R4   outer-most-down
  { r: 145, y: 50,  zone: 0x0E }, // L5  / R5   inner-middle low
  { r: 100, y: 95,  zone: 0x06 }, // L6  / R6   inner mid
  { r: 165, y: 160, zone: 0x0C }, // L7  / R7   middle-up outer
  { r: 205, y: 215, zone: 0x08 }, // L8  / R8   outer-upper
  { r: 255, y: 255, zone: 0x08 }, // L9  / R9   outer-most-up
  { r: 130, y: 230, zone: 0x02 }, // L10 / R10  inner upper
  { r: 80,  y: 175, zone: 0x02 }, // L11 / R11  inner middle up
  { r: 58,  y: 120, zone: 0x02 }, // L12 / R12  inner middle
]

const AURORA_WANDER_ZONE_DELAY_MS = [0, 120, 260, 420]  // CENTER / INNER / MIDDLE / OUTER

// 12 个关键帧：t_ms, hue_unwrap_deg, sat, val, peak_r, width_r, gain_q8, dir(±1)
//   hue_unwrap = 展开值：跨 0° 的色相存为负数，mod 360 后即真色相。
//   末帧 t=60000 与首帧 t=0 在所有维度上对齐 → 无缝循环。
const AURORA_WANDER_KEYS = [
  { t: 0,     hue: 218, sat: 219, val: 170, peak: 10,  width: 50,  gain: 90,  dir:  1 },
  { t: 8000,  hue: 222, sat: 174, val: 199, peak: 75,  width: 85,  gain: 140, dir:  1 },
  { t: 18000, hue: 190, sat: 255, val: 239, peak: 205, width: 120, gain: 185, dir:  1 },
  { t: 28000, hue: 145, sat: 179, val: 236, peak: 245, width: 150, gain: 225, dir:  1 },
  { t: 33000, hue: 78,  sat: 153, val: 243, peak: 200, width: 255, gain: 255, dir: -1 },
  { t: 38000, hue: 42,  sat: 153, val: 255, peak: 165, width: 255, gain: 250, dir: -1 },
  { t: 43000, hue: 21,  sat: 179, val: 255, peak: 185, width: 225, gain: 235, dir:  1 },
  { t: 48000, hue: 341, sat: 148, val: 255, peak: 225, width: 185, gain: 200, dir:  1 },
  { t: 52000, hue: 292, sat: 180, val: 249, peak: 150, width: 150, gain: 170, dir: -1 },
  { t: 56000, hue: 229, sat: 144, val: 247, peak: 90,  width: 115, gain: 130, dir: -1 },
  { t: 58000, hue: 222, sat: 174, val: 199, peak: 40,  width: 80,  gain: 95,  dir: -1 },
  { t: 60000, hue: 218, sat: 219, val: 170, peak: 10,  width: 50,  gain: 90,  dir:  1 }
]

// 7 个亮度环境锚点（0..255）：苏醒 / 流动 / 青绿 / 高潮 / 暖色 / 紫漫游 / 回归
const AURORA_WANDER_ENV = [
  { t: 0,     v: 26  },
  { t: 8000,  v: 77  },
  { t: 18000, v: 140 },
  { t: 28000, v: 191 },
  { t: 38000, v: 230 },
  { t: 48000, v: 204 },
  { t: 56000, v: 115 },
  { t: 60000, v: 26  }
]

function auroraWanderSample(tMs) {
  let k = 0
  while (k < AURORA_WANDER_KEYS.length - 1 && tMs >= AURORA_WANDER_KEYS[k + 1].t) k++
  const a = AURORA_WANDER_KEYS[k]
  const b = AURORA_WANDER_KEYS[k + 1] || a
  const span = b.t - a.t
  const f = span > 0 ? Math.max(0, Math.min(1, (tMs - a.t) / span)) : 0
  return {
    hue:   a.hue   + (b.hue   - a.hue)   * f,
    sat:   a.sat   + (b.sat   - a.sat)   * f,
    val:   a.val   + (b.val   - a.val)   * f,
    peak:  a.peak  + (b.peak  - a.peak)  * f,
    width: a.width + (b.width - a.width) * f,
    gain:  a.gain  + (b.gain  - a.gain)  * f,
    dir:   (f < 0.5 ? a.dir : b.dir)
  }
}

function auroraWanderEnv(tMs) {
  let k = 0
  while (k < AURORA_WANDER_ENV.length - 1 && tMs >= AURORA_WANDER_ENV[k + 1].t) k++
  const a = AURORA_WANDER_ENV[k]
  const b = AURORA_WANDER_ENV[k + 1] || a
  const span = b.t - a.t
  const f = span > 0 ? Math.max(0, Math.min(1, (tMs - a.t) / span)) : 0
  return a.v + (b.v - a.v) * f
}

function auroraWanderBand(r, peak, width, dir) {
  const signed = (r - peak) * dir
  const abs = Math.abs(signed)
  const half = signed >= 0 ? width * AURORA_WANDER_FRONT_RATIO : width * AURORA_WANDER_TAIL_RATIO
  if (half <= 0 || abs >= half) return 0
  // cos(π/2 · d/half)，中心 1 → 边缘 0
  return Math.cos((Math.PI / 2) * abs / half)
}

function auroraWanderLedValue(side, uiIndex, tMs) {
  const pos = AURORA_WANDER_LED_POS[uiIndex]
  const r = pos.r
  const y = pos.y
  const zone = pos.zone
  const rank = (zone & 0x01) ? 0 : (zone & 0x02) ? 1 : (zone & 0x04) ? 2 : 3
  const zoneDelay = AURORA_WANDER_ZONE_DELAY_MS[rank]

  // 该 LED 的局部时间（中心先亮、外翼后亮）
  const localT = ((tMs - zoneDelay) % AURORA_WANDER_DURATION_MS + AURORA_WANDER_DURATION_MS) % AURORA_WANDER_DURATION_MS
  const key = auroraWanderSample(localT)

  // 翼级时间：右翼滞后 0.7s
  const wingT = side === 'A' ? tMs : (tMs + AURORA_WANDER_DURATION_MS - AURORA_WANDER_PHASE_MS) % AURORA_WANDER_DURATION_MS
  const env = auroraWanderEnv(wingT)

  // 光带包络
  const band = auroraWanderBand(r, key.peak, key.width, key.dir)

  // 综合 V：色标 × 包络 × 光带增益 → 峰值；峰值下限避免暗场全黑
  let peakV = key.val * env / 255
  peakV = peakV * (256 + key.gain) / 256
  peakV = Math.max(AURORA_WANDER_BAND_MIN, Math.min(255, peakV))
  const wash = peakV * AURORA_WANDER_WASH_Q8 / 256
  let v = wash + (peakV - wash) * band

  // 呼吸 10s ±4%
  const breath = Math.sin(2 * Math.PI * (wingT % AURORA_WANDER_BREATH_MS) / AURORA_WANDER_BREATH_MS)
  v = v * (1 + breath * (AURORA_WANDER_BREATH_PCT / 100))

  // 双频扰动 ≈±2.5%
  const j1 = Math.sin(2 * Math.PI * (wingT % AURORA_WANDER_JA_MS) / AURORA_WANDER_JA_MS + uiIndex * 0.57)
  const j2 = Math.sin(2 * Math.PI * (wingT % AURORA_WANDER_JB_MS) / AURORA_WANDER_JB_MS + uiIndex * 0.94)
  v = v * (1 + (j1 + j2) * 0.5 * (AURORA_WANDER_JITTER_PCT / 100))

  // SWAY 12s ±6%（驱动 V 微抖 + hue 漂移）
  const sway = Math.sin(2 * Math.PI * (wingT % AURORA_WANDER_SWAY_MS) / AURORA_WANDER_SWAY_MS + y * 0.0069)
  v = v * (1 + sway * (AURORA_WANDER_SWAY_PCT / 100))

  return {
    v: Math.min(255, Math.max(0, v)),
    hue: key.hue + sway * AURORA_WANDER_SWAY_HUE_DEG + (j1 + j2) * 0.5 * 1.5,
    sat: key.sat,
    sway,
    wingT
  }
}
const DEFAULT_BREATH_FRAMES = 96
const DEFAULT_BREATH_HALF_FRAMES = DEFAULT_BREATH_FRAMES / 2
const DEFAULT_BREATH_MIN_VALUE = 10
const DEFAULT_BREATH_MAX_VALUE = 96
const SIMULATION_INTERVAL_MS = 160
const COLOR_WHEEL_MARKER_RADIUS_PERCENT = 44
const COLOR_WHEEL_CENTER_RADIUS_RATIO = 0.42
const BRIGHTNESS_RING_MARKER_RADIUS_PERCENT = 45
const PREVIEW_LED_MIN_VISIBLE_CHANNEL = 150
const TEMPERATURE_WARNING_C = 30
const HUMIDITY_WARNING_PERCENT = 60

const STATUS_FLAGS = {
  sensorAvailable: 0x01,
  sensorReadOk: 0x02,
  bleConnected: 0x04,
  notifyEnabled: 0x08,
  filterReady: 0x10,
  temperatureWarning: 0x20,
  humidityWarning: 0x40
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

const BLUE_LED_POSITIONS = [
  { id: 'D3', x: 43.6, y: 19.1, rotation: 0 },
  { id: 'D4', x: 56.4, y: 19.1, rotation: 180 }
]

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
  if (value < 18) {
    return '偏冷'
  }
  if (value >= TEMPERATURE_WARNING_C) {
    return '高温'
  }
  return '舒适'
}

function temperatureStateTone(value, ready) {
  if (!ready || !Number.isFinite(value)) {
    return 'waiting'
  }
  if (value < 18) {
    return 'cold'
  }
  if (value >= TEMPERATURE_WARNING_C) {
    return 'warm'
  }
  return 'comfort'
}

function humidityStateText(value, ready) {
  if (!ready || !Number.isFinite(value)) {
    return '等待'
  }
  if (value < 40) {
    return '偏干'
  }
  if (value >= HUMIDITY_WARNING_PERCENT) {
    return '高湿'
  }
  return '舒适'
}

function humidityStateTone(value, ready) {
  if (!ready || !Number.isFinite(value)) {
    return 'waiting'
  }
  if (value < 40) {
    return 'dry'
  }
  if (value >= HUMIDITY_WARNING_PERCENT) {
    return 'wet'
  }
  return 'comfort'
}

// 湿度档位映射到图标色彩变体：normal 薄荷（舒适）、cool 深紫蓝（偏低/偏干）、warm 珊瑚（偏高/警告）
function humidityIconTier(value, ready) {
  if (!ready || !Number.isFinite(value)) {
    return 'normal'
  }
  if (value < 40) {
    return 'cool'
  }
  if (value >= 70) {
    return 'warm'
  }
  return 'normal'
}

function temperatureIconTier(value, ready) {
  if (!ready || !Number.isFinite(value)) {
    return 'normal'
  }
  if (value < 18) {
    return 'cold'
  }
  if (value > 26) {
    return 'warm'
  }
  return 'normal'
}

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

// 极光漫游（mode 21 / command 0x21）—— AURORA_WANDER V2 复刻
// 设计：60s 无缝循环；按 L1~L12 / R1~R12 空间映射驱动；
//   12 个关键帧（色相/亮度/光带中心/光带宽度/光带增益/流动方向）
//   + 7 锚点亮度包络 + 4 段 zone delay（CENTER 先、OUTER 后）
//   + 暖色窗（38~48s）左右翼色相错相。
//   详细参数与固件 main/papillon_effects.c 的 s_aurora_wander_* 表对齐。
function auroraLedState(side, index, frame, brightness) {
  const tMs = frame * AURORA_FRAME_MS
  const led = auroraWanderLedValue(side, index, tMs)
  let hue = led.hue

  // 暖色窗 38~48s：左右翼色相错相（升余弦曲线 ±AURORA_WANDER_WARM_HUE_DEG）
  if (led.wingT >= 38000 && led.wingT <= 48000) {
    const wp = (led.wingT - 38000) / 10000
    const warm = (1 - Math.cos(Math.PI * wp)) / 2 * AURORA_WANDER_WARM_HUE_DEG
    hue += side === 'A' ? warm : -warm
  }
  hue = ((hue % 360) + 360) % 360

  const color = hsvToRgb(hue, Math.max(0, Math.min(100, led.sat * 100 / 255)), led.v * 100 / 255)
  return { color: scaleRgb(color, brightness), active: true }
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

function blueLedStyle(position) {
  return [
    `left:${position.x}%`,
    `top:${position.y}%`,
    `transform:rotate(${position.rotation || 0}deg)`
  ].join(';')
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
    ssid: '',
    password: '',
    passwordVisible: false,
    firmwareUrl: '',
    firmwareUrlDisplay: '设备内置升级地址，无需填写',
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

function createDefaultSunState() {
  return {
    lat: String(SUN_DEFAULT_LOCATION.lat),
    lng: String(SUN_DEFAULT_LOCATION.lng),
    locationName: SUN_DEFAULT_LOCATION.name,
    locating: false,
    fetching: false,
    fetched: false,
    errorText: '',
    sunriseText: '--:--',
    sunsetText: '--:--',
    sunriseIso: '',
    sunsetIso: '',
    sunDateKey: '',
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
    guardEnabled: false,
    guardArmedAt: 0,
    settingsOpen: false,
    autoTriggered: {}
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
  if (error) {
    return 'err'
  }
  if (connected) {
    return 'ok'
  }
  if (credReceived || credSaved) {
    return 'pending'
  }
  return 'idle'
}

// Wi-Fi 配置状态标识：把状态包第 15 字节的 4 个配置位映射成三步进度条。
// 约定（对应固件 papillon_ble.c 的 WIFI_STATUS 位）：
//   stage 0 未配置 / stage 1 已收到凭据 / stage 2 凭据已写入保存 / stage 3 已联网
// 每一步的取值：todo（未开始）active（进行中，琥珀色脉冲）done（完成，绿色）error（失败，红色）
function buildWifiSteps(credReceived, connected, credSaved, error) {
  let stage = 0
  if (connected) {
    stage = 3
  } else if (credSaved) {
    stage = 2
  } else if (credReceived) {
    stage = 1
  }

  const defs = [
    { key: 'send', label: '凭据下发' },
    { key: 'save', label: '写入保存' },
    { key: 'online', label: '联网成功' }
  ]
  const states = defs.map((def, index) => {
    const order = index + 1
    if (connected) {
      return 'done'
    }
    if (error) {
      // 失败定位到第一个未完成的步骤：没收到凭据 = 下发失败，没保存 = 保存失败，其余 = 联网失败
      if (order <= stage) {
        return 'done'
      }
      return order === stage + 1 ? 'error' : 'todo'
    }
    if (stage === 0) {
      return 'todo'
    }
    if (order <= stage) {
      return 'done'
    }
    return order === stage + 1 ? 'active' : 'todo'
  })

  return defs.map((def, index) => ({
    key: def.key,
    label: def.label,
    state: states[index],
    // 节点之间的连线：左侧节点完成且右侧节点已推进时点亮
    lineState: index < defs.length - 1
      ? (states[index] === 'done' && states[index + 1] !== 'todo' ? (states[index + 1] === 'done' ? 'done' : 'active') : 'todo')
      : ''
  }))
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
  const fetchDateKey = resolveSunFetchDateKey(state, now)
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
  let companionTimeText = '日落：--:--'
  let nextEventText = '获取今日时间后可开启守候'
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
      nextEventText = `${next.label} ${sunWaitText(next.minutes)}`
    } else {
      dayEnded = true
      primaryEvent = 'sunrise'
      primaryEventText = '日出'
      primaryTimeText = formatTimeOfDay(sunrise)
      nextEventText = dataStale ? '先重新获取今天时间' : '获取明日时间后继续守候'
    }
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

  const guardEnabled = !!state.guardEnabled
  const guardReady = !!state.fetched && guardEnabled && !!canControl
  const guardText = !state.fetched
    ? '未获取时间'
    : (dayEnded ? (dataStale ? '时间已过期' : '今日已结束') : (guardEnabled ? (canControl ? '小程序守候中' : '等待电子蝴蝶连接') : '未开启守候'))
  const guardDetailText = dayEnded
    ? (dataStale
    ? '当前保存的是昨天的时间，先重新获取今天的日出日落。'
    : '今天的日出和日落都已经过去。点“获取明日时间”后继续守候。')
    : (guardReady
    ? '保持小程序在前台，并保持电子蝴蝶连接。到点后自动播放 45 分钟。'
    : (guardEnabled ? '重新连接电子蝴蝶，并保持小程序在前台，到点后自动播放 45 分钟。' : '获取今日时间后，点“开启守候”。小程序在前台保持连接时才会到点自动播放。'))
  const guardButtonText = dayEnded
    ? (dataStale ? '重新获取' : '获取明日时间')
    : (!state.fetched
    ? '开启守候'
    : (guardEnabled ? '停止守候' : '开启守候'))
  const guardButtonDisabled = !state.fetched || (!dayEnded && !canControl && !guardEnabled)
  const fetchButtonText = state.fetched
    ? (fetchDateKey > todayKey ? '获取明日时间' : '重新获取今日时间')
    : '获取今日时间'

  return {
    lat: state.lat,
    lng: state.lng,
    locationName: state.locationName,
    locating: !!state.locating,
    fetching: !!state.fetching,
    fetched: !!state.fetched,
    errorText: state.errorText || '',
    sunriseText: sunrise ? formatTimeOfDay(sunrise) : '--:--',
    sunsetText: sunset ? formatTimeOfDay(sunset) : '--:--',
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
    guardEnabled,
    guardArmedAt: state.guardArmedAt || 0,
    guardReady,
    guardText,
    guardDetailText,
    guardButtonText,
    guardButtonDisabled,
    fetchButtonText,
    primaryEvent,
    primaryEventText,
    primaryTimeText,
    companionTimeText,
    nextEventText,
    dayEnded,
    arcDotStyle: `left: ${Math.round(arcPercent)}%; top: ${arcTop}rpx;`,
    settingsOpen: !!state.settingsOpen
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

function buildOtaBadge(capable, unsupported, outdated, versionTag) {
  if (unsupported) {
    return '需升级固件'
  }
  if (!capable || versionTag === '未知') {
    return '等待版本'
  }
  if (outdated) {
    return '可升级'
  }
  return '已是最新'
}

function classifyFirmwareVersion(deviceCode, latestCode) {
  if (!deviceCode || !latestCode) {
    return '未知'
  }
  if (deviceCode < latestCode) {
    return '旧版'
  }
  if (deviceCode > latestCode) {
    return '新版'
  }
  return '同版'
}

function buildOtaViewState(session, input, currentWifi, latestFirmware) {
  const capable = !!(session && session.otaCapable)
  const unsupported = !!(session && session.otaUnsupported)
  const deviceVersion = session && session.status ? session.status.deviceVersion : '未知'
  const flags = (session && session.flags) || createDefaultFlags()
  const wifiStatusText = buildWifiStatusText(flags.wifiCredReceived, flags.wifiConnected, flags.wifiCredSaved, flags.wifiError)
  const wifiStatusTone = buildWifiStatusTone(flags.wifiCredReceived, flags.wifiConnected, flags.wifiCredSaved, flags.wifiError)
  const ssid = (input && input.ssid) || ''
  const password = (input && input.password) || ''
  const state = (session && session.otaState) || 'idle'
  const canSubmit = capable && !!(session && session.otaBusy) === false && state !== 'success' && !!ssid && password.length >= 8

  // 优先用云端 version_code 判新（单调整数），规避 semver 字符串陷阱。
  // 只有在云端拿不到 code 且 fallback 还没读到设备 semver 时,才退回字符串比较。
  const fwCode = (session && Number(session.fwVersionCode)) || 0
  const latest = latestFirmware || {}
  const latestCode = Number(latest.version_code) || 0
  const latestVersionName = (typeof latest.version_name === 'string' && latest.version_name)
    || OTA_FALLBACK_LATEST_VERSION
  const forceUpdate = !!(latest && latest.force_update)
  const deviceVersionTag = classifyFirmwareVersion(fwCode, latestCode)
  const latestVersionDisplay = formatVersionDisplay(latestVersionName, latestCode)
  const deviceVersionDisplay = fwCode > 0 && isValidSemver(deviceVersion)
    ? formatVersionDisplay(deviceVersion, fwCode)
    : (isValidSemver(deviceVersion) ? deviceVersion : '待读取')
  let outdated = false
  if (fwCode > 0 && latestCode > 0) {
    // 有云端版本号:严格按整数比,force_update 时也视为可升级
    outdated = fwCode < latestCode || forceUpdate
  } else if (latestCode === 0 && isValidSemver(deviceVersion)) {
    // 离线降级:云端没拉到,fallback 到本地 semver 字符串比对
    outdated = compareSemver(deviceVersion, OTA_FALLBACK_LATEST_VERSION) < 0
  }
  // release_notes:有缓存就传,UI 决定要不要展示
  const releaseNotes = typeof latest.release_notes === 'string' ? latest.release_notes : ''
  const firmwareUrlDisplay = session && session.otaFirmwareUrl
    ? `${latestVersionDisplay} · 已绑定升级通道`
    : `${latestVersionDisplay} · 设备内置地址`
  return {
    capable,
    unsupported,
    busy: !!(session && session.otaBusy),
    state,
    ssid,
    password,
    passwordVisible: !!(input && input.passwordVisible),
    firmwareUrl: (session && session.otaFirmwareUrl) || '',
    firmwareUrlDisplay,
    latestVersion: latestVersionDisplay,
    forceUpdate,
    releaseNotes,
    deviceVersion,
    deviceVersionTag,
    deviceVersionText: deviceVersionDisplay,
    // 版本未知（未读到 FW_VERSION 特征）时不能判定为"可升级"，避免误导
    outdated,
    wifiStatusText,
    wifiStatusTone,
    wifiSteps: buildWifiSteps(flags.wifiCredReceived, flags.wifiConnected, flags.wifiCredSaved, flags.wifiError),
    progressPercent: (session && Number.isFinite(session.otaProgress)) ? session.otaProgress : 0,
    progressTitle: (session && session.otaProgressTitle) || '准备升级',
    progressFillClass: (session && session.otaProgressFillClass) || '',
    detail: (session && session.otaProgressDetail) || (currentWifi ? `手机当前 Wi-Fi：${currentWifi}` : '点击「填入手机当前 Wi-Fi」可一键带入'),
    canSubmit
  }
}

function encodeWifiCredentials(ssid, password) {
  const ssidBytes = stringToUtf8Bytes(ssid || '')
  const passBytes = stringToUtf8Bytes(password || '')
  const total = ssidBytes.length + 1 + passBytes.length
  if (total <= 0 || total > WIFI_CRED_MAX_LEN) {
    return null
  }
  const buffer = new Uint8Array(total + 1)
  buffer[0] = total
  let offset = 1
  ssidBytes.forEach(item => {
    buffer[offset] = item
    offset += 1
  })
  buffer[offset] = 0
  offset += 1
  passBytes.forEach(item => {
    buffer[offset] = item
    offset += 1
  })
  return buffer
}

function stringToUtf8Bytes(text) {
  const encoded = encodeURIComponent(text || '')
  const bytes = []
  let cursor = 0
  while (cursor < encoded.length) {
    const char = encoded.charAt(cursor)
    if (char === '%' && cursor + 2 < encoded.length) {
      bytes.push(parseInt(encoded.substr(cursor + 1, 2), 16))
      cursor += 3
    } else {
      bytes.push(char.charCodeAt(0))
      cursor += 1
    }
  }
  return bytes
}

function chunkWifiCredentials(buffer) {
  // 设备端约定（firmware papillon_ble.c handle_wifi_cred_write）：
  //   首片 = [1 字节 total][内容...]，后续片 = 纯内容续接，累计收满 total 字节即算完整。
  // 因此必须从 buffer 下标 0 开始切，首片必须带上 total 头字节。
  // 旧实现从 cursor=1 起切，把 total 字节丢了 —— 设备会把 SSID 首字节当 total，
  // 随即判 total > WIFI_CRED_MAX_LEN 中断写入，导致 OTA 永远连不上 Wi-Fi。
  const result = []
  const view = buffer instanceof Uint8Array ? buffer : new Uint8Array(buffer)
  const total = view.byteLength
  let cursor = 0
  while (cursor < total) {
    // 首片多带 1 字节 total 头，仍控制在单包 ATT 负载内（默认 MTU 23）
    const budget = cursor === 0 ? WIFI_CRED_CHUNK_PAYLOAD + 1 : WIFI_CRED_CHUNK_PAYLOAD
    const end = Math.min(cursor + budget, total)
    // 必须转 ArrayBuffer：wx.writeBLECharacteristicValue 在新版基础库严格校验
    // value 类型，传 Uint8Array 视图会判 parameter error（iOS 真机必踩）。
    // 用 .slice() 复制出独立的 ArrayBuffer，避免下游拿到整个底层 buffer。
    result.push(view.subarray(cursor, end).slice().buffer)
    cursor = end
  }
  return result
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
    wifiCredReceived: false,
    wifiConnected: false,
    wifiCredSaved: false,
    wifiError: false,
    // 派生状态：flag-row 上的「Wi-Fi」徽章使用，避免 WXML 写复杂三元
    wifiReady: false,
    wifiPending: false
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
    humidityIconTier: 'normal',
    temperatureIconTier: 'normal',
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
      fwVersionCode: 0,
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
      otaFirmwareUrl: '',
      otaStartedAt: 0,
      otaWifiCredSent: false,
      otaBaselineVersion: 0,
      otaBaselineFwCode: 0,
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
  session.fwVersionCode = 0
  session.fwBuild = 0
  session.deviceInfoText = ''
  session.deviceUptimeSeconds = 0
  session.otaCapable = false
  session.otaUnsupported = false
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

function controlScopeText(scope, readyCount) {
  if (scope === CONTROL_SCOPES.all && readyCount > 1) {
    return `全部 ${readyCount}`
  }
  return '当前'
}

function computeCurrentPlanetColor(mode) {
  if (typeof mode !== 'number') return '#2369b4'
  const idx = mode - 6
  if (idx < 0 || idx >= PLANET_EFFECT_OPTIONS.length) return '#2369b4'
  return PLANET_EFFECT_OPTIONS[idx].color || '#2369b4'
}

function syncIdleText(scope, readyCount, ready) {
  if (!ready) {
    return '待连接'
  }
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
    controlScopeText: '当前',
    controlScopeAllEnabled: false,
    connectionText: '',
    connectionPillText: '未连接',
    scanButtonText: '扫描 PAPILLON',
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
    lightSyncText: '待连接',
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
    boardLedDots: [],
    blueLedDots: BLUE_LED_POSITIONS.map(position => ({
      id: position.id,
      active: false,
      style: blueLedStyle(position)
    })),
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
    this._otaInput = { ssid: '', password: '' }
    // 云端最新固件缓存：每 24h 拉一次 manifest,优先按 version_code 判新
    this._latestFirmwareInfo = null
    this._latestFirmwareQueriedAt = 0
    this._latestFirmwareInflight = false
    this._sunState = createDefaultSunState()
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
    this._safeRun('pickSunLocation', () => this.pickSunLocation({ silent: true }))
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
    const now = new Date()
    const next = this.recomputeSunView(this.data.canControl)
    this.setData({ sun: next })
    this.maybeAutoTriggerSunEffect(next, now)
  },

  onShow() {
    this._pageVisible = true
    this._pageVisibleSince = Date.now()
    this.refreshSimulation()
    // === 板载 LED 预览动画全暂停（灯光同步未实装），仿真定时器不再启动 ===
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

  onOtaSsidInput(event) {
    if (!this._otaInput) {
      this._otaInput = { ssid: '', password: '' }
    }
    this._otaInput.ssid = event.detail.value
    this.setData({
      'ota.ssid': this._otaInput.ssid,
      'ota.canSubmit': this.canSubmitOta()
    })
  },

  onOtaPasswordInput(event) {
    if (!this._otaInput) {
      this._otaInput = { ssid: '', password: '', passwordVisible: false }
    }
    this._otaInput.password = event.detail.value
    this.setData({
      'ota.password': this._otaInput.password,
      'ota.canSubmit': this.canSubmitOta()
    })
  },

  // 切换 Wi-Fi 密码输入框的明文/密文显示
  onOtaPasswordToggle() {
    const next = !this.data.ota.passwordVisible
    this.setData({ 'ota.passwordVisible': next })
    if (!this._otaInput) {
      this._otaInput = { ssid: '', password: '', passwordVisible: next }
    } else {
      this._otaInput.passwordVisible = next
    }
  },

  canSubmitOta() {
    const ota = this.data.ota
    if (!ota || !ota.capable || ota.busy || ota.state === 'success') {
      return false
    }
    return !!(ota.ssid && ota.password && ota.password.length >= 8)
  },

  onSunLatInput(event) {
    this._sunState.lat = event.detail.value
    this.setData({ 'sun.lat': this._sunState.lat })
  },

  onSunLngInput(event) {
    this._sunState.lng = event.detail.value
    this.setData({ 'sun.lng': this._sunState.lng })
  },

  toggleSunSettings() {
    if (!this._sunState) {
      return
    }
    this._sunState.settingsOpen = !this._sunState.settingsOpen
    this.setData({ 'sun.settingsOpen': this._sunState.settingsOpen })
  },

  applySunDefaultLocation() {
    this._sunState.lat = String(SUN_DEFAULT_LOCATION.lat)
    this._sunState.lng = String(SUN_DEFAULT_LOCATION.lng)
    this._sunState.locationName = SUN_DEFAULT_LOCATION.name
    this._sunState.locating = false
    this.setData({
      'sun.lat': this._sunState.lat,
      'sun.lng': this._sunState.lng,
      'sun.locationName': this._sunState.locationName,
      'sun.locating': false,
      'sun.errorText': ''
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

  pickSunLocation(options = {}) {
    if (!this._sunState) {
      return
    }
    if (!wx.getLocation) {
      if (!options.silent) {
        wx.showToast({ title: '需要微信授权位置', icon: 'none', duration: 1200 })
      }
      return
    }
    this._sunState.locating = true
    this.setData({ 'sun.locating': true })
    wx.getLocation({
      type: 'gcj02',
      success: res => {
        const lat = Number(((res && res.latitude) || 0).toFixed(4))
        const lng = Number(((res && res.longitude) || 0).toFixed(4))
        if (!Number.isFinite(lat) || !Number.isFinite(lng)) {
          this._sunState.locating = false
          this.setData({ 'sun.locating': false })
          if (!options.silent) {
            wx.showToast({ title: '定位失败', icon: 'none', duration: 1200 })
          }
          return
        }
        this._sunState.lat = String(lat)
        this._sunState.lng = String(lng)
        this._sunState.locationName = '城市识别中'
        this._sunState.locating = false
        this.setData({
          'sun.lat': String(lat),
          'sun.lng': String(lng),
          'sun.locationName': this._sunState.locationName,
          'sun.locating': false
        })
        this.addLog(`定位成功：(${lat}, ${lng})`)
        this.fetchSunTimesNow()
      },
      fail: err => {
        this._sunState.locating = false
        this.setData({ 'sun.locating': false })
        if (!options.silent) {
          wx.showToast({ title: (err && err.errMsg) || '未授权位置', icon: 'none', duration: 1200 })
        }
      }
    })
  },

  toggleSunGuard() {
    if (!this._sunState) {
      return
    }
    if (!this._sunState.fetched) {
      this.fetchSunTimesNow()
      return
    }
    const current = this.recomputeSunView(this.data.canControl)
    if (current.dayEnded) {
      this.fetchSunTimesNow()
      return
    }
    this._sunState.guardEnabled = !this._sunState.guardEnabled
    this._sunState.guardArmedAt = this._sunState.guardEnabled ? Date.now() : 0
    const next = this.recomputeSunView(this.data.canControl)
    this.setData({ sun: next })
    this.addLog(this._sunState.guardEnabled
      ? '已开启小程序日出/日落守候：前台保持连接，到点自动下发'
      : '已停止小程序日出/日落守候')
  },

  fetchSunTimesNow() {
    if (!this._sunState) {
      return
    }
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

    this._sunState.fetching = true
    this._sunState.errorText = ''
    this.setData({
      'sun.fetching': true,
      'sun.errorText': ''
    })

    // 城市名缓存：命中则沿用缓存文字，本次不触发高德逆地址解析（省每日配额）
    const cachedCity = getCachedSunCity(lat, lng)
    const resolveCity = !cachedCity
    if (cachedCity) {
      this._sunState.locationName = cachedCity
    }

    fetchSunTimesViaCloud(lat, lng, dateKey, resolveCity)
      .then(res => {
        this._sunState.fetching = false
        this._sunState.fetched = true
        this._sunState.isManual = false
        this._sunState.guardEnabled = false
        this._sunState.guardArmedAt = 0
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
        this.addLog(`日出 ${this._sunState.sunriseIso} · 日落 ${this._sunState.sunsetIso}${dateKey ? ` · ${dateKey}` : ''}`)
        const next = this.recomputeSunView(this.data.canControl)
        this.setData({ sun: { ...next, fetching: false, fetched: true, errorText: '' } })
        this.maybeAutoTriggerSunEffect(next, now)
      })
      .catch(err => {
        this._sunState.fetching = false
        this._sunState.errorText = sunFetchErrorText(err)
        this._sunState.settingsOpen = true
        this.addLog(`获取日出日落失败：${(err && err.errMsg) || this._sunState.errorText}`)
        this.setData({
          sun: this.recomputeSunView(this.data.canControl, { ...this._sunState, fetching: false })
        })
        wx.showModal({
          title: this._sunState.errorText,
          content: '请先在微信开发者工具里上传部署 getSunTimes 云函数。现在也可以展开下方设置，用占位时间测试守候交互。',
          confirmText: '我知道了',
          showCancel: false
        })
      })
  },

  setSunTimesManually() {
    const now = new Date()
    const today = `${now.getFullYear()}-${pad(now.getMonth() + 1)}-${pad(now.getDate())}`
    const sunrise = '06:00'
    const sunset = '18:30'
    const sunriseDate = new Date(`${today}T${sunrise}:00`)
    const sunsetDate = new Date(`${today}T${sunset}:00`)
    if (Number.isNaN(sunriseDate.getTime()) || Number.isNaN(sunsetDate.getTime())) {
      wx.showToast({ title: '时间格式错误', icon: 'none', duration: 1200 })
      return
    }
    this._sunState.fetched = true
    this._sunState.isManual = true
    this._sunState.guardEnabled = false
    this._sunState.guardArmedAt = 0
    this._sunState.sunDateKey = today
    this._sunState.sunriseIso = sunriseDate.toISOString()
    this._sunState.sunsetIso = sunsetDate.toISOString()
    this._sunState.dayLengthSeconds = Math.max(0, (sunsetDate.getTime() - sunriseDate.getTime()) / 1000)
    this._sunState.dayLengthText = formatDayLength(this._sunState.dayLengthSeconds)
    this._sunState.lastFetchedAt = Date.now()
    this._sunState.errorText = '已使用占位值（06:00 / 18:30），请尽快部署云函数'
    const next = this.recomputeSunView(this.data.canControl)
    this.setData({ sun: next })
    this.addLog('使用占位日出日落 (06:00 / 18:30)，请尽快部署 getSunTimes 云函数')
    this.maybeAutoTriggerSunEffect(next, now)
  },

  triggerSunriseEffect() {
    const now = new Date()
    const sun = this.recomputeSunView(this.data.canControl, this._sunState || createDefaultSunState())
    let triggerKey = ''
    if (sun.inSunriseWindow) {
      triggerKey = this.sunEffectTriggerKey('sunrise', now)
      this._sunState.autoTriggered = this._sunState.autoTriggered || {}
      this._sunState.autoTriggered[triggerKey] = 'pending'
    }
    this.sendSunEffectCmd(SUNRISE_CMD, '日出 45 分钟灯效', 'sunrise',
      triggerKey ? { autoTriggerKey: triggerKey } : {})
  },

  triggerSunsetEffect() {
    const now = new Date()
    const sun = this.recomputeSunView(this.data.canControl, this._sunState || createDefaultSunState())
    let triggerKey = ''
    if (sun.inSunsetWindow) {
      triggerKey = this.sunEffectTriggerKey('sunset', now)
      this._sunState.autoTriggered = this._sunState.autoTriggered || {}
      this._sunState.autoTriggered[triggerKey] = 'pending'
    }
    this.sendSunEffectCmd(SUNSET_CMD, '日落 45 分钟灯效', 'sunset',
      triggerKey ? { autoTriggerKey: triggerKey } : {})
  },

  sunEffectTriggerKey(mode, now) {
    if (!this._sunState || !mode || !now) {
      return ''
    }
    const dateKey = `${now.getFullYear()}-${pad(now.getMonth() + 1)}-${pad(now.getDate())}`
    return `${mode}:${dateKey}`
  },

  markSunEffectTriggered(mode, now) {
    const triggerKey = this.sunEffectTriggerKey(mode, now)
    if (!triggerKey) {
      return ''
    }
    this._sunState.autoTriggered = this._sunState.autoTriggered || {}
    this._sunState.autoTriggered[triggerKey] = Date.now()
    return triggerKey
  },

  maybeAutoTriggerSunEffect(sun, now) {
    if (!sun || !sun.fetched || !sun.guardEnabled || !this._pageVisible || !this.data.canControl || this.data.pendingCommand) {
      return
    }

    let mode = ''
    const sunrise = parseSunIso(this._sunState.sunriseIso)
    const sunset = parseSunIso(this._sunState.sunsetIso)
    const nowMs = now.getTime()
    const guardArmedAt = Number(this._sunState.guardArmedAt) || 0
    const visibleSince = Number(this._pageVisibleSince) || 0
    const sunriseReady = sunrise && guardArmedAt > 0 && visibleSince > 0 && guardArmedAt <= sunrise.getTime() && visibleSince <= sunrise.getTime()
    const sunsetReady = sunset && guardArmedAt > 0 && visibleSince > 0 && guardArmedAt <= sunset.getTime() && visibleSince <= sunset.getTime()
    const sunriseDue = sunriseReady && nowMs >= sunrise.getTime() && nowMs < sunrise.getTime() + SUN_AUTO_TRIGGER_GRACE_MS
    const sunsetDue = sunsetReady && nowMs >= sunset.getTime() && nowMs < sunset.getTime() + SUN_AUTO_TRIGGER_GRACE_MS

    if (sunriseDue && !sunsetDue) {
      mode = 'sunrise'
    } else if (sunsetDue && !sunriseDue) {
      mode = 'sunset'
    }
    if (!mode) {
      return
    }

    const triggerKey = this.sunEffectTriggerKey(mode, now)
    this._sunState.autoTriggered = this._sunState.autoTriggered || {}
    if (this._sunState.autoTriggered[triggerKey]) {
      return
    }

    this._sunState.autoTriggered[triggerKey] = 'pending'
    this.addLog(`进入${mode === 'sunrise' ? '日出' : '日落'}窗口，自动下发 45 分钟灯效`)
    this.sendSunEffectCmd(mode === 'sunrise' ? SUNRISE_CMD : SUNSET_CMD,
      `${mode === 'sunrise' ? '日出' : '日落'} 45 分钟灯效`,
      mode,
      { autoTriggerKey: triggerKey })
  },

  sendSunEffectCmd(bytes, label, mode, options = {}) {
    const targetIds = this.controlTargetIds()
    if (!targetIds.length) {
      if (options.autoTriggerKey && this._sunState && this._sunState.autoTriggered) {
        delete this._sunState.autoTriggered[options.autoTriggerKey]
      }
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
        if (options.autoTriggerKey && this._sunState && this._sunState.autoTriggered) {
          if (result.failed) {
            delete this._sunState.autoTriggered[options.autoTriggerKey]
          } else {
            this._sunState.autoTriggered[options.autoTriggerKey] = Date.now()
          }
        }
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
          this._currentWifi = ssid
          if (!this._otaInput) {
            this._otaInput = { ssid: '', password: '' }
          }
          this._otaInput.ssid = ssid
          this.setData({
            ota: {
              ...this.data.ota,
              ssid,
              detail: `已自动填入 ${ssid}，请补全密码`
            }
          })
          this.addLog(`自动填入手机当前 Wi-Fi：${ssid}`)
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

  startOta() {
    const session = this.sessions[this.data.activeDeviceId]
    if (!session || !session.otaCapable || !session.wifiCredCharacteristicId) {
      this.addLog('当前固件不支持 OTA，请升级到最新版固件')
      wx.showToast({ title: '当前固件不支持 OTA', icon: 'none', duration: 1500 })
      return
    }
    if (!this._otaInput || !this._otaInput.ssid || !this._otaInput.password) {
      wx.showToast({ title: '请补全 Wi-Fi 名称和密码', icon: 'none', duration: 1200 })
      return
    }
    if (this._otaInput.password.length < 8) {
      wx.showToast({ title: '密码至少 8 位', icon: 'none', duration: 1200 })
      return
    }

    const buffer = encodeWifiCredentials(this._otaInput.ssid, this._otaInput.password)
    if (!buffer) {
      const usedBytes = stringToUtf8Bytes(this._otaInput.ssid).length + 1 + stringToUtf8Bytes(this._otaInput.password).length
      this.addLog(`Wi-Fi 信息超长：${usedBytes} 字节，设备上限 ${WIFI_CRED_MAX_LEN} 字节（中文按 UTF-8 计 3 字节/字）`)
      wx.showToast({ title: 'Wi-Fi 信息过长', icon: 'none', duration: 1500 })
      return
    }

    const chunks = chunkWifiCredentials(buffer)
    const sessions = { ...this.sessions }
    const deviceId = session.deviceId
    const target = sessions[deviceId]
    target.otaBusy = true
    target.otaState = 'wifi'
    target.otaProgress = 12
    target.otaProgressTitle = '写入 Wi-Fi 凭据'
    target.otaProgressDetail = `凭据 ${buffer.byteLength - 1} 字节，分 ${chunks.length} 片下发`
    target.otaProgressFillClass = ''
    target.otaFirmwareUrl = ''
    target.otaStartedAt = Date.now()
    target.otaWifiCredSent = false
    // 记录升级前的固件版本，升级后重连读到新版本即可判定成功
    target.otaBaselineFwCode = target.fwVersionCode || 0
    this.syncSessionsToView(sessions, deviceId)
    this.writeWifiCredChunks(deviceId, target, chunks)
  },

  writeWifiCredChunks(deviceId, session, chunks, index = 0) {
    if (index >= chunks.length) {
      this.finalizeWifiCredWrite(deviceId)
      return
    }

    const written = index
    const totalChunks = chunks.length
    const percent = 12 + Math.round((written / totalChunks) * 38)
    const chunkBytes = chunks[index].byteLength

    session.otaProgress = percent
    session.otaProgressTitle = `写入凭据 ${written + 1}/${totalChunks}`
    session.otaProgressDetail = `本片 ${chunkBytes} 字节`
    this.setData({
      ota: {
        ...this.data.ota,
        progressPercent: percent,
        progressTitle: session.otaProgressTitle,
        detail: session.otaProgressDetail
      }
    })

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
        this.markOtaFailed(deviceId, `凭据写入失败：${(err && err.errMsg) || (err && err.errCode) || '未知错误'}`)
      }
    })
  },

  finalizeWifiCredWrite(deviceId) {
    const sessions = { ...this.sessions }
    const target = sessions[deviceId]
    if (!target) {
      return
    }
    target.otaProgress = 55
    target.otaProgressTitle = '触发 OTA 下载'
    target.otaProgressDetail = '等待设备连接 Wi-Fi'
    target.otaWifiCredSent = true
    this.syncSessionsToView(sessions, deviceId, {
      pendingCommand: 'ota',
      lightSyncState: 'syncing',
      lightSyncText: 'OTA 升级准备中'
    })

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
    const connectionText = connectedCount > 0
      ? `${activeName} · ${sessionStateText(activeSession)}`
      : (this.data.scanning ? '正在寻找 PAPILLON' : '')

    const ota = buildOtaViewState(activeSession, this._otaInput, this._currentWifi, this._latestFirmwareInfo)
    // 日出日落视图记忆化：稳态（canControl 未变化）下跳过 buildSunViewState 日期运算与 sun 重发，
    // 只在设备连接/断开导致 canControl 变化时重算一次。sun 的子字段仍由各 sun.* setData 直接更新。
    const sunDirty = !this._sunView || this._sunViewCanControl !== canControl
    const sun = sunDirty ? this.recomputeSunView(canControl) : this._sunView
    const sunBadgeText = sun.windowKey === 'sunrise' ? '日出窗口'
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
      controlScopeText: controlScopeText(effectiveScope, readyCount),
      controlScopeAllEnabled: readyCount > 1,
      connectionText,
      connectionPillText: connectedCount > 1 ? `${connectedCount} 已连接` : (connected ? '已连接' : '未连接'),
      lightSyncText: syncIdleText(effectiveScope, readyCount, canControl),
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
      otaBadgeText: buildOtaBadge(ota.capable, ota.unsupported, ota.outdated, ota.deviceVersionTag),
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
      connectedDeviceCount: connectedCount,
      controlScopeAllEnabled: readyCount > 1,
      connectionPillText: connectedCount > 1 ? `${connectedCount} 已连接` : (connectedCount > 0 ? '已连接' : '未连接')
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

  controlTargetIds() {
    const sessions = Object.values(this.sessions)
    if (this.data.controlScope === CONTROL_SCOPES.all && this.data.readyDeviceCount > 1) {
      return sessions.filter(item => item.ready).map(item => item.deviceId)
    }
    return this.data.activeDeviceId && this.data.ready ? [this.data.activeDeviceId] : []
  },

  setControlScope(event) {
    const scope = event.currentTarget.dataset.scope
    const nextScope = scope === CONTROL_SCOPES.all ? CONTROL_SCOPES.all : CONTROL_SCOPES.active
    this.syncSessionsToView(this.sessions, this.data.activeDeviceId, {
      controlScope: nextScope,
      lightSyncState: 'idle'
    })
  },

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

  startScan() {
    this.track('scan_start')
    this.setData({
      busy: true,
      scanButtonText: '正在扫描...',
      connectionText: '正在打开手机蓝牙'
    })

    this.ensurePrivacyAuthorized(granted => {
      if (!granted) {
        this.setData({
          busy: false,
          scanning: false,
          scanButtonText: '扫描 PAPILLON',
          connectionText: '需同意隐私协议后使用'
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
            scanButtonText: '重新扫描',
            connectionText: '请打开手机蓝牙'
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
          scanButtonText: '继续扫描',
          connectionText: '正在寻找 PAPILLON'
        })
        this.addLog('开始扫描 PAPILLON')
      },
      fail: err => {
        this.setData({
          busy: false,
          scanning: false,
          scanButtonText: '重新扫描',
          connectionText: '扫描启动失败'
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
      const looksLikePapillon = looksLikePapillonName(name) || serviceUuids.indexOf(SERVICE_UUID) >= 0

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

  // 单操作焦点：把除 targetDeviceId 之外、且处于"已连接/正在连接/已就绪"任一活跃态
  // 的设备一次性断掉。复用 disconnectTargets（已含 closeBLEConnection +
  // resetSessionConnection + syncSessionsToView）。被扫到但尚未连接的设备不在此列，
  // 保留在列表里供用户后续切换。
  dropOtherActiveSessions(targetDeviceId, targetName) {
    const sessions = this.sessions || {}
    const otherIds = Object.keys(sessions).filter(id => {
      if (id === targetDeviceId) return false
      const s = sessions[id]
      return !!(s && (s.connected || s.connecting || s.ready))
    })
    if (otherIds.length === 0) {
      return
    }
    const names = otherIds
      .map(id => (sessions[id] && sessions[id].name) || id)
      .filter(Boolean)
      .join('、')
    this.disconnectTargets(otherIds)
    this.addLog(
      `已切换为单设备模式，自动断开 ${otherIds.length} 台：${names}（准备连接 ${targetName || targetDeviceId}）`
    )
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
    // 单操作焦点：切到新设备前先断开其它已连接/正在连接的设备，
    // 避免屏幕上只显示 activeSession 但蓝牙层还并联着其它设备，
    // 造成"我按下去的命令到底发到哪只蝴蝶"这种状态混淆。
    this.dropOtherActiveSessions(deviceId, session.name)
    session.connecting = true
    sessions[deviceId] = session
    this.syncSessionsToView(sessions, deviceId, {
      busy: true,
      connectionText: `正在连接 ${device ? device.name : DEVICE_NAME}`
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
            scanButtonText: '重新扫描',
            connectionText: '已连接，正在发现服务'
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
            busy: false,
            connectionText: '连接失败'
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
              busy: false,
              connectionText: '未找到 PAPILLON 服务'
            })
          })
          this.addLog('未找到 PAPILLON 服务')
          return
        }

        this.updateSession(deviceId, item => {
          item.serviceId = service.uuid
        }, () => {
          this.setData({
            connectionText: '已找到服务，正在读取通道'
          })
        })
        this.addLog('已找到 PAPILLON 服务')
        this.discoverCharacteristics(deviceId, service.uuid)
      },
      fail: err => {
        this.updateSession(deviceId, item => {
          resetSessionConnection(item)
        }, () => {
          this.setData({
            busy: false,
            connectionText: '服务发现失败'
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
              busy: false,
              connectionText: '状态或命令通道缺失'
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
            busy: false,
            connectionText: '通道发现失败'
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
            lightSyncState: 'idle'
          })
        })
        this.addLog('状态通知已开启')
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
            busy: false,
            connectionText: '通知开启失败'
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
        this.setData({
          'status.temperature': fallbackTemperature,
          'status.humidity': fallbackHumidity,
          'status.temperatureText': `${fallbackTemperature.toFixed(1)}°C`,
          'status.humidityText': `${Math.round(fallbackHumidity)}%`,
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
      wifiReady: wifiCredSaved && wifiConnected,
      wifiPending: wifiCredReceived && !wifiCredSaved && !wifiError
    }
    const sensorDataReady = parsedFlags.filterReady ||
      (parsedFlags.sensorAvailable && parsedFlags.sensorReadOk)
    const temperatureStatusText = temperatureStateText(temperature, sensorDataReady)
    const humidityStatusText = humidityStateText(humidity, sensorDataReady)
    const temperatureGauge = temperatureGaugePercent(temperature, sensorDataReady)
    const humidityGauge = humidityGaugePercent(humidity, sensorDataReady)
    const shouldResetEffectClock = session.status.mode !== mode || !session.effectStartedAt
    // 状态包第 0 字节是"状态协议版本"，不是固件版本。固件版本优先级：
    //   1) 状态包自带的 semver（第 16~18 字节，iOS/Android 都可靠送达）
    //   2) FW_VERSION 只读特征读到的（部分 iOS 不上报，可能为空）
    //   3) 兜底"未知"
    const knownFirmwareVersion = session.fwVersionCode > 0 ? session.status.deviceVersion : ''
    const deviceVersion = statusFwVersion || knownFirmwareVersion || '未知'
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
      temperatureStateText: temperatureStatusText,
      humidityStateText: humidityStatusText,
      temperatureStateTone: temperatureStateTone(temperature, sensorDataReady),
      humidityStateTone: humidityStateTone(humidity, sensorDataReady),
      humidityIconTier: humidityIconTier(humidity, sensorDataReady),
      temperatureIconTier: temperatureIconTier(temperature, sensorDataReady),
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

    const activeDeviceId = this.data.activeDeviceId || deviceId
    if (deviceId === activeDeviceId) {
      this.syncSessionsToView(sessions, activeDeviceId)
    } else {
      this.refreshDeviceRows(sessions)
    }

    this.addLog(`${session.name} 状态 ${bufferToHex(buffer)}`)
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
        lightSyncText: syncIdleText(this.data.controlScope, this.data.readyDeviceCount, this.data.canControl)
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

  buildBlueLedDots() {
    const active = this.data.connected
    return BLUE_LED_POSITIONS.map(position => ({
      id: position.id,
      active,
      style: blueLedStyle(position)
    }))
  },

  refreshSimulation() {
    if (!this._pageVisible || this._unloaded) {
      return
    }

    // === 板载 LED 预览动画全暂停（灯光同步未实装） ===
    // 手机端 JS 预览与固件 C 渲染是两套独立实现，没有任何 mode 能保证两边一致。
    // 后续需要：BLE 真实回传 LED 状态包 → 用回传数据驱动 boardLedDots，
    // 到那时再放开这个早退，并把 simulationStateFor 路径换成回传数据。
    //
    // 首次进入页面时（_boardLedDots 未建）会构造一次节点结构，让 24 颗 LED
    // 有占位样式，之后不再重绘。
    if (this._boardLedDots) {
      return
    }

    const mode = this.data.status.mode
    const effectFrame = this.effectFrameFor(mode)
    const patch = {}

    if (!this._boardLedDots) {
      this._boardLedDots = this.buildBoardDots(effectFrame)
      patch.boardLedDots = this._boardLedDots
    }

    // 蓝色指示灯只依赖连接状态，连接不变时不重发
    if (this._blueLedConnected !== this.data.connected) {
      this._blueLedConnected = this.data.connected
      patch.blueLedDots = this.buildBlueLedDots()
    }

    if (Object.keys(patch).length > 0) {
      this.setData(patch)
    }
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

  handleAdapterStateChange(res) {
    if (!res.available) {
      const sessions = { ...this.sessions }
      Object.keys(sessions).forEach(deviceId => {
        resetSessionConnection(sessions[deviceId])
      })
      this.syncSessionsToView(sessions, this.data.activeDeviceId, {
        busy: false,
        scanning: false,
        connectionText: '手机蓝牙不可用',
        lightSyncState: 'idle',
        lightSyncText: '待连接'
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
          connectionText: '连接已断开',
          lightSyncState: 'idle'
        })
      })
      this.addLog(`${this.sessions[res.deviceId].name} 连接已断开`)
    }
  },

  addLog(message) {
    if (this._unloaded) {
      return
    }
    const now = new Date()
    const time = `${String(now.getHours()).padStart(2, '0')}:${String(now.getMinutes()).padStart(2, '0')}:${String(now.getSeconds()).padStart(2, '0')}`
    const logs = [`${time} ${message}`].concat(this.data.logs).slice(0, 12)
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
