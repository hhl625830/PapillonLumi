/**
 * constants.js — 环境与协议常量
 *
 * 📌 上线前待替换：API_BASE.prod 的真实域名（当前为占位，不可用于生产）
 */

const API_BASE = {
  /**
   * 本地后端。**这个值是模拟器专用**（开发者工具与 Mac 同源），真机走
   * resolveApiBase() 的探测结果，见下方 DEV_LAN_CANDIDATES。
   *
   * 2026-11-20 迁入 PAPILLON 时这里是写死的 192.168.1.7，而当时这台 Mac 实际是
   * 192.168.1.17（DHCP 变过），请求打到不存在的主机上，界面只显示
   * 「加载失败 / 网络或服务异常」——排查时先怀疑了代码和后端，其实是地址过期。
   * 所以地址不再写死在唯一位置，而是"候选表 + 探测"，见 resolveApiBase。
   */
  dev: 'http://127.0.0.1:8000',
  /** TODO 替换为真实域名（必须已备案 + 配进公众平台 request 合法域名） */
  prod: 'https://api.example.com'
}

/**
 * 当前环境**由平台告知**，不由人手改。
 *
 * 原来这里是 `const ENV = 'dev'`：上传体验版时忘了改，所有请求打到 127.0.0.1，
 * 手机上表现为整个小程序白屏 —— 而「改完忘了改回来」恰恰是最容易发生的事。
 * 现在按 envVersion 派生：正式版 → prod，开发版/体验版 → dev。
 */
function detectEnv() {
  try {
    const info = wx.getAccountInfoSync()
    const version = info && info.miniProgram && info.miniProgram.envVersion
    return version === 'release' ? 'prod' : 'dev'
  } catch (e) {
    // 老基础库/非小程序环境：按开发环境处理，宁可连不上也不要误连生产
    return 'dev'
  }
}

const ENV = detectEnv()

/** 真机调试用的接口地址覆盖键（见 getApiBase） */
const API_BASE_OVERRIDE_KEY = 'api_base_override'

/**
 * 取接口根地址。**每次调用都重新解析**，不缓存 —— 真机调试改完覆盖地址不该重启才生效。
 *
 * 真机上的 127.0.0.1 指向手机自己，必然连不上，以前要在源码里手改 IP、
 * 改完还得记得改回来。现在用 `wx.setStorageSync('api_base_override', 'http://192.168.x.x:8000')`
 * 即可，不必动源码。
 *
 * 正式版**永不接受本地覆盖**：存储里遗留的一条键就能把线上流量引到别处，
 * 这个口子不能开。
 */
/** 读本地覆盖地址（仅开发版生效）。空串表示没设 */
function readOverride() {
  if (ENV === 'prod') return ''
  try {
    const v = wx.getStorageSync(API_BASE_OVERRIDE_KEY)
    if (v && /^https?:\/\//.test(v)) return String(v).replace(/\/+$/, '')
  } catch (e) {
    /* 存储不可用就当没设 */
  }
  return ''
}

function getApiBase() {
  const override = readOverride()
  return override || API_BASE[ENV]
}

/**
 * 局域网候选地址（真机专用）。
 *
 * 为什么需要这张表：模拟器里 `127.0.0.1` 就是 Mac，真机上它是**手机自己**，
 * 所以同一个常量不可能两种场景都对。以前靠人手动
 * `wx.setStorageSync('api_base_override', ...)`，但手机上存储是另一份，
 * 在开发者工具里设的不会带过去 —— 真机第一次跑必然是「网络中断」。
 *
 * 现在的做法：进来先并发探 `/healthz`（后端健康检查，无需鉴权），谁通用谁。
 * 换网络后 Mac 的 IP 变了，只要往这里加一条，或继续用覆盖键强制指定。
 */
const DEV_LAN_CANDIDATES = ['http://192.168.1.29:8000', 'http://192.168.1.17:8000']

/** 探测超时。900ms 够局域网往返，又不至于让首屏白等 */
const PROBE_MS = 900

/** 本次冷启动已选定的地址；失败不缓存，下次进页面重试 */
let s_resolved = ''
let s_probing = null

function probe(base) {
  return new Promise((resolve) => {
    wx.request({
      url: base + '/healthz',
      method: 'GET',
      timeout: PROBE_MS,
      success: (res) => resolve(res.statusCode >= 200 && res.statusCode < 300),
      fail: () => resolve(false)
    })
  })
}

/**
 * 取一个**真的连得上**的接口根地址。网络层一律用这个，不要用 getApiBase()。
 *
 * 优先级：正式版固定 prod > 本地覆盖键 > 探测命中的候选 > 127.0.0.1。
 * 结果在本次冷启动内缓存；全部探测失败时**不缓存**，下次请求会再试一轮。
 */
function resolveApiBase() {
  if (ENV === 'prod') return Promise.resolve(API_BASE.prod)

  const override = readOverride()
  if (override) return Promise.resolve(override)

  if (s_resolved) return Promise.resolve(s_resolved)
  if (s_probing) return s_probing

  const list = DEV_LAN_CANDIDATES.concat([API_BASE.dev])
  s_probing = Promise.all(list.map(probe)).then((oks) => {
    s_probing = null
    const hit = list.filter((_, i) => oks[i])[0]
    if (hit) {
      s_resolved = hit
      console.log('[album] api base =', hit)
      return hit
    }
    // 全都不通：先按本机回环收尾，错误信息里会带上这个地址
    return API_BASE.dev
  })
  return s_probing
}

/** 接口路径（与 docs/电子相册开发文档.md §4.2 一一对应） */
const API = {
  login: '/v1/auth/wechat/login',
  refresh: '/v1/auth/refresh',
  householdMe: '/v1/households/me',
  assets: '/v1/assets',
  /** A03 六个固定规则视图；设备端只消费有序 asset_id，规则只在云端 */
  albumTemplates: '/v1/albums/templates',
  albumItems: (templateId) => `/v1/albums/${templateId}/items`,
  /** A02 收藏状态唯一写入口 */
  assetFavorite: (id) => `/v1/assets/${id}/favorite`,
  /** A06 感知哈希候选组：只读候选，确认删除仍走 assetDelete */
  duplicateCandidates: '/v1/assets/duplicate-candidates',
  /**
   * 软删一张照片。服务端同时作废所有指向它的未执行展示命令 ——
   * 否则相框上线后会先拉到那条命令、取图 404，白跑一趟还把屏刷成错误态。
   */
  assetDelete: (id) => `/v1/assets/${id}`,
  uploadTickets: '/v1/uploads/tickets',
  assetConfirm: (id) => `/v1/assets/${id}/confirm`,
  dialogQuery: '/v1/dialog/query',
  /**
   * 下发「当前展示哪张」（小程序 → 云）。202 受理，命令落 pending_command，
   * 再由 MQTT 通知设备拉 /v1/devices/pending —— 两个端点一个写一个读，不要混用。
   */
  deviceDisplay: (deviceId) => `/v1/devices/${deviceId}/display`,
  /** 家庭会话发起，生成一次性 6 位码（TTL 600s）供相框输入（小程序出码 / 相框输码） */
  deviceClaimCode: '/v1/devices/claim-code',
  /**
   * 解除绑定。服务端置 unbound_at 并清 secret_hash；
   * 相框下次拉 pending 得到 404，据此清掉本地准入窗口与缓存归属（设备侧自清理）。
   */
  deviceUnbind: (deviceId) => `/v1/devices/${deviceId}/unbind`,
  /** 设备侧拉取/ack（Device token 鉴权），小程序不调用，仅留作契约索引 */
  devicePending: '/v1/devices/pending',
  deviceAck: (commandId) => `/v1/devices/pending/${commandId}/ack`
}

/** 业务错误码 → 中文文案（开发文档 §6.2 一一对应，禁止合并） */
const UPLOAD_ERROR_TEXT = {
  HEIC_DECODE_FAIL: '这张 HEIC 格式无法转换',
  EXIF_INVALID: '照片信息损坏，无法读取',
  TOO_LARGE: '照片超过 30MB',
  UPLOAD_TIMEOUT: '上传超时',
  NETWORK: '网络中断',
  /*
   * 第 6 类：服务端故障（5xx / 票面异常 / 缺 ETag）。
   * 契约里的 5 类都是「用户可理解、可自行处理」的原因，服务端故障不属于其中任何一类。
   * 把它伪装成「网络中断」会让用户反复切网重试，所以单列，但同样可重试。
   * ⚠️ 设计稿 upload-v1.0.md §5 需补录此状态文案。
   */
  SERVER: '服务暂时不可用，请稍后再试',
  /*
   * 第 7 类：本地文件已失效（纯前端态，不来自服务端契约，也绝不上报）。
   * 触发场景：上次没传完，重进页面时系统已回收小程序临时文件 —— 三层派生图没了，
   * 既没法续传也没法重传，只能请用户重新选图。
   * 不给它一个明确文案，用户只会看到一张照片凭空消失。
   */
  SOURCE_LOST: '原图已失效，请重新选择'
}

/** 不可重试的错误码：界面给「移除」而非「重试」 */
const UPLOAD_ERROR_RETRYABLE = {
  HEIC_DECODE_FAIL: false,
  EXIF_INVALID: false,
  TOO_LARGE: false,
  UPLOAD_TIMEOUT: true,
  NETWORK: true,
  SERVER: true,
  // 本地文件已经没了，重试只会再失败一次
  SOURCE_LOST: false
}

/** 单张原始图上限 30MB，三层派生图合计上限 2MB（开发文档 §6.2） */
const LIMITS = {
  ORIGIN_MAX_BYTES: 30 * 1024 * 1024,
  DERIVED_MAX_BYTES: 2 * 1024 * 1024,
  CONCURRENT_UPLOAD: 3
}

/**
 * 三层派生图规格（开发文档 §6.2 + 技术方案 §149）
 *
 * L0：索引源。保原始比例，长边不超过 1024 且**不放大**（插值不增加信息，只增体积，
 *     还会让 content_sha256 依赖插值实现）。
 * L1：相框展示图。必须精确 800×480，设备端零二次缩放；默认完整适配留边，
 *     用户显式选填满或手动裁切时才按 5:3 裁切。
 * L2：结果列表缩略图。比例同 L1，0.4 倍。
 *
 * 三档统一压成 JPEG，重编码本身就是剥离 GPS / 设备标识 / 拍摄参数的唯一可靠手段。
 */
const LAYERS = {
  L0: { maxLongSide: 1024 },
  L1: { width: 800, height: 480 },
  L2: { width: 320, height: 192 }
}

/** JPEG 质量阶梯：三层合计超过 2MB 时逐级下调重编 */
const JPEG_QUALITY_LADDER = [0.82, 0.72, 0.62, 0.5]

/**
 * 相框 BLE 绑定页时序常量（album-ble）。
 *
 * 相框的 BLE 只在「需要配对的那一轮启动」里存在。app_main.c:187：
 *     need_ble = (net_init 返回 INVALID_STATE) || !net_is_paired()
 * 已绑定的机器上电直接跳过 ble_init（stage_skip name=ble reason=configured），
 * 35KB 整块还给麦克风 —— 所以**已绑定的相框根本不广播，扫不到是正常的**。
 * 配对成功后 on_pair_bound 起 pair_reboot 任务，PAIR_REBOOT_DELAY_MS=2000 后
 * esp_restart()，重启时 net_is_paired() 已为真，这次重启就是 BLE 的终点。
 * 注意别和组件内部行为混淆：app_ble.c 的 on_sync 确实无条件 advertise、断链后
 * 也会重播，但那是「已经被调起来之后」的行为，管不了「要不要起来」。
 * 排查「搜不到相框」的第一步就该确认：这台机器此前是否已经配对成功过。
 * 这组值只给绑定页编排用；UUID / MTU / STAGE / CODE 在 utils/ble-protocol.js 的 ALBUM_* 段。
 */
const ALBUM_BLE = {
  /** 扫不到设备多久后给可执行的提示：iOS 首次开适配器要 1~2s，太早提示等于误报 */
  SCAN_HINT_MS: 8000,
  /** 读 INFO / 等 STATUS 的窗口，与 album/utils/ble.js 的 INFO_WAIT_MS 同值 */
  STATUS_WAIT_MS: 3000,
  /** createBLEConnection 的 timeout，与 album/utils/ble.js 的 CONNECT_TIMEOUT_MS 同值 */
  CONNECT_TIMEOUT_MS: 12000,
  /** 固件在 EV_PAIR_BOUND 后 2s 重启回收 NimBLE（PAIR_REBOOT_DELAY_MS）；页面不据此开重连定时器 */
  REBOOT_GRACE_MS: 2000
}

module.exports = {
  ENV,
  ALBUM_BLE,
  API_BASE,
  getApiBase,
  resolveApiBase,
  DEV_LAN_CANDIDATES,
  API_BASE_OVERRIDE_KEY,
  API,
  UPLOAD_ERROR_TEXT,
  UPLOAD_ERROR_RETRYABLE,
  LIMITS,
  LAYERS,
  JPEG_QUALITY_LADDER
}
