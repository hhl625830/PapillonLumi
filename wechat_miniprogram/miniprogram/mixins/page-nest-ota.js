// mixins/page-nest-ota.js
//
// papillon_nest 终端 OTA —— UI / 连接层。方法体内的 this 指向 Page 实例。
//
// 分工：本模块只做「事件 → 相位」的搬运 —— 读版本号、写 0x04、收 notify、
// 断链后核对版本。协议解析 / 版本比较 / 错误归因一律调 utils/nest-ota.js，
// 那里有 node scripts/test-nest-ota.js 兜底，"1.2.10 < 1.2.9" 这类陷阱不必
// 在 UI 层再犯一次。
//
// 与蝴蝶 page-ota.js 的三点差异（别照抄）：
//   1) 触发帧是 0x04 START_WIFI_PULL（蝴蝶是 0x19）。设备自己去连 Wi-Fi 拉镜像，
//      小程序不发镜像数据，所以没有分片、没有进度推送线程要管。
//   2) 判新用 semver（蝴蝶用单调递增的 version_code）。
//   3) 升级成功后设备会重启 —— 断链是**预期**，不是故障。所以这里不做
//      "断链即失败"，而是记下升级前的版本号，等重连后读一次 0x16 比较：
//      版本号变了才算成功。这是唯一可靠的成功判据（进度可能停在 88% 不动）。
//
// 为什么不做自动重连扫描：页面已经有完整的扫描 / 连接状态机（startScan /
// connectDevice），再叠一套会两边抢 wx.onBluetoothDeviceFound。设备重启后
// 用户重新点一次连接即可，重连成功时 initNestOta() 会自然走到版本核对。

// UUID 从 ble-protocol 取，不在这里另写一份 —— 两处定义迟早漂移，
// 而漂移的症状是"订阅了却收不到包"，查起来极其费时。
const {
  NEST_PROV_FW_CTRL_UUID,
  NEST_PROV_FW_INFO_UUID
} = require('../utils/ble-protocol')

const {
  OTA_PHASE,
  OTA_WRITE_FAILURE,
  buildStartWifiPullCommand,
  describeOtaCtrlError,
  describeOtaPhase,
  describeOtaProgress,
  describeWriteFailure,
  isNewerVersion,
  isOtaTimedOut,
  parseFirmwareInfo,
  readOtaError
} = require('../utils/nest-ota')

const CLOUD_FUNCTION = 'getNestManifest'
// 云端版本号缓存 24h：一页里可能读好几次，没必要每次都打云函数。
const LATEST_CACHE_MS = 24 * 60 * 60 * 1000
const ELAPSED_TICK_MS = 1000

function normalizeUuid(uuid) {
  return String(uuid || '').toLowerCase()
}

module.exports = {
  /* ---- 连接就绪后调用一次：读设备版本 + 拉云端版本 ---- */

  initNestOta() {
    this.readNestFirmwareInfo()
    this.fetchNestLatestVersion()
  },

  /* 读 0x16：version|build_date|sha256。
   * 读不到不报错 —— 老固件可能没这个特征，此时只是不提供升级入口。 */
  readNestFirmwareInfo() {
    if (!this._deviceId || !this._serviceId || !this._fwInfoCharId) {
      return
    }
    wx.readBLECharacteristicValue({
      deviceId: this._deviceId,
      serviceId: this._serviceId,
      characteristicId: this._fwInfoCharId,
      success: res => {
        if (this._unloaded || !res || !res.value) {
          return
        }
        // ArrayBuffer -> UTF-8 字符串。微信的 value 是 ArrayBuffer，
        // 固件写的是 UTF-8（分隔符 '|' 及其两侧都是 ASCII/十六进制）。
        const text = arrayBufferToUtf8(res.value)
        const info = parseFirmwareInfo(text)
        if (!info) {
          // 畸形输入 parseFirmwareInfo 返回 null，绝不抛异常 —— 读不到版本
          // 只是降级，抛异常会把整条 BLE 连接打掉。
          return
        }
        const ota = Object.assign({}, this.data.ota, {
          capable: true,
          deviceVersion: info.version
        })
        // 升级中重连上来：版本号变了就是成功（见文件头）。
        if (this._otaBaselineVersion && info.version !== this._otaBaselineVersion) {
          const done = describeOtaPhase(OTA_PHASE.SUCCESS)
          Object.assign(ota, {
            phase: OTA_PHASE.SUCCESS,
            progress: done.progress,
            title: done.title,
            detail: done.detail,
            busy: false
          })
          this._otaBaselineVersion = ''
          this.stopNestOtaTimers()
        }
        this.setData({ ota })
        this.refreshNestOtaUpdateFlag()
      },
      fail: () => {}
    })
  },

  /* 云端最新版本：走 callFunction 而不是 wx.request —— 云开发域名不需要配
   * request 合法域名，也不用备案。
   * ⚠️ 失败不再静默吞掉：之前 fail: () => {} 让「真有更新」和「查不到」长得
   *    一模一样，用户完全分不清。现在把失败记进 ota.checkFailed，UI 上给一条
   *    「无法获取最新版本 · 重试」，点一下清缓存重查 —— 一眼区分「无更新」
   *    和「没查到」。 */
  fetchNestLatestVersion() {
    const now = Date.now()
    if (this._latestQueriedAt && now - this._latestQueriedAt < LATEST_CACHE_MS) {
      this.refreshNestOtaUpdateFlag()
      return
    }
    if (!wx.cloud) {
      this.setData({ ota: Object.assign({}, this.data.ota, { checkFailed: true }) })
      return
    }
    this._latestQueriedAt = now
    wx.cloud.callFunction({
      name: CLOUD_FUNCTION,
      data: { manifestOnly: true },
      success: res => {
        if (this._unloaded) {
          return
        }
        const result = (res && res.result) || {}
        if (result.errMsg || !result.version) {
          this.setData({ ota: Object.assign({}, this.data.ota, { checkFailed: true }) })
          return
        }
        this.setData({
          ota: Object.assign({}, this.data.ota, { latestVersion: result.version, checkFailed: false })
        })
        this.refreshNestOtaUpdateFlag()
      },
      fail: () => {
        this.setData({ ota: Object.assign({}, this.data.ota, { checkFailed: true }) })
      }
    })
  },

  /* checkFailed 时 UI 上的「重试」：清掉 24h 缓存时间戳再查一次。 */
  retryNestVersionCheck() {
    this._latestQueriedAt = 0
    this.fetchNestLatestVersion()
  },

  refreshNestOtaUpdateFlag() {
    const ota = this.data.ota || {}
    const hasUpdate = isNewerVersion(ota.latestVersion, ota.deviceVersion)
    if (hasUpdate === !!ota.hasUpdate) {
      return
    }
    this.setData({ ota: Object.assign({}, ota, { hasUpdate }) })
  },

  /* ---- 升级触发：写 0x15 = 0x04 ---- */

  startNestOta() {
    const ota = this.data.ota || {}
    if (!ota.capable || ota.busy || !this._fwCtrlCharId) {
      return
    }
    if (!this._deviceId || !this._serviceId) {
      return
    }

    // 记下升级前的版本：成功后设备重启，重连时靠它判定"确实换了镜像"。
    this._otaBaselineVersion = ota.deviceVersion || ''
    this._otaStartedAt = Date.now()

    const triggering = describeOtaPhase(OTA_PHASE.TRIGGERING)
    this.setData({
      ota: Object.assign({}, ota, {
        phase: OTA_PHASE.TRIGGERING,
        progress: triggering.progress,
        title: triggering.title,
        detail: triggering.detail,
        busy: true,
        errorText: ''
      })
    })

    const self = this
    // 0x15 是 WRITE（带应答，没有 WRITE_NO_RSP）：写成功 = 设备已在 ATT 层受理，
    // 这是唯一可靠的受理信号，所以相位直接用这个回调迁移，不要等断链。
    wx.writeBLECharacteristicValue({
      deviceId: this._deviceId,
      serviceId: this._serviceId,
      characteristicId: this._fwCtrlCharId,
      value: buildStartWifiPullCommand(),
      writeType: 'write',
      success: () => {
        if (self._unloaded) {
          return
        }
        const downloading = describeOtaPhase(OTA_PHASE.DOWNLOADING)
        self.setData({
          ota: Object.assign({}, self.data.ota, {
            phase: OTA_PHASE.DOWNLOADING,
            progress: downloading.progress,
            title: downloading.title,
            detail: downloading.detail
          })
        })
        self.startNestOtaTicker()
      },
      fail: () => {
        if (self._unloaded) {
          return
        }
        // 写被拒有三种成因（不在配网窗口 / 这版固件没编 manifest URL / 帧格式），
        // 微信只给自己的 errCode，看不出来。读一次 0x15 拿 error 字节归因。
        self.attributeNestOtaWriteFailure()
      }
    })
  },

  /* 写失败后读一次 0x15：err == 9 → 这版固件不支持；其余 → 多半不在配网状态。
   * 读本身失败 → 链路已经没了，按"设备已断开"处理。 */
  attributeNestOtaWriteFailure() {
    const self = this
    if (!this._deviceId || !this._serviceId || !this._fwCtrlCharId) {
      return
    }
    wx.readBLECharacteristicValue({
      deviceId: this._deviceId,
      serviceId: this._serviceId,
      characteristicId: this._fwCtrlCharId,
      success: res => {
        if (self._unloaded) {
          return
        }
        const errCode = readOtaError(res && res.value)
        self.applyNestOtaFailure(describeWriteFailure(errCode))
      },
      fail: () => {
        if (self._unloaded) {
          return
        }
        self.applyNestOtaFailure(describeWriteFailure(null))
      }
    })
  },

  applyNestOtaFailure(described) {
    const failed = describeOtaPhase(OTA_PHASE.FAILED)
    this.setData({
      ota: Object.assign({}, this.data.ota, {
        phase: OTA_PHASE.FAILED,
        progress: failed.progress,
        title: failed.title,
        detail: described.text,
        busy: false,
        // 只有 kind 明确的"不在配网/已断开"才值得让用户重试。
        canRetry: described.retryable
      })
    })
    this._otaBaselineVersion = ''
    this.stopNestOtaTimers()
  },

  /* ---- 0x15 notify ---- */

  handleNestOtaNotify(value) {
    const ota = this.data.ota || {}
    // 先判 error，再渲染进度：err != 0 表示这次升级已经定了性，
    // 此时 received/total 只是"下到多少断的"，不是进度。
    const err = readOtaError(value)
    if (err) {
      const described = describeOtaCtrlError(err)
      this.setData({
        ota: Object.assign({}, ota, {
          phase: OTA_PHASE.FAILED,
          progress: 0,
          title: describeOtaPhase(OTA_PHASE.FAILED).title,
          detail: described.text,
          busy: false,
          canRetry: described.retryable
        })
      })
      this._otaBaselineVersion = ''
      this.stopNestOtaTimers()
      return
    }
    if (ota.phase !== OTA_PHASE.DOWNLOADING) {
      return
    }
    // err == 0 的包不是"还没开始"的心跳，而是带着真进度（received/total）的
    // 进行中上报 —— 一次 2.8 MB 下载会来若干包，都要读。
    const progress = describeOtaProgress(value)
    if (!progress) {
      return
    }
    const next = Object.assign({}, ota)
    if (progress.kind === 'percent') {
      next.progress = progress.percent
      next.detail = `${formatBytes(progress.received)} / ${formatBytes(progress.total)}`
    } else if (progress.kind === 'unknown_size') {
      next.detail = `已下载 ${formatBytes(progress.received)}`
    } else {
      next.detail = '准备中…'
    }
    this.setData({ ota: next })
  },

  /* ---- 断链：升级中设备重启是预期，不是失败 ---- */

  onNestOtaDisconnected() {
    const ota = this.data.ota || {}
    if (ota.phase !== OTA_PHASE.DOWNLOADING && ota.phase !== OTA_PHASE.TRIGGERING) {
      return
    }
    const reconnecting = describeOtaPhase(OTA_PHASE.RECONNECTING)
    this.setData({
      ota: Object.assign({}, ota, {
        phase: OTA_PHASE.RECONNECTING,
        progress: reconnecting.progress,
        title: reconnecting.title,
        detail: '设备重启后请重新连接，连上后会自动核对版本号'
      })
    })
  },

  /* ---- 超时兜底 ---- */

  startNestOtaTicker() {
    this.stopNestOtaTimers()
    const self = this
    // 失败路径下设备不重启、BLE 保持连接，所以"等断开"永远等不到。
    // 计时必须从 0x04 写成功那刻起算。
    this._otaTicker = setInterval(() => {
      if (self._unloaded) {
        return
      }
      const ota = self.data.ota || {}
      if (ota.phase !== OTA_PHASE.DOWNLOADING && ota.phase !== OTA_PHASE.RECONNECTING) {
        self.stopNestOtaTimers()
        return
      }
      if (!isOtaTimedOut(self._otaStartedAt, Date.now())) {
        return
      }
      // 超时不判失败：重连可能还在路上，也可能设备确实还在下载。
      const timeout = describeOtaPhase(OTA_PHASE.TIMEOUT)
      self.setData({
        ota: Object.assign({}, ota, {
          phase: OTA_PHASE.TIMEOUT,
          progress: timeout.progress,
          title: timeout.title,
          detail: timeout.detail
        })
      })
      self.stopNestOtaTimers()
    }, ELAPSED_TICK_MS)
  },

  stopNestOtaTimers() {
    if (this._otaTicker) {
      clearInterval(this._otaTicker)
      this._otaTicker = null
    }
  },

  /* ---- 页面在特征发现后调用：订阅 0x15 notify ---- */

  enableNestOtaNotify() {
    if (!this._deviceId || !this._serviceId || !this._fwCtrlCharId) {
      return
    }
    const self = this
    wx.notifyBLECharacteristicValueChange({
      deviceId: this._deviceId,
      serviceId: this._serviceId,
      characteristicId: this._fwCtrlCharId,
      state: true,
      success: () => {
        if (self._unloaded) {
          return
        }
        // 订阅后先 read 一次：既确认 CCCD 写成功，也顺手拿到当前 error 字节。
        self.initNestOta()
      },
      fail: () => {}
    })
  }
}

/* ArrayBuffer -> UTF-8 字符串。
 * 小程序基础库没有直接的转换 API，用 FileSystemManager 读 ArrayBuffer 再转是
 * 唯一稳妥路径；这里固件写的全是 ASCII 范围内容，逐字节解码即可。 */
function arrayBufferToUtf8(buffer) {
  const bytes = new Uint8Array(buffer)
  let out = ''
  for (let i = 0; i < bytes.length; i++) {
    out += String.fromCharCode(bytes[i])
  }
  try {
    return decodeURIComponent(escape(out))
  } catch (e) {
    return out
  }
}

function formatBytes(n) {
  const value = Number(n) || 0
  if (value >= 1024 * 1024) {
    return (value / 1024 / 1024).toFixed(1) + ' MB'
  }
  if (value >= 1024) {
    return (value / 1024).toFixed(0) + ' KB'
  }
  return value + ' B'
}
