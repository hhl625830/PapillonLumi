const DEVICE_NAME = 'PAPILLON'
const SERVICE_UUID = '9f7d0001-3d5a-4f6b-9f8d-8b6f3a2c0001'
const STATUS_UUID = '9f7d0002-3d5a-4f6b-9f8d-8b6f3a2c0001'
const COMMAND_UUID = '9f7d0003-3d5a-4f6b-9f8d-8b6f3a2c0001'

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
  planetPluto: [0x16]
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
  14: '冥王星'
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
  return `/assets/planet_${slug}.png`
}

function planetNameStyle(planet) {
  if (!planet) {
    return ''
  }
  return [
    `color:${planet.css}`,
    `border-color:rgba(${planet.r}, ${planet.g}, ${planet.b}, 0.34)`,
    `background:rgba(${planet.r}, ${planet.g}, ${planet.b}, 0.12)`,
    `box-shadow:0 0 18rpx rgba(${planet.r}, ${planet.g}, ${planet.b}, 0.18)`
  ].join(';')
}

const EFFECT_OPTIONS = [
  { command: 'default', mode: 5, name: '星栖', desc: '九星轻呼吸', dots: PLANET_GLOW_SEQUENCE.map(item => sceneDot(item.name, item.css)) },
  { command: 'off', mode: 0, name: '收翼', desc: '全部熄灭', dots: [sceneDot('暗光', '#cbd5e1')] },
  { command: 'full', mode: 1, name: '展翼', desc: '双翼全亮', dots: [sceneDot('月白', '#ffffff'), sceneDot('银白', '#f7f9fc'), sceneDot('暖白', '#fff8ec')] },
  { command: 'scan', mode: 2, name: '巡游', desc: '逐颗编号', dots: [sceneDot('暮蓝', '#172033'), sceneDot('雾灰', '#7b8493'), sceneDot('珊瑚', '#ff6b7a')] },
  { command: 'rainbow', mode: 3, name: '流彩', desc: '彩虹流动', dots: [sceneDot('红', '#ff3b4f'), sceneDot('橙', '#ffbe3d'), sceneDot('绿', '#38d66b'), sceneDot('青', '#34d9ef'), sceneDot('蓝', '#426dff'), sceneDot('紫', '#a64cff')] },
  { command: 'demo', mode: 4, name: '飞舞', desc: '演示灯效', dots: [sceneDot('左翼', '#ff6b7a'), sceneDot('右翼', '#2dcdb5'), sceneDot('星光', '#a878ff')] },
  { command: 'planetMercury', mode: 6, name: '水星', desc: '银灰轨迹', dots: [sceneDot('水星', '#a4aebc')] },
  { command: 'planetVenus', mode: 7, name: '金星', desc: '暖金呼吸', dots: [sceneDot('金星', '#ffdd9a')] },
  { command: 'planetEarth', mode: 8, name: '地球', desc: '蓝色环行', dots: [sceneDot('地球', '#529cff')] },
  { command: 'planetMars', mode: 9, name: '火星', desc: '珊瑚脉冲', dots: [sceneDot('火星', '#ff6f4e')] },
  { command: 'planetJupiter', mode: 10, name: '木星', desc: '琥珀慢行', dots: [sceneDot('木星', '#ffb86f')] },
  { command: 'planetSaturn', mode: 11, name: '土星', desc: '沙金光环', dots: [sceneDot('土星', '#eece8e')] },
  { command: 'planetUranus', mode: 12, name: '天王星', desc: '青色掠过', dots: [sceneDot('天王星', '#68e1da')] },
  { command: 'planetNeptune', mode: 13, name: '海王星', desc: '深蓝慢闪', dots: [sceneDot('海王星', '#4c76ff')] },
  { command: 'planetPluto', mode: 14, name: '冥王星', desc: '紫色微光', dots: [sceneDot('冥王星', '#be96ff')] }
]

const MODE_BY_COMMAND = {
  default: 5,
  off: 0,
  full: 1,
  scan: 2,
  rainbow: 3,
  demo: 4,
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

const TEMPERATURE_ALERT_COLORS = [
  { upper: 33, color: { r: 255, g: 150, b: 190 } },
  { upper: 35, color: { r: 255, g: 76, b: 119 } },
  { upper: Infinity, color: { r: 255, g: 24, b: 44 } }
]

const HUMIDITY_ALERT_COLORS = [
  { upper: 70, color: { r: 120, g: 220, b: 255 } },
  { upper: 80, color: { r: 46, g: 140, b: 255 } },
  { upper: Infinity, color: { r: 0, g: 52, b: 210 } }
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

function environmentStateText(temperatureText, humidityText, ready) {
  if (!ready) {
    return '等待温湿度'
  }
  if (temperatureText === '舒适' && humidityText === '舒适') {
    return '环境舒适'
  }
  return `${temperatureText} · ${humidityText}`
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

function planetOrbitState(mode, frame) {
  const planetIndex = planetIndexFromMode(mode)
  const active = mode === 5 || planetIndex >= 0
  const breath = mode === 5 ? defaultBreathState(frame) : null
  const current = breath ? breath.planet : (planetIndex >= 0 ? PLANET_GLOW_SEQUENCE[planetIndex] : null)

  return {
    planetOrbitActive: active,
    currentPlanetName: current ? current.name : '星栖',
    currentPlanetStyle: planetNameStyle(current),
    planetOrbitDots: PLANET_GLOW_SEQUENCE.map((planet, index) => ({
      name: planet.name,
      icon: planetIconPath(planet.slug),
      style: planetNameStyle(planet),
      active: (!!breath && index === breath.colorIndex) || planetIndex === index
    }))
  }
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
    envAlertFastFlash: false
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
    humidityOffset: 0
  }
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
    connectionText: '未连接',
    connectionPillText: '未连接',
    scanButtonText: '扫描 PAPILLON',
    devices: [],
    deviceSessions: {},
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
    effectOptions: EFFECT_OPTIONS,
    pendingCommand: '',
    quickColors: QUICK_COLORS,
    paletteHue: 0,
    paletteSaturation: 0,
    paletteValue: 100,
    colorWheelMarkerStyle: colorWheelMarkerStyle(0, 0),
    brightnessDegrees: brightnessDegrees(255),
    brightnessRingStyle: brightnessRingStyle(255),
    brightnessRingMarkerStyle: brightnessRingMarkerStyle(255),
    simFrame: 0,
    effectStartedAt: 0,
    boardLedDots: [],
    planetOrbitActive: false,
    currentPlanetName: '星栖',
    currentPlanetStyle: '',
    planetOrbitDots: planetOrbitState(5, 0).planetOrbitDots,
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
    logs: []
  },

  onLoad() {
    wx.onBLECharacteristicValueChange(this.handleBleValueChange.bind(this))
    wx.onBluetoothAdapterStateChange(this.handleAdapterStateChange.bind(this))
    wx.onBLEConnectionStateChange(this.handleConnectionStateChange.bind(this))
    this.setData({ effectStartedAt: Date.now() }, () => {
      this.refreshSimulation()
    })
    this.simulationTimer = setInterval(() => {
      this.refreshSimulation()
    }, SIMULATION_INTERVAL_MS)
  },

  onUnload() {
    if (this.simulationTimer) {
      clearInterval(this.simulationTimer)
      this.simulationTimer = null
    }
    if (this.lightSyncTimer) {
      clearTimeout(this.lightSyncTimer)
      this.lightSyncTimer = null
    }
    this.disconnectAll()
    wx.closeBluetoothAdapter()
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
      : (this.data.scanning ? '正在寻找 PAPILLON' : '未连接')

    return {
      devices: sessionList.map(item => deviceRowFromSession(item, nextActiveDeviceId)),
      deviceSessions: sessions,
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
      ...brightnessControlState(brightness),
      ...colorControlState(color)
    }
  },

  syncSessionsToView(sessions, activeDeviceId = this.data.activeDeviceId, extra = {}, callback) {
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
    const sessionList = Object.values(sessions)
    const activeDeviceId = this.data.activeDeviceId
    const readyCount = sessionList.filter(item => item.ready).length
    const connectedCount = sessionList.filter(item => item.connected).length

    this.setData({
      deviceSessions: sessions,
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

    const sessions = { ...this.data.deviceSessions }
    const session = sessions[deviceId] || createDeviceSession({ deviceId })
    updater(session)
    sessions[deviceId] = session
    this.syncSessionsToView(sessions, this.data.activeDeviceId || deviceId, {}, callback)
  },

  updateTargetSessions(deviceIds, updater, callback) {
    const sessions = { ...this.data.deviceSessions }
    deviceIds.forEach(deviceId => {
      const session = sessions[deviceId]
      if (session) {
        updater(session)
      }
    })
    this.syncSessionsToView(sessions, this.data.activeDeviceId, {}, callback)
  },

  controlTargetIds() {
    const sessions = Object.values(this.data.deviceSessions)
    if (this.data.controlScope === CONTROL_SCOPES.all && this.data.readyDeviceCount > 1) {
      return sessions.filter(item => item.ready).map(item => item.deviceId)
    }
    return this.data.activeDeviceId && this.data.ready ? [this.data.activeDeviceId] : []
  },

  setControlScope(event) {
    const scope = event.currentTarget.dataset.scope
    const nextScope = scope === CONTROL_SCOPES.all ? CONTROL_SCOPES.all : CONTROL_SCOPES.active
    this.syncSessionsToView(this.data.deviceSessions, this.data.activeDeviceId, {
      controlScope: nextScope,
      lightSyncState: 'idle'
    })
  },

  activateDevice(event) {
    const deviceId = event.currentTarget.dataset.deviceId
    if (!deviceId || !this.data.deviceSessions[deviceId]) {
      return
    }
    this.syncSessionsToView(this.data.deviceSessions, deviceId)
  },

  startScan() {
    this.setData({
      busy: true,
      scanButtonText: '正在扫描...',
      connectionText: '正在打开手机蓝牙'
    })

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
  },

  scanDevices() {
    wx.offBluetoothDeviceFound()
    wx.onBluetoothDeviceFound(this.handleDeviceFound.bind(this))

    wx.startBluetoothDevicesDiscovery({
      allowDuplicatesKey: false,
      services: [SERVICE_UUID],
      success: () => {
        const sessions = { ...this.data.deviceSessions }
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
    foundDevices.forEach(device => {
      const name = device.name || device.localName || ''
      const serviceUuids = (device.advertisServiceUUIDs || []).map(normalizeUuid)
      const looksLikePapillon = looksLikePapillonName(name) || serviceUuids.indexOf(SERVICE_UUID) >= 0

      if (!looksLikePapillon || !device.deviceId) {
        return
      }

      const sessions = { ...this.data.deviceSessions }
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
        this.addLog(`发现 ${session.name}`)
      }

      this.syncSessionsToView(sessions, this.data.activeDeviceId || device.deviceId)
    })
  },

  connectDevice(event) {
    const deviceId = event.currentTarget.dataset.deviceId
    const device = this.data.deviceSessions[deviceId] || this.data.devices.find(item => item.deviceId === deviceId)

    if (!deviceId) {
      return
    }

    const sessions = { ...this.data.deviceSessions }
    const session = sessions[deviceId] || createDeviceSession({
      deviceId,
      name: device ? device.name : DEVICE_NAME
    })
    if (session.ready) {
      this.syncSessionsToView(sessions, deviceId)
      return
    }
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

        this.updateSession(deviceId, item => {
          item.statusCharacteristicId = statusChar.uuid
          item.commandCharacteristicId = commandChar.uuid
          item.commandWriteType = commandSupportsNoResponse ? 'writeNoResponse' : 'write'
          item.commandSupportsWrite = commandSupportsWrite
          item.commandSupportsNoResponse = commandSupportsNoResponse
          item.commandPropertiesText = describeProperties(commandChar.properties || {})
        }, () => {
          this.setData({
            connectionText: '正在开启状态通知'
          })
        })
        this.addLog(`命令通道 ${describeProperties(commandChar.properties || {})}`)
        this.enableNotify(deviceId, serviceId, statusChar.uuid)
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

  enableNotify(deviceId, serviceId, characteristicId) {
    wx.notifyBLECharacteristicValueChange({
      deviceId,
      serviceId,
      characteristicId,
      state: true,
      success: () => {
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
        setTimeout(() => {
          this.writeCommandToDevice(deviceId, COMMANDS.requestStatus, '请求状态')
        }, 300)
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

  handleBleValueChange(res) {
    if (normalizeUuid(res.characteristicId) !== STATUS_UUID) {
      return
    }
    this.parseStatus(res.value, res.deviceId)
  },

  parseStatus(buffer, deviceId = this.data.activeDeviceId) {
    if (!buffer || buffer.byteLength < 10) {
      this.addLog('收到状态包长度异常')
      return
    }

    const session = this.data.deviceSessions[deviceId]
    if (!session) {
      return
    }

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
      envAlertFastFlash: (envAlertFlags & ENV_ALERT_FLAGS.fastFlash) !== 0
    }
    const temperatureStatusText = temperatureStateText(temperature, parsedFlags.filterReady)
    const humidityStatusText = humidityStateText(humidity, parsedFlags.filterReady)
    const shouldResetEffectClock = session.status.mode !== mode || !session.effectStartedAt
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
      temperatureText: parsedFlags.filterReady ? `${temperature.toFixed(1)}°C` : '--.-°C',
      humidityText: parsedFlags.filterReady ? `${Math.round(humidity)}%` : '--%',
      temperatureStateText: temperatureStatusText,
      humidityStateText: humidityStatusText,
      temperatureStateTone: temperatureStateTone(temperature, parsedFlags.filterReady),
      humidityStateTone: humidityStateTone(humidity, parsedFlags.filterReady),
      environmentStateText: environmentStateText(temperatureStatusText, humidityStatusText, parsedFlags.filterReady),
      boardLightText: boardLightSummaryText(parsedFlags, version > 0),
      blueLed1Text: boardLightItemText(parsedFlags.temperatureAlertActive, version > 0, '粉红到红'),
      blueLed2Text: boardLightItemText(parsedFlags.humidityAlertActive, version > 0, '浅蓝到深蓝'),
      alertStageText: alertStageText(parsedFlags),
      temperatureThresholdText: `>=${TEMPERATURE_WARNING_C}°C`,
      humidityThresholdText: `>=${HUMIDITY_WARNING_PERCENT}%`,
      flags,
      filterReady: parsedFlags.filterReady,
      temperatureOffset,
      humidityOffset
    }

    const sessions = { ...this.data.deviceSessions }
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
    sessions[deviceId] = nextSession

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
      this.setData({
        pendingCommand: commandName,
        lightSyncState: 'syncing',
        lightSyncText: this.data.controlScope === CONTROL_SCOPES.all && targetIds.length > 1 ? '同步全部灯效中' : '同步灯效中',
        simFrame: commandName === 'default' ? 0 : this.data.simFrame,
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
    const sessions = { ...this.data.deviceSessions }
    const activeSession = sessions[this.data.activeDeviceId]
    if (activeSession) {
      activeSession.selectedColor = cloneColor(nextColor)
      sessions[this.data.activeDeviceId] = activeSession
    }

    this.setData({
      deviceSessions: sessions,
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
    const sessions = { ...this.data.deviceSessions }
    const activeSession = sessions[this.data.activeDeviceId]
    if (activeSession) {
      activeSession.selectedColor = cloneColor(nextColor)
      sessions[this.data.activeDeviceId] = activeSession
    }

    this.setData({
      deviceSessions: sessions,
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
        const sessions = { ...this.data.deviceSessions }
        const activeSession = sessions[this.data.activeDeviceId]
        if (activeSession) {
          activeSession.brightnessDraft = value
          sessions[this.data.activeDeviceId] = activeSession
        }
        this.setData({
          deviceSessions: sessions,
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
    if (planetIndexFromMode(mode) >= 0) {
      return frameFromElapsed(this.data.effectStartedAt, PLANET_FRAME_MS)
    }
    return this.data.simFrame || 0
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
      const intensity = alertIntensity(this.data.simFrame || 0, this.data.flags.envAlertFastFlash)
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

  buildBlueLedDots(frame) {
    const active = this.data.connected
    return BLUE_LED_POSITIONS.map(position => ({
      id: position.id,
      active,
      style: blueLedStyle(position)
    }))
  },

  refreshSimulation() {
    const frame = ((this.data.simFrame || 0) + 1) % 720
    const effectFrame = this.effectFrameFor(this.data.status.mode)
    const orbitState = planetOrbitState(this.data.status.mode, effectFrame)
    this.setData({
      simFrame: frame,
      boardLedDots: this.buildBoardDots(effectFrame),
      blueLedDots: this.buildBlueLedDots(frame),
      ...orbitState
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
    const session = this.data.deviceSessions[deviceId]
    if (!session || !session.ready || !session.serviceId || !session.commandCharacteristicId) {
      this.addLog('设备还未准备好')
      if (typeof options.onFail === 'function') {
        options.onFail({ errMsg: '设备还未准备好' })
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
      const session = this.data.deviceSessions[deviceId]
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

    const sessions = { ...this.data.deviceSessions }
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
      : Object.values(this.data.deviceSessions).filter(item => item.connected).map(item => item.deviceId)
    this.disconnectTargets(targetIds)
  },

  disconnectAll() {
    const targetIds = Object.values(this.data.deviceSessions).filter(item => item.connected).map(item => item.deviceId)
    this.disconnectTargets(targetIds)
  },

  handleAdapterStateChange(res) {
    if (!res.available) {
      const sessions = { ...this.data.deviceSessions }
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
    if (!this.data.deviceSessions[res.deviceId]) {
      return
    }

    if (!res.connected) {
      this.updateSession(res.deviceId, item => {
        resetSessionConnection(item)
      }, () => {
        this.setData({
          connectionText: '连接已断开',
          lightSyncState: 'idle'
        })
      })
      this.addLog(`${this.data.deviceSessions[res.deviceId].name} 连接已断开`)
    }
  },

  addLog(message) {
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
  planetPluto: '冥王星'
}
