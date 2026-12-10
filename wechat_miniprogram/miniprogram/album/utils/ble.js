/**
 * ble.js — 相框绑定页的一次性 BLE 通道（页面级 session 工厂）。
 *
 * wx.* 的蓝牙 API 全是「成功/失败回调 + 全局事件」的形态，页面里直接用会把一个配网
 * 流程嵌五层回调，还会让「连接状态」散在四个地方。这里收敛成：
 *   - 一次性动作（开适配器、扫描、连接、读/写特征）→ Promise；
 *   - 持续事件（发现设备、状态通知、断链）→ 显式回调注册，页面在 onHide/onUnload 撤。
 *
 * 与相框固件的三条硬约束（见 firmware/components/app_ble/include/app_ble.h）：
 *   1. 凭据格式 `[总长 u8]SSID\0PASSWORD` **只由 utils/wifi-cred.js 编码**，本文件一行都不复刻；
 *      分片也走同一份 chunkWifiCredentials（首片 16 B = 1 total 头 + 15 B 内容，后续 15 B），
 *      与蝴蝶/Nest 逐字节同源。凭据分片刻意不用 connect() 里 MTU 协商出的 chunkSize——
 *      iOS 微信 setBLEMTU 必 fail，20 B 临界片会撞 GATT Prepare Write 队列（10008）。
 *   2. 写特征必须逐片串行 await，且 writeType:'write'（带响应）：并发写会乱序，而
 *      无响应写在 iOS 微信上是**静默失败**（API 报成功、字节不出手机、串口无 cred_write），
 *      比直接报错难查得多。只有设备「只」声明无响应写时才退 writeNoResponse。
 *   3. 写凭据前重发现一次特征表刷新 iOS 句柄缓存（INFO 补 NOTIFY 后句柄整体位移）；
 *      订阅 STATUS 在写之后（subscribeStatus 内部会 read 一次拿当前值，不漏 CRED_OK）。
 *
 * 生命周期：页面持有一个实例，close() 只撤监听 + 断连接，**不关适配器**（蝴蝶页踩过：
 * 关掉再开在 iOS 会进「open/discovery 都 success 但零设备」的假活态）。相框配对成功后
 * 固件 2s 自行重启并永久撤 BLE，这里也没有任何重连定时器。
 */
const {
  encodeWifiCredentials,
  canSubmitWifi,
  chunkWifiCredentials
} = require('../../utils/wifi-cred')
const {
  MAGIC: FRAG_MAGIC,
  ACK: FRAG_ACK,
  makeV2Chunks,
  bodyFromV1Payload,
  parseAck,
  appendBaseUrl
} = require('./ble-fragment')
const { getResolvedApiBase } = require('./constants')
const {
  ALBUM_SVC_UUID,
  ALBUM_INFO_UUID,
  ALBUM_CRED_UUID,
  ALBUM_BIND_UUID,
  ALBUM_NONCE_UUID,
  ALBUM_STATUS_UUID,
  ALBUM_PAIR_UUID,
  ALBUM_MTU,
  ALBUM_NAME_PREFIX,
  normalizeUuid,
  parseAdvertisedUuids
} = require('../../utils/ble-protocol')

/** 未协商成功时的保守包长：ATT 默认 MTU 23 - 3 字节头 */
const DEFAULT_CHUNK = 20
/** 连接超时：与架构常量 ALBUM_BLE.CONNECT_TIMEOUT_MS 同值，session 层自带以免反向依赖页面常量 */
const CONNECT_TIMEOUT_MS = 12000
/** 读 INFO 的等待窗口 */
const INFO_WAIT_MS = 3000
/** 分片间隔：iOS 微信连续无间隔写多片会 10008，与 nest-provision WRITE_CHUNK_GAP_MS 同值 */
/** v2 每片等 ACK 的上限。BLE notify 通常百毫秒级，700ms 足够区分「丢了」和「老固件不回」。 */
const ACK_TIMEOUT_MS = 700
/** 同一片最多重传次数（不含首片那次「是不是老固件」的探测重试）。 */
const ACK_RETRY_MAX = 3
const WRITE_CHUNK_GAP_MS = 50

/** 把 wx 回调式 API 包成 Promise；失败统一过 normalize() */
function call(fn, options) {
  return new Promise((resolve, reject) => {
    fn(
      Object.assign({}, options, {
        success: resolve,
        fail: (err) => reject(normalize(err))
      })
    )
  })
}

/**
 * 把 wx 的蓝牙错误码翻成可读原因。
 * 不做这层，用户在「没开蓝牙」和「没给权限」两种情况下看到的都是 10000，而解法完全不同。
 * 隐私类文案由页面侧再叠 utils/privacy.js 的 privacyErrorText() 覆盖。
 */
function normalize(err) {
  const code = err && err.errCode
  const map = {
    10000: '蓝牙未开启，请到系统设置里打开蓝牙',
    10001: '请允许小程序使用蓝牙',
    10002: '没有找到指定设备',
    10003: '连接失败，请靠近相框再试',
    10004: '没有找到指定服务，可能固件版本不匹配',
    10005: '没有找到指定特征值，可能固件版本不匹配',
    10006: '连接已断开',
    10007: '该特征值不支持此操作',
    10008: '系统异常，请重试',
    10009: '系统版本过低，不支持蓝牙',
    10012: '连接超时，请靠近相框再试',
    10013: '设备 ID 无效'
  }
  const e = new Error((err && (map[code] || err.errMsg)) || '蓝牙操作失败')
  e.errCode = code
  e.raw = err
  return e
}

/** 仅供超时提示使用 */
function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms))
}

/**
 * 从广播里认出「这是我们家的相框」。
 * 判据优先 128 位服务 UUID（名字可能被别的设备占用）；iOS 把 UUID 塞满 31 B 广播包、
 * 名字放扫描响应，所以 advertisServiceUUIDs 与 advertisData 两条路都要认。
 */
function parseDevice(dev) {
  const rawName = dev.name || dev.localName || ''
  const advUuids = parseAdvertisedUuids(dev.advertisData)
  const uuids = (dev.advertisServiceUUIDs || [])
    .concat(advUuids)
    .map(normalizeUuid)
  const target = normalizeUuid(ALBUM_SVC_UUID)
  const byUuid = uuids.indexOf(target) >= 0
  const byName = rawName.indexOf(ALBUM_NAME_PREFIX) === 0
  if (!byUuid && !byName) return null

  // iOS 有时只给 UUID 不给名字；一行空白用户没法判断该点哪个
  const name = rawName || '相框'
  return {
    deviceId: dev.deviceId,
    name,
    /** 列表里只显示 SN 末四位，太长会折行 */
    shortName: rawName.replace(ALBUM_NAME_PREFIX, '') || name,
    rssi: typeof dev.RSSI === 'number' ? dev.RSSI : -127
  }
}

/** RSSI 排序：信号强的在前；同信号按 deviceId 兜底，保证列表稳定 */
function sortDevices(list) {
  return list.slice().sort((a, b) => {
    return (b.rssi - a.rssi) || (a.deviceId < b.deviceId ? -1 : 1)
  })
}

function toBuffer(value) {
  if (!value) return new ArrayBuffer(0)
  // 真机坑：微信 iOS 的 value 是 ArrayBuffer，但不同 JS 上下文里 instanceof 会失效；
  // 开发者工具里给的是普通 number[]。两者都按 byteLength/length 判定，不靠 instanceof。
  if (value.byteLength !== undefined) {
    if (value instanceof ArrayBuffer) return value
    // TypedArray / DataView：取它背后的字节，不能整块 buffer（会有偏移）
    if (ArrayBuffer.isView && ArrayBuffer.isView(value)) {
      return value.buffer.slice(value.byteOffset, value.byteOffset + value.byteLength)
    }
    return new Uint8Array(value).buffer
  }
  if (typeof value.length === 'number') return new Uint8Array(value).buffer
  return new ArrayBuffer(0)
}

/**
 * 创建一个 BLE 会话。
 * 刻意不做模块级单例：单例跨页面泄漏监听（二次进绑定页会收到两份 onBluetoothDeviceFound，
 * 设备列表出现重复项），页面生命周期才是最自然的边界。
 */
function createSession() {
  let adapterReady = false
  let connectedId = ''
  let chunkSize = DEFAULT_CHUNK
  /**
   * discover() 时记下设备「实际返回」的 service/characteristic uuid 原值。
   * iOS 上微信要求后续 read/notify/write 的 serviceId/characteristicId 与发现阶段
   * 返回的 uuid 字符串逐字一致；写死常量（小写）在 iOS 会对不上大写返回值，
   * 表现为 discover 归一化比对通过、但读特征报 10005。Android 大小写不敏感故从未暴露。
   */
  let discoveredSvcId = ''
  let discoveredChr = {}
  /** @type {Function|null} 发现设备回调 */
  let foundCb = null
  /** @type {Function|null} 适配器状态回调（具名，必须可 off） */
  let adapterStateCb = null
  /** @type {Function|null} STATUS 通知回调 */
  let statusCb = null
  /** @type {Function|null} 断链回调 */
  let lostCb = null
  /** @type {{handler:Function, pending:Map}|null} v2 分片的 STATUS ACK 会话 */
  let ackSession = null
  /**
   * 扫描诊断计数。必须区分三件事，因为它们在界面上都表现为「空列表」，
   * 但排查方向相反：
   *   callbacks === 0  → 一个广播都没收到：适配器/系统权限/相框没通电
   *   devices > 0 且 matched === 0 → 收到广播但判据都不认：广播内容或 UUID 不匹配
   *   matched > 0 却仍空列表 → 页面层问题，不是 BLE 层
   */
  const scanStats = {
    callbacks: 0,
    devices: 0,
    matched: 0,
    /** 附近其他设备的名字样本，用来判断「是不是压根没到相框那一步」 */
    unknownNames: []
  }
  /** @type {Set<Function>} readInfo 的一次性 waiter，close() 时全撤 */
  const valueWaiters = new Set()

  const onFound = (res) => {
    if (!foundCb) return
    const list = (res && res.devices) || []
    scanStats.callbacks += 1
    for (let i = 0; i < list.length; i += 1) {
      scanStats.devices += 1
      const parsed = parseDevice(list[i])
      if (parsed) {
        scanStats.matched += 1
        foundCb(parsed)
      } else if (scanStats.unknownNames.length < 6) {
        // 留几个名字样本：真机上「附近一个设备都没有」和「有一堆设备但不是相框」
        // 是两种完全不同的故障，不记录就只能靠猜
        const n = (list[i] && (list[i].name || list[i].localName)) || ''
        if (n && scanStats.unknownNames.indexOf(n) < 0) scanStats.unknownNames.push(n)
      }
    }
  }

  const onConnectionLost = (res) => {
    // wx.onBLEConnectionStateChange 在「连上」和「断开」时都会回调，用 res.connected 区分。
    // 早期版本漏了这个判断：createBLEConnection 成功后系统推送 connected:true，被这里
    // 当成断链清空 connectedId → connect() 的 150ms 观察窗必然判「被顶掉」→ 3 次重连
    // 全部失败 → 抛 10006「连接失败」，表现为蓝牙连接永远连不上。
    // 蝴蝶/Nest 侧 page-ble.js 的 handleConnectionStateChange 一直有 if (!res.connected)，
    // album 移植时漏掉了这一句。
    if (res && res.connected) {
      console.info('[album-ble][diag] onConnectionStateChange connected=true（建连成功，忽略）',
        'deviceId=', res.deviceId, 'timestamp=', Date.now())
      return
    }
    console.info('[album-ble][diag] onConnectionLost connectedId=', connectedId || '空',
      'res.deviceId=', res && res.deviceId, 'timestamp=', Date.now())
    // 内部清连接状态：否则页面以为「还连着」，后续写特征全部报 10006
    if (connectedId && (!res || res.deviceId === connectedId)) {
      closeAckSession()
      connectedId = ''
      discoveredSvcId = ''
      discoveredChr = {}
      if (lostCb) lostCb(res)
    }
  }

  async function openAdapter() {
    if (adapterReady) return
    await call(wx.openBluetoothAdapter)
    adapterReady = true
    // 全部具名注册，close()/stopScan() 用同一个 handler 引用 off —— 无参 off 会清掉
    // 蝴蝶/Nest 页的监听，这是 page-ble.js 踩过并已记录的坑。
    wx.onBluetoothDeviceFound(onFound)
    wx.onBLEConnectionStateChange(onConnectionLost)
  }

  /** 开始搜索 */
  async function startScan(onFoundDevice, onError) {
    await openAdapter()
    foundCb = onFoundDevice
    scanStats.callbacks = 0
    scanStats.devices = 0
    scanStats.matched = 0
    scanStats.unknownNames.length = 0
    if (adapterStateCb) {
      wx.offBluetoothAdapterStateChange(adapterStateCb)
      adapterStateCb = null
    }
    if (typeof onError === 'function') {
      adapterStateCb = onError
      wx.onBluetoothAdapterStateChange(adapterStateCb)
    }
    // 上一次搜索没停干净时 startBluetoothDevicesDiscovery 会返回 already discovering
    await call(wx.stopBluetoothDevicesDiscovery).catch(() => {})
    /**
     * 刻意**不传 services**。
     * 原先传 [ALBUM_SVC_UUID] 想靠系统过滤降噪，但它是「全有或全无」的开关：
     *   - iOS 侧该过滤不生效，等于没传；
     *   - Android 侧对 128 位 UUID 走字符串/字节匹配，大小写或格式稍有差异
     *     （小程序常量是小写，系统回的是大写）就会把设备静默滤掉，
     *     onBluetoothDeviceFound 一次都不回调 —— 表现为「附近明明有相框却搜不到」，
     *     而且 parseDevice 里「UUID 或名字前缀」的双路兜底根本没机会执行。
     * parseDevice 的判据已经足够严格（复合 UUID 或「相册-」前缀），无需系统级预过滤。
     * 代价只是多几次回调，换来的是不漏设备。
     */
    await call(wx.startBluetoothDevicesDiscovery, {
      allowDuplicatesKey: true,
      interval: 0
    })
  }

  async function stopScan() {
    foundCb = null
    if (adapterStateCb) {
      wx.offBluetoothAdapterStateChange(adapterStateCb)
      adapterStateCb = null
    }
    await call(wx.stopBluetoothDevicesDiscovery).catch(() => {})
  }

  /**
   * 建立连接并协商 MTU，返回最终单片字节数。
   * setBLEMTU 失败不是连接失败：回退 20 B 多几片照样能写，不因它判整次连接挂掉。
   */
  async function connect(deviceId) {
    // iOS 系统蓝牙会把「小程序上一次的连接」保留成系统级连接（设置里显示"已连接"），
    // 微信再 createBLEConnection 会复用这条旧链路然后立刻被系统顶掉 → 10006。
    // 连接前无条件清一次残留，失败无所谓（本来就没连）。
    await call(wx.closeBLEConnection, { deviceId }).catch(() => {})
    connectedId = ''
    discoveredSvcId = ''
    discoveredChr = {}

    // iOS 系统层可能延迟释放旧连接：createBLEConnection 报成功但随即被系统顶掉（10006）。
    // 建立后短暂观察，若 onConnectionLost 清空了 connectedId 就重连，最多 3 次。
    let lastErr = null
    for (let attempt = 0; attempt < 3; attempt += 1) {
      try {
        await call(wx.createBLEConnection, { deviceId, timeout: CONNECT_TIMEOUT_MS })
        connectedId = deviceId
        await sleep(150)
        if (!connectedId) {
          console.warn('[album-ble][diag] 连接被系统顶掉，重连 attempt=', attempt)
          lastErr = normalize({ errCode: 10006 })
          continue
        }
        console.info('[album-ble][diag] connect OK attempt=', attempt)
        lastErr = null
        break
      } catch (err) {
        lastErr = err
        console.warn('[album-ble][diag] connect attempt=', attempt, '失败', err && err.errCode, err && err.message)
        await sleep(200)
      }
    }
    if (!connectedId) throw lastErr || normalize({ errCode: 10003 })
    try {
      const res = await call(wx.setBLEMTU, { deviceId, mtu: ALBUM_MTU })
      const mtu = (res && res.mtu) || ALBUM_MTU
      chunkSize = Math.max(DEFAULT_CHUNK, mtu - 3)
    } catch (err) {
      console.warn('[album-ble] MTU 协商失败，回退 20B 分片', err)
      chunkSize = DEFAULT_CHUNK
    }
    // 不在这里 sleep：真机 A/B 证明 connect 后等 350ms 会让 iOS 把连接等断（10006，discover 第一行即抛）。
    // 特征发现的等待放到 discover() 内部的重试里，连接保持活跃。
    return chunkSize
  }

  /** 确认服务与四个特征齐全，缺一抛 10004/10005，不等到写入时才报 */
  async function discover() {
    if (!connectedId) throw normalize({ errCode: 10006 })
    const svc = await call(wx.getBLEDeviceServices, { deviceId: connectedId })
    // 记住大小写原值：后续 wx.* 的 serviceId 必须逐字用它，不能用归一化后的常量
    const hitSvc = (svc.services || []).find((s) => {
      return normalizeUuid(s.uuid) === normalizeUuid(ALBUM_SVC_UUID)
    })
    console.info('[album-ble][diag] services=', JSON.stringify((svc.services || []).map((s) => s.uuid)),
      'hit=', hitSvc ? hitSvc.uuid : 'null')
    if (!hitSvc) throw normalize({ errCode: 10004 })
    discoveredSvcId = hitSvc.uuid

    // iOS 上特征发现是异步的：即使服务已返回，紧查特征仍可能是空数组。
    // 轮试 3 次（每次递增延时），并交替用「设备原值 / 小写常量」当 serviceId，覆盖 iOS 的大小写怪癖。
    // 任一次拿到 4 特征即通过；全空才判 10005。Android 第一次就命中，无额外代价。
    const need = [ALBUM_INFO_UUID, ALBUM_CRED_UUID, ALBUM_STATUS_UUID, ALBUM_PAIR_UUID]
    const svcIdVariants = [discoveredSvcId, ALBUM_SVC_UUID, discoveredSvcId]
    const delays = [0, 250, 600]
    let found = false
    for (let attempt = 0; attempt < svcIdVariants.length; attempt += 1) {
      if (attempt > 0) await sleep(delays[attempt])
      const chr = await call(wx.getBLEDeviceCharacteristics, {
        deviceId: connectedId,
        serviceId: svcIdVariants[attempt]
      })
      discoveredChr = {}
      ;(chr.characteristics || []).forEach((c) => {
        // 连 properties 一起记：写的时候要按设备「实际声明」的写能力选 writeType，
        // 盲猜 'write' 在只声明无响应写的固件上会直接 10008。
        discoveredChr[normalizeUuid(c.uuid)] = { uuid: c.uuid, props: c.properties || {} }
      })
      const allOK = need.every((n) => !!discoveredChr[normalizeUuid(n)])
      console.info('[album-ble][diag] chr attempt=' + attempt,
        'svcId=' + svcIdVariants[attempt],
        'count=' + (chr.characteristics || []).length,
        'allOK=' + allOK)
      if (allOK) { found = true; break }
    }
    if (!found) throw normalize({ errCode: 10005 })
  }

  /** 把特征常量换成设备发现阶段回报的原值；discover 前调用会抛 10006 */
  function charId(constant) {
    const rec = discoveredChr[normalizeUuid(constant)]
    if (!rec) throw normalize({ errCode: 10005 })
    return rec.uuid
  }

  /** 设备对该特征实际声明的写能力；未发现时返回空对象（调用方按默认处理） */
  function charProps(constant) {
    const rec = discoveredChr[normalizeUuid(constant)]
    return (rec && rec.props) || {}
  }

  /**
   * 写前重发现特征表，刷新 iOS 微信的 GATT 属性缓存。
   *
   * 真机根因（2026-12-05 二查）：固件曾给 INFO 特征补 NOTIFY，ATT 句柄整体位移；
   * iOS 微信在同一台设备上可能沿用上次缓存的句柄表，导致 write 按旧句柄落到
   * 错误属性、从机回 ATT_ERR_INVALID_VALUE_SIZE（微信译成 10008）。写凭据前用
   * 设备原值 serviceId 重取一次特征，把 uuid → 最新句柄的映射重新对齐。
   *
   * 只做尽力刷新：重发现失败或缺特征时**保留** discover 时的缓存继续写，不因此判
   * 整次写入失败 —— 句柄对齐是保险，writeType 才是 10008 主因。
   */
  async function refreshCharacteristics() {
    if (!connectedId || !discoveredSvcId) return
    try {
      const chr = await call(wx.getBLEDeviceCharacteristics, {
        deviceId: connectedId,
        serviceId: discoveredSvcId
      })
      const next = {}
      ;(chr.characteristics || []).forEach((c) => {
        next[normalizeUuid(c.uuid)] = { uuid: c.uuid, props: c.properties || {} }
      })
      const need = [ALBUM_INFO_UUID, ALBUM_CRED_UUID, ALBUM_STATUS_UUID, ALBUM_PAIR_UUID]
      const complete = need.every((n) => !!next[normalizeUuid(n)])
      if (complete) {
        discoveredChr = next
        console.info('[album-ble][diag] refreshCharacteristics OK count=', (chr.characteristics || []).length)
      } else {
        console.warn('[album-ble][diag] refreshCharacteristics 特征不全，沿用 discover 缓存')
      }
    } catch (err) {
      console.warn('[album-ble][diag] refreshCharacteristics 失败，沿用 discover 缓存', err && err.errCode)
    }
  }

  /**
   * v2 分片 ACK 会话。挂一个独立的 value-change 监听，不复用页面的 STATUS 订阅：
   * 页面可能在写凭据之后才订阅（写前订阅会多一次 CCCD 操作），而 ACK 必须在写之前就位。
   * 两条监听互不干扰 —— 微信允许同一特征注册多个 handler，ACK 帧由首字节 0xA5 区分。
   */
  function ensureAckSession() {
    if (ackSession) return ackSession
    const pending = new Map()
    const handler = (res) => {
      if (!res || normalizeUuid(res.characteristicId) !== normalizeUuid(ALBUM_STATUS_UUID)) return
      if (res.deviceId !== connectedId) return
      const ack = parseAck(new Uint8Array(toBuffer(res.value)))
      if (!ack) return
      let key = ack.seq
      let waiter = pending.get(key)
      if (!waiter && ack.code === FRAG_ACK.OUT_OF_ORDER) {
        // 真机语义坑（2026-12-10 行为测试抓到）：固件 OUT_OF_ORDER 帧里的 seq 是
        // **它期望收到的下一片**，不是「这一片被确认了」。按 ack.seq 查 pending 必然
        // 落空（期望片 ≠ 当前在等的那片），ACK 被当成无关帧丢掉，只能白等 700ms 超时，
        // OUT_OF_ORDER 的回退提示等于没生效。写片严格串行，pending 至多一个 waiter，
        // 直接唤醒它，让 writeReliable 拿 ack.seq 立刻回退重传。
        const first = pending.entries().next()
        if (!first.done) {
          key = first.value[0]
          waiter = first.value[1]
        }
      }
      if (!waiter) return
      pending.delete(key)
      clearTimeout(waiter.timer)
      waiter.resolve(ack)
    }
    wx.onBLECharacteristicValueChange(handler)
    ackSession = { handler, pending }
    return ackSession
  }

  function closeAckSession() {
    if (!ackSession) return
    const session = ackSession
    ackSession = null
    wx.offBLECharacteristicValueChange(session.handler)
    session.pending.forEach((waiter) => {
      clearTimeout(waiter.timer)
      waiter.reject(new Error('BLE 会话已结束'))
    })
    session.pending.clear()
  }

  /** 先挂 waiter 再写：ACK 可能赶在 writeBLECharacteristicValue 的 success 回调前到达。 */
  function waitAck(seq) {
    const session = ensureAckSession()
    return new Promise((resolve, reject) => {
      const waiter = { resolve, reject, timer: null }
      waiter.timer = setTimeout(() => {
        if (session.pending.get(seq) !== waiter) return
        session.pending.delete(seq)
        const err = new Error('分片 ACK 超时 seq=' + seq)
        err.isAckTimeout = true
        err.seq = seq
        reject(err)
      }, ACK_TIMEOUT_MS)
      session.pending.set(seq, waiter)
    })
  }

  /**
   * 等某个特征的一次通知/读回；超时抛错，绝不 resolve undefined。
   *
   * 真机坑（2026-12-04，INFO len=0）：微信在 readBLECharacteristicValue 时会先推一个
   * characteristicId 匹配、但 value 为空的 change 事件。原来第一次匹配就 resolve，
   * 空帧直接变成「INFO 为空」，真值随后到达也没人接。现在空值一律跳过，继续等下一帧；
   * 同时暴露 feed() 给 read 的 success 回调——部分微信版本把数据直接放在 success 里，
   * 根本不走 change 事件（见同项目 page-ble.js 的读 CCCD 兼容处理）。
   */
  function waitValue(characteristicId, timeoutMs) {
    let feed = null
    const promise = new Promise((resolve, reject) => {
      const target = normalizeUuid(characteristicId)
      let settled = false

      const finish = (buffer) => {
        if (settled || !buffer || !buffer.byteLength) return
        settled = true
        valueWaiters.delete(handler)
        wx.offBLECharacteristicValueChange(handler)
        clearTimeout(timer)
        resolve(buffer)
      }

      const handler = (res) => {
        if (settled) return
        if (!res || normalizeUuid(res.characteristicId) !== target) return
        if (res.deviceId !== connectedId) return
        const buffer = toBuffer(res.value)
        console.info('[album-ble][diag] value-change', target, 'len=', buffer.byteLength)
        finish(buffer) // 空值不 settle，继续等真值
      }

      const timer = setTimeout(() => {
        if (settled) return
        settled = true
        valueWaiters.delete(handler)
        wx.offBLECharacteristicValueChange(handler)
        reject(new Error('相框没有响应，请靠近一点再试'))
      }, timeoutMs)

      feed = (value) => finish(toBuffer(value))
      valueWaiters.add(handler)
      wx.onBLECharacteristicValueChange(handler)
    })
    promise.feed = (value) => { if (feed) feed(value) }
    return promise
  }

  /**
   * 读 INFO：先挂 waiter 再发 read。
   * 反过来做，固件可能在 read 的 success 回调之前就回了值，监听还没挂上，
   * 那一帧永久丢失 —— 表现为「读了但没数据，3 秒后超时」，设备侧日志全正常。
   */
  async function readInfo() {
    // 顺序是硬约束：先挂 waiter → 再订阅 notify → 最后 read。
    // 固件在「订阅瞬间」和「read 回调」两处都会推 INFO；waiter 晚挂，第一帧必丢。
    const waiter = waitValue(ALBUM_INFO_UUID, INFO_WAIT_MS)
    // 订阅失败不致命——read 回调里的直出值仍可能到达，交给 waiter 统一超时。
    await call(wx.notifyBLECharacteristicValueChange, {
      deviceId: connectedId,
      serviceId: discoveredSvcId,
      characteristicId: charId(ALBUM_INFO_UUID),
      state: true
    }).catch(() => {})
    // read 自身失败不额外抛：交给 waiter 统一超时，避免同一次失败产生两条错误路径。
    // success 里的 res.value 也喂给 waiter：部分微信版本在这里直出数据。
    const res = await call(wx.readBLECharacteristicValue, {
      deviceId: connectedId,
      serviceId: discoveredSvcId,
      characteristicId: charId(ALBUM_INFO_UUID)
    }).catch(() => null)
    if (res && res.value) waiter.feed(res.value)
    return waiter
  }

  /**
   * 读绑定 nonce（16B ASCII hex，独立特征 0026）。
   * 老固件没有这个特征 → 返回空串，调用方走 6 位码降级，不打断配网。
   * 不从 INFO 读：INFO 含 sn 后 45B，追加 nonce 到 67B 会超微信单帧被截断。
   */
  async function readNonce() {
    if (!connectedId || !discoveredSvcId) return ''
    await refreshCharacteristics().catch(() => {})
    let cid
    try {
      cid = charId(ALBUM_NONCE_UUID)
    } catch (err) {
      console.info('[album-ble][diag] nonce 特征不存在（老固件），走 6 位码降级')
      return ''
    }
    const waiter = waitValue(ALBUM_NONCE_UUID, INFO_WAIT_MS)
    const res = await call(wx.readBLECharacteristicValue, {
      deviceId: connectedId,
      serviceId: discoveredSvcId,
      characteristicId: cid
    }).catch(() => null)
    if (res && res.value) waiter.feed(res.value)
    let buffer
    try {
      buffer = await waiter
    } catch (err) {
      console.warn('[album-ble][diag] nonce 读超时，走 6 位码降级', err && err.message)
      return ''
    }
    const bytes = new Uint8Array(buffer || new ArrayBuffer(0))
    let text = ''
    for (let i = 0; i < bytes.length; i += 1) text += String.fromCharCode(bytes[i])
    console.info('[album-ble][diag] nonce len=' + bytes.length + ' text=' + text)
    return /^[0-9a-f]{16}$/i.test(text) ? text.toLowerCase() : ''
  }

  /** 订阅 STATUS（2 字节 [stage, code]），返回具名取消函数 */
  async function subscribeStatus(cb) {
    if (!connectedId) throw normalize({ errCode: 10006 })
    await call(wx.notifyBLECharacteristicValueChange, {
      deviceId: connectedId,
      serviceId: discoveredSvcId,
      characteristicId: charId(ALBUM_STATUS_UUID),
      state: true
    })

    const handler = (res) => {
      if (!res || normalizeUuid(res.characteristicId) !== normalizeUuid(ALBUM_STATUS_UUID)) return
      if (res.deviceId !== connectedId) return
      const bytes = new Uint8Array(toBuffer(res.value))
      if (bytes.length < 2) return
      // v2 分片 ACK 是 3 字节 [A5][seq][code]，由内部 ACK 会话消费；
      // 漏给页面会被 onStatus 当未知 stage 刷警告，且可能误触失败分支。
      if (bytes.length === 3 && bytes[0] === FRAG_MAGIC) return
      cb({ stage: bytes[0], code: bytes[1] })
    }
    statusCb = handler
    wx.onBLECharacteristicValueChange(handler)

    // iOS 兼容：订阅后 read 一次特征值确认 CCCD，避免连续订阅时第一个 notify 通道静默失效。
    // read 失败一律忽略 —— 它只是确认手段，不是订阅成功的判据。
    await call(wx.readBLECharacteristicValue, {
      deviceId: connectedId,
      serviceId: discoveredSvcId,
      characteristicId: charId(ALBUM_STATUS_UUID)
    }).catch(() => {})

    return () => {
      wx.offBLECharacteristicValueChange(handler)
      if (statusCb === handler) statusCb = null
    }
  }

  /**
   * 写单片。writeType 按设备「实际声明」的写能力选，不再盲猜：
   *
   * 真机根因（2026-12-05）：固件 CRED 同时声明 WRITE|WRITE_NO_RSP。iOS 微信对
   * 这种特征用 writeNoResponse 是**静默失败**——API 报成功、界面显示「已发送」，
   * 但字节根本不出手机、串口无 cred_write，比直接报 10008 更难排查。
   *
   * 照抄 papillon_nest 终端（量产、配网稳定，pages/nest-provision/index.js:753）：
   *   优先带响应写 'write'，只有设备**只**声明了无响应写时才退 'writeNoResponse'。
   * 带响应写能确认真正送达；失败必须抛出，绝不退到 writeNoResponse 制造"假成功"。
   */
  function pickWriteType(cid) {
    const props = charProps(cid)
    const hasWrite = props.write === true
    const hasNoRsp = props.writeNoResponse === true
    // 依据 nest-provision:753 —— _credWriteType = writeNoResponse && !write ? 'writeNoResponse' : 'write'
    if (hasWrite) return 'write'
    if (hasNoRsp) return 'writeNoResponse'
    return 'write'
  }

  async function writeOne(cid, buffer) {
    const writeType = pickWriteType(cid)
    const len = (buffer && buffer.byteLength) || 0
    console.info('[album-ble][diag] writeOne len=', len, 'writeType=', writeType)
    // 单次直写，失败即抛：不在 iOS 上退 writeNoResponse（那是静默失败，见 pickWriteType）。
    try {
      await call(wx.writeBLECharacteristicValue, {
        deviceId: connectedId,
        serviceId: discoveredSvcId,
        characteristicId: cid,
        value: buffer,
        writeType
      })
    } catch (err) {
      // 10008 是微信兜底码，真正的系统原因在 errMsg（如 GATT PREPARE Q FULL）。
      // 不把 errMsg 打全，下次真机失败仍只能看到「系统异常」，无法定位。
      console.error('[album-ble][diag] writeOne 失败 len=', len, 'writeType=', writeType,
        'errCode=', err && err.errCode,
        'errMsg=', err && err.raw && err.raw.errMsg)
      throw err
    }
  }

  /**
   * 逐片串行写。value 必须是独立 ArrayBuffer：新版基础库严格校验类型，
   * 传 Uint8Array 视图在 iOS 真机会判 parameter error。
   * 片间留 WRITE_CHUNK_GAP_MS：iOS 微信连续无间隔写多片也会 10008。
   */
  async function writeChunks(characteristicId, bytes) {
    if (!connectedId) throw normalize({ errCode: 10006 })
    // 写前重发现特征表：iOS 微信可能缓存旧句柄表（INFO 补 NOTIFY 后句柄位移），
    // 旧句柄让 write 落到错误属性 → 10008。刷新失败仍用 discover 缓存继续写。
    await refreshCharacteristics()
    const view = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes)
    const cid = charId(characteristicId)
    console.info('[album-ble][diag] writeChunks total=', view.length, 'chunk=', chunkSize)
    for (let offset = 0; offset < view.length; offset += chunkSize) {
      const slice = view.subarray(offset, Math.min(offset + chunkSize, view.length))
      await writeOne(cid, slice.slice().buffer)
      if (offset + chunkSize < view.length) await sleep(WRITE_CHUNK_GAP_MS)
    }
    console.info('[album-ble][diag] writeChunks done')
  }

  /**
   * 降级路径：老固件的 v1 分片（首片带总长，后续裸数据），无序号无 ACK。
   * 仍保留 50ms 片间隔和带响应写，避免 iOS 10008。
   */
  async function writeV1(cid, payload) {
    const chunks = chunkWifiCredentials(payload)
    console.info('[album-ble][diag] writeV1 chunks=', chunks.length)
    for (let i = 0; i < chunks.length; i += 1) {
      await writeOne(cid, chunks[i])
      if (i < chunks.length - 1) await sleep(WRITE_CHUNK_GAP_MS)
    }
  }

  /**
   * 可靠下发：v2 序号分片 + 逐片 ACK + 重传；首片确认不了就整包降级 v1。
   *
   * 为什么降级而不是直接失败：老固件把 0xA5 当总长（>cap）会回 BAD_CRED，
   * 但它不会回 3 字节 ACK。首片重试一次仍无 ACK 即可判定为老固件，
   * 用 v1 重发整包（此时老固件的会话还未建立，可以正常接收）。
   *
   * @param characteristicUuid 逻辑 UUID（会在函数内 refresh 后取实际句柄）
   * @param body               v2 body（SSID\0PSK 或 id\0secret，不含总长头）
   * @param v1Payload          v1 payload（首字节总长 + body），降级时用
   */
  async function writeReliable(characteristicUuid, body, v1Payload) {
    const chunks = makeV2Chunks(body)
    if (!chunks) throw new Error('凭据长度超出设备限制')
    await refreshCharacteristics()
    const cid = charId(characteristicUuid)

    try {
      // STATUS 的 CCCD 必须先打开，否则设备 notify 的 ACK 到不了手机。
      // 订阅失败不致命：接下来首片收不到 ACK，会按老固件降级 v1。
      await call(wx.notifyBLECharacteristicValueChange, {
        deviceId: connectedId,
        serviceId: discoveredSvcId,
        characteristicId: charId(ALBUM_STATUS_UUID),
        state: true
      })
    } catch (err) {
      console.warn('[album-ble][diag] STATUS 订阅失败，直接降级 v1', err && err.message)
      return writeV1(cid, v1Payload)
    }

    ensureAckSession()
    try {
      let seq = 0
      let retries = 0
      /**
       * 总写入步数上限，防「回退不收敛」原地打转。
       * 不能用「连续 OUT_OF_ORDER 计数」——OK/OUT_OF_ORDER 交替出现时计数器被
       * 正常前进清零，照样无限循环（行为测试抓到过一次真打转）。这里按总步数封顶：
       * 理论最坏 = 每片都重传满 3 次，再留 8 步余量；超了说明两端序号已经谈不拢，
       * 整包降级 v1（整包重发能从任意错位自愈）。
       */
      let steps = 0
      const stepsMax = chunks.length * (ACK_RETRY_MAX + 1) + 8
      while (seq < chunks.length) {
        steps += 1
        if (steps > stepsMax) {
          console.warn('[album-ble][diag] 分片步数超限 ' + steps + '/' + stepsMax + '，降级 v1')
          return writeV1(cid, v1Payload)
        }
        // 顺序硬约束：先挂 waiter，再写；ACK 常赶在 write 的 success 回调前到达。
        const waiter = waitAck(seq)
        waiter.catch(() => {}) // writeOne 抛错时避免 unhandled rejection
        await writeOne(cid, chunks[seq])
        let ack
        try {
          ack = await waiter
        } catch (err) {
          if (!err.isAckTimeout) throw err
          if (seq === 0 && retries === 0) {
            retries += 1
            console.warn('[album-ble][diag] v2 首片 ACK 超时，重试一次以排除老固件')
            continue
          }
          if (retries < ACK_RETRY_MAX) {
            retries += 1
            console.warn('[album-ble][diag] v2 片 ' + seq + ' ACK 超时，重传 n=' + retries)
            continue
          }
          // 重传耗尽：整包降级 v1。固件收到非 A5 首片会丢弃半包 v2 会话重开，
          // 所以不是只有「首片没回应」才能降级，中途 ACK 全丢也能救回来。
          console.warn('[album-ble][diag] v2 第 ' + seq + ' 片 ACK 重传耗尽，降级 v1')
          return writeV1(cid, v1Payload)
        }
        retries = 0
        if (ack.code === FRAG_ACK.OK || ack.code === FRAG_ACK.DUP) {
          seq += 1
        } else if (ack.code === FRAG_ACK.OUT_OF_ORDER) {
          // 中间片丢了：设备把期望序号带回，跳回去重发那一片
          seq = ack.seq
        } else if (ack.code === FRAG_ACK.BAD_TOTAL) {
          console.warn('[album-ble][diag] 固件回 BAD_TOTAL，降级 v1')
          return writeV1(cid, v1Payload)
        } else {
          throw new Error('相框返回未知的分片确认码 ' + ack.code)
        }
        if (seq < chunks.length) await sleep(WRITE_CHUNK_GAP_MS)
      }
      console.info('[album-ble][diag] writeReliable v2 done chunks=', chunks.length)
    } finally {
      closeAckSession()
    }
  }

  /**
   * 下发 Wi-Fi：编码只走 wifi-cred.js 的 encodeWifiCredentials()。
   * 这里刻意不写任何 UTF-8 / [总长]SSID\0PASSWORD 的拼装 —— 第二份编码会和
   * 蝴蝶/Nest 分叉，症状是「配网看着成功、设备永远连不上」。
   */
  async function writeCredentials(ssid, psk) {
    const s = String(ssid || '')
    const p = String(psk || '')
    if (!canSubmitWifi(s, p)) {
      throw new Error('Wi‑Fi 名称或密码不合法（密码至少 8 位，且不超过字节上限）')
    }
    const payload = encodeWifiCredentials(s, p)
    if (!payload) throw new Error('Wi‑Fi 名称或密码过长')

    /*
     * v2 每片 3 字节头 + ≤15B body = ≤18B，仍远离 iOS 微信 20B 临界；
     * 降级路径才用 wifi-cred.js 的 v1 分片（首片 16B = 1 total 头 + 15B，后续 15B），
     * 与蝴蝶/Nest 逐字节同源。两条路都不走 writeChunks 的 20B 自适应切分。
     *
     * 真机根因（2026-12-05 三查）：iOS 微信在 setBLEMTU 失败后（该 API 仅 Android 支持，
     * iOS 必 fail），writeBLECharacteristicValue 带响应写的 value 上限是 20 B，且贴近
     * 20 B 时会走 GATT Prepare Write 长包队列；连续 BLE 操作之后 prepare queue 已满，
     * 微信译成 10008（GATT PREPARE Q FULL）。固定 15B 负载 + 逐片 ACK 是量产口径。
     */
    /*
     * 第三段 = 小程序此刻实际在用的接口基址。设备把它落 NVS，从此「Mac 换 IP →
     * 设备静默离线」这种故障靠重新配网就能自愈，不必接串口改（2026-12-10 真机踩过）。
     * 老固件读到 PSK 结束的 NUL 就停，第三段对它不可见，所以不需要能力协商；
     * 但放不进 BODY_MAX 时必须退回两段体，否则老固件会按总长非法回 BAD_CRED。
     */
    const body = appendBaseUrl(bodyFromV1Payload(payload), getResolvedApiBase())
    // 降级重发的 v1 payload 由同一份 body 重建，保证两版内容逐字节一致
    const v1 = new Uint8Array(body.length + 1)
    v1[0] = body.length
    v1.set(body, 1)
    await writeReliable(ALBUM_CRED_UUID, body, v1)
    console.info('[album-ble][diag] writeCredentials done', 'body_len=' + body.length)
  }

  /**
   * 下发绑定凭据（扫码绑定路径）：`[总长]device_id\0device_secret`。
   *
   * 与 Wi-Fi 凭据同构、同分片（15 B 固定、首片带 total 头），原因也相同：
   * id(36) + secret(48) 远超单片，20 B 临界会撞 iOS GATT Prepare Write 队列。
   * 固件 BIND 特征收齐后才写 NVS —— 半截 secret 落盘等于永久换不到令牌。
   *
   * 这里只编码字节、不校验 uuid 形状：服务端 bind-by-qr 是唯一签发者，
   * 若它返回坏 id，写下去也只会在设备侧被 36 字节校验挡掉并回 BAD_CRED。
   */
  async function writeBindCredentials(deviceId, deviceSecret) {
    const id = String(deviceId || '')
    const sec = String(deviceSecret || '')
    if (!id || !sec) throw new Error('绑定凭据不完整')
    const body = id + '\0' + sec
    const bodyBytes = new Uint8Array(body.length)
    const v1Payload = new Uint8Array(body.length + 1)
    v1Payload[0] = body.length // v1 首字节总长；id+sec < 96，不会溢出
    for (let i = 0; i < body.length; i += 1) {
      bodyBytes[i] = body.charCodeAt(i) & 0xff
      v1Payload[i + 1] = bodyBytes[i]
    }

    await writeReliable(ALBUM_BIND_UUID, bodyBytes, v1Payload)
    console.info('[album-ble][diag] writeBindCredentials done')
  }

  /** 下发 6 位配对码（ASCII 数字，不带 NUL） */
  async function writePairCode(code) {
    const c = String(code || '')
    if (!/^\d{6}$/.test(c)) throw new Error('配对码必须是 6 位数字')
    const bytes = new Uint8Array(6)
    for (let i = 0; i < 6; i += 1) bytes[i] = c.charCodeAt(i)
    await writeChunks(ALBUM_PAIR_UUID, bytes)
  }

  function onDisconnect(cb) {
    lostCb = cb
  }

  /** 停扫描 → 撤所有具名回调 → 断连接；**不关适配器**，交给系统回收 */
  async function close() {
    await stopScan()
    if (statusCb) {
      wx.offBLECharacteristicValueChange(statusCb)
      statusCb = null
    }
    valueWaiters.forEach((handler) => wx.offBLECharacteristicValueChange(handler))
    valueWaiters.clear()
    closeAckSession()
    if (connectedId) {
      await call(wx.closeBLEConnection, { deviceId: connectedId }).catch(() => {})
      connectedId = ''
    }
    // 发现阶段缓存必须随连接一起清：下次连的设备 uuid 大小写/实例可能不同
    discoveredSvcId = ''
    discoveredChr = {}
    wx.offBLEConnectionStateChange(onConnectionLost)
    wx.offBluetoothDeviceFound(onFound)
    adapterReady = false
  }

  return {
    startScan,
    stopScan,
    connect,
    discover,
    readInfo,
    readNonce,
    subscribeStatus,
    writeCredentials,
    writeBindCredentials,
    writePairCode,
    onDisconnect,
    close,
    isConnected: () => !!connectedId,
    currentChunk: () => chunkSize,
    /** 扫描诊断快照，供页面在「搜不到」时给出可执行的提示 */
    scanStats: () =>
      Object.assign({}, scanStats, { unknownNames: scanStats.unknownNames.slice() })
  }
}

module.exports = {
  createSession,
  normalize,
  parseDevice,
  sortDevices,
  sleep
}
