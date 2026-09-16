// 本文件由 tools/split-index.js 从 pages/index/index.js 自动拆出，请勿手改内容。
// 需要调整请先改 index.js 后重跑脚本，或直接编辑本文件并从 index.js 摘掉对应片段。

const {
  rgbToCss,
  rgbToHex,
  rgbToHsv
} = require('./color')
const {
  clampNumber
} = require('./numeric')

const COLOR_WHEEL_MARKER_RADIUS_PERCENT = 44

const COLOR_WHEEL_CENTER_RADIUS_RATIO = 0.42

const BRIGHTNESS_RING_MARKER_RADIUS_PERCENT = 45

const QUICK_COLORS = [
  { name: '珊瑚', r: 255, g: 107, b: 122, css: '#ff6b7a' },
  { name: '蜜桃', r: 255, g: 179, b: 128, css: '#ffb380' },
  { name: '薄荷', r: 56, g: 198, b: 167, css: '#38c6a7' },
  { name: '湖蓝', r: 76, g: 154, b: 255, css: '#4c9aff' },
  { name: '紫藤', r: 168, g: 120, b: 255, css: '#a878ff' },
  { name: '月白', r: 255, g: 255, b: 255, css: '#ffffff' }
]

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

module.exports = {
  BRIGHTNESS_RING_MARKER_RADIUS_PERCENT,
  COLOR_WHEEL_CENTER_RADIUS_RATIO,
  COLOR_WHEEL_MARKER_RADIUS_PERCENT,
  QUICK_COLORS,
  brightnessControlState,
  brightnessDegrees,
  brightnessRingMarkerStyle,
  brightnessRingStyle,
  colorControlState,
  colorWheelMarkerStyle,
  frameFromElapsed,
  touchPointFromEvent
}
