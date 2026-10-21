// 首页 OTA 方法模块。方法体内的 this 指向 Page 实例。

const {
  LATEST_FIRMWARE_CACHE_MS,
  OTA_CMD,
  OTA_ELAPSED_TICK_MS,
  OTA_FALLBACK_LATEST_VERSION,
  OTA_REBOOT_WAIT_MS,
  OTA_RECONNECT_INTERVAL_MS,
  OTA_RECONNECT_MAX_MS,
  OTA_RESCAN_AFTER_FAILS,
  OTA_RESOLVE_SCAN_MS,
  OTA_TIMEOUT_MS,
  SERVICE_UUID
} = require('../utils/ble-protocol')
const {
  buildOtaViewState,
  createDeviceSession
} = require('../utils/device-session')

module.exports = {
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
    target.otaDisconnected = false
    // 记录升级前的固件版本，升级后重连读到新版本即可判定成功
    target.otaBaselineFwCode = target.fwVersionCode || 0
    // 新一轮升级重置扫描定位的"已用过"标记：上一轮用掉了，这一轮还得能用
    this._otaResolveTried = false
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
      if (target.otaDisconnected) {
        // 已经走到 88%（BLE 让给 Wi-Fi）就别再改文案，交给秒表和重连循环。
        this.addLog('设备已断 BLE，正在连 Wi‑Fi 下载固件')
      } else if (target.connected && target.ready) {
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
        `设备仍未上报新版本，已等待 ${Math.floor(OTA_TIMEOUT_MS / 1000)} 秒；重连仍在自动进行，也可点「扫描 PAPILLON」手动重连后确认版本`
      )
    }, OTA_TIMEOUT_MS)
  },

  /* 88% 阶段的自动重连（2026-09-16）：设备让出 BLE 后不会自己回来（小程序没有
   * 系统级重连），手机不主动 createBLEConnection 就永远读不到新版本号，进度条
   * 只能停在 88% 等 4 分钟超时。这里按固定间隔重试，直到连上 / 升级结束 / 超上限。
   * 重试用的是**已保存的 deviceId**：Android 是 MAC（重启后不变），iOS 是系统为
   * 该外设分配的 UUID（同一台手机保持稳定），都可以在不重新扫描的情况下直连。 */
  startOtaReconnect(deviceId) {
    this.stopOtaReconnect()
    const startedAt = Date.now()
    let failedAttempts = 0
    this._otaReconnectTimer = setInterval(() => {
      const target = this.sessions[deviceId]
      if (this._unloaded || !target || !target.otaBusy) {
        this.stopOtaReconnect()
        return
      }
      if (target.connected) {
        this.stopOtaReconnect()
        return
      }
      if (Date.now() - startedAt > OTA_RECONNECT_MAX_MS) {
        this.addLog('自动重连已超过上限，请手动扫描连接后核对固件版本')
        this.stopOtaReconnect()
        return
      }
      if (this._otaConnectInflight) {
        return
      }
      // 直连连着失败 N 次：多半不是"还没重启完"，而是**重启后 BLE 地址变了**
      // （设备侧开 RPA 时 iOS 的 UUID / Android 的 MAC 都会换），
      // 这时原 deviceId 已经指向一个不存在的设备，再试也没用 —— 转扫描定位。
      if (failedAttempts >= OTA_RESCAN_AFTER_FAILS && !this._otaResolveId && !this._otaResolveTried) {
        this.startOtaDiscoveryFallback(deviceId)
      }
      // 扫描定位进行中不再并发直连：发现过程本身占着射频，此时 createBLEConnection
      // 在 iOS 上大概率失败，还会和发现抢同一份回调，白耗一次 8s 超时。
      if (this._otaResolveId) {
        return
      }
      this._otaConnectInflight = true
      wx.createBLEConnection({
        deviceId,
        timeout: 8000,
        success: () => {
          this._otaConnectInflight = false
          this.stopOtaReconnect()
          this.finalizeConnectedSession(deviceId)
        },
        fail: () => {
          // 设备还没重启完 / 还在下载：静默重试，不写日志，避免刷屏
          this._otaConnectInflight = false
          failedAttempts += 1
        }
      })
    }, OTA_RECONNECT_INTERVAL_MS)
  },

  /* 直连失效时的兜底：开一次发现，按**名字**把那台正在升级的蝶找回来。
   * 命中后如果 deviceId 变了，就把 OTA 会话状态搬到新 id 上再连 ——
   * 否则新会话里没有 otaBaselineFwCode，parseFirmwareVersion 的版本比对
   * （OTA 成功的唯一判据）永远不会触发，等于白连一次。 */
  startOtaDiscoveryFallback(deviceId) {
    const session = this.sessions[deviceId]
    if (!session) {
      return
    }
    this._otaResolveId = deviceId
    this._otaResolveName = session.name || ''
    // 一次升级最多只走一轮扫描定位：扫描占射频、还会往会话列表里加行，
    // 反复来回扫没有收益 —— 地址真变了必然在某一轮命中，没变则直连迟早成功。
    this._otaResolveTried = true
    this.addLog('原设备标识连不上（可能重启后换址），开始扫描定位…')

    wx.offBluetoothDeviceFound()
    wx.onBluetoothDeviceFound(this.handleDeviceFound.bind(this))
    // OTA 定位扫描同样带 services 过滤，回报的必然是蝴蝶；这里显式置位，
    // 免得上一次首页兜底留下的「全量扫描」标记让 handleDeviceFound 二次过滤误杀。
    this._scanFiltered = true
    wx.startBluetoothDevicesDiscovery({
      allowDuplicatesKey: false,
      services: [SERVICE_UUID],
      fail: err => {
        this.addLog(`扫描定位失败：${(err && err.errMsg) || (err && err.errCode) || '未知'}`)
      }
    })

    this._otaResolveTimer && clearTimeout(this._otaResolveTimer)
    this._otaResolveTimer = setTimeout(() => {
      if (this._otaResolveId) {
        this.addLog('扫描定位未发现该设备，继续按原标识重试')
        this.stopOtaDiscovery()
      }
    }, OTA_RESOLVE_SCAN_MS)
  },

  stopOtaDiscovery() {
    if (this._otaResolveTimer) {
      clearTimeout(this._otaResolveTimer)
      this._otaResolveTimer = null
    }
    if (this._otaResolveId) {
      wx.stopBluetoothDevicesDiscovery()
    }
    this._otaResolveId = ''
    this._otaResolveName = ''
  },

  // 扫描命中：把 OTA 会话搬（或确认）到命中的 deviceId 上，再继续自动重连。
  resolveOtaReconnect(foundId) {
    const fromId = this._otaResolveId
    if (!fromId) {
      return
    }
    this.stopOtaDiscovery()

    const sessions = { ...this.sessions }
    const from = sessions[fromId]
    if (!from) {
      return
    }
    if (foundId !== fromId) {
      const to = sessions[foundId] || createDeviceSession({ deviceId: foundId, name: from.name })
      // 只搬 OTA 相关的字段：连上后要能接着判"版本换没换"、进度条要接着走。
      // （旧会话本轮末会被整条删掉，这里顺手把它清干净，避免删除前后有代码
      //   读到 still-otaBusy 的旧会话。）
      ;['otaBusy', 'otaState', 'otaProgress', 'otaProgressTitle', 'otaProgressDetail',
        'otaProgressFillClass', 'otaBaselineFwCode', 'otaBaselineVersion', 'otaDisconnected',
        'otaCapable'].forEach(key => {
        to[key] = from[key]
        if (key === 'otaBusy' || key === 'otaDisconnected') {
          from[key] = false
        }
      })
      sessions[foundId] = to
      // 旧标识整条删掉，不留 from 这一行：它连不上（已经失败 ≥5 次）、又和
      // 新标识是同一台物理设备，留着只会在扫描列表里多出一条永远离线的幽灵设备。
      // 顺带让旧 id 的秒表/重连循环自然失效（两者都以 sessions[id] 存在为前提）。
      delete sessions[fromId]
      this.addLog(`设备换址：${from.name} → 新标识，已接管升级进度`)
    }
    this.syncSessionsToView(sessions, foundId)
    this.startOtaElapsedTicker(foundId)
    this.startOtaReconnect(foundId)
  },

  stopOtaReconnect() {
    if (this._otaReconnectTimer) {
      clearInterval(this._otaReconnectTimer)
      this._otaReconnectTimer = null
    }
    this._otaConnectInflight = false
    this.stopOtaDiscovery()
  },

  /* 88% 停留期间的秒表：进度条不动时，至少让用户看到"还在等、等了多久"，
   * 而不是怀疑小程序死了。每次 OTA 阶段变化都会重启。 */
  startOtaElapsedTicker(deviceId) {
    this.stopOtaElapsedTicker()
    const startedAt = Date.now()
    this._otaElapsedTimer = setInterval(() => {
      const target = this.sessions[deviceId]
      if (this._unloaded || !target || !target.otaBusy) {
        this.stopOtaElapsedTicker()
        return
      }
      const seconds = Math.floor((Date.now() - startedAt) / 1000)
      this.markOtaProgress(
        deviceId,
        88,
        '升级进行中',
        target.otaDisconnected
          ? `设备已断 BLE ${seconds}s（Wi‑Fi 占用射频，属正常）· 正在下载与刷写，完成后自动重连`
          : `已等待 ${seconds}s · 正在下载与刷写`
      )
    }, OTA_ELAPSED_TICK_MS)
  },

  stopOtaElapsedTicker() {
    if (this._otaElapsedTimer) {
      clearInterval(this._otaElapsedTimer)
      this._otaElapsedTimer = null
    }
  },

  markOtaProgress(deviceId, percent, title, detail) {
    const sessions = { ...this.sessions }
    const target = sessions[deviceId]
    if (!target) {
      return
    }
    // 只增不减：阶段回退（例如 88% 之后 4s 定时器还想写 82）会让进度条倒退，
    // 用户看到的就是"卡住又回弹"。
    target.otaProgress = Math.max(target.otaProgress || 0, percent)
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
    target.otaDisconnected = false
    this._otaSuccessTimer && clearTimeout(this._otaSuccessTimer)
    this._otaSuccessTimer = null
    this._otaWaitTimer && clearTimeout(this._otaWaitTimer)
    this._otaWaitTimer = null
    this.stopOtaReconnect()
    this.stopOtaElapsedTicker()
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
    target.otaDisconnected = false
    this._otaWaitTimer && clearTimeout(this._otaWaitTimer)
    this._otaWaitTimer = null
    this._otaSuccessTimer && clearTimeout(this._otaSuccessTimer)
    this._otaSuccessTimer = null
    this.stopOtaReconnect()
    this.stopOtaElapsedTicker()
    this.addLog(message)
    this.syncSessionsToView(sessions, deviceId, {
      pendingCommand: '',
      lightSyncState: 'fail',
      lightSyncText: 'OTA 失败'
    })
    wx.showToast({ title: 'OTA 升级失败', icon: 'none', duration: 1500 })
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
  }
}
