// ============================================================================
// 终端配网页 —— papillon_nest（ESP32-S3 控制终端）
//
// 产品口径：小程序与终端的交集是**两件事** —— 通过蓝牙把家里的 Wi-Fi 交给它，
// 以及触发终端自身的固件升级（OTA, 2026-10-25 加入）。
// 灯效 / 音乐 / 温湿度全是电子蝴蝶（papillon_wing）的事，这里一概不做，所以
// 不读 20 字节蝴蝶状态包、不显示仪表。
//
// ⚠️ 终端 OTA 与蝴蝶 OTA 是两套协议，别合并：
//     终端 = 0x04 START_WIFI_PULL + semver 版本号（mixins/page-nest-ota.js）
//     蝴蝶 = 0x19 START_OTA + 单调递增 version_code（mixins/page-ota.js）
//   两者共用 utils/ 下的解析，但触发帧、判新口径、状态包语义都不同。
//
// 与 08 章那套蝴蝶配网的关键区别（**别把两套逻辑合并**）：
//   蝴蝶 = 投递：凭据交给固件存着，等 OTA 时自取 —— 永远没有「已联网」这个稳态；
//   终端 = 加网：凭据存 NVS + 立刻连 + 常驻在线 —— 所以这一页唯一的成功判据
//         就是「已联网」，指示灯也只有走到那一步才点亮（不是「收到凭据」）。
// 规格：papillon_nest/docs/phase4_ble_provisioning.md（§8 状态映射）
// ============================================================================

const {
  WIFI_CRED_MAX_LEN,
  WIFI_SSID_MAX_BYTES,
  WIFI_PASSWORD_MAX_BYTES,
  canSubmitWifi,
  clampToUtf8Bytes,
  stringToUtf8Bytes,
  encodeWifiCredentials,
  chunkWifiCredentials
} = require('../../utils/wifi-cred')
const {
  privacyErrorText
} = require('../../utils/privacy')
// 终端 OTA（0x15/0x16）。协议解析全在 utils/nest-ota.js，这里只有连接层。
const nestOtaMixin = require('../../mixins/page-nest-ota')

// 终端服务（9f7d0010 段）与蝴蝶服务（9f7d0001 段）同家族、不重叠。
const NEST_PROV_SERVICE_UUID = '9f7d0010-3d5a-4f6b-9f8d-8b6f3a2c0001'
// 凭据写入：[总长]SSID\0PASSWORD（分片）—— 字节格式与蝴蝶逐字节相同
const NEST_PROV_CRED_UUID = '9f7d0011-3d5a-4f6b-9f8d-8b6f3a2c0001'
// 配网状态（notify + read）：[state][flags][rssi][reserved]
const NEST_PROV_STATUS_UUID = '9f7d0012-3d5a-4f6b-9f8d-8b6f3a2c0001'
// 固件控制（write + read + notify）：OTA 触发与状态包。**可选** —— 没有也能配网，
// 只是不提供升级入口（见 mixins/page-nest-ota.js）。
const NEST_PROV_FW_CTRL_UUID = '9f7d0015-3d5a-4f6b-9f8d-8b6f3a2c0001'
// 固件信息（read）：version|build_date|sha256。同样可选。
const NEST_PROV_FW_INFO_UUID = '9f7d0016-3d5a-4f6b-9f8d-8b6f3a2c0001'

const STATUS_LEN = 4
const BLE_TARGET_MTU = 247
const CONNECT_TIMEOUT_MS = 10000
// 建链前等「系统确认停止扫描」的时间上限。BLE 建链与设备发现不能并发（iOS 微信
// 下会直接失败），但微信基础库偶尔不回调 stop 的 success/fail，所以不能死等 ——
// 超时即照常建链。800ms 与蝴蝶链路 mixins/page-ble.js 取同一个值，不另立标准。
const CONNECT_SCAN_STOP_WAIT_MS = 800
// 一轮扫描的「认输」时间。要盖过两层兜底（3s 转全扫描 + 6 轮 ×1.2s 拉取 = 7.2s）
// 再留一倍余量，否则会在降级手段还没跑完时就把扫描判死。
const SCAN_GIVE_UP_MS = 15000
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

// 状态包第 4 字节：固件拒掉上一包凭据的原因（nest_wifi_prov.c 的 NEST_PROV_REJECT_*）。
// 这一字节原来恒为 0，固件后来用它区分「太长」和「格式错」——两者给用户的指引完全不同：
// 太长要改短，格式错要重发。不读它的话，两种都只显示「下发失败」。
const REJECT_NONE = 0
const REJECT_TOO_LONG = 1
const REJECT_MALFORMED = 2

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
    rssi: rssiRaw === RSSI_UNKNOWN ? null : (rssiRaw > 127 ? rssiRaw - 256 : rssiRaw),
    reject: view[3]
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
function describeStatus(state, flags, reject) {
  // 拒绝原因排在所有稳态**之前**：它是「刚才那一次下发」的直接结果，比任何稳态都
  // 更该被看见。否则用户盯着「未配置网络」，没法知道刚填的凭据为什么没生效 ——
  // 而固件在拒绝时不会把状态推到 FAILED，state 仍是旧值。
  if (reject === REJECT_TOO_LONG) {
    return { text: '名称或密码太长（按字节算：名称最多 32、密码最多 64）', tone: 'err' }
  }
  if (reject === REJECT_MALFORMED) {
    return { text: '凭据格式未被接受，请重新下发一次', tone: 'err' }
  }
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

// 广播包（advertisData）解析 —— 安卓兜底的**唯一**依靠。
//
// `advertisServiceUUIDs` 在 iOS 上稳定，在不少安卓机型上是空数组（系统不把
// ADV 里的 UUID 暴露给小程序），而只按它过滤的结果就是「列表永远为空」。
// 微信自己也建议用 advertisData 匹配，所以这里把原始 AD 结构解一遍。
//
// AD 结构 = [len][type][data…]，逐个跳过即可；UUID 一律**小端反序**存放，
// 必须反转后再拼，否则比出来的字符串永远对不上。
const AD_TYPE_UUID_16_PARTIAL = 0x02
const AD_TYPE_UUID_16 = 0x03
const AD_TYPE_UUID_32_PARTIAL = 0x04
const AD_TYPE_UUID_32 = 0x05
const AD_TYPE_UUID_128_PARTIAL = 0x06
const AD_TYPE_UUID_128 = 0x07

// 终端广播名形如 PAPILLON-NEST-A1B2C3；电子蝴蝶是 PAPILLON-A1B2C3（同名族、
// 不同中段），所以这里必须带 NEST —— 用 PAPILLON- 会把蝴蝶一起收进来。
const NEST_NAME_PREFIX = 'PAPILLON-NEST'

function bytesToHex(bytes) {
  let hex = ''
  for (let i = 0; i < bytes.length; i += 1) {
    const piece = (bytes[i] & 0xff).toString(16)
    hex += piece.length < 2 ? `0${piece}` : piece
  }
  return hex
}

function parseAdvertisedUuids(advertisData) {
  if (!advertisData) {
    return []
  }
  let bytes = null
  try {
    bytes = new Uint8Array(advertisData)
  } catch (err) {
    return []
  }
  const uuids = []
  let offset = 0
  while (offset + 2 <= bytes.length) {
    const len = bytes[offset]
    if (len === 0) {
      break
    }
    const type = bytes[offset + 1]
    const start = offset + 2
    const valueLen = len - 1
    if (valueLen < 0 || start + valueLen > bytes.length) {
      break
    }
    const value = bytes.slice(start, start + valueLen)
    if (
      type === AD_TYPE_UUID_16_PARTIAL || type === AD_TYPE_UUID_16 ||
      type === AD_TYPE_UUID_32_PARTIAL || type === AD_TYPE_UUID_32 ||
      type === AD_TYPE_UUID_128_PARTIAL || type === AD_TYPE_UUID_128
    ) {
      const hex = bytesToHex(Array.from(value).reverse())
      uuids.push(
        valueLen === 16
          ? `${hex.slice(0, 8)}-${hex.slice(8, 12)}-${hex.slice(12, 16)}-${hex.slice(16, 20)}-${hex.slice(20)}`
          : hex
      )
    }
    offset += len + 1
  }
  return uuids
}

// UUID 命中 **或** 名字命中，二者任一即收。
// 名字之所以能当判据：终端的名字里带 NEST 中段，是它自己写进 scan response 的。
function isNestDevice(device) {
  if (!device || !device.deviceId) {
    return false
  }
  const uuids = (device.advertisServiceUUIDs || [])
    .map(normalizeUuid)
    .concat(parseAdvertisedUuids(device.advertisData).map(normalizeUuid))
  if (uuids.indexOf(NEST_PROV_SERVICE_UUID) >= 0) {
    return true
  }
  const name = (device.name || device.localName || '').toUpperCase()
  return name.indexOf(NEST_NAME_PREFIX) === 0
}

Page(Object.assign({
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
    emptyHint: '',
    // 终端固件升级。capable 由读到 0x16 的版本号后置位 —— 没读到就不给升级入口，
    // 而不是摆一个点了必然失败的按钮。
    ota: {
      phase: 'idle',
      progress: 0,
      title: '',
      detail: '',
      deviceVersion: '',
      latestVersion: '',
      hasUpdate: false,
      checkFailed: false,
      busy: false,
      capable: false,
      canRetry: false
    }
  },

  onLoad() {
    this._unloaded = false
    // ⚠️ 全局 BLE 回调是**应用级**的，index 页也在用（它可能正连着蝴蝶）。
    //    所以这里只注册**自己的**具名监听、注销时也必须带上同一个引用
    //    （wx.off...（listener)），**绝不**调用不带参数的 off —— 那会把
    //    index 页的状态包回调一起摘掉，蝴蝶会「突然不再更新」。
    this._statusListener = this.handleBleValueChange.bind(this)
    this._connListener = this.handleConnectionStateChange.bind(this)
    // 设备发现回调同样必须固化引用：scanDevices() 每次重扫都是 off → on，
    // 若现场 bind 则 off 摘不掉旧的、on 又叠一个新的，重扫几轮后同一条广播
    // 会被 handleDeviceFound 处理 N 次（列表里同一台设备反复进）。
    this._deviceFoundListener = this.handleDeviceFound.bind(this)
    this.checkPrivacyThenScan()
  },

  onUnload() {
    this._unloaded = true
    // OTA 的超时/进度定时器持有 deviceId 闭包，必须随页面一起收掉
    this.stopNestOtaTimers()
    this.teardownConnection()
    this.stopScanTimers()
    // ⚠️ 不调 wx.closeBluetoothAdapter()：适配器是应用级的，index 页可能正连着
    //    一只蝴蝶，关掉会把它的连接一起拆了。这里只收拾自己的那一份。
    if (wx.offBLECharacteristicValueChange) {
      wx.offBLECharacteristicValueChange(this._statusListener)
    }
    if (wx.offBLEConnectionStateChange) {
      wx.offBLEConnectionStateChange(this._connListener)
    }
    if (wx.offBluetoothDeviceFound && this._deviceFoundListener) {
      wx.offBluetoothDeviceFound(this._deviceFoundListener)
    }
    // 离页必须真的放手，代价记在固件侧：Nest 的 s_client_connected 会一直为真，
    // 它据此不再对任何手机广播（固件审计 P1 §4 D-11 的同一条因果 —— 广播窗口
    // 只能靠用户手势重开），而连接名额只有 MAX_CONNECTIONS=4，返回首页后这一路
    // 还白占着。扫描同理：不 stop 的话系统扫描一直在跑，耗电且干扰首页发现。
    if (wx.stopBluetoothDevicesDiscovery) {
      wx.stopBluetoothDevicesDiscovery({ complete: () => {} })
    }
    if (this._deviceId) {
      wx.closeBLEConnection({ deviceId: this._deviceId, complete: () => {} })
      this._deviceId = ''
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
      fail: err => {
        this.setData({
          needPrivacyTap: true,
          errorText: privacyErrorText(err, 'bluetooth') || '未同意隐私协议，无法使用蓝牙'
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
      emptyHint: '正在扫描附近的终端设备…',
      errorText: ''
    })
    // 上一轮的兜底定时器必须先清：devices 已清空，旧的「全扫描」退化和拉取
    // 节奏会叠在新一轮上。
    this.stopScanTimers()
    // 扫不到必须有个终点。这一页「扫不到」是最常见的结果 —— 终端有凭据且已连网时
    // 根本不广播（nest_radio_coex.c:738 只返回 SHOW_STATUS），所以无限转圈等于
    // 什么都不说：用户分不清是终端没进配网态、手机蓝牙没开，还是设备坏了。
    this._scanGiveUpTimer = setTimeout(() => this.giveUpScanning(), SCAN_GIVE_UP_MS)

    wx.openBluetoothAdapter({
      success: () => this.scanDevices(),
      fail: err => {
        const hint = privacyErrorText(err, 'bluetooth')
        this.setData({
          scanning: false,
          emptyHint: '',
          errorText: hint
            ? `蓝牙初始化失败：${hint}`
            : `蓝牙初始化失败：${(err && (err.errMsg || err.errCode)) || '未知错误'}`
        })
      }
    })
  },

  scanDevices() {
    // ⚠️ 两条都不能写错，且错法相反：
    //   off 不带参数 → 把 index 页（mixins/page-ble.js 注册的发现回调）一起摘掉，
    //     回首页后蝴蝶「不再发现新设备」，且首页不会自动重挂，无法自恢复；
    //   on 传现场 bind 的新函数 → off 摘不掉旧监听，每次重扫叠一层。
    // 二者都用 onLoad 里固化好的同一个引用。
    if (wx.offBluetoothDeviceFound && this._deviceFoundListener) {
      wx.offBluetoothDeviceFound(this._deviceFoundListener)
    }
    if (wx.onBluetoothDeviceFound && this._deviceFoundListener) {
      wx.onBluetoothDeviceFound(this._deviceFoundListener)
    }
    // 终端的 ADV 包里就是这一条完整的 128 位服务 UUID（名字在 scan response 里），
    // 所以连接前就能确定「这是终端」，不必先连上再问。
    this.startDiscovery([NEST_PROV_SERVICE_UUID])
    this.pullDiscoveredDevices()

    // 第二层保险：个别安卓机型带着 services 过滤一条都不回（系统扫描过滤器对
    // 128 位 UUID 的实现不一致）。3 秒后仍一无所获，就改成全扫描 —— 过滤交给
    // isNestDevice()（解广播包 + 名字），功能完全等价，只是周围设备会多一些。
    if (this._fallbackTimer) {
      clearTimeout(this._fallbackTimer)
    }
    this._fallbackTimer = setTimeout(() => {
      this._fallbackTimer = null
      if (this._unloaded || !this.data.scanning || this.data.devices.length) {
        return
      }
      if (wx.stopBluetoothDevicesDiscovery) {
        wx.stopBluetoothDevicesDiscovery({ complete: () => {} })
      }
      this.setData({ emptyHint: '换一种方式再找一遍…' })
      this.startDiscovery(null)
    }, 3000)
  },

  startDiscovery(services) {
    const onSuccess = () => {
      this.setData({ scanning: true, emptyHint: '正在扫描附近的终端设备…' })
    }
    const onFail = err => {
      this.setData({
        scanning: false,
        emptyHint: '',
        errorText: `扫描失败：${(err && err.errMsg) || (err && err.errCode) || '未知错误'}`
      })
    }
    // 两个分支分开写：「不过滤」必须是不传 services 字段 —— 传空数组在
    // 部分基础库上会被当成「过滤所有」，一条设备都回不来。
    if (services && services.length) {
      wx.startBluetoothDevicesDiscovery({
        allowDuplicatesKey: false,
        services,
        success: onSuccess,
        fail: onFail
      })
    } else {
      wx.startBluetoothDevicesDiscovery({
        allowDuplicatesKey: false,
        success: onSuccess,
        fail: onFail
      })
    }
  },

  // 第三层保险：部分机型 onBluetoothDeviceFound 一次都不回调，但
  // getBluetoothDevices 里有货。扫描期间按固定节奏拉几次喂给同一个解析器。
  pullDiscoveredDevices() {
    if (this._pullTimer) {
      clearInterval(this._pullTimer)
    }
    let rounds = 0
    this._pullTimer = setInterval(() => {
      if (this._unloaded || !this.data.scanning) {
        return
      }
      wx.getBluetoothDevices({
        success: res => {
          if (res && res.devices && res.devices.length) {
            this.handleDeviceFound({ devices: res.devices })
          }
        },
        fail: () => {}
      })
      rounds += 1
      if (rounds >= 6) {
        clearInterval(this._pullTimer)
        this._pullTimer = null
      }
    }, 1200)
  },

  stopScanTimers() {
    if (this._pullTimer) {
      clearInterval(this._pullTimer)
      this._pullTimer = null
    }
    if (this._fallbackTimer) {
      clearTimeout(this._fallbackTimer)
      this._fallbackTimer = null
    }
    // 建链前那个「等 stop 回调」的兜底定时器也归这里管：离页/重扫时若不清，
    // 它会在 800ms 后对着一个已经不存在的页面发起连接。
    this.clearScanStopTimer()
    if (this._scanGiveUpTimer) {
      clearTimeout(this._scanGiveUpTimer)
      this._scanGiveUpTimer = null
    }
  },

  // 一轮扫描到点仍一无所获。不停在这里，用户面对的就是永远的「正在寻找…」，
  // 而这一页扫不到的**最常见**原因恰恰不在手机侧：终端已连过网时不进配网态、
  // 不广播（nest_radio_coex.c:738）。所以提示必须指向那一步，而不是泛泛说「重试」。
  giveUpScanning() {
    this._scanGiveUpTimer = null
    if (this._unloaded || !this.data.scanning || this.data.devices.length) {
      return
    }
    if (wx.stopBluetoothDevicesDiscovery) {
      wx.stopBluetoothDevicesDiscovery({ complete: () => {} })
    }
    this.setData({
      scanning: false,
      emptyHint: '没找到终端。请先在终端上点 Wi-Fi 图标进入配网（已连过网要先「忘记网络」），再点上面的「继续扫描」。'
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
      // UUID 优先，但**不能只认 UUID**：安卓不少机型给的
      // advertisServiceUUIDs 是空数组，只按它过滤的结果是列表永远为空。
      // isNestDevice() 额外解一遍原始广播包，并用 PAPILLON-NEST 名字兜底
      // （名字必须带 NEST 中段：蝴蝶是 PAPILLON-，会被误收）。
      if (!isNestDevice(device)) {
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
      emptyHint: devices.length ? '' : '正在扫描附近的终端设备…'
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

    this.stopScanTimers()

    const createConnection = () => {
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
    }

    // BLE 建链与设备发现不能并发 —— 扫描还在跑就建链，iOS 微信下连接直接失败。
    // 照 mixins/page-ble.js:319-373 的既有约定，三件事一起做：
    //   ① once 守卫：stop 的 success 与 800ms 超时兜底只有一个真正建链，不会双发；
    //   ② stop 的 fail **不建链**（环境确实不对，别硬连），且必须顺手取消超时兜底
    //      并置位 started —— 否则兜底会在 800ms 后绕过这个判断照样发连接，约定形同
    //      虚设（这个错在蝴蝶链路上犯过一次，见 page-ble.js:350-354 的注释）；
    //   ③ 800ms 内 success/fail 都不回调也建链：微信基础库偶尔不回调。
    if (this.data.scanning && wx.stopBluetoothDevicesDiscovery) {
      let started = false
      const startOnce = () => {
        if (started || this._unloaded) {
          return
        }
        started = true
        this.clearScanStopTimer()
        this.setData({ scanning: false })
        createConnection()
      }
      this._scanStopTimer = setTimeout(startOnce, CONNECT_SCAN_STOP_WAIT_MS)
      wx.stopBluetoothDevicesDiscovery({
        success: () => startOnce(),
        fail: err => {
          started = true
          this.clearScanStopTimer()
          if (this._unloaded) {
            return
          }
          this._deviceId = ''
          this.setData({
            scanning: false,
            connecting: false,
            connectId: '',
            ready: false,
            connected: false,
            statusText: '未连接终端',
            statusTone: 'idle',
            errorText: `停止扫描失败，无法连接：${(err && err.errMsg) || (err && err.errCode) || '未知错误'}`
          })
        }
      })
      return
    }

    createConnection()
  },

  clearScanStopTimer() {
    if (this._scanStopTimer) {
      clearTimeout(this._scanStopTimer)
      this._scanStopTimer = null
    }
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
        // OTA 特征是可选的：老固件没有照样能配网，只是不显示升级块。
        // 所以这里不 failConnection —— 缺 OTA 不是配网失败。
        const fwCtrlChar = list.find(item => normalizeUuid(item.uuid) === NEST_PROV_FW_CTRL_UUID)
        const fwInfoChar = list.find(item => normalizeUuid(item.uuid) === NEST_PROV_FW_INFO_UUID)
        this._fwCtrlCharId = fwCtrlChar ? fwCtrlChar.uuid : ''
        this._fwInfoCharId = fwInfoChar ? fwInfoChar.uuid : ''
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
        // OTA 特征是可选的，存在才订阅（内部会读一次 0x16 版本 + 拉云端版本）
        this.enableNestOtaNotify()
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
    // 升级过程中断开是**预期**（设备写完镜像会重启），不是失败。先让 OTA 状态机
    // 切到「等待重连」，再拆连接 —— 否则一次成功的升级会被记成失败。
    this.onNestOtaDisconnected()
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
    // OTA 状态包（0x15）与配网状态包（0x12）走同一个全局回调，按特征 UUID 分流。
    if (this._fwCtrlCharId &&
        normalizeUuid(res.characteristicId) === normalizeUuid(this._fwCtrlCharId)) {
      this.handleNestOtaNotify(res.value)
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
    const described = describeStatus(packet.state, packet.flags, packet.reject)
    this.setData({
      statusText: described.text,
      statusTone: described.tone,
      rssiText: packet.state === STATE_CONNECTED ? formatRssi(packet.rssi) : ''
    })
  },

  // ---------------------------------------------------------------- 凭据

  onSsidInput(event) {
    // 字节口径，不是字符口径：wxml 的 maxlength 数的是字符，而设备按 UTF-8 字节
    // 校验（32 字节，中文一个字 3 字节）。字符数合格也可能超限，让超限内容打进去
    // 的后果是设备拒掉**最后一片**，界面只显示「下发失败」，看不出是长度问题。
    // 所以这里按字节裁断（不切半个汉字），让超出的部分压根进不来。
    const clamped = clampToUtf8Bytes(event.detail.value, WIFI_SSID_MAX_BYTES)
    this.warnOnceOnClamp(clamped.truncated, '_ssidClamped',
      `网络名称最多 ${WIFI_SSID_MAX_BYTES} 字节`)
    const ssidText = clamped.text
    this.setData({
      ssidText,
      canSubmit: canSubmitWifi(ssidText, this.data.password)
    })
  },

  onPasswordInput(event) {
    const clamped = clampToUtf8Bytes(event.detail.value, WIFI_PASSWORD_MAX_BYTES)
    this.warnOnceOnClamp(clamped.truncated, '_passClamped',
      `密码最多 ${WIFI_PASSWORD_MAX_BYTES} 字节`)
    const password = clamped.text
    this.setData({
      password,
      canSubmit: canSubmitWifi(this.data.ssidText, password)
    })
  },

  // 裁断提示只弹一次：中文输入是逐字上屏的，被裁之后每打一个字都会再触一次，
  // 每次都 toast 会糊屏。字段回退到未超限状态时复位，下次再犯会重新提示。
  warnOnceOnClamp(truncated, flag, message) {
    if (truncated && !this[flag]) {
      this[flag] = true
      wx.showToast({ title: message, icon: 'none', duration: 1800 })
    } else if (!truncated) {
      this[flag] = false
    }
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
}, nestOtaMixin))
