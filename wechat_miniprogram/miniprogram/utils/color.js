// 本文件由 tools/split-index.js 从 pages/index/index.js 自动拆出，请勿手改内容。
// 需要调整请先改 index.js 后重跑脚本，或直接编辑本文件并从 index.js 摘掉对应片段。

const {
  clampNumber
} = require('./numeric')

const PREVIEW_LED_MIN_VISIBLE_CHANNEL = 150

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

function cloneColor(color) {
  return {
    r: clampNumber(Math.round(color.r), 0, 255),
    g: clampNumber(Math.round(color.g), 0, 255),
    b: clampNumber(Math.round(color.b), 0, 255)
  }
}

module.exports = {
  HUMIDITY_ALERT_COLORS,
  PREVIEW_LED_MIN_VISIBLE_CHANNEL,
  TEMPERATURE_ALERT_COLORS,
  alertIntensity,
  bytesToHex,
  cloneColor,
  colorForStops,
  componentToHex,
  hsvToRgb,
  humidityAlertColor,
  rgbToCss,
  rgbToHex,
  rgbToHsv,
  scaleRgb,
  scaleRgbValue,
  temperatureAlertColor,
  triangleWave
}
