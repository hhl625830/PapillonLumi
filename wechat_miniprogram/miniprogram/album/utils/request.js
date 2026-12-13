/**
 * request.js — 网络层
 *
 * 三条硬约束（来自技术方案与开发文档 §4.1）：
 *   1. household_id 一律由会话派生，请求体出现即拒绝 —— 这里做前端拦截
 *   2. 写接口必须带 Idempotency-Key，重放返回首次结果
 *   3. token 过期自动续期，只重试一次
 */
const { resolveApiBase, resetResolvedBase, ENV, API } = require('./constants')
const { callContainer } = require('./cloud-call')
const auth = require('./auth')

const FORBIDDEN_KEYS = ['household_id', 'householdId']

/** 递归检查请求体是否混入归属字段（深度限制 4 层足够覆盖业务结构） */
function hasHouseholdId(obj, depth = 0) {
  if (!obj || typeof obj !== 'object' || depth > 4) return false
  return Object.keys(obj).some(
    (k) => FORBIDDEN_KEYS.indexOf(k) >= 0 || hasHouseholdId(obj[k], depth + 1)
  )
}

/** 幂等键：时间戳 + 随机串，同一次写操作的多次重试复用同一个 */
function makeIdempotencyKey() {
  return 'mp_' + Date.now() + '_' + Math.random().toString(36).slice(2, 10)
}

function buildError(statusCode, body) {
  const err = new Error((body && body.message) || '请求失败')
  err.statusCode = statusCode
  err.code = (body && body.code) || 'UNKNOWN'
  err.traceId = (body && body.trace_id) || ''
  return err
}

/** 上一次提示过的地址：连不上时只提示一次，别把 Console 刷满 */
let s_hintedBase = ''

function doRequest(options) {
  const { path, method = 'GET', data, header = {}, idempotencyKey } = options
  const token = auth.getToken()

  const headers = Object.assign(
    { 'Content-Type': 'application/json' },
    token ? { Authorization: 'Bearer ' + token } : {},
    method !== 'GET' && idempotencyKey ? { 'Idempotency-Key': idempotencyKey } : {},
    header
  )

  /* 地址要先探测再发请求：真机上 127.0.0.1 是手机自己，直连必然失败。
   * resolveApiBase() 只在本次冷启动的第一次请求上真正探测，之后走缓存。
   * 全部地址都探不通时它会 reject（code=BACKEND_UNREACHABLE，带 tried 列表），
   * 这里直接放行该错误 —— 它不是「网络中断」，而是「没找到后端」。 */
  return resolveApiBase().then((base) => new Promise((resolve, reject) => {
    const onResponse = (res) => {
      if (res.statusCode >= 200 && res.statusCode < 300) {
        resolve(res.data)
        return
      }
      reject(buildError(res.statusCode, res.data))
    }

    /* 正式版走微信私有链路：path 不带 host，resolveApiBase() 返回 '' 只是标记。
     * JWT 仍由 auth.getToken() 放在 Authorization 头里，平台注入的 X-WX-OPENID 本期不接。
     * 401 → refreshNow() → 重试一次的契约在 request() 里，完全没动。 */
    if (ENV === 'prod') {
      callContainer({ path, method, data, header: headers }).then(onResponse, (err) => {
        const e = err && err.code ? err : new Error('网络中断')
        if (!e.code) {
          e.code = 'NETWORK'
          e.statusCode = 0
        }
        e.baseUrl = 'cloud://' + path
        reject(e)
      })
      return
    }

    wx.request({
      url: base + path,
      method,
      data,
      header: headers,
      timeout: 15000,
      success: onResponse,
      fail: (err) => {
        const e = new Error('网络中断')
        e.code = 'NETWORK'
        e.statusCode = 0
        e.raw = err
        /* 把实际用的地址带出去：以前只有一句「网络中断」，分不清是后端没起、
         * IP 变了，还是手机不在同一网络 —— 三种原因的排查方向完全不同。 */
        e.baseUrl = base
        /* 探测时通、真请求时不通：后端可能刚重启、或换了端口/IP。
         * 作废缓存地址，下一次（下拉重试）重新探一轮，而不是钉在死地址上。 */
        resetResolvedBase()
        if (s_hintedBase !== base) {
          s_hintedBase = base
          console.warn(
            '[album] 连不上 ' + base +
            '：确认后端已启动；手机需与 Mac 同一 Wi-Fi；真机调试需勾选「不校验合法域名」'
          )
        }
        reject(e)
      }
    })
  }))
}

/** needs_selection 期间只允许这些端点：选户流程自身、续期、邀请加入 */
function isSelectionPath(path) {
  const p = String(path || '')
  return (
    p === API.householdsMine ||
    p === API.householdSwitch ||
    p === API.refresh ||
    p === API.login ||
    /^\/v1\/households\/invites\//.test(p)
  )
}

function request(options) {
  /*
   * 还没选当前家就不发业务请求：否则选户页背后的首页可能先把另一户的照片
   * 渲染出来，用户点选后界面一闪，等于把「禁止自动挑最早户」变成了「先偷看再挑」。
   */
  const session = auth.getSession()
  if (session && session.needsSelection && !isSelectionPath(options.path)) {
    const e = new Error('请先选择当前家')
    e.code = 'NEED_SELECTION'
    return Promise.reject(e)
  }

  if (options.data && hasHouseholdId(options.data)) {
    return Promise.reject(
      new Error('禁止在请求体传入 household_id：归属一律由会话派生（开发文档 §4.1）')
    )
  }

  const idempotencyKey = options.method && options.method !== 'GET'
    ? options.idempotencyKey || makeIdempotencyKey()
    : undefined

  /*
   * 发请求前记下家庭纪元。切换家庭会抬 epoch 并原子换票；这条请求无论成功、
   * 失败还是正在 401 换票途中，只要纪元变了就一律作废 —— 否则上一户的响应
   * 会画到这一户的界面上，或者用新票重发一条本属于旧户的写操作。
   */
  const epochAtStart = auth.getEpoch()
  const guard = (value) => {
    if (auth.getEpoch() !== epochAtStart) throw auth.householdChangedError()
    return value
  }

  return doRequest(Object.assign({}, options, { idempotencyKey }))
    .then(guard)
    .catch((err) => {
      /* 纪元变了优先于任何 HTTP 错误：401 也不能触发换票重试 */
      if (auth.getEpoch() !== epochAtStart) throw auth.householdChangedError()
      /*
       * 401 一律强制换票，不看本地有效期。
       *
       * 本地 expires_at 只是「我们以为的有效期」：密钥轮换、家庭重新绑定、服务端吊销
       * 都会让一张本地看着还新鲜的令牌直接失效。此时走 ensureSession() 会原样返回
       * 同一个 token，重试必然再 401 —— 用户看到的是「怎么点都失败」。
       */
      if (err.statusCode === 401 && !options._retried) {
        return auth
          .refreshNow()
          .then(() => {
            /*
             * 换票期间用户切了户：此时手上的会话已经是新户的票，
             * 拿它重发一条属于旧户的写操作只会把数据写错户 —— 直接作废。
             * 这一检查必须在 doRequest **之前**，等回包再 guard 就晚了。
             */
            if (auth.getEpoch() !== epochAtStart) throw auth.householdChangedError()
            return doRequest(Object.assign({}, options, { idempotencyKey, _retried: true }))
          })
          .then(guard)
      }
      throw err
    })
}

function get(path, data) {
  return request({ path, method: 'GET', data })
}

function post(path, data, options = {}) {
  return request(Object.assign({ path, method: 'POST', data }, options))
}

/**
 * PUT。
 *
 * ⚠ 微信 `wx.request` 的合法 method 只有 OPTIONS / GET / HEAD / POST / PUT /
 * DELETE / TRACE / CONNECT —— **没有 PATCH**。语义上「只改一个字段」本该用
 * PATCH，但客户端根本发不出来，所以后端把这类接口都收敛到 PUT。
 */
function put(path, data, options = {}) {
  return request(Object.assign({ path, method: 'PUT', data }, options))
}

/**
 * DELETE。没有请求体，但要带幂等键：中间层重发同一个 DELETE 不该被当成两次删除。
 * 服务端对已删资产一律返回 404，不做「已删也返回成功」的伪装（见 gallery 的收尾逻辑）。
 */
function del(path) {
  return request({ path, method: 'DELETE' })
}

module.exports = {
  request,
  get,
  post,
  put,
  del,
  makeIdempotencyKey
}
