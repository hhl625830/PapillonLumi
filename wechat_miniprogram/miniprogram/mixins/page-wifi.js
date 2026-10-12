// 首页 Wi-Fi 方法模块。方法体内的 this 指向 Page 实例。

const {
  WIFI_CRED_MAX_LEN,
  canSubmitWifi,
  chunkWifiCredentials,
  encodeWifiCredentials,
  stringToUtf8Bytes
} = require('../utils/wifi-cred')

module.exports = {
  onWifiSsidInput(event) {
    if (!this._wifiInput) {
      this._wifiInput = { ssid: '', password: '' }
    }
    this._wifiInput.ssid = event.detail.value
    this.setData({
      'wifi.ssid': this._wifiInput.ssid,
      'wifi.canSubmit': canSubmitWifi(this._wifiInput.ssid, this._wifiInput.password)
    })
  },

  onWifiPasswordInput(event) {
    if (!this._wifiInput) {
      this._wifiInput = { ssid: '', password: '', passwordVisible: false }
    }
    this._wifiInput.password = event.detail.value
    this.setData({
      'wifi.password': this._wifiInput.password,
      'wifi.canSubmit': canSubmitWifi(this._wifiInput.ssid, this._wifiInput.password)
    })
  },

  // 切换 Wi-Fi 密码输入框的明文/密文显示
  onWifiPasswordToggle() {
    const next = !this.data.wifi.passwordVisible
    this.setData({ 'wifi.passwordVisible': next })
    if (!this._wifiInput) {
      this._wifiInput = { ssid: '', password: '', passwordVisible: next }
    } else {
      this._wifiInput.passwordVisible = next
    }
  },

  fillCurrentWifi() {
    const fallback = () => {
      wx.showToast({ title: '请手动填写 Wi-Fi 信息', icon: 'none', duration: 1200 })
    }
    if (!wx.getConnectedWifi) {
      fallback()
      return
    }
    // 运行时必须先初始化 Wi-Fi 模块，否则 getConnectedWifi 报 12000 not init。
    // getConnectedWifi 不在 requiredPrivateInfos 中声明（该字段仅接受 8 个定位接口），
    // 它只需手机系统 GPS 开启（失败码 12006 gps not turned on），不依赖小程序定位 scope。
    // ⚠️ app.json 的 permission 里只声明 scope.userFuzzyLocation：本小程序全程用
    // getFuzzyLocation（精确位置在灯具/硬件类目批不下来）。若误声明 scope.userLocation，
    // 提审时平台会按「wx.getLocation 未配置且无权限」拦截——2026-10-10 踩过。
    const fetchWifi = () => {
      wx.getConnectedWifi({
        success: res => {
          const ssid = (res && res.wifi && res.wifi.SSID) || (res && res.SSID) || ''
          if (!ssid) {
            fallback()
            return
          }
          if (!this._wifiInput) {
            this._wifiInput = { ssid: '', password: '' }
          }
          this._wifiInput.ssid = ssid
          this.setData({
            'wifi.ssid': ssid,
            'wifi.canSubmit': canSubmitWifi(ssid, this._wifiInput.password)
          })
          this.addLog(`自动填入手机当前 Wi-Fi：${ssid}`)
          // 密码不会自动带入（微信拿不到），所以这里只提示已填 SSID
          wx.showToast({ title: '已填入 SSID，请补全密码', icon: 'none', duration: 1500 })
        },
        fail: err => {
          this.addLog(`获取当前 Wi-Fi 失败：${(err && err.errMsg) || (err && err.errCode) || '未知错误'}`)
          fallback()
        }
      })
    }
    if (wx.startWifi) {
      wx.startWifi({ success: fetchWifi, fail: fetchWifi })
    } else {
      fetchWifi()
    }
  },

  // ===== 08 · Wi-Fi 配置：只下发凭据，不触发升级（2026-09-13 与 OTA 解耦）=====
  // 固件在 OTA 任务里按 take_wifi_credentials()（本次 BLE 缓冲）|| load_credentials(NVS)
  // 取凭据，所以「先配网、再升级」两段式不需要任何固件改动：凭据会留在缓冲里，
  // 直到 0x19 触发升级时才被取走并写进 NVS。
  // 也因为没有进度可言（1~3 片，每片 50ms），这里不占用 ota 的进度通道，
  // 失败只落在 wifi.errorText + 日志，不污染 otaState。
  writeWifiCredentials() {
    const session = this.sessions[this.data.activeDeviceId]
    if (!session || !session.wifiCredCharacteristicId) {
      this.addLog('当前固件未提供 Wi-Fi 凭据特征，无法配置')
      wx.showToast({ title: '当前固件不支持配网', icon: 'none', duration: 1500 })
      return
    }
    const ssid = (this._wifiInput && this._wifiInput.ssid) || ''
    const password = (this._wifiInput && this._wifiInput.password) || ''
    if (!ssid || !password) {
      wx.showToast({ title: '请补全 Wi-Fi 名称和密码', icon: 'none', duration: 1200 })
      return
    }
    if (password.length < 8) {
      wx.showToast({ title: '密码至少 8 位', icon: 'none', duration: 1200 })
      return
    }

    const buffer = encodeWifiCredentials(ssid, password)
    if (!buffer) {
      const usedBytes = stringToUtf8Bytes(ssid).length + 1 + stringToUtf8Bytes(password).length
      this.addLog(`Wi-Fi 信息超长：${usedBytes} 字节，设备上限 ${WIFI_CRED_MAX_LEN} 字节（中文按 UTF-8 计 3 字节/字）`)
      wx.showToast({ title: 'Wi-Fi 信息过长', icon: 'none', duration: 1500 })
      return
    }

    const chunks = chunkWifiCredentials(buffer)
    const sessions = { ...this.sessions }
    const deviceId = session.deviceId
    const target = sessions[deviceId]
    target.wifiBusy = true
    target.wifiErrorText = ''
    // 2026-09-15：进度写进 wifi 自己的字段（显示在 08 配网状态行），
    // 不再借 06 的 lightSync 同步条 —— 那条是灯效/颜色/亮度的。
    target.wifiDeliverState = 'syncing'
    target.wifiDeliverText = '正在下发 Wi-Fi 凭据'
    this.syncSessionsToView(sessions, deviceId, {
      pendingCommand: 'wifi'
    })
    this.writeWifiCredChunks(deviceId, target, chunks)
  },

  writeWifiCredChunks(deviceId, session, chunks, index = 0) {
    if (index >= chunks.length) {
      const sessions = { ...this.sessions }
      const target = sessions[deviceId]
      if (target) {
        target.wifiBusy = false
        target.wifiDeliverState = 'done'
        target.wifiDeliverText = 'Wi-Fi 凭据已下发'
      }
      this.addLog('Wi-Fi 凭据已下发，等待设备回报')
      this.syncSessionsToView(sessions, deviceId, {
        pendingCommand: ''
      })
      wx.showToast({ title: '凭据已下发', icon: 'success', duration: 1200 })
      return
    }

    wx.writeBLECharacteristicValue({
      deviceId,
      serviceId: session.serviceId,
      characteristicId: session.wifiCredCharacteristicId,
      value: chunks[index],
      writeType: session.wifiCredWriteType || 'write',
      success: () => {
        setTimeout(() => {
          this.writeWifiCredChunks(deviceId, session, chunks, index + 1)
        }, 50)
      },
      fail: err => {
        const message = `凭据写入失败：${(err && err.errMsg) || (err && err.errCode) || '未知错误'}`
        const sessions = { ...this.sessions }
        const target = sessions[deviceId]
        if (target) {
          target.wifiBusy = false
          target.wifiErrorText = message
          target.wifiDeliverState = 'fail'
          target.wifiDeliverText = 'Wi-Fi 凭据下发失败'
        }
        this.addLog(message)
        this.syncSessionsToView(sessions, deviceId, {
          pendingCommand: ''
        })
        wx.showToast({ title: 'Wi-Fi 凭据下发失败', icon: 'none', duration: 1500 })
      }
    })
  }
}
