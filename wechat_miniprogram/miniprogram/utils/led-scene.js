// 本文件由 tools/split-index.js 从 pages/index/index.js 自动拆出，请勿手改内容。
// 需要调整请先改 index.js 后重跑脚本，或直接编辑本文件并从 index.js 摘掉对应片段。

const {
  PREVIEW_LED_MIN_VISIBLE_CHANNEL,
  hsvToRgb,
  scaleRgb,
  scaleRgbValue,
  triangleWave
} = require('./color')
const {
  clampNumber
} = require('./numeric')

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

const PLANET_BREATH_MIN = [18, 24, 20, 22, 18, 16, 18, 16, 14]

const PLANET_BREATH_MAX = [108, 142, 132, 148, 120, 112, 126, 118, 104]

const PLANET_SPEED = [5, 4, 3, 4, 2, 2, 3, 2, 1]

const PLANET_TAIL = [2, 3, 4, 3, 5, 5, 4, 5, 3]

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

function computeCurrentPlanetColor(mode) {
  if (typeof mode !== 'number') return '#2369b4'
  const idx = mode - 6
  if (idx < 0 || idx >= PLANET_EFFECT_OPTIONS.length) return '#2369b4'
  return PLANET_EFFECT_OPTIONS[idx].color || '#2369b4'
}

module.exports = {
  AURORA_FRAME_MS,
  BASIC_EFFECT_OPTIONS,
  BOARD_LED_POSITIONS,
  DEFAULT_BREATH_FRAMES,
  DEFAULT_BREATH_HALF_FRAMES,
  DEFAULT_BREATH_MAX_VALUE,
  DEFAULT_BREATH_MIN_VALUE,
  DEFAULT_FRAME_MS,
  DEMO_FRAME_MS,
  JELLYFISH_FRAME_MS,
  LED_COUNT_PER_WING,
  METEOR_FRAME_MS,
  PLANET_BREATH_MAX,
  PLANET_BREATH_MIN,
  PLANET_COL,
  PLANET_EFFECT_OPTIONS,
  PLANET_FRAME_MS,
  PLANET_GLOW_SEQUENCE,
  PLANET_ORBIT_CENTER_X,
  PLANET_ORBIT_CENTER_Y,
  PLANET_SPEED,
  PLANET_TAIL,
  RAINBOW_FRAME_MS,
  SIMULATION_INTERVAL_MS,
  auroraLedState,
  computeCurrentPlanetColor,
  defaultBreathState,
  jellyfishLedState,
  ledGlowStyle,
  ledPackageStyle,
  meteorLedState,
  planetIconPath,
  planetIndexFromMode,
  planetLedState,
  sceneDot
}
