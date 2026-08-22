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
  default: [0x09]
}

const MODE_TEXT = {
  0: '全灭',
  1: '全亮',
  2: '逐颗扫描',
  3: '彩虹',
  4: '演示',
  5: '九星呼吸'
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
  { command: 'demo', mode: 4, name: '飞舞', desc: '演示灯效', dots: [sceneDot('左翼', '#ff6b7a'), sceneDot('右翼', '#2dcdb5'), sceneDot('星光', '#a878ff')] }
]

const MODE_BY_COMMAND = {
  default: 5,
  off: 0,
  full: 1,
  scan: 2,
  rainbow: 3,
  demo: 4
}

const RAINBOW_FRAME_MS = 60
const DEMO_FRAME_MS = 120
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
  if (value > 28) {
    return '偏暖'
  }
  return '舒适'
}

function humidityStateText(value, ready) {
  if (!ready || !Number.isFinite(value)) {
    return '等待'
  }
  if (value < 40) {
    return '偏干'
  }
  if (value > 70) {
    return '偏湿'
  }
  return '舒适'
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

function planetOrbitState(mode, frame) {
  const active = mode === 5
  const breath = active ? defaultBreathState(frame) : null
  const current = breath ? breath.planet : null

  return {
    planetOrbitActive: active,
    currentPlanetName: current ? current.name : '星栖',
    currentPlanetStyle: planetNameStyle(current),
    planetOrbitDots: PLANET_GLOW_SEQUENCE.map((planet, index) => ({
      name: planet.name,
      icon: planetIconPath(planet.slug),
      style: planetNameStyle(planet),
      active: !!breath && index === breath.colorIndex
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

Page({
  data: {
    busy: false,
    scanning: false,
    connected: false,
    ready: false,
    connectionText: '未连接',
    scanButtonText: '扫描 PAPILLON',
    devices: [],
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
      flags: 0,
      filterReady: false,
      temperatureOffset: 0,
      humidityOffset: 0
    },
    flags: {
      sensorAvailable: false,
      sensorReadOk: false,
      bleConnected: false,
      notifyEnabled: false,
      filterReady: false
    },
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
    this.disconnect()
    wx.closeBluetoothAdapter()
  },

  startScan() {
    this.setData({
      busy: true,
      devices: [],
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
        this.setData({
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
      const looksLikePapillon = name === DEVICE_NAME || serviceUuids.indexOf(SERVICE_UUID) >= 0

      if (!looksLikePapillon || !device.deviceId) {
        return
      }

      const devices = this.data.devices.slice()
      const index = devices.findIndex(item => item.deviceId === device.deviceId)
      const nextDevice = {
        deviceId: device.deviceId,
        name: name || DEVICE_NAME,
        RSSI: device.RSSI || 0
      }

      if (index >= 0) {
        devices[index] = nextDevice
      } else {
        devices.push(nextDevice)
        this.addLog(`发现 ${nextDevice.name}`)
      }

      this.setData({ devices })
    })
  },

  connectDevice(event) {
    const deviceId = event.currentTarget.dataset.deviceId
    const device = this.data.devices.find(item => item.deviceId === deviceId)

    if (!deviceId) {
      return
    }

    this.setData({
      busy: true,
      connectionText: `正在连接 ${device ? device.name : DEVICE_NAME}`
    })

    wx.stopBluetoothDevicesDiscovery()
    wx.createBLEConnection({
      deviceId,
      timeout: 10000,
      success: () => {
        this.setData({
          deviceId,
          connected: true,
          scanning: false,
          scanButtonText: '重新扫描',
          connectionText: '已连接，正在发现服务'
        })
        this.addLog('设备已连接')
        setTimeout(() => {
          this.discoverServices(deviceId)
        }, 500)
      },
      fail: err => {
        this.setData({
          busy: false,
          connected: false,
          ready: false,
          connectionText: '连接失败'
        })
        this.addLog(`连接失败：${err.errMsg || err.errCode}`)
      }
    })
  },

  discoverServices(deviceId) {
    wx.getBLEDeviceServices({
      deviceId,
      success: res => {
        const service = (res.services || []).find(item => normalizeUuid(item.uuid) === SERVICE_UUID)
        if (!service) {
          this.setData({
            busy: false,
            connectionText: '未找到 PAPILLON 服务'
          })
          this.addLog('未找到 PAPILLON 服务')
          return
        }

        this.setData({
          serviceId: service.uuid,
          connectionText: '已找到服务，正在读取通道'
        })
        this.addLog('已找到 PAPILLON 服务')
        this.discoverCharacteristics(deviceId, service.uuid)
      },
      fail: err => {
        this.setData({
          busy: false,
          connectionText: '服务发现失败'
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
          this.setData({
            busy: false,
            connectionText: '状态或命令通道缺失'
          })
          this.addLog('未找到状态通知或命令写入通道')
          return
        }

        const commandSupportsWrite = !!(commandChar.properties && commandChar.properties.write)
        const commandSupportsNoResponse = !!(commandChar.properties && commandChar.properties.writeNoResponse)

        this.setData({
          statusCharacteristicId: statusChar.uuid,
          commandCharacteristicId: commandChar.uuid,
          commandWriteType: commandSupportsNoResponse ? 'writeNoResponse' : 'write',
          commandSupportsWrite,
          commandSupportsNoResponse,
          commandPropertiesText: describeProperties(commandChar.properties || {}),
          connectionText: '正在开启状态通知'
        })
        this.addLog(`命令通道 ${describeProperties(commandChar.properties || {})}`)
        this.enableNotify(deviceId, serviceId, statusChar.uuid)
      },
      fail: err => {
        this.setData({
          busy: false,
          connectionText: '通道发现失败'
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
        this.setData({
          busy: false,
          ready: true,
          connectionText: '已连接，可以调试',
          lightSyncState: 'idle',
          lightSyncText: '可同步到光翼'
        })
        this.addLog('状态通知已开启')
        setTimeout(() => {
          this.writeCommand(COMMANDS.requestStatus, '请求状态')
        }, 300)
      },
      fail: err => {
        this.setData({
          busy: false,
          ready: false,
          connectionText: '通知开启失败'
        })
        this.addLog(`通知开启失败：${err.errMsg || err.errCode}`)
      }
    })
  },

  handleBleValueChange(res) {
    if (normalizeUuid(res.characteristicId) !== STATUS_UUID) {
      return
    }
    this.parseStatus(res.value)
  },

  parseStatus(buffer) {
    if (!buffer || buffer.byteLength < 10) {
      this.addLog('收到状态包长度异常')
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
    const temperatureOffsetX100 = hasOffsets ? view.getInt16(10, true) : Math.round(this.data.temperatureOffset * 100)
    const humidityOffsetX100 = hasOffsets ? view.getInt16(12, true) : Math.round(this.data.humidityOffset * 100)
    const temperatureOffset = temperatureOffsetX100 / 100
    const humidityOffset = humidityOffsetX100 / 100
    const parsedFlags = {
      sensorAvailable: (flags & 0x01) !== 0,
      sensorReadOk: (flags & 0x02) !== 0,
      bleConnected: (flags & 0x04) !== 0,
      notifyEnabled: (flags & 0x08) !== 0,
      filterReady: (flags & 0x10) !== 0
    }
    const shouldResetEffectClock = this.data.status.mode !== mode || !this.data.effectStartedAt

    this.setData({
      ...brightnessControlState(brightness),
      effectStartedAt: shouldResetEffectClock ? Date.now() : this.data.effectStartedAt,
      flags: parsedFlags,
      temperatureOffset,
      humidityOffset,
      temperatureOffsetText: offsetTextFromX100(temperatureOffsetX100, '°C'),
      humidityOffsetText: offsetTextFromX100(humidityOffsetX100, '%RH'),
      offsetSyncText: hasOffsets ? '已从设备同步' : '固件未上报偏移',
      status: {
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
        temperatureStateText: temperatureStateText(temperature, parsedFlags.filterReady),
        humidityStateText: humidityStateText(humidity, parsedFlags.filterReady),
        flags,
        filterReady: parsedFlags.filterReady,
        temperatureOffset,
        humidityOffset
      }
    }, () => {
      this.refreshSimulation()
    })

    this.addLog(`状态 ${bufferToHex(buffer)}`)
  },

  sendSimpleCommand(event) {
    const commandName = event.currentTarget.dataset.command
    const command = COMMANDS[commandName]
    if (!command) {
      return
    }

    const mode = MODE_BY_COMMAND[commandName]
    const nextData = {
      pendingCommand: commandName,
      lightSyncState: 'syncing',
      lightSyncText: '同步灯效中'
    }
    if (commandName === 'full') {
      this.updateSelectedColor({ r: 255, g: 255, b: 255 })
    }
    if (typeof mode !== 'undefined') {
      nextData.effectStartedAt = Date.now()
      nextData.status = {
        ...this.data.status,
        mode,
        modeText: MODE_TEXT[mode] || this.data.status.modeText,
        ledA: 0xff,
        ledB: 0xff,
        ledAText: '-',
        ledBText: '-'
      }
    }
    if (commandName === 'default') {
      nextData.simFrame = 0
    }

    this.clearLightSyncTimer()
    this.setData(nextData, () => {
      this.refreshSimulation()
    })
    wx.showToast({
      title: MODE_TEXT_BY_COMMAND[commandName] || '已发送',
      icon: 'none',
      duration: 600
    })
    this.writeCommand(command, MODE_TEXT_BY_COMMAND[commandName] || '发送命令', {
      onSuccess: () => {
        this.setData({
          pendingCommand: '',
          lightSyncState: 'success',
          lightSyncText: '灯效已同步'
        })
        this.clearLightSyncSoon()
      },
      onFail: () => {
        this.setData({
          pendingCommand: '',
          lightSyncState: 'fail',
          lightSyncText: '灯效同步失败'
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
      this.writeCommand([0x05, color.r, color.g, color.b], `设置颜色 ${rgbToHex(color)}`)
    })
  },

  sendSelectedColor() {
    const { r, g, b } = this.data.selectedColor
    const selectedColorText = this.data.selectedColorText
    const writeType = this.data.commandSupportsNoResponse ? 'writeNoResponse' : this.data.commandWriteType
    this.clearLightSyncTimer()
    this.setData({
      lightSyncState: 'syncing',
      lightSyncText: '同步颜色中',
      effectStartedAt: Date.now(),
      status: {
        ...this.data.status,
        mode: 1,
        modeText: MODE_TEXT[1],
        ledA: 0xff,
        ledB: 0xff,
        ledAText: '-',
        ledBText: '-'
      }
    }, () => {
      this.refreshSimulation()
    })
    this.writeCommand([0x05, r, g, b], `设置颜色 ${selectedColorText}`, {
      allowFallback: true,
      writeType,
      onSuccess: () => {
        this.setData({
          lightSyncState: 'success',
          lightSyncText: '颜色已同步'
        })
        wx.showToast({
          title: '颜色已同步',
          icon: 'none',
          duration: 600
        })
        this.clearLightSyncSoon()
        setTimeout(() => {
          this.writeCommand(COMMANDS.requestStatus, '请求状态')
        }, 260)
      },
      onFail: () => {
        this.setData({
          lightSyncState: 'fail',
          lightSyncText: '颜色同步失败'
        })
        wx.showToast({
          title: '颜色同步失败',
          icon: 'none',
          duration: 800
        })
        this.clearLightSyncSoon()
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
        lightSyncState: this.data.ready ? 'idle' : 'idle',
        lightSyncText: this.data.ready ? '可同步到光翼' : '待连接'
      })
      this.lightSyncTimer = null
    }, 1400)
  },

  updateSelectedColor(color, callback) {
    const nextColor = {
      r: clampNumber(Math.round(color.r), 0, 255),
      g: clampNumber(Math.round(color.g), 0, 255),
      b: clampNumber(Math.round(color.b), 0, 255)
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
        this.setData({
          ...brightnessControlState(value)
        }, () => {
          this.refreshSimulation()
        })
      })
      .exec()
  },

  onBrightnessRingEnd() {
    if (!this.data.ready) {
      return
    }

    const value = this.data.brightnessDraft
    this.clearLightSyncTimer()
    this.setData({
      lightSyncState: 'syncing',
      lightSyncText: '同步亮度中'
    })
    this.writeCommand([0x06, value], `设置亮度 ${value}`, {
      onSuccess: () => {
        this.setData({
          lightSyncState: 'success',
          lightSyncText: '亮度已同步'
        })
        this.clearLightSyncSoon()
      },
      onFail: () => {
        this.setData({
          lightSyncState: 'fail',
          lightSyncText: '亮度同步失败'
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
    return this.data.simFrame || 0
  },

  simulationStateFor(side, index, effectFrame) {
    const mode = this.data.status.mode
    const frame = typeof effectFrame === 'number' ? effectFrame : this.effectFrameFor(mode)
    const brightness = this.data.brightnessDraft
    const selected = this.data.selectedColor
    const offColor = { r: 24, g: 30, b: 34 }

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

    if (actual === null || !Number.isFinite(current) || !this.data.status.filterReady) {
      this.addLog('请输入实际温度')
      return
    }

    const offsetX100 = clampOffset(this.data.temperatureOffset + actual - current)
    const offset = offsetX100 / 100
    const [low, high] = toSignedOffsetBytes(offsetX100)
    this.writeCommand([0x0a, low, high], `温度偏移 ${formatSigned(offset)} °C`, {
      allowFallback: true,
      onSuccess: () => {
        this.setData({
          temperatureOffset: offset,
          temperatureOffsetText: `${formatSigned(offset)} °C`,
          offsetSyncText: '等待设备确认'
        })
        setTimeout(() => {
          this.writeCommand(COMMANDS.requestStatus, '请求状态')
        }, 300)
      }
    })
  },

  applyHumidityCalibration() {
    const actual = parseDecimal(this.data.actualHumidity)
    const current = this.data.status.humidity

    if (actual === null || !Number.isFinite(current) || !this.data.status.filterReady) {
      this.addLog('请输入实际湿度')
      return
    }

    const offsetX100 = clampOffset(this.data.humidityOffset + actual - current)
    const offset = offsetX100 / 100
    const [low, high] = toSignedOffsetBytes(offsetX100)
    this.writeCommand([0x0b, low, high], `湿度偏移 ${formatSigned(offset)} %RH`, {
      allowFallback: true,
      onSuccess: () => {
        this.setData({
          humidityOffset: offset,
          humidityOffsetText: `${formatSigned(offset)} %RH`,
          offsetSyncText: '等待设备确认'
        })
        setTimeout(() => {
          this.writeCommand(COMMANDS.requestStatus, '请求状态')
        }, 300)
      }
    })
  },

  resetCalibration() {
    this.writeCommand([0x0a, 0x00, 0x00], '温度偏移清零', {
      allowFallback: true,
      onSuccess: () => {
        this.setData({
          temperatureOffset: 0,
          temperatureOffsetText: '+0.00 °C',
          offsetSyncText: '等待设备确认'
        })
        setTimeout(() => {
          this.writeCommand([0x0b, 0x00, 0x00], '湿度偏移清零', {
            allowFallback: true,
            onSuccess: () => {
              this.setData({
                humidityOffset: 0,
                humidityOffsetText: '+0.00 %RH',
                offsetSyncText: '等待设备确认'
              })
              setTimeout(() => {
                this.writeCommand(COMMANDS.requestStatus, '请求状态')
              }, 300)
            }
          })
        }, 300)
      }
    })
  },

  requestStatus() {
    this.writeCommand(COMMANDS.requestStatus, '请求状态')
  },

  writeCommand(bytes, label, options = {}) {
    if (!this.data.ready || !this.data.deviceId || !this.data.serviceId || !this.data.commandCharacteristicId) {
      this.addLog('设备还未准备好')
      if (typeof options.onFail === 'function') {
        options.onFail({ errMsg: '设备还未准备好' })
      }
      return
    }

    const hex = bytesToHex(bytes)
    const writeType = options.writeType || this.data.commandWriteType || 'write'
    const writeOptions = {
      deviceId: this.data.deviceId,
      serviceId: this.data.serviceId,
      characteristicId: this.data.commandCharacteristicId,
      value: bytesToBuffer(bytes),
      writeType,
      success: () => {
        this.addLog(`${label}：${hex} ${writeType}`)
        if (typeof options.onSuccess === 'function') {
          options.onSuccess()
        }
      },
      fail: err => {
        const errCode = err && typeof err.errCode !== 'undefined' ? err.errCode : 'unknown'
        const errMsg = err && err.errMsg ? err.errMsg : ''
        this.addLog(`${label}失败：${hex} code=${errCode} ${errMsg}`)

        const fallbackWriteType = writeType === 'writeNoResponse' && this.data.commandSupportsWrite
          ? 'write'
          : this.data.commandSupportsNoResponse && writeType !== 'writeNoResponse'
            ? 'writeNoResponse'
            : ''

        if (options.allowFallback && fallbackWriteType) {
          this.addLog(`${label}改用${fallbackWriteType === 'writeNoResponse' ? '无回复写' : '普通写'}重试`)
          setTimeout(() => {
            this.writeCommand(bytes, label, {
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

  disconnect() {
    if (this.data.scanning) {
      wx.stopBluetoothDevicesDiscovery()
    }

    if (this.data.deviceId) {
      wx.closeBLEConnection({ deviceId: this.data.deviceId })
    }

    this.setData({
      busy: false,
      scanning: false,
      connected: false,
      ready: false,
      connectionText: '未连接',
      lightSyncState: 'idle',
      lightSyncText: '待连接',
      scanButtonText: '扫描 PAPILLON',
      deviceId: '',
      serviceId: '',
      statusCharacteristicId: '',
      commandCharacteristicId: '',
      commandWriteType: 'write',
      commandSupportsWrite: false,
      commandSupportsNoResponse: false,
      commandPropertiesText: '--',
      temperatureOffset: 0,
      humidityOffset: 0,
      temperatureOffsetText: '--',
      humidityOffsetText: '--',
      offsetSyncText: '等待设备状态'
    })
  },

  handleAdapterStateChange(res) {
    if (!res.available) {
      this.setData({
        busy: false,
        scanning: false,
        connected: false,
        ready: false,
        connectionText: '手机蓝牙不可用',
        lightSyncState: 'idle',
        lightSyncText: '待连接'
      })
      this.addLog('手机蓝牙不可用')
    }
  },

  handleConnectionStateChange(res) {
    if (res.deviceId !== this.data.deviceId) {
      return
    }

    if (!res.connected) {
      this.setData({
        busy: false,
        connected: false,
        ready: false,
        connectionText: '连接已断开',
        lightSyncState: 'idle',
        lightSyncText: '待连接'
      })
      this.addLog('连接已断开')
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
  demo: '演示灯效'
}
