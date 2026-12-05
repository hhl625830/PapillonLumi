/**
 * bind.js — 连接相框（扫码一次配网优先 / BLE 一站式 / 配对码降级）
 *
 * 主路径：扫设备二维码 → 填家庭 Wi-Fi → 云端换一次性码 → 连设备热点 →
 *         本地 /provision 一次下发 → 连回家庭 Wi-Fi → 云端确认。
 * BLE 路：靠近 → 选相框 →（选 Wi-Fi）→ 等 STATUS 推进 → 出码写给设备 → 云端确认。
 * 降级路：任何一环失败（扫码 / 蓝牙 / 隐私 / 定位 / 超时）都能切到「改用配对码」，
 *         走原来的「小程序出码、相框触屏输码」流程。
 *
 * 三条必须守住的点：
 *   1. 归属只由服务端判。小程序只 POST claim-code 出码、GET households/me 轮询确认；
 *      设备侧消费码的那一步由固件完成，前端绝不插手（设备只能自己匿名 claim）。
 *   2. BOUND 只是「设备说它提交了」，不是成功。收到即断 BLE，之后只认云端。
 *   3. 隐私授权必须在用户 tap 的调用栈里同步触发，所以有 entry 这一屏：
 *      onLoad 不扫描、不出码，点「蓝牙一键连接」才进入 BLE 流程。
 */
const { API, ALBUM_BLE } = require('../../utils/constants')
const { get, post } = require('../../utils/request')
const { ensureAuthorized } = require('../../utils/privacy')
const { privacyErrorText } = require('../../../utils/privacy')
const {
  canSubmitWifi,
  clampToUtf8Bytes,
  WIFI_SSID_MAX_BYTES,
  WIFI_PASSWORD_MAX_BYTES
} = require('../../../utils/wifi-cred')
const ble = require('../../utils/ble')
const { parseFrameInfo } = require('../../utils/ble-info')
const command = require('../../utils/command')
const provisionQr = require('../../utils/provision-qr')
const provision = require('../../utils/provision')
const { ALBUM_STAGE, ALBUM_CODE } = require('../../../utils/ble-protocol')

/** 轮询确认绑定的间隔：相框提交后 1~2s 内落库，3s 足够快又不至于打爆接口 */
const POLL_INTERVAL = 3 * 1000
/** 兜底上限：码的 TTL 是 600s，超过这轮就没意义了 */
const POLL_MAX = 10 * 60 * 1000
/**
 * 等待多久开始给排查提示。
 * 40s 是折中：输完 6 位到 claim 完成通常 1~2s，留 20 倍余量；再晚用户已经退出去了。
 */
const STALL_MS = 40 * 1000

/** STATUS 的已知枚举值，未知值只记日志、绝不推进 */
const KNOWN_STAGES = [ALBUM_STAGE.IDLE, ALBUM_STAGE.CRED_OK, ALBUM_STAGE.NET_UP, ALBUM_STAGE.BOUND]
const KNOWN_CODES = [ALBUM_CODE.OK, ALBUM_CODE.BAD_CRED, ALBUM_CODE.CLAIM_FAILED, ALBUM_CODE.PENDING]

function pad2(n) {
  return n < 10 ? '0' + n : '' + n
}

function rssiText(rssi) {
  if (rssi >= -60) return '很近'
  if (rssi >= -75) return '较近'
  return '稍远'
}

/** 隐私类错误优先用专门的文案覆盖，其余原样透出 */
function friendlyError(err, type) {
  const hint = privacyErrorText(err, type)
  if (hint) return hint
  return (err && err.message) || '操作失败，请重试'
}

Page({
  data: {
    /** entry | scan | connecting | wifi | pairing | code | bound | error */
    scene: 'entry',

    /** 扫描 / 连接 */
    devices: [],
    scanning: false,
    scanHint: '',
    target: null,

    /** Wi-Fi 表单：值已由 clampToUtf8Bytes 按字节边界裁剪 */
    ssid: '',
    psk: '',
    pskVisible: false,
    wifiBusy: false,
    wifiSsidTruncated: false,
    wifiPskTruncated: false,
    /** 由 canSubmitWifi 驱动，视图不得自造长度规则 */
    canSubmit: false,
    /** A08 扫码主路径；BLE 路径恒为 false */
    scanMode: false,
    qrBusy: false,
    qrSn: '',
    qrApSsid: '',
    scanError: '',

    /** pairing 阶段进度 */
    stepText: '',
    stepIndex: 0,

    deviceName: '',
    errorText: '',
    errorCanRetry: true,

    /** 降级：配对码（原 ready 场景改名为 code，block 内容原样保留） */
    digits: [],
    countdownText: '10:00',
    expired: false,
    waitingText: '正在等相框输入…',
    stalled: false,
    /** 从 BLE 降级过来时，说明为什么切换（不占用 errorText） */
    codeHint: ''
  },

  _session: null,
  _found: {},
  _hintTimer: null,
  _expiresAt: 0,
  _tick: null,
  _poll: null,
  _pollStartedAt: 0,
  _bound: false,
  _unsubStatus: null,
  _leaving: false,
  /** doPair 幂等守卫：重复 NET_UP 不得出第二张码 */
  _pairing: false,
  /** generate 幂等守卫（原降级逻辑保留） */
  _requesting: false,
  _info: null,
  /** 本次要绑的这台相框的 SN（BLE INFO 上报）。为空说明走的是拿不到 INFO 的降级路 */
  _bindSn: '',
  /** 开始绑定前家里已有的 device_id 列表；没有 SN 时靠「新增一台」认设备 */
  _baselineIds: null,
  /** 扫码异步链令牌：页面重进或切路径后，旧回调不得继续改 UI */
  _bindRunId: 0,
  _apConnected: false,

  /* ------------------------------------------------------------ 生命周期 */

  onLoad() {
    // 不自动扫描、不自动出码：BLE 授权要走 tap 手势同步栈，扫码则连授权都不需要
    this.setData({ scene: 'entry' })
  },

  onShow() {
    if (this._leaving) this._leaving = false
    const scene = this.data.scene
    /*
     * 扫码可靠兜底：wx.scanCode 弹原生界面会把小程序推到 onHide（JS 上下文暂停，
     * beginQrScan 里的 setTimeout 不保证触发）。用户取消/扫完返回必定触发 onShow。
     * 若此时仍停在 entry + qrBusy=true，说明扫码回调没回来（取消或静默失败），
     * 必须在这里解锁，否则按钮永久"正在打开扫码…"、startQrScan 的 qrBusy 闸门再也点不动。
     * 这是比定时器更可靠的出口——onShow 是生命周期事件，不依赖被暂停的 JS 定时器。
     */
    if (scene === 'entry' && this.data.qrBusy) {
      this.setData({ qrBusy: false })
      return
    }
    if (scene === 'code' && !this.data.expired) {
      // 从后台回来：码还在有效期内才继续等
      this.startTimers()
    } else if (scene === 'scan' || scene === 'connecting' || scene === 'wifi' || scene === 'pairing') {
      // onHide 已把 BLE 会话整个撤掉；回来必须重新走手势入口，不能对着死连接继续操作
      this._bindRunId += 1
      this.cleanupBle()
      this.cleanupQrWifi()
      this.setData({
        scene: 'entry', devices: [], scanning: false, scanHint: '',
        scanMode: false, qrSn: '', qrApSsid: '', scanError: ''
      })
    }
  },

  onHide() {
    this._leaving = true
    this.stopScan()
    this.stopTimers()
    this.cleanupBle()
  },

  onUnload() {
    this._leaving = true
    this._bindRunId += 1
    this.stopScan()
    this.stopTimers()
    this.cleanupBle()
    this.cleanupQrWifi()
  },

  /** 断开设备热点；只做连接清理，不决定用户接下来回到哪个页面。 */
  cleanupQrWifi() {
    this._apConnected = false
    provision.disconnectWifi()
  },

  /** 撤 STATUS 订阅 + 断 BLE；幂等，可在任意失败分支重复调用 */
  cleanupBle() {
    if (this._unsubStatus) {
      this._unsubStatus()
      this._unsubStatus = null
    }
    if (this._session) {
      const session = this._session
      this._session = null
      session.close().catch((err) => console.warn('[bind] 关闭 BLE 会话失败', err))
    }
  },

  /* ------------------------------------------------------------ 入口（手势内授权） */

  /**
   * entry 主按钮。
   * ⚠️ ensureAuthorized() 必须在这里**同步**调用 —— 不能先 await getPrivacySetting
   * 或其它任何东西，否则 requirePrivacyAuthorize 拿 errno `gesture`，BLE 直接不可用。
   */
  startBle() {
    return ensureAuthorized().then(
      () => this.beginScan(),
      (err) => {
        if (this._leaving) return
        console.warn('[bind] 隐私授权未通过', err)
        const hint = friendlyError(err, 'bluetooth')
        this.useCodeInstead(hint === '操作失败，请重试' ? '未同意隐私授权，已切换到配对码方式' : hint)
      }
    )
  },

  /**
   * A08 入口：wx.scanCode 必须在用户 tap 的**同步调用栈**里调用。
   *
   * 真机取证 2026-12-04：原实现是 ensureAuthorized().then(() => beginQrScan())，
   * requirePrivacyAuthorize 的 success 是异步回调，把 wx.scanCode 推到微任务里；
   * 真机上点击手势已被消费，原生扫码界面不弹、success/fail 都不回调，按钮永久停在
   * "正在打开扫码…"。同页 BLE 入口写法相同却正常，只因蓝牙 API 不挑手势栈。
   *
   * 这里刻意**不**做隐私预授权：wx.scanCode 调起的是微信原生扫码界面，不读取相册/
   * 通讯录等隐私信息，不在 app.json requiredPrivateInfos 里（只有 getFuzzyLocation），
   * 隐私框架不拦截它。多此一举的 requirePrivacyAuthorize 只会丢手势、把主路径卡死。
   * 若将来真把扫码纳入隐私管辖，应改为在 tap 同步栈先调 wx.scanCode，
   * 由 onNeedPrivacyAuthorization（app.js 已注册）弹窗，切勿再套 .then()。
   */
  startQrScan() {
    if (this._leaving || this.data.qrBusy) return
    this.beginQrScan()
  },

  async beginQrScan() {
    if (this._leaving || this.data.qrBusy) return
    const runId = ++this._bindRunId
    this.stopTimers()
    this.cleanupBle()
    this._session = null
    this._bindSn = ''
    this._baselineIds = null
    this._bound = false
    this._pairing = false
    this.setData({ qrBusy: true, scanError: '', codeHint: '' })

    /*
     * wx.scanCode 必须在 tap 同步栈里调用（见 startQrScan 注释），所以把它放进
     * Promise executor 同步执行，不套任何 .then/await 前置。真机偶发 success/fail/complete
     * 全不回调（静默挂起）：没有兜底 qrBusy 会永久为 true，按钮永远停在"正在打开扫码…"、
     * 再点无效。故加 12s 超时哨兵，超时即强制解锁并降级到配对码，保证用户总有出口。
     */
    let res
    try {
      res = await new Promise((resolve) => {
        let settled = false
        let timer = null
        const settle = (value) => {
          if (settled) return
          settled = true
          if (timer) clearTimeout(timer)
          resolve(value)
        }
        timer = setTimeout(() => settle({ __timeout: true }), 12000)
        try {
          wx.scanCode({
            /* 不限单一码型：真机上码型不匹配会"一直扫、无回调"（微信社区已知案例） */
            scanType: ['qrCode', 'barCode', 'wxCode'],
            success: (r) => settle(r),
            fail: (err) => {
              const msg = (err && err.errMsg) || ''
              if (/cancel/i.test(msg)) {
                settle(null)
                return
              }
              settle({ __error: msg || 'scanCode failed' })
            }
          })
        } catch (e) {
          settle({ __error: (e && e.message) || 'scanCode threw' })
        }
      })
    } catch (err) {
      res = { __error: (err && err.message) || 'scanCode threw' }
    }

    if (this._leaving || runId !== this._bindRunId) return
    /* 静默挂起超时：解锁 + 可操作提示 + 降级配对码（useCodeInstead 会显示 codeHint） */
    if (res && res.__timeout) {
      console.warn('[bind] wx.scanCode 12s 无回调（静默挂起），降级配对码')
      this.setData({ qrBusy: false })
      this.useCodeInstead('扫码没有响应，请确认已允许相机权限；已切换到配对码方式')
      return
    }
    if (res && res.__error) {
      console.warn('[bind] wx.scanCode 失败', res.__error)
      this.setData({ qrBusy: false })
      this.useCodeInstead('扫码失败，请确认相机权限，或改用配对码方式')
      return
    }
    if (!res || !res.result) {
      /* 用户主动取消：安静回到入口，但必须解锁，否则按钮永久"正在打开扫码…" */
      this.setData({ qrBusy: false })
      return
    }
    const payload = provisionQr.decode(res.result.trim())
    this._bindSn = payload.sn
    this.setData({
      qrBusy: false,
      scanMode: true,
      qrSn: payload.sn,
      qrApSsid: payload.ap_ssid,
      scene: 'wifi',
      ssid: '',
      psk: '',
      pskVisible: false,
      wifiSsidTruncated: false,
      wifiPskTruncated: false,
      canSubmit: false,
      scanError: ''
    })
    this.fillCurrentWifi()
  },

  async beginScan() {
    if (this._leaving) return
    this._bindRunId += 1
    this.cleanupBle()
    this.cleanupQrWifi()
    // 新的一轮连接：上一台的 SN 与基线一律作废，否则会拿旧身份去确认新相框
    this._bindSn = ''
    this._baselineIds = null
    this.setData({ scanMode: false, qrSn: '', qrApSsid: '', scanError: '' })
    this._session = ble.createSession()
    this.startScan()
  },

  /* ------------------------------------------------------------ 扫描 */

  async startScan() {
    if (!this._session || this._leaving) return
    this._found = {}
    this.setData({ scene: 'scan', devices: [], scanning: true, scanHint: '', errorText: '', codeHint: '' })

    this._hintTimer = setTimeout(() => {
      if (this._leaving || this.data.scene !== 'scan' || this.data.devices.length > 0) return
      this.setData({ scanHint: this.scanHintFromStats() })
    }, ALBUM_BLE.SCAN_HINT_MS)

    try {
      await this._session.startScan((d) => this.onFound(d))
    } catch (err) {
      if (this._leaving) return
      console.error('[bind] 蓝牙不可用', err)
      const hint = friendlyError(err, 'bluetooth')
      this.useCodeInstead(hint === '操作失败，请重试' ? '蓝牙不可用，已切换到配对码方式' : hint)
    }
  },

  /**
   * 把「搜不到」翻译成一句能照着做的话。
   * 三种情况在界面上都是空列表，但下一步完全不同：
   * 没收到广播（手机/相框侧）、收到了但认不出（判据/广播内容）、认出却没上列表（页面层）。
   */
  scanHintFromStats() {
    const stats =
      this._session && typeof this._session.scanStats === 'function' ? this._session.scanStats() : null
    console.info('[bind][diag] 扫描诊断', stats)
    if (!stats || stats.callbacks === 0) {
      return '一个蓝牙广播都没收到：请确认手机蓝牙已打开、相框已通电，并把手机靠近相框 1 米内'
    }
    if (stats.matched === 0) {
      const sample = stats.unknownNames.length ? `（附近有「${stats.unknownNames[0]}」等设备，但都不是相框）` : ''
      return `收到 ${stats.devices} 个蓝牙设备${sample}，没有识别到相框：请确认相框已通电且在配对状态`
    }
    return '已经识别到相框但列表没刷新，请点「重新搜索」'
  },

  onFound(d) {
    if (this._leaving) return
    // allowDuplicatesKey=true 用于刷新 RSSI，同一台设备会被反复上报，自己去重
    const prev = this._found[d.deviceId]
    this._found[d.deviceId] = d
    if (prev && prev.rssi === d.rssi) return

    const list = ble.sortDevices(Object.keys(this._found).map((k) => this._found[k]))
      .map((x) => Object.assign({}, x, { signalText: rssiText(x.rssi) }))
    this.setData({ devices: list, scanHint: '' })
  },

  stopScan() {
    if (this._hintTimer) {
      clearTimeout(this._hintTimer)
      this._hintTimer = null
    }
    if (this._session) this._session.stopScan().catch(() => {})
    if (this.data.scanning) this.setData({ scanning: false })
  },

  rescan() {
    this.startScan()
  },

  /* ------------------------------------------------------------ 连接 → 读 INFO */

  async pick(e) {
    const deviceId = e.currentTarget.dataset.id
    const target = this._found[deviceId]
    if (!target || !this._session || this._leaving) return
    // 捕获本次会话：onHide/onUnload 会把 this._session 置空，await 之后必须校验仍属同一会话
    const session = this._session

    this.stopScan()
    this.setData({ scene: 'connecting', target, stepText: '正在连接 ' + target.name })

    try {
      await session.connect(deviceId)
      if (this._leaving || this._session !== session) return
      session.onDisconnect(() => this.onLost())
      await session.discover()
      if (this._leaving || this._session !== session) return

      const buffer = await session.readInfo()
      if (this._leaving || this._session !== session) return
      const text = this.decodeUtf8(buffer)
      // INFO 解析失败时只报「升级固件」会把传输层截断/读错特征等问题全盖掉。
      // 真机排查必须能看见原始字节：长度、hex、解码文本三者一起落日志。
      const bytes = new Uint8Array(buffer || new ArrayBuffer(0))
      let hex = ''
      for (let i = 0; i < bytes.length; i += 1) hex += ('0' + bytes[i].toString(16)).slice(-2)
      console.info('[bind][diag] INFO len=' + bytes.length + ' hex=' + hex + ' text=' + text)
      let info
      try {
        info = parseFrameInfo(text)
      } catch (err) {
        console.error('[bind][diag] INFO 解析失败', err && err.message)
        throw new Error('相框返回的信息无法识别，请升级相框固件后重试')
      }
      console.info('[bind][diag] INFO 解析', info.truncated ? '前缀截断兜底' : '完整 JSON',
        'paired=' + info.paired + ' wifi=' + info.wifi + ' sn=' + info.sn)
      this._info = info
      this._bindSn = String(info.sn || '')
      /*
       * 老固件 INFO 里没有 sn 时，趁 claim 还没发生先把「家里现有设备」记下来：
       * 之后只能靠「集合里多了一台」确认这次绑的是哪台。放到 claim 之后记就晚了。
       */
      if (!this._bindSn) this.ensureBaseline()

      if (info.paired) {
        // 已绑定：可能是本账号之前绑过，也可能是别人的相框。两种都不该在这里写码
        await this.finishIfAlreadyMine(info)
        return
      }

      if (info.wifi) {
        // 固件 INFO 的 wifi 字段存在（app_ble.c:220-232）：已配网就跳过选网屏
        this.setData({ scene: 'pairing', stepIndex: 0, stepText: '正在准备配对…' })
        this.doPair()
      } else {
        this.setData({
          scene: 'wifi', ssid: '', psk: '', pskVisible: false,
          wifiSsidTruncated: false, wifiPskTruncated: false, canSubmit: false
        })
        this.fillCurrentWifi()
      }
    } catch (err) {
      console.error('[bind] 连接相框失败', err)
      this.fail(friendlyError(err, 'bluetooth'), true)
    }
  },

  /** ArrayBuffer → UTF-8 字符串。小程序没有稳定的 TextDecoder，手写一遍 */
  decodeUtf8(buffer) {
    const bytes = new Uint8Array(buffer || new ArrayBuffer(0))
    let out = ''
    let i = 0
    while (i < bytes.length) {
      const c = bytes[i]
      i += 1
      if (c < 0x80) {
        out += String.fromCharCode(c)
      } else if (c < 0xe0) {
        out += String.fromCharCode(((c & 0x1f) << 6) | (bytes[i] & 0x3f))
        i += 1
      } else if (c < 0xf0) {
        out += String.fromCharCode(
          ((c & 0x0f) << 12) | ((bytes[i] & 0x3f) << 6) | (bytes[i + 1] & 0x3f)
        )
        i += 2
      } else {
        // INFO JSON 只有 ASCII，四字节字符不该出现；跳过而不是解出乱码
        i += 3
      }
    }
    return out
  },

  async finishIfAlreadyMine(info) {
    const household = await get(API.householdMe).catch(() => null)
    if (this._leaving) return
    const devices = (household && household.devices) || []
    const serial = String((info && info.sn) || '')
    /*
     * 只按 SN 精确匹配。原来写成 `devices.length === 0` 的反面（有设备就宣布成功），
     * 家里已有旧相框时会把别人的设备名当成这台；而匹配字段 serial_no/sn 后端根本没返回，
     * 于是又必走「绑了别的账号」的不可重试死路。
     */
    const mine = serial ? devices.filter((d) => String(d.sn || '') === serial) : []
    if (mine.length > 0) {
      // 云端确认归属后才宣布成功：BLE 用完即断
      this.cleanupBle()
      this.setData({ scene: 'bound', stepText: '', deviceName: mine[0].name || '相框' })
      return
    }
    if (!serial) {
      // 没有 SN 就没有判据。别套用「绑了别的账号」，那句话会把用户引向错误的排查方向
      this.fail('相框没有上报序列号，无法确认归属。请升级相框固件后重试。', true)
      return
    }
    this.fail('这台相框已经绑定了别的账号。请在相框上解除绑定，再回来连接。', false)
  },

  /* ------------------------------------------------------------ Wi-Fi */

  /** SSID 预填尽力而为：定位未授权 / Android ROM 关定位都静默失败，手动输入一样可用 */
  async fillCurrentWifi() {
    try {
      await new Promise((resolve) => {
        if (!wx.startWifi) return resolve()
        wx.startWifi({ success: resolve, fail: resolve })
      })
      if (this._leaving) return
      const res = await new Promise((resolve, reject) => {
        wx.getConnectedWifi({ success: resolve, fail: reject })
      })
      const ssid = res && res.wifi && res.wifi.SSID
      if (this._leaving) return
      if (ssid && !this.data.ssid) {
        const clamped = clampToUtf8Bytes(ssid, WIFI_SSID_MAX_BYTES)
        this.setData({
          ssid: clamped.text,
          wifiSsidTruncated: clamped.truncated,
          canSubmit: canSubmitWifi(clamped.text, this.data.psk)
        })
      }
    } catch (err) {
      // 不提示、不引导去系统设置：那是部署/ROM 问题，不是绑定页能修的
    }
  },

  onSsidInput(e) {
    const clamped = clampToUtf8Bytes(e.detail.value || '', WIFI_SSID_MAX_BYTES)
    this.setData({
      ssid: clamped.text,
      wifiSsidTruncated: clamped.truncated,
      canSubmit: canSubmitWifi(clamped.text, this.data.psk)
    })
  },

  onPskInput(e) {
    const clamped = clampToUtf8Bytes(e.detail.value || '', WIFI_PASSWORD_MAX_BYTES)
    this.setData({
      psk: clamped.text,
      wifiPskTruncated: clamped.truncated,
      canSubmit: canSubmitWifi(this.data.ssid, clamped.text)
    })
  },

  togglePsk() {
    this.setData({ pskVisible: !this.data.pskVisible })
  },

  async submitWifi() {
    const ssid = (this.data.ssid || '').trim()
    const psk = this.data.psk || ''
    if (!canSubmitWifi(ssid, psk) || this._leaving) {
      wx.showToast({ title: '请填写 Wi-Fi 名称和密码（至少 8 位）', icon: 'none' })
      return
    }
    if (this.data.scanMode) {
      return this.submitWifiScan(ssid, psk)
    }
    if (!this._session) return
    const session = this._session

    this.setData({ wifiBusy: true, scene: 'pairing', stepIndex: 0, stepText: '正在发送 Wi‑Fi 信息…' })
    try {
      // BAD_CRED 会退回表单让用户重填；重订阅前必须撤掉上一份，否则两个 handler 并存，
      // 同一帧 STATUS 会被处理两次（NET_UP 两次 → 虽有 _pairing 守卫，日志与进度会错乱）
      if (this._unsubStatus) {
        this._unsubStatus()
        this._unsubStatus = null
      }
      /*
       * 顺序按电子蝴蝶（量产稳定）来：**先写凭据，写完再订阅 STATUS**。
       *
       * 原来这里是「先订阅 STATUS notify → 立即写凭据」，恰好踩中官方文档点名的
       * 10008 触发场景（notify 订阅成功后立刻写特征值，iOS 报「系统异常」、
       * 字节不出手机）。真机现象完全对得上：两片全 10008，设备侧没有 cred_write。
       * 写完再订阅不丢状态：subscribeStatus 内部会 read 一次 STATUS 拿当前值，
       * 固件此刻的 CRED_OK / BAD_CRED 都能读到。
       */
      await session.writeCredentials(ssid, psk)
      if (this._leaving || this._session !== session) return
      this._unsubStatus = await session.subscribeStatus((s) => this.onStatus(s))
      if (this._leaving || this._session !== session) return
      this.setData({ stepText: 'Wi‑Fi 信息已发送，正在连接…' })
      // 不等通知往下走：CRED_OK / NET_UP / BOUND 都由 onStatus 推
    } catch (err) {
      console.error('[bind] 发送 Wi-Fi 信息失败', err)
      if (this._leaving) return
      this.setData({ wifiBusy: false })
      this.fail(friendlyError(err, 'bluetooth'), true)
    }
  },

  /**
   * A08 扫码主路径。关键顺序不可换：
   * 1) 手机还在家庭网络时先换一次性码；
   * 2) 再切到设备热点，本地 POST /provision；
   * 3) 最后连回家庭 Wi-Fi，云端轮询才是有效判据。
   */
  async submitWifiScan(ssid, psk) {
    if (this.data.wifiBusy || !this.data.qrApSsid) return
    const runId = ++this._bindRunId
    this._bound = false
    this.setData({
      wifiBusy: true,
      scene: 'pairing',
      stepIndex: 0,
      stepText: '正在获取一次性配对码…',
      scanError: ''
    })

    try {
      // 必须在家用网络里完成：claim-code 是 SessionGuard 接口，设备热点没有出网路由。
      const claim = await post(API.deviceClaimCode, {})
      if (this._leaving || runId !== this._bindRunId) return
      const claimCode = (claim && claim.code) || ''
      if (!/^\d{6}$/.test(claimCode)) {
        throw Object.assign(new Error('配对码格式异常'), { code: 'BAD_CODE' })
      }

      this.setData({ stepIndex: 1, stepText: '正在连接相框热点…' })
      await provision.connectWifi(this.data.qrApSsid, '')
      if (this._leaving || runId !== this._bindRunId) return
      this._apConnected = true

      this.setData({ stepIndex: 2, stepText: '正在把 Wi‑Fi 和配对信息送给相框…' })
      const body = provision.encodeProvisionBody(ssid, psk, claimCode)
      await provision.postProvision(body)
      if (this._leaving || runId !== this._bindRunId) return

      this.setData({ stepIndex: 3, stepText: '信息已送达，正在连回家里 Wi‑Fi…' })
      await provision.disconnectWifi()
      this._apConnected = false
      try {
        await provision.connectWifi(ssid, psk)
      } catch (wifiErr) {
        // 设备侧已经接受凭据；手机连回失败不等于绑定失败。保留轮询，网络恢复后继续确认。
        console.warn('[bind] 手机连回家庭 Wi-Fi 失败，继续等待云端确认', wifiErr)
        this.setData({ stepText: '相框已收到配网信息，请把手机连回家里 Wi‑Fi' })
      }
      if (this._leaving || runId !== this._bindRunId) return
      this.awaitBound()
    } catch (err) {
      if (this._leaving || runId !== this._bindRunId) return
      console.error('[bind] 扫码配网失败', err)
      // 已连设备热点时先撤掉；否则下一步连云端换码会一直超时。
      if (this._apConnected) {
        await provision.disconnectWifi()
        this._apConnected = false
        try {
          await provision.connectWifi(ssid, psk)
        } catch (restoreErr) {
          console.warn('[bind] 无法自动连回家庭 Wi-Fi', restoreErr)
        }
      }
      if (this._leaving || runId !== this._bindRunId) return
      const text = err && err.code === 'PROVISION_REJECTED'
        ? '相框没有接受信息，请检查 Wi-Fi 名称和密码后重试'
        : friendlyError(err, 'bluetooth')
      this.setData({
        scene: 'wifi',
        wifiBusy: false,
        scanError: text === '操作失败，请重试' ? '发送失败，已保留 Wi-Fi 信息，请重试' : text
      })
    }
  },

  /* ------------------------------------------------------------ STATUS 状态机（唯一映射） */

  /**
   * app_ble 的 2 字节 [stage, code] → UI 的唯一映射表。
   * 顺序：未知值 → BOUND 非法 code → 失败/进度 code → 按 stage 推进。
   * 任何未知组合只记日志，绝不推进、绝不崩溃。
   */
  onStatus(s) {
    if (this._leaving || !s) return
    const stage = s.stage
    const code = s.code

    if (KNOWN_STAGES.indexOf(stage) < 0 || KNOWN_CODES.indexOf(code) < 0) {
      console.warn('[bind] 忽略未知 STATUS', stage, code)
      return
    }

    // BOUND 带非 OK：契约未定义，按失败处理并留日志，不宣布成功
    if (stage === ALBUM_STAGE.BOUND && code !== ALBUM_CODE.OK) {
      console.error('[bind] 契约未定义：BOUND + code', code)
      this.fail('相框返回了无法识别的状态，请重新连接再试', true)
      return
    }

    if (code === ALBUM_CODE.BAD_CRED) {
      this.setData({ scene: 'wifi', wifiBusy: false })
      wx.showToast({ title: 'Wi‑Fi 信息没收到，请检查名称和密码后重试', icon: 'none' })
      return
    }
    if (code === ALBUM_CODE.CLAIM_FAILED) {
      this.fail('配对码无效或已过期，请重新连接再试', true)
      return
    }
    if (code === ALBUM_CODE.PENDING) {
      // NET_UP / CRED_OK 都可能带 PENDING：这是进度码，不是失败
      this.setData({ stepIndex: 3, stepText: '正在确认绑定结果…' })
      this.awaitBound()
      return
    }

    // 以下 code === OK
    if (stage === ALBUM_STAGE.IDLE) {
      // 还没收到任何东西：仅记录，不改文案、不改场景
      console.log('[bind] STATUS IDLE/OK（尚未收到数据）')
      return
    }
    if (stage === ALBUM_STAGE.CRED_OK) {
      this.setData({ stepIndex: 1, stepText: 'Wi‑Fi 信息已收到，正在连接…' })
      return
    }
    if (stage === ALBUM_STAGE.NET_UP) {
      this.setData({ stepIndex: 2, stepText: '相框已联网，正在完成配对…', wifiBusy: false })
      this.doPair()
      return
    }
    if (stage === ALBUM_STAGE.BOUND) {
      this.setData({ stepIndex: 3, stepText: '相框已连接，正在确认…' })
      // 立即断 BLE：固件 2s 后重启并永久撤 BLE，之后只走云端轮询
      this.cleanupBle()
      this.awaitBound()
    }
  },

  /* ------------------------------------------------------------ 配对 */

  async doPair() {
    // 重复 NET_UP / 重复 tap 都不能出第二张码
    if (this._pairing || this._bound || this._leaving || !this._session) return
    this._pairing = true
    const session = this._session
    try {
      if (!this._unsubStatus) {
        this._unsubStatus = await session.subscribeStatus((s) => this.onStatus(s))
        if (this._leaving || this._session !== session) return
      }
      this.setData({ stepIndex: 2, stepText: '正在获取配对码…' })

      const res = await post(API.deviceClaimCode, {})
      if (this._leaving || this._session !== session) return
      const code = (res && res.code) || ''
      if (!/^\d{6}$/.test(code)) {
        throw Object.assign(new Error('配对码格式异常'), { code: 'BAD_CODE' })
      }
      // expires_at（绝对时间）优先，本机时钟被改过也不会错得太离谱
      const serverAt = res.expires_at ? new Date(res.expires_at).getTime() : 0
      const ttl = (res.expires_in || 600) * 1000
      this._expiresAt = serverAt > 0 ? serverAt : Date.now() + ttl

      await session.writePairCode(code)
      if (this._leaving || this._session !== session) return
      this.setData({ stepIndex: 3, stepText: '正在确认绑定结果…' })
      this.awaitBound()
    } catch (err) {
      console.error('[bind] 配对失败', err)
      if (this._leaving) return
      // 失败时放开守卫，让「再试一次」能重新出码
      this._pairing = false
      this.fail(
        err && err.code === 'CLAIM_CODE_EXHAUSTED'
          ? '系统繁忙，请稍后重试'
          : friendlyError(err, 'bluetooth'),
        true
      )
    }
  },

  /* ------------------------------------------------------------ 云端确认（BLE 与降级共用） */

  /**
   * 记录「开始绑定前家里有哪些设备」。
   * 只在拿不到 SN 的降级路径有意义：相框触屏输码后小程序没有任何设备侧信息，
   * 唯一能确认「这次绑的是哪台」的证据就是云端列表里多出来的一台。
   */
  async ensureBaseline(attempt) {
    if (this._bindSn || this._baselineIds) return
    const n = attempt || 0
    const household = await get(API.householdMe).catch(() => null)
    if (this._leaving) return
    if (household && Array.isArray(household.devices)) {
      this._baselineIds = household.devices.map((d) => d.device_id)
      return
    }
    // 网络抖一下别直接判死：再试一次，仍失败就交给上层决定（出码前会拦）
    if (n < 1) await this.ensureBaseline(n + 1)
  },

  /**
   * 从云端设备列表里认出「这次绑定的那一台」，认不出返回 null。
   * 有 SN 按 SN 精确匹配；没有 SN 按「相对基线新增」。
   * **绝不退回 devices[0]**：那正好是 ORDER BY bound_at 里最老的一台。
   */
  pickBoundDevice(devices) {
    const list = devices || []
    if (list.length === 0) return null
    if (this._bindSn) {
      for (let i = 0; i < list.length; i += 1) {
        if (String(list[i].sn || '') === this._bindSn) return list[i]
      }
      return null
    }
    const base = this._baselineIds
    if (!base) return null
    for (let i = 0; i < list.length; i += 1) {
      if (base.indexOf(list[i].device_id) < 0) return list[i]
    }
    return null
  },

  /** 清旧轮询 → 置起点 → 立即查一次 → 起 3s 轮询；云端是唯一判定者 */
  awaitBound() {
    if (this._leaving || this._bound) return
    if (this._poll) {
      clearInterval(this._poll)
      this._poll = null
    }
    this._pollStartedAt = Date.now()
    // 先开定时器再立即查：checkBound 成功会 stopTimers 把它清掉，不会留下僵尸轮询
    this._poll = setInterval(() => this.checkBound(), POLL_INTERVAL)
    this.checkBound()
  },

  async checkBound() {
    if (this._bound || this._leaving) return
    if (Date.now() - this._pollStartedAt > POLL_MAX) {
      this.stopTimers()
      this.fail('相框没有确认绑定，请重新靠近连接一次', true)
      return
    }
    try {
      const household = await get(API.householdMe)
      // 请求在途时页面可能已隐藏，回调不得再改 UI 或重置场景
      if (this._leaving) return
      const hit = this.pickBoundDevice((household && household.devices) || [])
      // 认不出就继续等：claim 可能还没落库，也可能列表里那台根本不是这次的
      if (!hit) return

      // 一旦确认就停轮询：多打一次就可能读到「刚解绑」的中间态
      this._bound = true
      this.stopTimers()
      this.cleanupBle()
      this.setData({
        scene: 'bound',
        stepText: '',
        deviceName: hit.name || '相框'
      })
    } catch (err) {
      // 网络抖一下就把用户从「等着」打成「失败」是最烦人的体验，下一轮再试
      console.warn('[bind] 轮询失败，下一轮再试', err)
    }
  },

  /* ------------------------------------------------------------ 失败 / 断开 */

  onLost() {
    if (this._leaving) return
    if (this.data.scene === 'bound') return
    this.fail('和相框的连接断开了，请靠近一点再试', true)
  },

  fail(text, canRetry) {
    if (this._leaving) return
    this._bindRunId += 1
    this.stopScan()
    this.stopTimers()
    this.cleanupBle()
    this.cleanupQrWifi()
    this.setData({
      scene: 'error',
      errorText: text,
      errorCanRetry: canRetry !== false,
      wifiBusy: false,
      stalled: false
    })
  },

  retry() {
    this.stopTimers()
    this.cleanupBle()
    this.cleanupQrWifi()
    this._session = null
    this._bound = false
    this._pairing = false
    if (this.data.scanMode) {
      // 重新扫码必须留在 tap 调用栈里完成隐私授权
      this.startQrScan()
      return
    }
    // startBle 在 tap 调用栈里同步做隐私授权
    this.startBle()
  },

  /* ------------------------------------------------------------ 降级 / 反向切换 */

  async useCodeInstead(hint) {
    this._bindRunId += 1
    this.stopTimers()
    this.cleanupBle()
    this._session = null
    this._bound = false
    this._pairing = false
    // 配对码要走云端出码；如果手机还在设备热点，先尽力连回家庭 Wi-Fi。
    if (this._apConnected || this.data.scanMode) {
      const ssid = (this.data.ssid || '').trim()
      const psk = this.data.psk || ''
      await provision.disconnectWifi()
      this._apConnected = false
      if (ssid && psk) {
        try {
          await provision.connectWifi(ssid, psk)
        } catch (err) {
          console.warn('[bind] 降级前连回家庭 Wi-Fi 失败', err)
        }
      }
    }
    if (this._leaving) return
    this.setData({ scanMode: false, qrApSsid: '', scanError: '' })
    this.enterCodeScene(hint)
  },

  async enterCodeScene(hint) {
    this.setData({ codeHint: hint || '' })
    /*
     * 出码前先记基线。码一显示相框随时可能 claim 完成，之后再记就等于把
     * 「新绑的这台」写进了基线，之后永远认不出来（会一直等到超时）。
     * ensureBaseline 在有 SN 时直接返回，不影响 BLE 主路径。
     * 先拿判据再切场景，否则会闪一下没有数字的「码」页。
     */
    await this.ensureBaseline()
    if (this._leaving) return
    if (!this._bindSn && !this._baselineIds) {
      // 既没有 SN 也没有基线 → 没有任何判据能确认「这次绑的是哪台」，宁可不给码
      this.setData({
        scene: 'error',
        errorCanRetry: true,
        errorText: '网络异常，请稍后重试'
      })
      return
    }
    return this.generate()
  },

  /**
   * 从配对码退回蓝牙。
   * 相框未配网时屏幕没有键盘，降级路是死路 —— 必须留反向入口。
   * 走 startBle() 是为了让「用蓝牙连接」这个 tap 也处在上报授权的手势里。
   */
  useBleInstead() {
    this._bindRunId += 1
    this.stopTimers()
    this.cleanupBle()
    this.cleanupQrWifi()
    this._session = null
    this._bound = false
    this._pairing = false
    this.setData({ codeHint: '', scanMode: false, qrSn: '', qrApSsid: '', scanError: '' })
    this.startBle()
  },

  /** 原降级流程：出码 → 相框输码 → 云端确认。契约与计时口径不变 */
  async generate() {
    if (this._requesting) return
    this._requesting = true
    this._bound = false
    this.setData({
      scene: 'code',
      expired: false,
      errorText: '',
      stalled: false,
      digits: [],
      waitingText: '正在等相框输入…'
    })

    try {
      const res = await post(API.deviceClaimCode, {})
      if (this._leaving) return
      const code = (res && res.code) || ''
      if (!/^\d{6}$/.test(code)) {
        throw Object.assign(new Error('配对码格式异常'), { code: 'BAD_CODE' })
      }
      const serverAt = res.expires_at ? new Date(res.expires_at).getTime() : 0
      const ttl = (res.expires_in || 600) * 1000
      this._expiresAt = serverAt > 0 ? serverAt : Date.now() + ttl

      this.setData({
        digits: code.split('').map((c, i) => ({ i: i, c: c })),
        countdownText: this.formatRemain(this._expiresAt - Date.now())
      })
      this.startTimers()
    } catch (err) {
      if (this._leaving) return
      console.error('[bind] 生成配对码失败', err)
      this.setData({
        scene: 'error',
        errorCanRetry: false,
        errorText:
          err && err.code === 'CLAIM_CODE_EXHAUSTED'
            ? '系统繁忙，请稍后重试'
            : '网络或服务异常，请稍后重试'
      })
    } finally {
      this._requesting = false
    }
  },

  regenerate() {
    this.stopTimers()
    this.generate()
  },

  /* ------------------------------------------------------------ 计时器 */

  formatRemain(ms) {
    const total = Math.max(0, Math.ceil(ms / 1000))
    return pad2(Math.floor(total / 60)) + ':' + pad2(total % 60)
  },

  startTimers() {
    this.stopTimers()

    this._tick = setInterval(() => {
      if (this._leaving) return
      const remain = this._expiresAt - Date.now()
      if (remain <= 0) {
        this.stopTimers()
        this.setData({ countdownText: '00:00', expired: true, waitingText: '' })
        return
      }
      if (!this.data.stalled && Date.now() - this._pollStartedAt > STALL_MS) {
        this.setData({ stalled: true, waitingText: '相框还没有响应' })
      }
      this.setData({ countdownText: this.formatRemain(remain) })
    }, 1000)

    this._pollStartedAt = Date.now()
    this._poll = setInterval(() => this.checkBound(), POLL_INTERVAL)
  },

  stopTimers() {
    if (this._tick) {
      clearInterval(this._tick)
      this._tick = null
    }
    if (this._poll) {
      clearInterval(this._poll)
      this._poll = null
    }
    if (this._hintTimer) {
      clearTimeout(this._hintTimer)
      this._hintTimer = null
    }
  },

  /* ------------------------------------------------------------ 交互 */

  copyCode() {
    if (this.data.scene !== 'code' || this.data.expired) return
    const code = this.data.digits.map((d) => d.c).join('')
    if (!code) return
    wx.setClipboardData({
      data: code,
      success: () => wx.showToast({ title: '已复制', icon: 'none' })
    })
  },

  finish() {
    /*
     * 绑定成功后直接进传图页。
     * 保留原 redirectTo：绑定页已完成使命，留在栈里返回会看到「码已用过」的过期页；
     * upload 也不是 tab 页，不能用 switchTab。
     */
    // 换相框后清掉旧的 device 摘要，否则上传完的自动上屏会发给上一台设备
    command.resetCache()
    wx.redirectTo({ url: '/album/pages/upload/upload' })
  }
})
