// 首页灯效方法模块。方法体内的 this 指向 Page 实例。

const {
  COMMANDS,
  CONTROL_SCOPES,
  MODE_TEXT
} = require('../utils/ble-protocol')
const {
  alertIntensity,
  cloneColor,
  hsvToRgb,
  humidityAlertColor,
  rgbToHex,
  scaleRgb,
  scaleRgbValue,
  temperatureAlertColor
} = require('../utils/color')
const {
  butterflyGlowClass,
  butterflyLightVariant,
  butterflySpecimenNo
} = require('../utils/device-session')
const {
  clampOffset,
  formatSigned,
  parseDecimal,
  toSignedOffsetBytes
} = require('../utils/environment')
const {
  AURORA_FRAME_MS,
  BOARD_LED_POSITIONS,
  DEFAULT_FRAME_MS,
  DEMO_FRAME_MS,
  JELLYFISH_FRAME_MS,
  LED_COUNT_PER_WING,
  METEOR_FRAME_MS,
  PLANET_FRAME_MS,
  RAINBOW_FRAME_MS,
  auroraLedState,
  defaultBreathState,
  jellyfishLedState,
  ledGlowStyle,
  ledPackageStyle,
  meteorLedState,
  planetIndexFromMode,
  planetLedState
} = require('../utils/led-scene')
const {
  clampNumber
} = require('../utils/numeric')
const {
  COLOR_WHEEL_CENTER_RADIUS_RATIO,
  brightnessControlState,
  colorControlState,
  frameFromElapsed,
  touchPointFromEvent
} = require('../utils/ui-control')

module.exports = {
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

  // 色盘 / 亮度环的几何（中心、半径）在一次手势内不变，但页面可滚动，
  // 故每次「手势开始」重新量一次，touchmove 复用缓存 —— 避免每帧强制一次 layout read
  // （clientX/Y 与 boundingClientRect 的 left/top 同为视口坐标，缓存安全）。
  applyColorFromWheelPoint(point, rect, callback) {
    if (!point || !rect || !rect.width || !rect.height) {
      if (typeof callback === 'function') {
        callback(false)
      }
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
  },

  updateColorFromWheelPoint(point, callback) {
    if (!point) {
      return
    }
    // 缓存命中：直接算，不读布局
    if (this._colorWheelRect) {
      this.applyColorFromWheelPoint(point, this._colorWheelRect, callback)
      return
    }
    wx.createSelectorQuery()
      .in(this)
      .select('#colorWheel')
      .boundingClientRect(rect => {
        if (rect && rect.width && rect.height) {
          this._colorWheelRect = rect
        }
        this.applyColorFromWheelPoint(point, rect, callback)
      })
      .exec()
  },

  onColorWheelTouchStart(event) {
    const point = touchPointFromEvent(event)
    // 手势开始重新量一次（页面可滚动，缓存会因滚动而失效）
    wx.createSelectorQuery()
      .in(this)
      .select('#colorWheel')
      .boundingClientRect(rect => {
        if (rect && rect.width && rect.height) {
          this._colorWheelRect = rect
        }
        this.applyColorFromWheelPoint(point, rect)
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

  applyBrightnessFromRingPoint(point, rect) {
    if (!point || !rect || !rect.width || !rect.height) {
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
  },

  updateBrightnessFromRingPoint(point) {
    if (!point) {
      return
    }
    if (this._brightnessRingRect) {
      this.applyBrightnessFromRingPoint(point, this._brightnessRingRect)
      return
    }
    wx.createSelectorQuery()
      .in(this)
      .select('#brightnessRing')
      .boundingClientRect(rect => {
        if (rect && rect.width && rect.height) {
          this._brightnessRingRect = rect
        }
        this.applyBrightnessFromRingPoint(point, rect)
      })
      .exec()
  },

  onBrightnessRingTouchStart(event) {
    const point = touchPointFromEvent(event)
    wx.createSelectorQuery()
      .in(this)
      .select('#brightnessRing')
      .boundingClientRect(rect => {
        if (rect && rect.width && rect.height) {
          this._brightnessRingRect = rect
        }
        this.applyBrightnessFromRingPoint(point, rect)
      })
      .exec()
  },

  onBrightnessRingTouch(event) {
    this.updateBrightnessFromRingPoint(touchPointFromEvent(event))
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

    // 帧计数（_simFrame）原驱动 ENVIRONMENT 环境卡告警闪烁与灯板预览，这两处
    // 视图均已下线（buildBoardDots / simulationStateFor 为 dead 代码，05 章换皮
    // 将告警闪烁改为纯 CSS 动画），故不再推进。蝶身光感只随模式 / 亮度 /
    // 连接态 / 告警的 signature 变化而 setData 一次。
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
  }
}
