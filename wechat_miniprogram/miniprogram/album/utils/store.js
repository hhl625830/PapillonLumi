/**
 * store.js — 跨页面的「数据已变」信号
 *
 * 单例状态只能放 app.globalData，但让每个页面直接读写它，副作用会散成一片没有契约的
 * if。这里只收敛一件事：某个页面的写操作改了服务端数据，用它告诉下一个回到前台的页面
 * 「你手上的列表可能过期了」。
 *
 * 用时间戳而不是布尔：布尔会被先 onShow 的任意页面消费掉，后到的页面拿不到；
 * 时间戳可以和页面自己的「上次加载时间」比较，谁真的过期就对谁生效。
 *
 * 目前三个生产方：
 *   - gallery 删除照片（不标记的话，返回首页那张被删的照片还挂在「最近照片」里）
 *   - upload 单张传完（不标记的话，传完切回首页看不到刚传的那张，得等 30s 节流过期）
 *   - bind 绑定成功（不标记的话，绑完回首页 30s 内仍显示「还没有连接相框 / 去连接」，
 *     用户点进去又被引导配网 —— 「已绑定却反复要求配网」的最后一环）
 */
function globals() {
  const app = typeof getApp === 'function' ? getApp() : null
  return app && app.globalData ? app.globalData : null
}

/** 标记「照片集合变了」 */
function markAssetsChanged() {
  const g = globals()
  if (g) g.assetsChangedAt = Date.now()
}

/** since 之后是否发生过变化；页面传自己的 _lastLoadAt */
function assetsChangedAfter(since) {
  const g = globals()
  if (!g) return false
  return (g.assetsChangedAt || 0) > (since || 0)
}

/* ---------------------------------------------------------------- 本机相框记忆
 *
 * 只用于「devices[] 为空时说哪句文案」：说过连过的相框 vs 从来没连过。
 * 三条纪律：
 *   · **不上传**、不作为任何绑定判据（绑定只认服务端 devices[]）；
 *   · 主动解绑 / 转赠成功时必须清掉 —— 用户是自己删的，不是"丢了一台相框"，
 *     留着会让首页说「没找到之前那台相框」，等于替用户记错了他做过的事；
 *   · 宿主缺 storage 能力时一律静默降级（测试桩、部分基础库），不许把整页带崩。
 */
const LAST_FRAME_KEY = 'last_known_frame'

function safeGet(key) {
  if (typeof wx === 'undefined' || typeof wx.getStorageSync !== 'function') return ''
  try {
    return wx.getStorageSync(key)
  } catch (err) {
    return ''
  }
}

function safeSet(key, value) {
  if (typeof wx === 'undefined' || typeof wx.setStorageSync !== 'function') return
  try {
    wx.setStorageSync(key, value)
  } catch (err) {
    /* 写失败只影响下一次的文案分支，不值得打断当前渲染 */
  }
}

/** 读记忆；没有 / 形状不对一律返回 null（不猜、不继承半个对象） */
function readLastFrame() {
  const raw = safeGet(LAST_FRAME_KEY)
  if (!raw || typeof raw !== 'object' || !raw.name) return null
  return { name: String(raw.name), lastSeenAt: raw.lastSeenAt || 0 }
}

/** 记住这台相框（只用于选文案） */
function writeLastFrame(device) {
  if (!device) return
  safeSet(LAST_FRAME_KEY, { name: device.name || '相框', lastSeenAt: Date.now() })
}

/** 主动解绑 / 转赠成功后必须调用 */
function clearLastFrame() {
  if (typeof wx === 'undefined' || typeof wx.removeStorageSync !== 'function') return
  try {
    wx.removeStorageSync(LAST_FRAME_KEY)
  } catch (err) {
    /* 同上：清不掉只是下次文案偏保守，不影响正确性 */
  }
}

module.exports = {
  markAssetsChanged,
  assetsChangedAfter,
  LAST_FRAME_KEY,
  readLastFrame,
  writeLastFrame,
  clearLastFrame
}
