// 首页模块级常量与纯函数位于 miniprogram/utils/：
//   ble-protocol  协议/UUID/命令表/时序常量
//   color         颜色数学与告警色
//   led-scene     LED 几何、灯效帧计算、行星选项
//   environment   温湿度文案与仪表
//   sun-times     日出日落：缓存、模糊定位、本地天文计算、视图状态
//   moon-times    月相：本地天文计算（月相 / 照射范围 / 下次朔望 / 月出月落）
//   device-session 设备会话、OTA / Wi-Fi 视图状态、控件状态

const {
  CONTROL_SCOPES,
  DEVICE_NAME,
  LOG_MAX_LINES
} = require('../../utils/ble-protocol')

const {
  BUTTERFLY_LIGHT_DEFAULT,
  buildOtaViewState,
  buildWifiViewState,
  butterflyGlowClass,
  createDefaultFlags,
  createDefaultOtaState,
  createDefaultStatus,
  createDefaultWifiState,
  createDeviceSession,
  deviceFirmwareText,
  deviceRowFromSession,
  sessionStateText,
  syncIdleText
} = require('../../utils/device-session')

const {
  BASIC_EFFECT_OPTIONS,
  PLANET_EFFECT_OPTIONS,
  computeCurrentPlanetColor
} = require('../../utils/led-scene')

const {
  SUN_WINDOW_MINUTES,
  createDefaultSunState
} = require('../../utils/sun-times')
const {
  buildMoonViewState,
  createDefaultMoonState
} = require('../../utils/moon-times')
const {
  QUICK_COLORS,
  brightnessControlState,
  brightnessDegrees,
  brightnessRingMarkerStyle,
  brightnessRingStyle,
  colorControlState,
  colorWheelMarkerStyle
} = require('../../utils/ui-control')

// Page 方法按职责拆分到 miniprogram/mixins/：
//   page-ble   扫描 / 连接 / 发现 / 读写 / 状态包解析
//   page-ota   OTA 全流程与重连兜底
//   page-wifi  Wi-Fi 凭据下发
//   page-sun   日出日落：定位、本地天文计算、时钟同步、预约
//   page-light 颜色 / 亮度 / 灯效模拟 / 校准
//   page-moon  月相：本地天文计算（月相/照射范围/下次朔望/月出月落）
// 本文件保留 data、生命周期与跨模块的视图同步。

const sunMixin = require('../../mixins/page-sun')
const wifiMixin = require('../../mixins/page-wifi')
const otaMixin = require('../../mixins/page-ota')
const bleMixin = require('../../mixins/page-ble')
const lightMixin = require('../../mixins/page-light')
const moonMixin = require('../../mixins/page-moon')

Page(Object.assign({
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
    // 02 章上沿的商店入口开关（2026-10-21）。
    // ⚠️ 提审版置 false：pages/purchase 目前只有「购买通道正在建设中」占位，
    //    而该入口在 connectedDeviceCount === 0 时**必定渲染** —— 审核员没有硬件，
    //    一进首页就能看到它，点进去是空壳页，属于典型的「有入口无内容 / 功能不可用」。
    //    等 purchase 页补上真实商品内容（图版 + 规格 + 联系方式）后再置 true；
    //    入口本身的 WXML 与 gotoPurchase 方法都保留，不需要重写。
    purchaseEntryVisible: false,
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
      cloudFirmware: '--',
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
    sun: createDefaultSunState(),
    // 月相：加载时直接算好首屏（月相不需要坐标，未授权定位也有内容）
    moon: buildMoonViewState(new Date())
  },
  onShareAppMessage() {
    return {
      title: 'PAPILLON 智能灯板 · 用手机控制你的蝴蝶灯',
      path: '/pages/index/index?from=share',
      imageUrl: '/assets/papillon-board.png'
    }
  },
  onShareTimeline() {
    return {
      title: 'PAPILLON 智能灯板 · 蓝牙控制灯效与温湿度',
      query: 'from=timeline',
      imageUrl: '/assets/papillon-board.png'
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
    this._moonState = createDefaultMoonState()
    this._moonSig = ''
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
        sun: this.recomputeSunView(this.data.canControl),
        moon: this.recomputeMoonView()
      }, () => {
        this._safeRun('refreshSimulation', () => this.refreshSimulation())
      })
    })
    this._safeRun('startSunTickTimer', () => this.startSunTickTimer())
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
  // 云开发初始化。2026-10-18 起**日出日落已改本地计算**（utils/sun-times.computeSunTimesLocal），
  // 不再依赖云函数；这里保留初始化是因为云端固件 manifest（09 OTA 拉最新版本号）还走 wx.cloud。
  maybeInitCloud() {
    if (typeof wx === 'undefined' || !wx.cloud || typeof wx.cloud.init !== 'function') {
      this.addLog('当前基础库不支持 wx.cloud，云端固件版本号不可用（日出日落不受影响，已本地计算）')
      return
    }
    try {
      wx.cloud.init({ traceUser: true })
      this._sunState.cloudAvailable = true
      this.setData({ 'sun.cloudAvailable': true })
      this.addLog('云开发已初始化（用于云端固件 manifest；日出日落于本地计算）')
    } catch (err) {
      this._sunState.cloudAvailable = false
      this.setData({ 'sun.cloudAvailable': false })
      this.addLog(`云开发初始化失败：${(err && err.errMsg) || '未知错误'}（日出日落不受影响，已本地计算）`)
    }
  },
  onShow() {
    this._pageVisible = true
    this._pageVisibleSince = Date.now()
    this.refreshSimulation()
    this.startSunTickTimer()
    this.tickSunWindow()
  },
  onHide() {
    this._pageVisible = false
    this._pageVisibleSince = 0
    this.stopSunTickTimer()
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
      url: '/pages/purchase/index',
      fail: () => {
        wx.showToast({ title: '购买页暂未开放', icon: 'none' })
      }
    })
  },
  onUnload() {
    this._unloaded = true
    this._pageVisible = false
    this.stopSunTickTimer()
    if (this._statusPollTimer) {
      clearInterval(this._statusPollTimer)
      this._statusPollTimer = null
    }
    // OTA 的两个轮询定时器必须随页面一起收掉：它们各自持有 deviceId 闭包，
    // 页面卸载后继续跑会去 setData 一个已经销毁的页面。
    this.stopOtaReconnect()
    this.stopOtaElapsedTicker()
    if (this.lightSyncTimer) {
      clearTimeout(this.lightSyncTimer)
      this.lightSyncTimer = null
    }
    // 连接流程的「停止扫描」兜底定时器（page-ble.js startOnce）：页面已卸载时
    // 它若还活着会去 createBLEConnection + setData 一个销毁的页面。
    if (this._scanStopTimer) {
      clearTimeout(this._scanStopTimer)
      this._scanStopTimer = null
    }
    // 扫描兜底定时器（全量降级 / getBluetoothDevices 轮询）同理，页面卸载后必须收掉
    this.clearScanTimers()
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
    // 只有真的连上（ready / connected）才把设备名顶到封面下方。否则扫描一发现
    // 设备就顶着它的名字，而「断开」还是灰的 —— 看上去像已经连上了，且和列表里
    // 那一行重复，容易被读成「连了一台却显示两台」。
    const activeName = activeSession && (activeSession.ready || activeSession.connected)
      ? activeSession.name
      : DEVICE_NAME

    // ota 先于 deviceRecord 构建：DEVICE RECORD 的 CLOUD 行要用同一份
    // "云端最新版本号"，两处各拉一次迟早会漂。
    const ota = buildOtaViewState(activeSession, this._latestFirmwareInfo)

    const deviceRecord = {
      name: activeName,
      deviceId: nextActiveDeviceId,
      stateText: activeSession ? sessionStateText(activeSession) : '离线',
      rssi: activeSession ? (activeSession.RSSI || 0) : 0,
      rssiText: activeSession && activeSession.RSSI ? `${activeSession.RSSI} dBm` : '--',
      // 带 codenum（1.3.0.64），与 09 OTA 的「当前固件版本」同一口径，见 deviceFirmwareText
      firmware: deviceFirmwareText(activeSession) || '--',
      // 云端最新固件号（2026-09-16，用户定）：与 09 OTA 的「最新固件版本」同源。
      // 只有真的拉到云 manifest 才有值，云函数不可达时显示 '--' ——
      // 拿本地 fallback 常量冒充"云端最新"会直接误导要不要升级的判断。
      cloudFirmware: ota.cloudVersionText || '--',
      // 型号必须与固件侧驱动一致（main/board_config.h + hdc1080.c）。
      // 2026-09-16 修正：这里原写死 'SHT40'，而固件用的是 HDC1080 ——
      // 排障时按 SHT40 去查会完全跑偏（这行是"设备记录"里的只读快照，
      // 用户会拿它当事实）。若将来板子真的换成 SHT40，改这行的同时必须
      // 换固件驱动，否则这里就是在撒谎。
      sensor: flags.sensorAvailable ? 'HDC1080 · Temp / Humidity' : '--'
    }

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
  // 差量 setData。
  // buildViewState 每次都重建整份视图对象（status / flags / ota / wifi / deviceRecord /
  // devices / sun 等 40+ 字段），而设备状态包是 notify + 2s 轮询双通道，稳态下每 2 秒
  // 就要走一次。整包下发意味着：即使只有温度变了，也要把 40 个字段全部序列化过桥，
  // 并让渲染层对整页 WXML 做一次 diff（首页 655 行）。
  // 这里逐字段比对，只把真正变化的字段交给 setData。
  // 附带收益：NaN 经 JSON.stringify 变成 null，两边同为 NaN 时判等 → 不再把 NaN 塞进
  // setData（微信对 NaN 直接报 "data is invalid"，这是 BLE 解析异常时最容易踩的雷）。
  // 嵌套对象差量比较用 JSON.stringify 做内容判等。稳态下 this.data 里的
  // status / flags / ota / wifi / deviceRecord 等对象引用稳定，但 buildViewState
  // 每次都重建整份视图（after 是新引用），于是 before 端会被反复 stringify。
  // 用 WeakMap 缓存「对象引用 → 序列化串」：命中缓存即可省掉一次 stringify，
  // 且 key 随对象被 GC 自动回收，无内存泄漏。after 端每次都是新构造仍需一次
  // stringify，但会被缓存供下一轮当 prev 命中。零行为变化。
  diffViewPayload(next) {
    const prev = this.data
    if (!this._payloadStringifyCache) {
      this._payloadStringifyCache = new WeakMap()
    }
    const cache = this._payloadStringifyCache
    let diff = null
    Object.keys(next).forEach(key => {
      const before = prev[key]
      const after = next[key]
      if (before === after) {
        return
      }
      if (before && after && typeof before === 'object' && typeof after === 'object') {
        try {
          const stringifyCached = obj => {
            const cached = cache.get(obj)
            if (typeof cached === 'string') {
              return cached
            }
            const str = JSON.stringify(obj)
            cache.set(obj, str)
            return str
          }
          if (stringifyCached(before) === stringifyCached(after)) {
            return
          }
        } catch (e) {
          // 极端情况（循环引用等）：保守起见按「有变化」处理
        }
      }
      if (!diff) {
        diff = {}
      }
      diff[key] = after
    })
    return diff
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

    const applyViewState = () => {
      this.refreshSimulation()
      if (typeof callback === 'function') {
        callback()
      }
    }
    // 差量下发：内容没变就一个字节都不过桥，但回调语义保持不变
    // （调用方普遍依赖回调续接下一步 BLE 操作）。
    const diff = this.diffViewPayload(Object.assign({}, viewState, extraData))
    if (!diff) {
      applyViewState()
      return
    }
    this.setData(diff, applyViewState)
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
  writeCommand(bytes, label, options = {}) {
    this.writeCommandToDevice(this.data.activeDeviceId, bytes, label, options)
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
  logTimeLabel() {
    const now = new Date()
    return `${String(now.getHours()).padStart(2, '0')}:${String(now.getMinutes()).padStart(2, '0')}:${String(now.getSeconds()).padStart(2, '0')}`
  },
  addLog(message) {
    if (this._unloaded) {
      return
    }
    const logs = [`${this.logTimeLabel()} ${message}`].concat(this.data.logs).slice(0, LOG_MAX_LINES)
    this.setData({ logs })
  }
}, sunMixin, wifiMixin, otaMixin, bleMixin, lightMixin, moonMixin))

// MODE_TEXT_BY_COMMAND 原先定义在这里（Page() 之后）。它是 mixins/page-ble.js
// 在用的东西，而两个文件是独立模块作用域 —— 放在这里对 page-ble.js 不可见，
// 运行时就是 Can't find variable。2026-10-09 已下沉到 utils/ble-protocol.js，
// 与 MODE_TEXT / COMMANDS 同处，两边统一 require。详见那里的注释。
