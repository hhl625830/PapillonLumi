/**
 * display-poll.js — 「命令已发出 → 相框已上屏」的对账循环（§7.2）
 *
 * 预览页使用的唯一轮询实现。
 *
 * 轮询只发生在用户明确操作后的预览页。首页读取这份共享状态，不另发命令；
 * 上传完成不启动显示轮询。
 *
 * 职责边界（三者严格分工，互不越界）：
 *   display-state.js  纯判定，无 IO 无定时器          ← 判
 *   本模块            只负责「什么时候去问、问几次」  ← 问
 *   各页 applyDisplayState()  只负责「结论怎么显示」  ← 画
 *
 * 所以这里**一个 if 判定都不写**（除了「跑满 4 次仍失败」这条时序规则），
 * 也**不碰 setData**。
 */
const { decide, MAX_ATTEMPT } = require('./display-state')

/** 4 次对账的时点。 */
const POLL_OFFSETS_MS = [2000, 6000, 14000, 30000]

/**
 * @param {object} opts
 * @param {() => Promise<object>} opts.fetchHousehold 拉 GET /v1/households/me（由页面注入，本模块不碰网络层）
 * @param {(verdict: object) => void} opts.onVerdict 拿到结论后怎么渲染（页面自己的 applyDisplayState）
 * @param {string} [opts.tag] console 前缀
 * @param {() => boolean} [opts.isAlive] 页面是否还活着（onUnload 后不再回写，避免 setData on unmounted page）
 * @returns {{start: Function, stop: Function, assetId: Function, polls: Function}}
 */
function createTracker(opts) {
  const o = opts || {}
  if (typeof o.fetchHousehold !== 'function') {
    throw new Error('createTracker: fetchHousehold 必填')
  }
  const fetchHousehold = o.fetchHousehold
  const onVerdict = typeof o.onVerdict === 'function' ? o.onVerdict : function () {}
  const tag = o.tag || 'display'
  const isAlive = typeof o.isAlive === 'function' ? o.isAlive : function () { return true }
  /* 测试用压缩时序；生产路径永远走 POLL_OFFSETS_MS */
  const offsets = Array.isArray(o.offsets) && o.offsets.length ? o.offsets : POLL_OFFSETS_MS

  /** 当前在追的那张。换张时旧定时器必须全部失效 */
  let current = ''
  let currentDeviceId = ''
  /** 已经拿到的对账结果，按 attempt 递增喂给 decide() */
  let polls = []
  let timers = []
  let stopped = true

  function stop() {
    timers.forEach((t) => clearTimeout(t))
    timers = []
    stopped = true
  }

  /**
   * 结论落地：先写 globalData（任何页面 onShow 都能读到，§7.2 跨页记忆），
   * 再交给页面渲染。终态立刻停表，不等第 4 次。
   */
  function emit(verdict) {
    const state = (verdict && verdict.state) || 'timeout'
    const app = typeof getApp === 'function' ? getApp() : null
    if (app && app.globalData) {
      app.globalData.displayState = { assetId: current, state, at: Date.now() }
    }
    onVerdict(verdict)
    if (!verdict || !verdict.continuePolling) stop()
  }

  async function tick(wantAssetId, attempt) {
    /* 三道闸：已停表 / 已经换了目标 / 页面已卸载 —— 任一命中都不许再发请求 */
    if (stopped || current !== wantAssetId || !isAlive()) return

    let poll = null
    try {
      const household = await fetchHousehold()
      const devices = (household && household.devices) || []
      const device = currentDeviceId
        ? devices.find((candidate) => candidate && candidate.device_id === currentDeviceId)
        : devices[0]
      poll = {
        attempt,
        nowShowingAssetId: (device && device.now_showing && device.now_showing.asset_id) || '',
        /* 没有 devices[] 就没有「在线」可言；那属于未绑定，交给下发时的 reject 分支，不在这里猜 */
        deviceOnline: device ? !!device.online : false
      }
    } catch (err) {
      console.error('[' + tag + '] 对账失败 attempt=' + attempt, (err && err.code) || err)
    }

    /* await 期间可能已经换人/卸载，重新过闸 */
    if (stopped || current !== wantAssetId || !isAlive()) return

    if (!poll) {
      /*
       * 单次请求失败**不改判**：下一轮再试。
       * 跑满 4 次仍一次都没成功，才认「超时」—— 否则网络抖一下，
       * 一张其实已经上屏的照片就会被说成「没发出去」。
       */
      if (attempt >= MAX_ATTEMPT) {
        emit({ state: 'timeout', text: '', canRetry: true, continuePolling: false })
      }
      return
    }

    polls.push(poll)
    emit(decide({ wantAssetId, polls }))
  }

  function start(assetId, deviceId) {
    stop()
    current = assetId || ''
    currentDeviceId = deviceId || ''
    polls = []
    stopped = false
    timers = offsets.map((offset, i) =>
      setTimeout(() => tick(current, i + 1), offset)
    )
  }

  return {
    start,
    stop,
    assetId: () => current,
    /** 仅供测试观察对账次数，页面代码不该读它 */
    polls: () => polls
  }
}

module.exports = { createTracker, POLL_OFFSETS_MS }
