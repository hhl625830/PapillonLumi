/**
 * command.js — 命令下发：把「设为相框当前照片」写成一条设备待执行命令
 *
 * 契约链路（技术方案 §7「设备不接收图片 URL」，开发文档 §4.2 / §4.3）：
 *   1. 小程序 POST /v1/devices/{device_id}/display {asset_id, display_policy, ttl_s}
 *   2. 服务端校验归属 + 绑定 → 写 pending_command → MQTT 发 {command_id, generation}
 *   3. 设备 GET /v1/devices/pending 取任务 → 换 L1 短时效凭证 → 下载 → POST ack
 *
 * 三条边界，前端必须守住：
 *   - **离线不是失败**：命令照样落库，设备上线后自己拉。离线给「等上线」提示，不给「设置失败」。
 *   - **不猜成功**：只有服务端受理（202 且回 command_id）才算成功，本地不留「假装已设置」的乐观态。
 *   - **一次点击一条命令**：重复点同一张不再发，避免 generation 空转把设备刷成幻灯片。
 */
const { API } = require('./constants')
const { get, post } = require('./request')

/** 本期只有一个策略：单张替换当前画面。真正的播放列表是另一条产品线，不预留假字段 */
const DISPLAY_POLICY = 'single'

/**
 * 命令有效期 24h（服务端写入 expires_at，设备侧按此丢弃过期命令）。
 * 取 24h 的理由：设备离线可能持续几天，但隔了三天突然亮出一张「昨天点的」照片是惊吓不是惊喜；
 * 一天之内上线补显示符合预期，超过就当作过期，用户重新点一次成本极低。
 */
const DISPLAY_TTL_S = 24 * 3600

/** 设备摘要缓存 5min：足够让连续几次点击不再打 /households/me，又不会把解绑信息缓存太久 */
const DEVICE_CACHE_MS = 5 * 60 * 1000

let deviceCache = null
let devicePromise = null

function fail(code, message) {
  const e = new Error(message || code)
  e.code = code
  return e
}

/**
 * 设备选择（V1.4 §3.1.7，本节标为「这条是真 bug」）。
 *
 * 旧实现是「在线优先」（`online[0] || list[0]`）：一户两台相框、第一台离线时，
 * 用户明明在看第一台，命令却会被推到第二台 —— **照片推到了他没在看的设备上**。
 * 所以优先级改成：
 *   1. **当前查看的那台**（`app.globalData.currentDeviceId` 命中）——用户在小程序里
 *      看到的相框条是哪台，推的就是哪台（会话级，不落盘；页面重进默认 devices[0]）；
 *   2. 其次在线的那台（1 台家庭的默认路径完全不变：currentDeviceId 未设置 → 命中不到）；
 *   3. 最后 `devices[0]`（与后端排序一致，至少行为可预期）。
 *
 * @param {{devices?: Array<object>}} household GET /v1/households/me 的响应体
 * @returns {{deviceId: string, name: string, online: boolean}}
 * @throws {Error} code=NO_DEVICE 家庭下没有任何设备
 */
function pickDevice(household) {
  const list = (household && household.devices) || []
  if (list.length === 0) throw fail('NO_DEVICE', '家庭下没有设备')

  const app = typeof getApp === 'function' ? getApp() : null
  const currentId = (app && app.globalData && app.globalData.currentDeviceId) || ''
  const current = currentId ? list.find((d) => d && d.device_id === currentId) : null

  const online = list.filter((d) => d && d.online)
  const d = current || online[0] || list[0]
  return {
    deviceId: d.device_id || '',
    name: d.name || '相框',
    online: !!d.online
  }
}

/** 复用 app.globalData 里首页已拉到的家庭摘要，避免进 chat 页再打一次 */
function householdFromApp() {
  const app = typeof getApp === 'function' ? getApp() : null
  const h = app && app.globalData && app.globalData.household
  return h && h.devices && h.devices.length ? h : null
}

/**
 * 取当前设备（带缓存与并发去重）。
 * force=true 用于收到 DEVICE_NOT_FOUND 后重取一次，避免拿到已被解绑的旧摘要。
 */
function ensureDevice(force) {
  if (!force && deviceCache && Date.now() - deviceCache.at < DEVICE_CACHE_MS) {
    return Promise.resolve(deviceCache.value)
  }
  if (devicePromise) return devicePromise

  const cached = force ? null : householdFromApp()
  devicePromise = (cached ? Promise.resolve(cached) : get(API.householdMe))
    .then((household) => {
      const device = pickDevice(household)
      deviceCache = { at: Date.now(), value: device }
      return device
    })
    .finally(() => {
      devicePromise = null
    })

  return devicePromise
}

function resetCache() {
  deviceCache = null
  devicePromise = null
  /*
   * 首页写进 globalData 的那份摘要也要一起作废：它不含刚绑上的新相框，
   * 留着会让 ensureDevice() 优先命中它、继续选中旧设备 —— 照片就发错相框了。
   */
  const app = typeof getApp === 'function' ? getApp() : null
  if (app && app.globalData) app.globalData.household = null
}

function normalizePush(res, device) {
  const body = res || {}
  if (!body.command_id) {
    // 没有 command_id 就没有可追溯的命令，不能当成功
    throw fail('SERVER', '响应缺少 command_id')
  }
  return {
    commandId: body.command_id,
    deviceId: device.deviceId,
    generation: typeof body.generation === 'number' ? body.generation : 0,
    accepted: body.accepted !== false,
    // 服务端没回 device_online 时退到本地摘要：两者都可能过期，但比默认 true 更保守
    deviceOnline: typeof body.device_online === 'boolean' ? body.device_online : !!device.online,
    expiresAt: body.expires_at || '',
    /*
     * 服务端 202 回执里的受理时刻，晚到栅栏（契约 §2 第 9 行）要用它：
     * `now_showing.since >= created_at` 才敢把 accepted 收敛成 shown。
     * **必须用服务端给的时刻，绝不本地 new Date()**：客户端时钟不可信，
     * 而且重复点击时服务端回的是**原命令**的 created_at（duplicate 分支），
     * 自己造时间会让晚到栅栏在重放时误判。老后端没有这个字段 → 空串，
     * display-poll 据此关闭栅栏（新增字段一律可选）。
     */
    createdAt: body.created_at || '',
    duplicate: !!body.duplicate
  }
}

/**
 * 下发「显示这张照片」命令。
 * @param {{assetId: string, turnId?: string}} options
 * @returns {Promise<{commandId:string, generation:number, accepted:boolean,
 *                    deviceId:string, deviceOnline:boolean, expiresAt:string,
 *                    createdAt:string, duplicate:boolean}>}
 *          createdAt 来自服务端 202 回执；重复点击回原命令的受理时刻，
 *          调用方必须把它原样交给 display-poll.start() 作为晚到栅栏的时间基准。
 */
async function pushDisplay(options) {
  const assetId = options && options.assetId
  if (!assetId) throw fail('INVALID_ARGUMENT', '缺少 asset_id')

  const device = await ensureDevice()
  if (!device.deviceId) throw fail('NO_DEVICE', '设备缺少 device_id')

  const body = {
    asset_id: assetId,
    display_policy: DISPLAY_POLICY,
    ttl_s: DISPLAY_TTL_S
  }
  // turn_id 只用于服务端把命令和当轮检索串起来做问题定位，不参与业务判定
  if (options.turnId) body.turn_id = options.turnId

  const res = await post(API.deviceDisplay(device.deviceId), body)
  return normalizePush(res, device)
}

/* ================= 文案映射 ================= */

const TOAST = {
  NO_DEVICE: '还没有绑定相框',
  DEVICE_NOT_FOUND: '相框已被解绑',
  ASSET_NOT_FOUND: '这张照片已不在相册里',
  RATE_LIMITED: '操作太频繁，请稍后重试',
  INVALID_ARGUMENT: '设置失败，请重试',
  AUTH: '登录已失效，请重新进入小程序',
  NETWORK: '网络中断，请重试',
  /*
   * 地址探测全灭：这不是「网络中断」。全候选都没人应答，切网重试毫无意义，
   * 说成「网络中断」会把人送去反复开关 Wi-Fi —— 而那从来不是成因。
   * 首页用的是同一套判据，两处文案必须一致，否则同一个故障两种说法。
   */
  BACKEND_UNREACHABLE: '没找到后端服务，确认已启动',
  /*
   * 有人在应答但健康检查没过（后端自己坏了，或该端口被别的应用占着）。
   * 和上面分开：一个要「去启动」，一个要「去看后端日志 / 查端口占用」。
   */
  BACKEND_UNHEALTHY: '后端服务异常，请稍后再试',
  SERVER: '服务暂时不可用，请稍后再试',
  UNKNOWN: '设置失败，请重试'
}

/** 可重试的码：界面保留按钮，其余（解绑、照片被删）重试只会再失败一次 */
const RETRYABLE = {
  RATE_LIMITED: true,
  NETWORK: true,
  BACKEND_UNREACHABLE: true,
  BACKEND_UNHEALTHY: true,
  SERVER: true,
  UNKNOWN: true
}

function resolveCode(err) {
  if (!err) return 'UNKNOWN'
  if (err.code && TOAST[err.code]) return err.code
  const s = err.statusCode || 0
  if (s === 401 || s === 403) return 'AUTH'
  /*
   * display 是设备维度端点：服务端校验 asset 归属时若照片已删会带 code=ASSET_NOT_FOUND，
   * 上面按 code 优先已接住。剩下**不带业务 code 的 404 基本都是设备已解绑**，
   * 旧的兜底把它说成「照片不在相册里」，既不重置设备缓存，用户也会一直点一直失败。
   */
  if (s === 404) return 'DEVICE_NOT_FOUND'
  if (s === 429) return 'RATE_LIMITED'
  if (s >= 500) return 'SERVER'
  if (err.code === 'NETWORK' || s === 0) return 'NETWORK'
  return 'UNKNOWN'
}

/** 统一错误出口：页面只读 { code, toast, retryable }，不自己拼文案 */
function describeError(err) {
  const code = resolveCode(err)
  return {
    code,
    toast: TOAST[code] || TOAST.UNKNOWN,
    retryable: !!RETRYABLE[code]
  }
}

/**
 * 成功提示。同一动作三种事实，不能合成一句：
 *   - 离线：命令进了队列，等相框上线才执行
 *   - 在线：命令只是「受理」，相框还要等下一次轮询才拿到（3s 一轮）+ 下载 1~2s
 *
 * 在线这句**绝不能写「已设为相框当前照片」**。真机症状：用户看到「已设置」→ 抬头看
 * 相框没变 → 以为没生效 → 再点一次，而第二下恰好赶上轮询，于是稳定复现成
 * 「要点两下才切」。写成「几秒内显示」既是真的，也顺手拦掉了重复点击。
 */
function toastFor(res) {
  return res && res.deviceOnline === false
    ? '相框当前离线，联网后会自动显示'
    : '已发送，相框几秒内显示'
}

/** 按钮完成态文案：同上，在线也只能说「已发送」——受理 ≠ 已经亮起来 */
function pushedText(res) {
  return res && res.deviceOnline === false ? '已排队，等相框上线' : '已发送，稍后显示'
}

module.exports = {
  DISPLAY_POLICY,
  DISPLAY_TTL_S,
  ensureDevice,
  pushDisplay,
  describeError,
  toastFor,
  pushedText,
  pickDevice,
  resetCache
}
