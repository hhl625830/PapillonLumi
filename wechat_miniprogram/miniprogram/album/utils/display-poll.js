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
 * V1.7 P0-2：对账结论改由 `deriveDisplayState()` 给出契约五态 + 文案键；
 * 但**保留**老形状响应（没有 `last_command` 字段）的 `decide()` 路径，
 * 这样既有 335 条单测与老后端行为都不回归。判据只有一处："字段在不在"。
 *
 * `offline` / `timeout` 是本地终态，不混进契约五态：
 *   - 发送时 / 轮询中设备不在线 → offline（常态，不是错误）；
 *   - 单次请求失败**不改判**，4 次全失败才 timeout（网络抖一下不能说"没发出去"）。
 */
const { decide, deriveDisplayState, MAX_ATTEMPT } = require('./display-state')

/** 4 次对账的时点。生产永远走这组；测试可注入 offsets 压缩到毫秒级。 */
const POLL_OFFSETS_MS = [2000, 6000, 14000, 30000]

/** 契约 §6：accepted 长期不变时只改本地文案，**不改 state** */
const ACCEPTED_STALL_COUNT = 30
const STALL_TEXT = '相框暂无响应，请重试'

/** 本地终态的统一形状（与契约视图同字段，页面不必分支） */
function localVerdict(state) {
  const retryable = state === 'timeout'
  return {
    state,
    copyKey: null,
    text: retryable ? '相框还没换图' : '相框离线，联网后会显示',
    retryable,
    countsAsFailure: false,
    tone: retryable ? 'warning' : 'neutral',
    /* LEGACY 字段：既有单测与页面据此决定是否停表 */
    canRetry: retryable,
    continuePolling: false
  }
}

/** 契约 §6 的终止条件：shown / not_shown(带 reason) / expired 即停 */
function shouldContinue(state) {
  return state === 'accepted' || state === 'not_sent' || state === 'browsing'
}

/**
 * @param {object} opts
 * @param {() => Promise<object>} opts.fetchHousehold 拉 GET /v1/households/me（由页面注入，本模块不碰网络层）
 * @param {(verdict: object) => void} opts.onVerdict 拿到结论后怎么渲染（页面自己的 applyDisplayState）
 * @param {string} [opts.tag] console 前缀
 * @param {() => boolean} [opts.isAlive] 页面是否还活着（onUnload 后不再回写）
 * @param {number[]} [opts.offsets] 测试用压缩时序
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
  const offsets = Array.isArray(o.offsets) && o.offsets.length ? o.offsets : POLL_OFFSETS_MS

  /** 当前在追的那张与它的受理时刻。换张时旧定时器必须全部失效 */
  let current = ''
  let currentDeviceId = ''
  let currentCreatedAt = ''
  /** accepted 连续未变化的次数：只影响文案，不影响 state */
  let acceptedTicks = 0
  /** 已拿到的对账结果（LEGACY decide 仍用），按 attempt 递增喂给它 */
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
   *
   * 契约视图的五个字段**原样**写进 globalData 并交给 onVerdict：
   * 页面只读 verdict.text，不自己拼文案（否则"已受理"和"已显示"又会各说各话）。
   */
  function emit(verdict) {
    const v = verdict || localVerdict('timeout')
    const app = typeof getApp === 'function' ? getApp() : null
    if (app && app.globalData) {
      app.globalData.displayState = {
        assetId: current,
        state: v.state,
        at: Date.now(),
        copyKey: v.copyKey || null,
        text: v.text || '',
        retryable: !!v.retryable,
        countsAsFailure: !!v.countsAsFailure,
        tone: v.tone || 'neutral'
      }
    }
    onVerdict(v)
    if (!v.continuePolling) stop()
  }

  async function tick(wantAssetId, attempt) {
    /* 三道闸：已停表 / 已经换了目标 / 页面已卸载 —— 任一命中都不许再发请求 */
    if (stopped || current !== wantAssetId || !isAlive()) return

    let household = null
    let fetchOk = false
    try {
      household = await fetchHousehold()
      fetchOk = true
    } catch (err) {
      console.error('[' + tag + '] 对账失败 attempt=' + attempt, (err && err.code) || err)
    }

    /* await 期间可能已经换人/卸载，重新过闸 */
    if (stopped || current !== wantAssetId || !isAlive()) return

    if (!fetchOk) {
      /*
       * 单次请求失败**不改判**：下一轮再试。
       * 跑满 4 次仍一次都没成功，才认「超时」—— 否则网络抖一下，
       * 一张其实已经上屏的照片就会被说成「没发出去」。
       */
      if (attempt >= MAX_ATTEMPT) emit(localVerdict('timeout'))
      return
    }

    const devices = (household && household.devices) || []
    const device = currentDeviceId
      ? devices.find((candidate) => candidate && candidate.device_id === currentDeviceId)
      : devices[0]

    /* 没有 devices[] 就没有「在线」可言；那是未绑定，不属于轮询产物 */
    if (!device || device.online === false) {
      emit(localVerdict('offline'))
      return
    }

    /*
     * 兼容闸：`last_command` 字段**不在**响应里 = 老后端 → 走 LEGACY decide。
     * 字段存在（哪怕是 null）= 新后端 → 走 derive，null 由契约第 1 行判 not_sent。
     * 新增字段可选，老客户端/老服务端两边都不会因为这次升级改变行为。
     */
    if (!Object.prototype.hasOwnProperty.call(device, 'last_command')) {
      const legacy = {
        attempt,
        nowShowingAssetId: (device.now_showing && device.now_showing.asset_id) || '',
        deviceOnline: true
      }
      polls.push(legacy)
      emit(decide({ wantAssetId, polls }))
      return
    }

    const derived = deriveDisplayState({
      now_showing: device.now_showing || null,
      last_command: device.last_command,
      self: currentCreatedAt
        ? { asset_id: wantAssetId, created_at: currentCreatedAt }
        : null,
      now: new Date().toISOString()
    })

    if (derived.state === 'accepted') acceptedTicks += 1
    else acceptedTicks = 0

    const verdict = {
      state: derived.state,
      copyKey: derived.copyKey,
      /* 契约 §6：连续 30 次 accepted 只换本地文案，state 仍是 accepted */
      text: acceptedTicks >= ACCEPTED_STALL_COUNT ? STALL_TEXT : derived.text,
      retryable: derived.retryable,
      countsAsFailure: derived.countsAsFailure,
      tone: derived.tone,
      canRetry: derived.retryable,
      continuePolling: shouldContinue(derived.state)
    }
    polls.push({ attempt, mode: 'derive', state: derived.state })
    emit(verdict)
  }

  /**
   * @param {string} assetId 本次下发的照片
   * @param {string} [deviceId] 命令目标设备（多设备时不能用 devices[0] 蒙）
   * @param {string} [createdAt] 服务端 202 回执里的受理时刻（晚到栅栏基准）
   */
  function start(assetId, deviceId, createdAt) {
    stop()
    current = assetId || ''
    currentDeviceId = deviceId || ''
    currentCreatedAt = createdAt || ''
    acceptedTicks = 0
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

module.exports = {
  createTracker,
  POLL_OFFSETS_MS,
  ACCEPTED_STALL_COUNT,
  STALL_TEXT
}
