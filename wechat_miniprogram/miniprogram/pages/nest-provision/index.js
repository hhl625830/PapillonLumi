// ============================================================================
// 终端配网页 —— papillon_nest（ESP32-S3 控制终端）
//
// 产品口径：小程序与终端的**唯一交集**就是这一页 —— 通过蓝牙把家里的 Wi-Fi 交给它。
// 灯效 / 音乐 / 温湿度全是电子蝴蝶（papillon_wing）的事，这里一概不做，所以
// 不读 20 字节蝴蝶状态包、不显示仪表、不触发 OTA、不比固件版本。
//
// 与 08 章那套蝴蝶配网的关键区别（**别把两套逻辑合并**）：
//   蝴蝶 = 投递：凭据交给固件存着，等 OTA 时自取 —— 永远没有「已联网」这个稳态；
//   终端 = 加网：凭据存 NVS + 立刻连 + 常驻在线 —— 所以这一页唯一的成功判据
//         就是「已联网」，指示灯也只有走到那一步才点亮（不是「收到凭据」）。
// 规格：papillon_nest/docs/phase4_ble_provisioning.md（§8 状态映射）
// ============================================================================

const {
  WIFI_CRED_MAX_LEN,
  canSubmitWifi,
  stringToUtf8Bytes,
  encodeWifiCredentials,
  chunkWifiCredentials
} = require('../../utils/wifi-cred')

// 终端服务（9f7d0010 段）与蝴蝶服务（9f7d0001 段）同家族、不重叠。
const NEST_PROV_SERVICE_UUID = '9f7d0010-3d5a-4f6b-9f8d-8b6f3a2c0001'
// 凭据写入：[总长]SSID\0PASSWORD（分片）—— 字节格式与蝴蝶逐字节相同
const NEST_PROV_CRED_UUID = '9f7d0011-3d5a-4f6b-9f8d-8b6f3a2c0001'
// 配网状态（notify + read）：[state][flags][rssi][reserved]
const NEST_PROV_STATUS_UUID = '9f7d0012-3d5a-4f6b-9f8d-8b6f3a2c0001'

const STATUS_LEN = 4
const BLE_TARGET_MTU = 247
const CONNECT_TIMEOUT_MS = 10000
// 单片之间的间隔。保守 50ms：固件端在 BLE 写回调里只做内存搬运，
// 落盘与联网都在 app 任务（nest_wifi_prov_poll），所以这里不需要更长的余量。
const WRITE_CHUNK_GAP_MS = 50
// 状态轮询周期（notify 的备份通道，与 index 页蝴蝶逻辑同策略）：
// 微信部分基础库/机型上首个 notify 通道会静默失效，4 字节的包用 read 兜底代价极低。
const STATUS_POLL_MS = 2000

// 终端 Wi-Fi 状态机（papillon_nest/main/nest_wifi.h: nest_wifi_state_t）
const STATE_DISABLED = 0
const STATE_IDLE = 1
const STATE_CONNECTING = 2
const STATE_CONNECTED = 3
const STATE_FAILED = 4

// 状态包 flags 字节（papillon_nest/main/nest_wifi_prov.c）
const FLAG_CRED_SAVED = 0x01 // bit0: NVS 里有一份可用凭据
const FLAG_BLOB_RECEIVED = 0x02 // bit1: 本次这一包凭据收全了
const FLAG_STORE_FAILED = 0x04 // bit2: NVS 写失败，没有发起连接

// 固件约定的「没有 RSSI」哨兵值（0x7F）
const RSSI_UNKNOWN = 0x7f

function parseStatusPacket(value) {
  if (!value) {
    return null
  }
  const view = new Uint8Array(value)
  if (view.byteLength < STATUS_LEN) {
    return null
  }
  const rssiRaw = view[2]
  return {
    state: view[0],
    flags: view[1],
    // int8：负数在 0x80~0xFF 区间，0x7F 是「未联网、没有 RSSI」
    rssi: rssiRaw === RSSI_UNKNOWN ? null : (rssiRaw > 127 ? rssiRaw - 256 : rssiRaw)
  }
}

// 状态 → 文案 / 色调。**唯一档位源**，视图与断言都吃这一个函数。
//
// 优先级刻意这么排（与规格 §8 的一张表等同，只把一处含糊定死）：
//   失败 > 已联网 > 连接中 > 其余。
// ⚠️ 「已收到凭据」（bit1）写在「连接中」之后：固件收到凭据后 app 任务会立刻
//    把状态推到 CONNECTING，所以 bit1 真正可读的窗口只在两次 poll 之间。
//    若把 bit1 排在前面，用户会一直看到「已收到凭据」而看不到「连接中」，
//    「它在试了」这个反馈就丢了。规格表里的「bit1 且 state≤2」按此收敛为 state=1。
function describeStatus(state, flags) {
  const storeFailed = (flags & FLAG_STORE_FAILED) !== 0
  const credSaved = (flags & FLAG_CRED_SAVED) !== 0
  const blobReceived = (flags & FLAG_BLOB_RECEIVED) !== 0

  if (state === STATE_FAILED) {
    return storeFailed
      ? { text: '凭据未能保存，网络不会被记住', tone: 'err' }
      : { text: '连接失败，请检查密码或信号', tone: 'err' }
  }
  if (state === STATE_CONNECTED) {
    return { text: '已联网', tone: 'ok' }
  }
  if (state === STATE_CONNECTING) {
    return { text: '连接中…', tone: 'idle' }
  }
  if (state === STATE_DISABLED) {
    return { text: '终端 Wi-Fi 未启用', tone: 'idle' }
  }
  if (blobReceived) {
    return { text: '已收到凭据', tone: 'idle' }
  }
  if (credSaved) {
    // 开机自连的路上、NVS 里有凭据但还没连上 —— 规格表未覆盖，这里补上，
    // 否则会显示成「未配置网络」，与事实相反。
    return { text: '已记住网络，等待连接', tone: 'idle' }
  }
  return { text: '未配置网络', tone: 'idle' }
}

function formatRssi(rssi) {
  if (rssi === null || rssi === undefined) {
    return ''
  }
  return `${rssi} dBm`
}

function normalizeUuid(uuid) {
  return (uuid || '').toLowerCase()
}

Page({
  data: {
    // 扫描 / 连接
    scanning: false,
    connecting: false,
    listing: false,
    connectId: '',
    connected: false,
    ready: false,
    devices: [],
    deviceName: '',
    // 手机侧表单
    ssidText: '',
    password: '',
    passwordVisible: false,
    canSubmit: false,
    // 状态行
    statusText: '未连接终端',
    statusTone: 'idle',
    rssiText: '',
    // 手机侧下发进度（与设备侧事实**并排**显示，别混成一个字段）
    deliverText: '',
    deliverState: 'idle',
    errorText: '',
    // 隐私协议未授权 → 换成「同意协议并扫描」按钮（弹窗必须在手势里申请）
    needPrivacyTap: false,
    // 扫描列表为空时的引导
    emptyHint: ''
  },

  onLoad() {
    this._unloaded = false
    // ⚠️ 全局 BLE 回调是**应用级**的，index 页也在用（它可能正连着蝴蝶）。
    //    所以这里只注册**自己的**具名监听、注销时也必须带上同一个引用
    //    （wx.off...（listener)），**绝不**调用不带参数的 off —— 那会把
    //    index 页的状态包回调一起摘掉，蝴蝶会「突然不再更新」。
    this._statusListener = this.handleBleValueChange.bind(this)
    this._connListener = this.handleConnectionStateChange.bind(this)
    this.checkPrivacyThenScan()
  },

  onUnload() {
    this._unloaded = true
    this.teardownConnection()
    // ⚠️ 不调 wx.closeBluetoothAdapter()：适配器是应用级的，index 页可能正连着
    //    一只蝴蝶，关掉会把它的连接一起拆了。这里只收拾自己的那一份。
    if (wx.offBLECharacteristicValueChange) {
      wx.offBLECharacteristicValueChange(this._statusListener)
    }
    if (wx.offBLEConnectionStateChange) {
      wx.offBLEConnectionStateChange(this._connListener)
    }
  },

  // 隐私授权：不需要授权就直接扫；需要授权时换成按钮（requirePrivacyAuthorize
  // 必须在用户手势里调用，写在 onLoad 里会被判「未经用户触发」）。
  checkPrivacyThenScan() {
    if (!wx.getPrivacySetting) {
      this.startScan()
      return
    }
    wx.getPrivacySetting({
      success: res => {
        if (res && res.needAuthorization) {
          this.setData({ needPrivacyTap: true })
          return
        }
        this.startScan()
      },
      // 低版本基础库没有隐私授权逻辑，直接放行
      fail: () => this.startScan()
    })
  },

  authorizeAndScan() {
    if (!wx.requirePrivacyAuthorize) {
      this.startScan()
      return
    }
    wx.requirePrivacyAuthorize({
      success: () => {
        this.setData({ needPrivacyTap: false })
        this.startScan()
      },
      fail: () => {
        this.setData({
          needPrivacyTap: true,
          errorText: '未同意隐私协议，无法使用蓝牙'
        })
      }
    })
  },

  // ---------------------------------------------------------------- 扫描

  startScan() {
    if (this.data.connected) {
      wx.showToast({ title: '请先断开当前终端', icon: 'none' })
      return
    }
    this.setData({
      scanning: true,
      connecting: false,
      listing: true,
      devices: [],
      emptyHint: '正在寻找附近的终端设备…',
      errorText: ''
    })

    wx.openBluetoothAdapter({
      success: () => this.scanDevices(),
      fail: err => {
        this.setData({
          scanning: false,
          emptyHint: '',
          errorText: `蓝牙初始化失败：${(err && err.errMsg) || (err && err.errCode) || '未知错误'}`
        })
      }
    })
  },

  scanDevices() {
    if (wx.offBluetoothDeviceFound) {
      wx.offBluetoothDeviceFound()
    }
    if (wx.onBluetoothDeviceFound) {
      wx.onBluetoothDeviceFound(this.handleDeviceFound.bind(this))
    }
    wx.startBluetoothDevicesDiscovery({
      allowDuplicatesKey: false,
      // 终端的 ADV 包里就是这一条完整的 128 位服务 UUID（名字在 scan response 里），
      // 所以连接前就能确定「这是终端」，不必先连上再问。
      services: [NEST_PROV_SERVICE_UUID],
      success: () => {
        this.setData({ scanning: true, emptyHint: '正在寻找附近的终端设备…' })
      },
      fail: err => {
        this.setData({
          scanning: false,
          emptyHint: '',
          errorText: `扫描失败：${(err && err.errMsg) || (err && err.errCode) || '未知错误'}`
        })
      }
    })
  },

  handleDeviceFound(res) {
    const found = (res && res.devices) || []
    const known = {}
    this.data.devices.forEach(item => {
      known[item.deviceId] = item
    })

    let changed = false
    found.forEach(device => {
      const uuids = (device.advertisServiceUUIDs || []).map(normalizeUuid)
      // **只看 UUID，不看名字**：名字给人看，UUID 给程序分流。
      // （反向的坑在 index 页修过 —— 那边按 `PAPILLON-` 前缀会把终端误收成蝴蝶。）
      if (!device.deviceId || uuids.indexOf(NEST_PROV_SERVICE_UUID) < 0) {
        return
      }
      const previous = known[device.deviceId]
      known[device.deviceId] = {
        deviceId: device.deviceId,
        // 名字来自 scan response，个别机型上会晚一拍才有，先占位再更新
        name: device.name || device.localName || (previous && previous.name) || 'PAPILLON NEST',
        rssi: device.RSSI || (previous && previous.rssi) || 0
      }
      changed = true
    })

    if (!changed) {
      return
    }

    const devices = Object.keys(known)
      .map(deviceId => known[deviceId])
      .sort((a, b) => b.rssi - a.rssi)
      .map(item => ({
        deviceId: item.deviceId,
        name: item.name,
        rssiText: formatRssi(item.rssi)
      }))

    this.setData({
      devices,
      emptyHint: devices.length ? '' : '正在寻找附近的终端设备…'
    })
  },

  closeList() {
    this.setData({ listing: false, emptyHint: '' })
  },

  // ---------------------------------------------------------------- 连接

  connectDevice(event) {
    const deviceId = event.currentTarget.dataset.deviceId
    if (!deviceId || this.data.connecting) {
      return
    }
    const item = this.data.devices.find(device => device.deviceId === deviceId)
    this._deviceId = deviceId
    this.setData({
      connecting: true,
      connectId: deviceId,
      deviceName: (item && item.name) || 'PAPILLON NEST',
      errorText: '',
      statusText: '正在连接终端…',
      statusTone: 'idle'
    })

    if (this.data.scanning && wx.stopBluetoothDevicesDiscovery) {
      wx.stopBluetoothDevicesDiscovery()
      this.setData({ scanning: false })
    }

    wx.createBLEConnection({
      deviceId,
      timeout: CONNECT_TIMEOUT_MS,
      success: () => {
        if (this._unloaded) {
          return
        }
        // MTU 协商：固件端 NimBLE 的 PREFERRED_MTU 已配 247，协商成功时凭据 1 片发完。
        // 必须在订阅 notify 之前发起；失败安静回退到默认 23（多几片而已，不影响功能）。
        if (typeof wx.setBLEMTU === 'function') {
          wx.setBLEMTU({
            deviceId,
            mtu: BLE_TARGET_MTU,
            fail: () => {}
          })
        }
        setTimeout(() => {
          this.discoverServices(deviceId)
        }, 500)
      },
      fail: err => {
        if (this._unloaded) {
          return
        }
        this._deviceId = ''
        this.setData({
          connecting: false,
          connectId: '',
          ready: false,
          connected: false,
          statusText: '未连接终端',
          statusTone: 'idle',
          errorText: `连接失败：${(err && err.errMsg) || (err && err.errCode) || '未知错误'}`
        })
      }
    })
  },

  discoverServices(deviceId) {
    wx.getBLEDeviceServices({
      deviceId,
      success: res => {
        if (this._unloaded) {
          return
        }
        const service = (res.services || []).find(
          item => normalizeUuid(item.uuid) === NEST_PROV_SERVICE_UUID
        )
        if (!service) {
          // 理论上不会发生 —— 扫描就是按这条 UUID 过滤的 —— 除非链路上被别的设备顶掉了
          this.failConnection('这台设备没有终端配网服务，请确认固件版本')
          return
        }
        this._serviceId = service.uuid
        this.discoverCharacteristics(deviceId, service.uuid)
      },
      fail: err => {
        this.failConnection(`服务发现失败：${(err && err.errMsg) || (err && err.errCode) || '未知错误'}`)
      }
    })
  },

  discoverCharacteristics(deviceId, serviceId) {
    wx.getBLEDeviceCharacteristics({
      deviceId,
      serviceId,
      success: res => {
        if (this._unloaded) {
          return
        }
        const list = res.characteristics || []
        const credChar = list.find(item => normalizeUuid(item.uuid) === NEST_PROV_CRED_UUID)
        const statusChar = list.find(item => normalizeUuid(item.uuid) === NEST_PROV_STATUS_UUID)
        if (!credChar || !statusChar) {
          this.failConnection('终端固件未提供配网特征，请升级终端固件')
          return
        }
        this._credCharId = credChar.uuid
        this._statusCharId = statusChar.uuid
        // 优先带响应写：凭据只有 1~3 片，性能差异可忽略，但逐片确认能精确定位失败片。
        const props = credChar.properties || {}
        this._credWriteType = props.writeNoResponse && !props.write ? 'writeNoResponse' : 'write'
        this.enableStatusNotify(deviceId, serviceId, statusChar.uuid)
      },
      fail: err => {
        this.failConnection(`特征发现失败：${(err && err.errMsg) || (err && err.errCode) || '未知错误'}`)
      }
    })
  },

  enableStatusNotify(deviceId, serviceId, characteristicId) {
    wx.notifyBLECharacteristicValueChange({
      deviceId,
      serviceId,
      characteristicId,
      state: true,
      success: () => {
        if (this._unloaded) {
          return
        }
        // 用**具名监听**注册（不带参数的 off 会摘掉 index 页的回调，见 onLoad 注释）
        wx.onBLECharacteristicValueChange(this._statusListener)
        wx.onBLEConnectionStateChange(this._connListener)
        this.setData({
          connecting: false,
          connectId: '',
          connected: true,
          ready: true,
          listing: false,
          emptyHint: '',
          statusText: '读取终端状态…',
          statusTone: 'idle'
        })
        // 订阅后先 read 一次：既强制 CCCD 写入确认（iOS 上连续订阅时第一个
        // notify 通道可能静默失效），也顺手拿到第一份状态。
        this.readStatus()
        this.startStatusPoll(deviceId, serviceId, characteristicId)
      },
      fail: err => {
        this.failConnection(`状态通知订阅失败：${(err && err.errMsg) || (err && err.errCode) || '未知错误'}`)
      }
    })
  },

  handleConnectionStateChange(res) {
    if (this._unloaded || !res || res.deviceId !== this._deviceId) {
      return
    }
    if (res.connected) {
      return
    }
    // 被动断开：只提示，不弹窗打断（用户可能只是走远了 / 终端休眠了）
    this.teardownConnection()
    this._deviceId = ''
    this.setData({
      connected: false,
      ready: false,
      connecting: false,
      connectId: '',
      deviceName: '',
      statusText: '未连接终端',
      statusTone: 'idle',
      rssiText: '',
      errorText: '与终端的蓝牙连接已断开'
    })
  },

  disconnect() {
    const deviceId = this._deviceId
    this.teardownConnection()
    this._deviceId = ''
    if (deviceId) {
      wx.closeBLEConnection({ deviceId, complete: () => {} })
    }
    this.setData({
      connected: false,
      ready: false,
      connecting: false,
      connectId: '',
      deviceName: '',
      statusText: '未连接终端',
      statusTone: 'idle',
      rssiText: '',
      deliverText: '',
      deliverState: 'idle',
      errorText: ''
    })
  },

  failConnection(message) {
    const deviceId = this._deviceId
    this.teardownConnection()
    this._deviceId = ''
    if (deviceId) {
      wx.closeBLEConnection({ deviceId, complete: () => {} })
    }
    this.setData({
      connected: false,
      ready: false,
      connecting: false,
      connectId: '',
      deviceName: '',
      statusText: '未连接终端',
      statusTone: 'idle',
      errorText: message
    })
  },

  // 清掉所有「属于本次连接」的定时器与监听。幂等。
  teardownConnection() {
    if (this._statusPollTimer) {
      clearInterval(this._statusPollTimer)
      this._statusPollTimer = null
    }
    if (this._statusListener && wx.offBLECharacteristicValueChange) {
      wx.offBLECharacteristicValueChange(this._statusListener)
    }
    if (this._connListener && wx.offBLEConnectionStateChange) {
      wx.offBLEConnectionStateChange(this._connListener)
    }
  },

  // ---------------------------------------------------------------- 状态

  startStatusPoll(deviceId, serviceId, characteristicId) {
    if (this._statusPollTimer) {
      clearInterval(this._statusPollTimer)
    }
    this._statusPollTimer = setInterval(() => {
      if (this._unloaded || !this.data.ready) {
        return
      }
      wx.readBLECharacteristicValue({
        deviceId,
        serviceId,
        characteristicId,
        success: res => {
          if (res && res.value && res.value.byteLength >= STATUS_LEN) {
            this.applyStatus(res.value)
          }
        },
        fail: () => {}
      })
    }, STATUS_POLL_MS)
  },

  readStatus() {
    if (!this._deviceId || !this._serviceId || !this._statusCharId) {
      return
    }
    wx.readBLECharacteristicValue({
      deviceId: this._deviceId,
      serviceId: this._serviceId,
      characteristicId: this._statusCharId,
      success: res => {
        if (res && res.value && res.value.byteLength >= STATUS_LEN) {
          this.applyStatus(res.value)
        }
      },
      fail: () => {}
    })
  },

  handleBleValueChange(res) {
    if (this._unloaded || !res || res.deviceId !== this._deviceId) {
      // 只认自己那台：index 页可能同时连着一只蝴蝶，它的状态包会走同一个全局回调
      return
    }
    if (normalizeUuid(res.characteristicId) !== normalizeUuid(this._statusCharId)) {
      return
    }
    this.applyStatus(res.value)
  },

  applyStatus(value) {
    const packet = parseStatusPacket(value)
    if (!packet) {
      return
    }
    const described = describeStatus(packet.state, packet.flags)
    this.setData({
      statusText: described.text,
      statusTone: described.tone,
      rssiText: packet.state === STATE_CONNECTED ? formatRssi(packet.rssi) : ''
    })
  },

  // ---------------------------------------------------------------- 凭据

  onSsidInput(event) {
    const ssidText = event.detail.value
    this.setData({
      ssidText,
      canSubmit: canSubmitWifi(ssidText, this.data.password)
    })
  },

  onPasswordInput(event) {
    const password = event.detail.value
    this.setData({
      password,
      canSubmit: canSubmitWifi(this.data.ssidText, password)
    })
  },

  togglePasswordView() {
    this.setData({ passwordVisible: !this.data.passwordVisible })
  },

  // 微信拿不到已连接 Wi-Fi 的密码，只能自动填 SSID。
  fillCurrentWifi() {
    if (!wx.getConnectedWifi) {
      wx.showToast({ title: '请手动填写 Wi-Fi 信息', icon: 'none', duration: 1200 })
      return
    }
    const fetchWifi = () => {
      wx.getConnectedWifi({
        success: res => {
          const ssid = (res && res.wifi && res.wifi.SSID) || (res && res.SSID) || ''
          if (!ssid) {
            wx.showToast({ title: '请手动填写 Wi-Fi 信息', icon: 'none', duration: 1200 })
            return
          }
          this.setData({
            ssidText: ssid,
            canSubmit: canSubmitWifi(ssid, this.data.password)
          })
          wx.showToast({ title: '已填入 SSID，请补全密码', icon: 'none', duration: 1500 })
        },
        fail: () => {
          wx.showToast({ title: '请手动填写 Wi-Fi 信息', icon: 'none', duration: 1200 })
        }
      })
    }
    // getConnectedWifi 使用前必须先初始化 Wi-Fi 模块，否则报 12000 not init
    if (wx.startWifi) {
      wx.startWifi({ success: fetchWifi, fail: fetchWifi })
    } else {
      fetchWifi()
    }
  },

  writeCredentials() {
    if (!this.data.ready || !this._deviceId) {
      return
    }
    const ssid = this.data.ssidText
    const password = this.data.password
    if (!canSubmitWifi(ssid, password)) {
      wx.showToast({ title: '请补全 Wi-Fi 名称和密码（至少 8 位）', icon: 'none', duration: 1500 })
      return
    }

    const buffer = encodeWifiCredentials(ssid, password)
    if (!buffer) {
      const usedBytes = stringToUtf8Bytes(ssid).length + 1 + stringToUtf8Bytes(password).length
      this.setData({
        errorText: `Wi-Fi 信息超长：${usedBytes} 字节，设备上限 ${WIFI_CRED_MAX_LEN} 字节（中文按 UTF-8 计 3 字节/字）`
      })
      return
    }

    const chunks = chunkWifiCredentials(buffer)
    this.setData({
      deliverState: 'syncing',
      deliverText: '正在下发 Wi-Fi 凭据',
      errorText: ''
    })
    this.writeCredChunks(chunks, 0)
  },

  writeCredChunks(chunks, index) {
    if (this._unloaded) {
      return
    }
    if (index >= chunks.length) {
      this.setData({
        deliverState: 'done',
        deliverText: '凭据已下发'
      })
      wx.showToast({ title: '凭据已下发', icon: 'success', duration: 1200 })
      // 设备侧会立刻开始连接并 notify；这里主动读一次，别让用户干等一个轮询周期
      setTimeout(() => this.readStatus(), 600)
      return
    }
    wx.writeBLECharacteristicValue({
      deviceId: this._deviceId,
      serviceId: this._serviceId,
      characteristicId: this._credCharId,
      value: chunks[index],
      writeType: this._credWriteType || 'write',
      success: () => {
        setTimeout(() => this.writeCredChunks(chunks, index + 1), WRITE_CHUNK_GAP_MS)
      },
      fail: err => {
        if (this._unloaded) {
          return
        }
        this.setData({
          deliverState: 'fail',
          deliverText: '凭据下发失败',
          errorText: `凭据写入失败：${(err && err.errMsg) || (err && err.errCode) || '未知错误'}`
        })
      }
    })
  }
})
