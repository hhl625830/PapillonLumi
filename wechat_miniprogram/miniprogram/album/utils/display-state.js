/**
 * display-state.js — 「命令已发出 → 相框已上屏」的纯判定函数
 *
 * 为什么需要它：`POST /display` 只返回 202 + command_id，那是**受理**，不是上屏。
 * 相框要等下一轮轮询（3s）把命令取走、下载图（1~2s）才会换图。这段时间里界面
 * 如果直接说「已显示」，就是 V1.3 修过一轮的那个谎 —— 用户抬头看相框没变，
 * 判断"没传上"，再点一次。
 *
 * 唯一可靠的「已上屏」判据是服务端字段：`devices[0].now_showing.asset_id`
 * （backend/src/household/household.service.ts:31 定义，:84 注释与 :100 SQL 明确
 * 只有 `acked_at IS NOT NULL` 的 show_assets 命令才会写它）。所以这里不猜、不推、
 * 不做「已取走」这种服务端没有的中间档 —— 那等于造第四个状态来骗人。
 *
 * 为什么是纯函数而不是状态机：时序（+2/+6/+14/+30s 四次 GET）留在页面里，
 * 判定逻辑只有这一支。这样它可以 `node --test` 直接测，不需要桩定时器。
 *
 * 四条边界（写错任何一条，状态机就会骗人）：
 *   1. `now_showing.asset_id` 是 `payload.asset_ids[0]`（household.service.ts:106）。
 *      一次下发多张时判据只反映第一张。本期 `display_policy='single'`（command.js:18）
 *      恒为单张，所以成立；**若将来支持多张下发，此处判据必须改**，否则「已上屏」漏判。
 *   2. 照片被软删后 `now_showing` **仍会返回它**（后端有意为之：相框上会留到你换下一张）。
 *      所以「这张已不在当前列表里」**不能**当作「没上屏」。`assetDeleted` 字段可以收，
 *      但**不参与判定** —— 收到的这张就是相框上真实的那张。
 *   3. `offline` 覆盖"发送时在线、轮询途中掉线"：只要任一次 `deviceOnline === false`
 *      就落 offline，**不许落 timeout**。前者是常态（相框待机/断网），后者是异常
 *      （在线却没换图），文案责任完全不同。
 *   4. 未绑定 / 网络不可达**不进这张表** —— 它们是 `pushDisplay()` 的 reject，
 *      走 `command.describeError()`（command.js），不是轮询产物。
 */

/**
 * 四态文案。逐字集中在这里，页面不许自造（AC-31）。
 * 断言用关键词，不要整句相等 —— 改标点就会红。
 */
const TEXT = {
  pending: '已发送，相框几秒内显示',
  shown: '已经显示在相框上',
  timeout: '相框没反应，再试一次',
  offline: '相框离线，联网后自动显示'
}

/** 轮询上限：第 4 次仍不命中即判超时（与页面时序 +2/+6/+14/+30s 对应） */
const MAX_ATTEMPT = 4

/**
 * @param {object} opts
 * @param {string} opts.wantAssetId  本次要显示的照片 id
 * @param {Array<{attempt:number, nowShowingAssetId?:string, deviceOnline?:boolean, assetDeleted?:boolean}>} [opts.polls]
 *        attempt 0 = 刚受理（尚无轮询结果）；1..4 = 第几次 GET 的结果
 * @returns {{state:'pending'|'shown'|'timeout'|'offline', text:string, canRetry:boolean, continuePolling:boolean}}
 */
function decide(opts) {
  const o = opts || {}
  const want = o.wantAssetId
  const polls = Array.isArray(o.polls) ? o.polls : []

  /* ── 1. shown 优先级最高：任一次命中即终态 ──────────────────────────
   * 即使后续 poll 显示离线也不回退 —— 已经亮在相框上是不可逆事实，
   * 掉了电也不改变"它曾经上去过、且相框当前显示的就是它"。
   * assetDeleted 故意不参与：软删后 now_showing 仍返回这张，那就是真相。 */
  const hit = polls.some((p) => p && want != null && p.nowShowingAssetId === want)
  if (hit) {
    return { state: 'shown', text: TEXT.shown, canRetry: false, continuePolling: false }
  }

  /* ── 2. offline：任一次在线判定为假即终态 ──────────────────────────
   * 含 attempt 0（发送时就离线，不轮询）与"第 4 次才掉线"。
   * 不许落 timeout：设备不在线时"没换图"是必然结果，不是故障。 */
  const offline = polls.some((p) => p && p.deviceOnline === false)
  if (offline) {
    return { state: 'offline', text: TEXT.offline, canRetry: false, continuePolling: false }
  }

  /* ── 3. timeout：跑满 4 次、始终在线、仍没命中 ────────────────────── */
  const last = polls.length ? polls[polls.length - 1] : null
  const attemptsDone = last && typeof last.attempt === 'number' ? last.attempt : 0
  if (attemptsDone >= MAX_ATTEMPT) {
    return { state: 'timeout', text: TEXT.timeout, canRetry: true, continuePolling: false }
  }

  /* ── 4. pending：还没出结论，继续等 ──────────────────────────────── */
  return {
    state: 'pending',
    text: TEXT.pending,
    canRetry: false,
    continuePolling: true
  }
}

module.exports = { decide, TEXT, MAX_ATTEMPT }
