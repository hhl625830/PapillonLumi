/**
 * auth.js — 登录态管理
 *
 * 契约（开发文档 §4.1）：
 *   小程序 Authorization: Bearer <session_jwt>，30min 有效，refresh 30d
 *
 * 注意：code 只能发到服务端换 session_key，前端不接触 session_key。
 */
const { API, resolveApiBase, DEV_FIXED_LOGIN_CODE } = require('./constants')

const STORAGE_KEY = 'session'

/**
 * 家庭纪元（epoch）：每次**登录 / 切换家庭 / 清空登录态**都 +1。
 *
 * 存在的理由：token 是「这一刻属于哪一户」的凭据，光换 token 不够 —— 换票之前
 * 已经发出去的请求仍带着旧 token 在路上，回来时会把上一户的数据画到这一户的界面上。
 * request.js 与 uploader.js 各自记住发请求时的 epoch，回来发现变了就丢弃结果。
 * 存进 storage 而不是只放内存：切后台被回收后重进也能挡住旧在途结果。
 */
const EPOCH_KEY = 'household_epoch'

/** needs_selection 时唯一允许落地的页面（登录入口不在这个小程序里，见下方 notifySelection） */
const HOUSEHOLD_SELECT_PAGE = '/album/pages/household/household'

/** 内存缓存的会话，避免每次请求读存储 */
let sessionCache = null
/** 并发登录去重：多个请求同时发现过期时只登录一次 */
let loginPromise = null
/** epoch 内存缓存；null = 还没读过 */
let epochCache = null
/** needs_selection 只跳一次，避免重试链把用户反复弹回选户页 */
let s_selectionNotified = false

function getSession() {
  if (sessionCache) return sessionCache
  sessionCache = wx.getStorageSync(STORAGE_KEY) || null
  return sessionCache
}

function getEpoch() {
  if (epochCache !== null) return epochCache
  const raw = wx.getStorageSync(EPOCH_KEY)
  epochCache = Number(raw) > 0 ? Number(raw) : 0
  return epochCache
}

/** 同步 +1；与 saveSession() 连用时两者之间**不得有 await**，否则会留下旧票窗口 */
function bumpEpoch() {
  epochCache = getEpoch() + 1
  wx.setStorageSync(EPOCH_KEY, epochCache)
  return epochCache
}

/** 切换/登录态作废后的统一错误：上层据此丢弃旧户结果，不当成网络故障重试 */
function householdChangedError() {
  const e = new Error('家庭已切换，这次操作已作废')
  e.code = 'HOUSEHOLD_SWITCHED'
  return e
}

/** needs_selection = 多户且未选：强制去选户页，绝不自动挑最早那一户 */
function notifySelection() {
  if (s_selectionNotified) return
  s_selectionNotified = true
  try {
    if (typeof wx.navigateTo === 'function') wx.navigateTo({ url: HOUSEHOLD_SELECT_PAGE })
  } catch (e) {
    console.warn('[auth] 跳转家庭选择页失败，用户可从「我的家」进入', (e && e.errMsg) || e)
  }
}

function getToken() {
  const s = getSession()
  return s && s.token ? s.token : ''
}

/** 提前 60s 视为过期，避免请求途中失效 */
function isExpired(session) {
  if (!session || !session.expires_at) return true
  return Date.now() >= session.expires_at - 60 * 1000
}

/**
 * 原子换票：先落存储再换内存引用，两步之间无 await —— 上传链路不可能读到
 * 「新 epoch + 旧 token」或「旧 epoch + 新 token」这种混合态。
 */
function saveSession(session) {
  const next = session || null
  wx.setStorageSync(STORAGE_KEY, next)
  sessionCache = next
  /* 会话里统一是 needsSelection；兼容直接传后端原样的 needs_selection */
  if (next && (next.needsSelection || next.needs_selection)) notifySelection()
  else s_selectionNotified = false
  return next
}

function clearSession() {
  bumpEpoch()
  sessionCache = null
  wx.removeStorageSync(STORAGE_KEY)
}

/**
 * 把登录 / refresh / switch / accept 的响应收敛成同一份会话形状。
 * refresh 响应通常不带家庭字段，必须沿用上一份，不能因为续个期就把当前户清空。
 */
function sessionFrom(res, prev) {
  const body = res || {}
  const old = prev || {}
  const tokens = body.tokens || body
  if (!tokens.token) {
    const e = new Error('响应缺少 token')
    e.code = 'SERVER'
    throw e
  }
  return {
    token: tokens.token,
    refreshToken: tokens.refresh_token || old.refreshToken || '',
    expires_at: Date.now() + (tokens.expires_in || 1800) * 1000,
    householdId: body.household_id || old.householdId || '',
    householdName: body.household_name || old.householdName || '',
    needsSelection: body.needs_selection === undefined
      ? !!old.needsSelection
      : !!body.needs_selection
  }
}

/**
 * 切换家庭：换票 + 抬 epoch 在同一个同步块里完成。
 * 调用方负责在成功后再清设备缓存与在途上传 —— 失败时什么都不动，旧的当前户继续可用。
 */
function applySwitch(res) {
  const session = sessionFrom(res, getSession())
  /* 切换成功本身就是「已选定」；后端没回这个字段时也按已选定处理 */
  session.needsSelection = !!(res && res.needs_selection === true)
  bumpEpoch()
  saveSession(session)
  return session
}

/** 邀请加入成功同样会重签会话（后端返回 tokens），按切换同一口径处理 */
function applyInviteAccept(res) {
  return applySwitch(res)
}

function wxLogin() {
  // 联调固定身份：wx.login 的 code 是一次性随机码，后端 mock 据此派生 openid
  // 会每次登录都变 → 每次新建家庭。填了固定值后同一 code 恒得同一 openid。
  if (DEV_FIXED_LOGIN_CODE) return Promise.resolve(DEV_FIXED_LOGIN_CODE)
  return new Promise((resolve, reject) => {
    wx.login({
      success: (res) => (res.code ? resolve(res.code) : reject(new Error('wx.login 未返回 code'))),
      fail: reject
    })
  })
}

/** 裸请求，不经过 request.js，避免与其循环依赖 */
function post(path, data, headers) {
  /* 登录也必须走探测后的地址：真机直连 127.0.0.1 会连到手机自己，
   * 表现是「一进小程序就白屏/全页网络中断」，连错误都拿不到 */
  return resolveApiBase().then((base) => new Promise((resolve, reject) => {
    wx.request({
      url: base + path,
      method: 'POST',
      data,
      header: Object.assign({ 'Content-Type': 'application/json' }, headers),
      timeout: 15000,
      success: (res) => {
        if (res.statusCode >= 200 && res.statusCode < 300) resolve(res.data)
        else reject(Object.assign(new Error('登录失败'), { statusCode: res.statusCode, body: res.data }))
      },
      fail: reject
    })
  }))
}

/** 用 code 换会话 */
async function login() {
  const code = await wxLogin()
  const res = await post(API.login, { code })
  // 全新登录可能落到另一户（上次会话已失效），抬 epoch 让旧在途结果作废
  bumpEpoch()
  /* 新登录是新的身份事实：不带旧户字段过来，否则换账号后还显示上一户 */
  const session = sessionFrom(res, null)
  saveSession(session)
  return session
}

/** 用 refresh_token 续期 */
async function refresh() {
  const s = getSession()
  if (!s || !s.refreshToken) return login()
  /*
   * 续期是「旧身份的一次异步往返」，回包可能在用户切户之后才到。
   * 记下发起时的 epoch；回包时若已切户，这次续期属于刚离开的户 ——
   * 它的 token 与 household_name 都不能覆盖当前会话，直接放弃写入。
   */
  const epochAtStart = getEpoch()
  const res = await post(API.refresh, { refresh_token: s.refreshToken })
  if (getEpoch() !== epochAtStart) return getSession()
  /* 续期只换票、不换户：不 bump epoch，也不改 householdId / householdName。 */
  const session = sessionFrom(res, s)
  saveSession(session)
  return session
}

/**
 * 强制换一张令牌，**不看本地有效期**。并发调用只打一次。
 *
 * 服务端回 401 时本地 expires_at 完全可能还在未来：密钥轮换、家庭重新绑定、
 * 服务端主动吊销都会这样。按有效期判断会返回**同一个** token，重试必然再次 401
 * —— 用户看到的是「怎么点都失败，杀掉小程序重进才好」。
 * 所以 401 这条路径必须绕过 isExpired 直接换票，refresh_token 也废了才回落到重新登录。
 */
function refreshNow() {
  if (!loginPromise) {
    const s = getSession()
    loginPromise = (s && s.refreshToken ? refresh() : login())
      .catch(() => login())
      .finally(() => {
        loginPromise = null
      })
  }
  return loginPromise
}

/** 保证有可用会话；并发调用只登录一次 */
function ensureSession() {
  const s = getSession()
  if (s && !isExpired(s)) return Promise.resolve(s)
  return refreshNow()
}

module.exports = {
  getToken,
  getSession,
  saveSession,
  clearSession,
  ensureSession,
  refreshNow,
  login,
  /* 多家庭身份：epoch 是「当前票属于哪一户」的代际号 */
  getEpoch,
  bumpEpoch,
  applySwitch,
  applyInviteAccept,
  householdChangedError,
  sessionFrom,
  HOUSEHOLD_SELECT_PAGE
}
