// 首页 BLE 方法模块。方法体内的 this 指向 Page 实例。

const {
  ACK_STATUS_TEXT,
  ACK_UUID,
  ALERT_LOG_COOLDOWN_MS,
  BLE_TARGET_MTU,
  COMMANDS,
  COMMAND_UUID,
  CONTROL_SCOPES,
  DEVICE_INFO_UUID,
  DEVICE_NAME,
  ENV_ALERT_FLAGS,
  FW_VERSION_UUID,
  MODE_BY_COMMAND,
  MODE_TEXT,
  MODE_TEXT_BY_COMMAND,
  NEST_PROV_SERVICE_UUID,
  OTA_CMD,
  OTA_FALLBACK_LATEST_VERSION,
  PARAM_COMMANDS,
  SERVICE_UUID,
  STATUS_FLAGS,
  STATUS_UUID,
  WIFI_CRED_UUID,
  WIFI_STATUS,
  bufferToHex,
  bytesToBuffer,
  describeProperties,
  normalizeUuid,
  parseAdvertisedUuids
} = require('../utils/ble-protocol')
const {
  bytesToHex,
  cloneColor
} = require('../utils/color')
const {
  buildOtaViewState,
  buildWifiStatusText,
  createDefaultFlags,
  createDefaultStatus,
  createDeviceSession,
  formatUptime,
  isValidSemver,
  resetSessionConnection,
  syncIdleText
} = require('../utils/device-session')
const {
  HUMIDITY_WARNING_PERCENT,
  TEMPERATURE_WARNING_C,
  alertStageText,
  boardLightItemText,
  boardLightSummaryText,
  environmentStateText,
  formatLed,
  gaugeMarkerStyle,
  gaugeStyle,
  humidityGaugePercent,
  humidityStateText,
  humidityStateTone,
  offsetTextFromX100,
  readingTierText,
  temperatureGaugePercent,
  temperatureStateText,
  temperatureStateTone
} = require('../utils/environment')
const {
  colorControlState
} = require('../utils/ui-control')
const {
  classifyPrivacyError,
  privacyErrorText
} = require('../utils/privacy')

// 扫描期间多久没再收到某台设备的广播，就判定它已离场（拔电、走远）。
// allowDuplicatesKey 打开后在场设备会持续刷新 lastSeenAt，这是唯一可靠的在场判据。
const SCAN_STALE_MS = 8000

module.exports = {
  // 蓝牙属于隐私接口：未同意隐私协议时 openBluetoothAdapter 会被平台直接拦掉
  // （errno 112 = 后台没声明「访问你的蓝牙」；103/104 = 用户拒绝/未同意）。
  //
  // ⚠️ 必须在这里**同步**调 requirePrivacyAuthorize：微信要求它在用户手势里调用，
  // 中间夹一次异步（比如先 getPrivacySetting 再判断再调）手势就丢了，会直接 fail。
  // 已同意的用户走这条路径是幂等的 —— 立即 success，不弹窗。
  ensurePrivacyAuthorized(callback) {
    const done = granted => {
      if (typeof callback === 'function') {
        callback(granted)
      }
    }

    if (typeof wx.requirePrivacyAuthorize !== 'function') {
      // 基础库 < 2.32.3 未集成隐私功能，也不会拦截隐私接口
      done(true)
      return
    }

    wx.requirePrivacyAuthorize({
      success: () => done(true),
      fail: err => {
        this.addLog(privacyErrorText(err, 'bluetooth') || '未同意隐私协议，无法使用蓝牙')
        done(false)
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
    this.setData({
      busy: true,
      // 扫描结果就地展开在按钮下方，不再需要滚到 DEVICE 章节去看列表
      scanListVisible: true,
      scanButtonText: '正在扫描…'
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

      // 定位挪到隐私通过之后：模糊定位同样是隐私接口，若与蓝牙在「未同意」状态下并发，
      // 官方弹窗只处理一次，第二个接口会被 103/104 直接拒掉 —— 表现就是
      // 「定位失败 + 蓝牙初始化失败」两条红字同时冒出来，看着像蓝牙坏了。
      // 不 await：定位失败/被拒都不该拖住扫描。坐标就绪后，蝴蝶连上时会用它取日出日落。
      this.resolveSunGeo(true)

      // 先关再开：adapter 可能停在「假活」态（系统蓝牙重启过、或上一次连接/断开
      // 留下半死实例）。这种状态下 openBluetoothAdapter 与 startBluetoothDevicesDiscovery
      // 都返回成功，却一条设备都收不到 —— 实测表现为「突然一台都扫不到，连 Mac、
      // 手表都不回」。close 是唯一可靠的复位手段。
      const openAdapter = () => wx.openBluetoothAdapter({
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
          // 隐私类错误翻成「谁该做什么」，其余原样展示（adapter 未开 / 超时等）
          const hint = privacyErrorText(err, 'bluetooth')
          this.addLog(hint ? `蓝牙初始化失败：${hint}` : `蓝牙初始化失败：${(err && (err.errMsg || err.errCode)) || '未知错误'}`)
          // 日志区在下方要滚动才看得到，故障态再给一次抬眼可及的提示
          if (hint) {
            wx.showToast({
              title: classifyPrivacyError(err && err.errMsg) === 'denied'
                ? '请同意隐私协议后重试'
                : '蓝牙权限未就绪，详见日志',
              icon: 'none',
              duration: 3000
            })
          }
        }
      })

      if (typeof wx.closeBluetoothAdapter === 'function') {
        // 这行也是「是否跑到最新包」的标记：日志里没有它就说明编译没生效
        this.addLog('重置蓝牙适配器')
        wx.closeBluetoothAdapter({ complete: openAdapter })
      } else {
        openAdapter()
      }
    })
  },

  // 清掉扫描兜底用的两个定时器。停止扫描 / 建链 / 页面卸载都要调，
  // 否则全量降级会在扫描已经结束后再起一次 discovery。
  clearScanTimers() {
    if (this._scanFallbackTimer) {
      clearTimeout(this._scanFallbackTimer)
      this._scanFallbackTimer = null
    }
    if (this._scanPullTimer) {
      clearInterval(this._scanPullTimer)
      this._scanPullTimer = null
    }
    if (this._scanGiveUpTimer) {
      clearTimeout(this._scanGiveUpTimer)
      this._scanGiveUpTimer = null
    }
    if (this._scanJanitorTimer) {
      clearInterval(this._scanJanitorTimer)
      this._scanJanitorTimer = null
    }
  },

  // 扫描环境自检：一次复测就能看清卡在哪一环 —— 平台 / 适配器是否可用 / 定位是否授权。
  // 只在每轮扫描首次 startDiscovery 成功时打一条，不刷屏。
  logScanDiagnostics() {
    if (this._scanDiagLogged) {
      return
    }
    this._scanDiagLogged = true

    let platform = '未知平台'
    try {
      platform = (wx.getSystemInfoSync() || {}).platform || '未知平台'
    } catch (err) {}

    const flush = adapterText => {
      if (typeof wx.getSetting !== 'function') {
        this.addLog(`扫描环境：${platform} · ${adapterText}`)
        return
      }
      wx.getSetting({
        success: res => {
          const auth = (res && res.authSetting) || {}
          const loc = auth['scope.userFuzzyLocation']
          const locText = loc === true ? '定位已授权' : (loc === false ? '定位被拒' : '定位未询问')
          this.addLog(`扫描环境：${platform} · ${adapterText} · ${locText}`)
        },
        fail: () => this.addLog(`扫描环境：${platform} · ${adapterText}`)
      })
    }

    if (typeof wx.getBluetoothAdapterState !== 'function') {
      flush('适配器状态未知')
      return
    }
    wx.getBluetoothAdapterState({
      success: res => {
        if (!res || !res.available) {
          flush('适配器不可用')
          return
        }
        flush(res.discovering ? '正在扫描' : '适配器可用但未扫描')
      },
      fail: () => flush('适配器状态读取失败')
    })
  },

  scanDevices() {
    wx.offBluetoothDeviceFound()
    wx.onBluetoothDeviceFound(this.handleDeviceFound.bind(this))

    this.clearScanTimers()
    this._scanDiagLogged = false
    this._scanMissLogged = false
    this._scanLiveFound = false
    this.startDiscovery([SERVICE_UUID])
    this.pullDiscoveredDevices()
    this.startScanJanitor()

    // 第二层保险：个别安卓机型带着 services 过滤一条都不回（系统扫描过滤器对
    // 128 位 UUID 的实现不一致）。3 秒后仍一无所获，改成全量扫描 —— 过滤交给
    // handleDeviceFound（服务 UUID 或名字命中），功能等价，只是周围设备会多一些。
    this._scanFallbackTimer = setTimeout(() => {
      this._scanFallbackTimer = null
      if (this._unloaded || !this.data.scanning || this.data.devices.length) {
        return
      }
      if (wx.stopBluetoothDevicesDiscovery) {
        wx.stopBluetoothDevicesDiscovery({ complete: () => {} })
      }
      this.addLog('未发现设备，改为全量扫描')
      this.startDiscovery(null)

      // 全量扫描也空 → 小程序侧三层全走过仍无货，基本可判定「空气中没有这只蝶」。
      // 给一条可执行的二分指引，别让用户继续在小程序里反复点。
      this._scanGiveUpTimer = setTimeout(() => {
        this._scanGiveUpTimer = null
        if (this._unloaded || !this.data.scanning || this.data.devices.length) {
          return
        }
        this.addLog('全量扫描仍无设备：请用手机系统蓝牙列表确认能否看到 PAPILLON')
      }, 6000)
    }, 3000)
  },

  // 两个分支分开写：「不过滤」必须是不传 services 字段 —— 传空数组在
  // 部分基础库上会被当成「过滤所有」，一条设备都回不来。
  startDiscovery(services) {
    // 全量扫描时 onBluetoothDeviceFound 不再只回蝴蝶，handleDeviceFound 必须自己判。
    this._scanFiltered = !!(services && services.length)
    const onSuccess = () => {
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
      this.logScanDiagnostics()
    }
    const onFail = err => {
      this.setData({
        busy: false,
        scanning: false,
        scanButtonText: '重新扫描'
      })
      this.addLog(`扫描失败：${(err && (err.errMsg || err.errCode)) || '未知错误'}`)
    }

    // allowDuplicatesKey 必须为 true：false 时同一台设备只回调一次，lastSeenAt
    // 再也不刷新，就没法判断它是否还在广播 —— 断电的蝴蝶会一直留在列表里。
    if (this._scanFiltered) {
      wx.startBluetoothDevicesDiscovery({
        allowDuplicatesKey: true,
        services,
        success: onSuccess,
        fail: onFail
      })
      return
    }
    wx.startBluetoothDevicesDiscovery({
      allowDuplicatesKey: true,
      success: onSuccess,
      fail: onFail
    })
  },

  // 在场巡检：每 2 秒摘掉「扫描期间超过 SCAN_STALE_MS 没再被广播」的会话。
  // 已连接/连接中的不动（它们本来就不广播）。
  startScanJanitor() {
    if (this._scanJanitorTimer) {
      clearInterval(this._scanJanitorTimer)
    }
    this._scanJanitorTimer = setInterval(() => {
      if (this._unloaded || !this.data.scanning) {
        return
      }
      const now = Date.now()
      const sessions = { ...this.sessions }
      let removed = false
      Object.keys(sessions).forEach(id => {
        const item = sessions[id]
        if (!item || item.connected || item.connecting || item.otaBusy) {
          return
        }
        if (now - (item.lastSeenAt || 0) > SCAN_STALE_MS) {
          delete sessions[id]
          removed = true
        }
      })
      if (removed) {
        this.syncSessionsToView(sessions, this.data.activeDeviceId)
      }
    }, 2000)
  },

  // 第三层保险：部分机型 onBluetoothDeviceFound 一次都不回调，但
  // getBluetoothDevices 里有货。扫描期间按固定节奏拉几次喂给同一个解析器。
  pullDiscoveredDevices() {
    let rounds = 0
    this._scanPullTimer = setInterval(() => {
      if (this._unloaded || !this.data.scanning) {
        return
      }
      rounds += 1
      if (rounds > 10) {
        this.clearScanTimers()
        return
      }
      // ⚠️ getBluetoothDevices 是**累积**列表：设备停止广播（断开、拔电）之后仍留在
      // 里面，且 allowDuplicatesKey=false 下不会再上报。把它当"在场"判据，就会把
      // 早已断开的蝴蝶每隔 1.2s 喂回来一次 —— 表现为「连过的那台一直挂在列表里」。
      // 所以只在**一次实时回调都没收到**时才用它兜底（真兜底场景：某些机型
      // onBluetoothDeviceFound 完全不回调）。
      if (this._scanLiveFound) {
        return
      }
      wx.getBluetoothDevices({
        success: res => {
          if (res && res.devices && res.devices.length) {
            this.handleDeviceFound({ devices: res.devices }, true)
          }
        },
        fail: () => {}
      })
    }, 1200)
  },

  // fromPull=true 表示数据来自 getBluetoothDevices 的累积缓存，不能当"此刻在场"。
  handleDeviceFound(res, fromPull) {
    if (!fromPull) {
      this._scanLiveFound = true
    }
    const foundDevices = res.devices || []
    const sessions = { ...this.sessions }
    const newDeviceNames = []
    // 命中蝴蝶服务 UUID 的设备（名字可能为空），用于区分「空气里没有蝶」与「蝶在但没名字」
    const hitDevices = []
    let firstNewDeviceId = ''
    let changed = false

    foundDevices.forEach(device => {
      const name = device.name || device.localName || ''
      // 部分机型不给 advertisServiceUUIDs，只给 AD 原始字节 —— 两块都看一遍。
      const serviceUuids = (device.advertisServiceUUIDs || [])
        .map(normalizeUuid)
        .concat(parseAdvertisedUuids(device.advertisData).map(normalizeUuid))

      if (serviceUuids.indexOf(SERVICE_UUID) >= 0) {
        hitDevices.push(`${name || '无名'} / ${(device.deviceId || '').slice(-6)}`)
      }
      // 终端(NEST)广播 PAPILLON-NEST-xxxxxx。startBluetoothDevicesDiscovery 已带
      // services:[SERVICE_UUID] 过滤，NEST 本就不会被回报；这里只做尽力排除。
      const isNest = serviceUuids.indexOf(NEST_PROV_SERVICE_UUID) >= 0 || name.toUpperCase().indexOf('PAPILLON-NEST') === 0

      // 本次扫描已按 SERVICE_UUID 过滤，onBluetoothDeviceFound 回报的设备必然广播了该服务。
      // iOS 下 advertisServiceUUIDs 与 name/localName 经常为空，若再据这些字段二次过滤，
      // 蝴蝶会被静默丢弃、列表永远为空（经典「扫得到却显示不出」）。故只要 deviceId 在、
      // 且非 NEST，就收进 session。
      if (isNest || !device.deviceId) {
        return
      }

      // ⚠️ 不再依赖平台过滤：实测 iOS 的 startBluetoothDevicesDiscovery({services})
      // 会连 Mac、手表、iPad 一起回传，安卓部分机型则相反（带过滤一条都不回）。
      // 所以两种模式下都自己认蝶 —— 服务 UUID 命中 **或** 名字以 PAPILLON 开头。
      // UUID 优先看 advertisData 解包，iOS 的 advertisServiceUUIDs 常为空。
      const isButterfly = serviceUuids.indexOf(SERVICE_UUID) >= 0 || name.toUpperCase().indexOf('PAPILLON') === 0
      if (!isButterfly) {
        return
      }

      // 能扫到 = 它此刻不在连接态（固件一旦被连上就停广播）。本地若还挂着同 ID /
      // 同名的 connected 会话，只能是断链事件没到留下的残影 —— 不清掉的话
      // startScan / connectDevice 都会被 data.connected 拦住，表现就是「点连接没反应」。
      Object.keys(sessions).forEach(sessionId => {
        const stale = sessions[sessionId]
        if (!stale || !stale.connected || stale.connecting) {
          return
        }
        if (sessionId === device.deviceId || (name && stale.name === name)) {
          delete sessions[sessionId]
        }
      })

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

    // OTA 扫描定位（page-ota.startOtaDiscoveryFallback）：升级中途设备重置换址后，
    // 按**名字**把它找回来。必须放在 changed 判空之前 —— 命中那台设备时若它的
    // deviceId 与旧的一致，就没有"新设备"可言，changed 为假会直接把命中丢掉。
    if (this._otaResolveId) {
      const hit = foundDevices.find(device => {
        if (!device.deviceId) {
          return false
        }
        if (device.deviceId === this._otaResolveId) {
          return true
        }
        const foundName = device.name || device.localName || ''
        return !!this._otaResolveName && foundName === this._otaResolveName
      })
      if (hit) {
        this.resolveOtaReconnect(hit.deviceId)
      }
    }

    // 诊断用原始数据（真机调试 Console 可见，不进日志区）：确认无名设备的广播包里
    // 到底有没有蝴蝶服务 UUID —— 这是「空气里没有蝶」与「蝶在但没名字」的唯一判据。
    if (typeof console !== 'undefined' && foundDevices.length) {
      console.log('[PAPILLON] deviceFound', JSON.stringify(foundDevices.map(device => ({
        n: device.name || '',
        ln: device.localName || '',
        id: (device.deviceId || '').slice(-6),
        u: device.advertisServiceUUIDs || [],
        pu: parseAdvertisedUuids(device.advertisData),
        ad: device.advertisData ? device.advertisData.byteLength : 0
      }))))
    }

    if (!changed) {
      return
    }

    if (hitDevices.length) {
      this.addLog(`命中蝴蝶广播：${hitDevices.join('、')}`)
    } else if (!this._scanMissLogged && foundDevices.length) {
      this._scanMissLogged = true
      this.addLog(`收到 ${foundDevices.length} 台设备，无一台是 PAPILLON`)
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

    const createConnection = () => {
      const startConnection = () => {
        wx.createBLEConnection({
          deviceId,
          timeout: 10000,
          success: () => {
            this.finalizeConnectedSession(deviceId, session.name)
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
      }

      // 半连接态（connected / connecting 却始终没 ready，例如上次订阅中断、或设备
      // 断电后断链事件没到）：旧链路还挂在系统里，再发 createBLEConnection 只会
      // 拿到「连接已存在」，表现就是点「连接」毫无反应。先断，再连。
      if (session.connected || session.connecting) {
        resetSessionConnection(session)
        if (typeof wx.closeBLEConnection === 'function') {
          wx.closeBLEConnection({
            deviceId,
            complete: () => startConnection()
          })
        } else {
          startConnection()
        }
        return
      }
      startConnection()
    }

    if (this.data.scanning) {
      this.clearScanTimers()
      // BLE 建链与设备发现不能并发；等待系统确认停止扫描，避免 iOS 微信下连接直接失败。
      // 2026-10-07：这条链路上任何一环不回调，连接就会永久停在 busy —— 连带九宫格
      // 整片 disabled（canControl 依赖 session.ready），现象正是「点了没反应」。
      // 所以三件事一起做：
      //   ① once 守卫：success 与超时兜底只会有一个真正建链，不会双发；
      //   ② fail 不再判死：stop 只是尽力而为，照旧建链（回到改动前的老行为）；
      //   ③ 800ms 无任何回调也建链：微信基础库偶尔不回调 success/fail。
      let started = false
      const startOnce = () => {
        if (started || this._unloaded) {
          return
        }
        started = true
        if (this._scanStopTimer) {
          clearTimeout(this._scanStopTimer)
          this._scanStopTimer = null
        }
        this.setData({ scanning: false })
        createConnection()
      }
      this._scanStopTimer = setTimeout(startOnce, 800)
      wx.stopBluetoothDevicesDiscovery({
        success: () => {
          startOnce()
        },
        fail: err => {
          // 停止扫描**失败** → 不建链。扫描还在跑就建链，两者并发在 iOS 微信下会
          // 直接失败；这是项目既有约定（scripts/verify-ble-connection.js 的
          // testStopFailureAbortsConnection：fail 时要清 busy、重置 connecting、留日志）。
          //
          // 2026-10-07 这里一度改成"fail 也建链"，理由是防止永久卡死 —— 那是个错判：
          // 卡死的原因是**回调不触发**，而不是回调失败。前者该由上面的 800ms 超时
          // 兜底接管，后者恰恰是"环境确实不对、别硬连"的信号。
          // ⚠️ fail 分支必须顺手取消超时兜底并置位 started，否则兜底会在 800ms 后
          //    绕过这个判断把连接照样发出去，约定形同虚设。
          started = true
          if (this._scanStopTimer) {
            clearTimeout(this._scanStopTimer)
            this._scanStopTimer = null
          }
          this.updateSession(deviceId, item => {
            resetSessionConnection(item)
          }, () => {
            this.setData({
              busy: false
            })
          })
          this.addLog(`停止扫描失败，无法连接：${err.errMsg || err.errCode}`)
        }
      })
      return
    }

    createConnection()
  },

  /* 连上之后的固定收尾：置位 → MTU 协商 → 发现服务 → 订阅 notify。
   * 手动连接（connectDevice）与 OTA 后的自动重连（startOtaReconnect）走同一条路 ——
   * 两条路各写一份必然漂，而自动重连漏掉 MTU/订阅会连上却读不到 FW_VERSION，
   * OTA 成功判定就永远等不到。
   * 参数 name 只在手动连接时传入（那时 session 可能刚创建），自动重连从 session 取。 */
  finalizeConnectedSession(deviceId, name) {
    const session = this.sessions[deviceId]
    const displayName = name || (session && session.name) || DEVICE_NAME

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
    this.addLog(`${displayName} 已连接`)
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
          // 2026-10-07：命令通道改为**优先带响应的写**。
          // 原先是「有 writeNoResponse 就用 writeNoResponse」，而 iOS 微信下无响应写
          // 的失败率明显高于带响应写，写失败还是静默的（ATT 层不报错给对端）。
          // 命令是低频且必须送达的操作，宁可多一次往返换「确认真发出去了」；
          // 万一 'write' 也失败，allowFallback 会再换回 writeNoResponse 试一次。
          // Wi-Fi 凭据分片（wifiCredWriteType）保持 noResponse 优先 —— 那里吞吐优先，
          // 且走的是自己的重试与校验链路，不共用这里的策略。
          item.commandWriteType = commandSupportsWrite
            ? 'write'
            : (commandSupportsNoResponse ? 'writeNoResponse' : 'write')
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
        // （命中缓存只读、未命中才本地计算）。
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
      // 2026-10-07：这里原先只 addLog 一句就 return —— 用户点了九宫格，界面上
      // 什么都不会发生（按钮不变灰、不弹提示、灯效文字不动），看上去就是「发送
      // 指令无响应」。而那条日志躺在 09 诊断折叠区里，真机上根本看不见。
      // 现在补一条 Toast + 一句可执行的下一步，让「没反应」变成「有原因」，
      // 同时把分诊要用的两个字段（activeDeviceId / ready）写进日志。
      const hint = this.data.connected ? '命令通道未就绪，请稍候重试' : '未连接蝴蝶，请先连接'
      this.addLog(`${hint}（activeDeviceId=${this.data.activeDeviceId || '空'} ready=${!!this.data.ready}）`)
      wx.showToast({ title: hint, icon: 'none', duration: 1800 })
      return
    }

    const mode = MODE_BY_COMMAND[commandName]
    const nextColor = commandName === 'full' ? { r: 255, g: 255, b: 255 } : null

    this.track('effect_apply', { command: commandName })

    // 2026-10-09：写入前把"通道四元组"打出来。
    // 固件串口收不到任何字节时，可能的断点只有三处：目标 session 不存在、
    // serviceId / commandCharacteristicId 为空（writeCommandToDevice 会在
    // 第一行就 return，连 wx.writeBLECharacteristicValue 都不会调，字节根本
    // 不出手机）、或者写属性与 writeType 不匹配。这一行把四个量一次摊平，
    // 不用逐个加日志试。
    const firstSession = this.sessions[targetIds[0]]
    this.addLog(`发送 ${commandName}｜目标 ${targetIds[0]}｜svc ${(firstSession && firstSession.serviceId) || '空'}｜cmd ${(firstSession && firstSession.commandCharacteristicId) || '空'}｜type ${(firstSession && firstSession.commandWriteType) || '空'}｜ready ${!!(firstSession && firstSession.ready)}`)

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
    // 2026-10-07：allowFallback 必带 —— 灯效命令是**唯一**没带它的写入入口
    // （page-light 的颜色 0x05 / 亮度 0x06 / 偏移 0x0a·0x0b 全都带了）。缺了它，
    // 一旦 session.commandWriteType 与设备当前可用的写属性不符（iOS 微信下
    // writeNoResponse 尤其容易失败），写一次失败就结束，设备收不到字节，而界面
    // 只淡淡显示「灯效同步失败」—— 表现为「九宫格点了没反应」。带上之后会按
    // write ⇄ writeNoResponse 自动换档重试一次。
    this.writeCommandToTargets(targetIds, command, MODE_TEXT_BY_COMMAND[commandName] || '发送命令', {
      allowFallback: true,
      // 2026-10-09：换档重试也失败后才走到这里（writeCommandToDevice 只在没有
      // fallback 可走时才调 onFail）。真机上"点了没反应"最难分的就是"小程序
      // 没发出去"和"设备收到没执行"，这里把错误码直接弹出来，一眼定性。
      onFail: err => {
        const code = err && typeof err.errCode !== 'undefined' ? err.errCode : (err && err.errMsg) || '未知'
        wx.showToast({ title: `发送失败 ${code}`, icon: 'none', duration: 2200 })
      },
      onComplete: result => {
        // 2026-10-07：写入结果落一条日志。九宫格「点了没反应」最难分诊的地方在于
        // 分不清「小程序没发出去」还是「设备收到了没执行」—— 这条把前者钉死，
        // 剩下的就是固件侧的事。成功时上面的 writeCommandToDevice 已记了字节与 writeType。
        this.addLog(`${MODE_TEXT_BY_COMMAND[commandName] || commandName} 写入结果：成功 ${result.success} / 失败 ${result.failed}`)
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

  requestStatus() {
    const targetIds = this.controlTargetIds()
    if (!targetIds.length) {
      this.addLog('设备还未准备好')
      return
    }
    // 与灯效命令同口径：失败时按 write ⇄ writeNoResponse 换档重试一次。
    this.writeCommandToTargets(targetIds, COMMANDS.requestStatus, '请求状态', { allowFallback: true })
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

  disconnectTargets(targetIds) {
    this.clearScanTimers()
    if (this.data.scanning) {
      wx.stopBluetoothDevicesDiscovery()
    }

    targetIds.forEach(deviceId => {
      wx.closeBLEConnection({ deviceId })
    })

    // 断开即摘掉会话：手动断开后不该继续在列表里挂着这台设备
    const sessions = { ...this.sessions }
    targetIds.forEach(deviceId => {
      delete sessions[deviceId]
    })

    this.syncSessionsToView(sessions, this.data.activeDeviceId, {
      busy: false,
      scanning: false,
      lightSyncState: 'idle',
      scanButtonText: '扫描 PAPILLON'
    })
  },

  handleAdapterStateChange(res) {
    if (!res.available) {
      // 关蓝牙前记下是否在扫描：手机蓝牙重启后，小程序手里的 adapter 实例已经
      // 失效 —— 再 openBluetoothAdapter 虽然返回成功，startBluetoothDevicesDiscovery
      // 也会 success，但**一条设备都不回**（实测：全量扫描 0 台，连 Mac、手表
      // 都扫不到）。必须 close 掉让下次 open 干净重建。
      this._scanInterrupted = !!(this.data.scanning || this.data.busy)
      this.clearScanTimers()
      if (typeof wx.closeBluetoothAdapter === 'function') {
        wx.closeBluetoothAdapter({ complete: () => {} })
      }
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
      return
    }

    // 蓝牙重新打开：接上中断前的那轮扫描
    if (!this._scanInterrupted) {
      return
    }
    this._scanInterrupted = false
    wx.openBluetoothAdapter({
      success: () => {
        this.addLog('手机蓝牙已恢复，重新扫描')
        this.scanDevices()
      },
      fail: err => {
        this.addLog(`蓝牙恢复失败：${(err && (err.errMsg || err.errCode)) || '未知'}`)
      }
    })
  },

  handleConnectionStateChange(res) {
    if (!this.sessions[res.deviceId]) {
      return
    }

    if (!res.connected) {
      const target = this.sessions[res.deviceId]
      if (target && target.otaBusy) {
        // 88% = 「BLE 已经让给 Wi‑Fi」，不是下载进度：设备侧没有任何百分比回报，
        // 手机只能等它重启后重连、再读 FW_VERSION 特征判断是否换版本。
        this.sessions[res.deviceId].otaDisconnected = true
        this.markOtaProgress(res.deviceId, 88, '升级进行中', '设备已断 BLE，正在连 Wi-Fi 升级')
        this.startOtaElapsedTicker(res.deviceId)
        this.startOtaReconnect(res.deviceId)
        return
      }
      // 断线即把这条会话整条摘掉（不是 reset）：蝴蝶断电/拔线后链路超时断开，
      // 若只 reset，列表里会一直挂着这台「上次连接的设备」，看起来像还连着。
      const droppedName = target ? target.name : ''
      const sessions = { ...this.sessions }
      delete sessions[res.deviceId]
      this.syncSessionsToView(sessions, this.data.activeDeviceId, {
        lightSyncState: 'idle'
      })
      this.addLog(`${droppedName || '设备'} 连接已断开`)
    }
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
  }
}
