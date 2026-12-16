/**
 * display-state.js — 「命令已发出 → 相框已上屏」的纯判定函数
 *
 * 为什么需要它：`POST /display` 只返回 202 + command_id，那是**受理**，不是上屏。
 * 相框要等下一轮轮询（3s）把命令取走、下载图（1~2s）才会换图。这段时间里界面
 * 如果直接说「已显示」，就是 V1.3 修过一轮的那个谎 —— 用户抬头看相框没变，
 * 判断"没传上"，再点一次。
 *
 * V1.7 P0-2（C-2）起有**两套**判定，互不覆盖：
 *   1. `deriveDisplayState()` —— 新链路唯一实现，逐字实现交付契约 §2 的 9 行判定表。
 *      输入是后端 `GET /v1/households/me` 的 `now_showing` + `last_command`
 *      + 202 回执的 `self`，输出契约五态 + 文案键。文案与 tone 只从
 *      `display-state-table.js` 的 `copy_keys` 取（由同名 JSON 契约副本生成，测试防漂移），页面不许自造。
 *   2. `decide()` —— **LEGACY**，只服务老形状响应（没有 `last_command` 字段）与
 *      既有的 335 条单测。新链路一律 `derive`，不许再往 `decide` 里加分支。
 *
 * 为什么是纯函数而不是状态机：时序（+2/+6/+14/+30s 四次 GET）留在 display-poll，
 * 判定逻辑只有这一支。这样它可以 `node --test` 直接测，不需要桩定时器。
 *
 * 契约纪律（写错任何一条，界面就会骗人）：
 *   - `now_showing` 与 `last_command` **不合并**：前者答"屏上亮着哪张"，后者答
 *     "我那条命令结束了没有"。一个字段同时表达两件事，必然有一半在说谎。
 *   - 失败不吞上一张：最近一条 ack 是 failed 时 `now_showing` 仍是上一张成功的图，
 *     所以必须继续看 `last_command.result` 才知道这次失败了。
 *   - 晚到栅栏（契约第 9 行）**收敛优先于** accepted / expired：ack 晚到时
 *     `now_showing.asset_id === self.asset_id && since >= self.created_at` → shown。
 *   - failed 警示 + 可重试 + 计入失败；ignored 中性 + 不计入失败。
 *   - `browsing` 是**契约保留位**：固件今天没有"用户正在浏览"事件，Batch A 可达的
 *     ignored 只会落到 `not_shown.ignored` 兜底文案；测试仍覆盖这一行，固件补
 *     `reason=busy_watching` 后无需改客户端。
 */
// 小程序 JS 运行时不能 require('.json')；JS 副本由 display-state-table.json 生成，契约测试校验一致性
const TABLE = require('./display-state-table.js')

/** 文案唯一真源；逐字取自机器可读契约副本（与后端权威文件 sha256 相同） */
const COPY_KEYS = TABLE.copy_keys || {}

/** 契约 §2 的五态；`offline` / `timeout` 是本地终态，不属于契约五态 */
const STATES = ['not_sent', 'accepted', 'shown', 'browsing', 'not_shown']

/** 构造一个契约视图：text / tone 都只读 copy_keys，杜绝第二份文案 */
function view(state, copyKey, retryable, countsAsFailure) {
  const entry = copyKey ? COPY_KEYS[copyKey] : null
  return {
    state,
    copyKey: copyKey || null,
    text: entry ? entry.zh : '',
    retryable: !!retryable,
    countsAsFailure: !!countsAsFailure,
    tone: entry ? entry.tone : 'muted'
  }
}

/** 旧四态文案（LEGACY）。逐字集中在这里，页面不许自造（AC-31）。 */
const TEXT = {
  pending: '已发送，相框联网后会显示',
  shown: '已在相框上',
  timeout: '相框还没换图',
  offline: '相框离线，联网后会显示'
}

/** 轮询上限：第 4 次仍不命中即判超时（与页面时序 +2/+6/+14/+30s 对应） */
const MAX_ATTEMPT = 4

/**
 * 契约 §2 的唯一实现：从后端事实推出上屏状态。纯函数，无 IO、无定时器、无 setData。
 *
 * @param {object} input
 * @param {{asset_id:string, since:string}|null} input.now_showing 服务端认为的当前展示
 * @param {object|null} input.last_command 最近一条 show_assets（ack 与否都算）
 * @param {{asset_id:string, created_at:string}|null} input.self 本次 202 回执（asset_id + 受理时刻）
 * @param {string} input.now 当前时刻（保留在签名里；本判定按优先级不依赖挂钟，供调用方透传事实）
 * @returns {{state:string, copyKey:string|null, text:string, retryable:boolean,
 *            countsAsFailure:boolean, tone:string}}
 */
function deriveDisplayState(input) {
  const o = input || {}
  const last = o.last_command

  /* 契约第 1 行：没有命令就不猜（不拿"最近上传"冒充"正在显示"） */
  if (!last) return view('not_sent', null, false, false)

  /* 契约第 2 行：明确 displayed 即终态 */
  if (last.result === 'displayed') return view('shown', 'shown', false, false)

  /*
   * 契约第 9 行：晚到栅栏，**先于**下面的 accepted / expired 判定。
   * 缺 created_at 时不可比较，不启用栅栏（老 202 回执没有这个字段，宁可停在 accepted
   * 也不要用空串把任意 since 都比成"已显示"）。
   */
  const showing = o.now_showing || null
  const self = o.self || null
  if (
    self && showing && self.asset_id && showing.asset_id === self.asset_id &&
    self.created_at && showing.since &&
    Date.parse(showing.since) >= Date.parse(self.created_at)
  ) {
    return view('shown', 'shown', false, false)
  }

  /* 契约第 3/4 行：命令还在路上（result=null），到期与否是两套文案 */
  if (last.result === null || last.result === undefined) {
    if (last.expired === true) return view('not_shown', 'not_shown.expired', true, false)
    return view('accepted', 'accepted', false, false)
  }

  /* 契约第 5 行：设备明确失败 → 警示 + 可重试 + 计入失败 */
  if (last.result === 'failed') {
    const reason = last.reason
    const key = reason && COPY_KEYS['not_shown.failed.' + reason]
      ? 'not_shown.failed.' + reason
      : 'not_shown.failed.decode_failed' // 老固件不传 reason 时的兜底
    return view('not_shown', key, true, true)
  }

  /* 契约第 6/7/8 行：ignored = 压根没执行展示，中性、不计入失败 */
  if (last.result === 'ignored') {
    if (last.reason === 'busy_watching') return view('browsing', 'browsing', true, false)
    if (last.reason === 'superseded') return view('not_shown', 'not_shown.superseded', false, false)
    return view('not_shown', 'not_shown.ignored', true, false)
  }

  /*
   * 契约未定义的 result（脏数据 / 未来固件）——不猜、不报错，走 ignored 兜底。
   * 让一条脏字段把整轮对账打成 reject，比显示兜底文案更糟。
   */
  return view('not_shown', 'not_shown.ignored', true, false)
}

/**
 * LEGACY：`decide()` 保留给旧形状响应与既有单测，不再用于新链路。
 * 老后端没有 `last_command`，只有 `now_showing` + `online`；那段事实下这四态仍然成立。
 *
 * @deprecated 新代码请用 deriveDisplayState()。本函数只保证历史行为不回归。
 * @param {object} opts
 * @param {string} opts.wantAssetId  本次要显示的照片 id
 * @param {Array<{attempt:number, nowShowingAssetId?:string, deviceOnline?:boolean, assetDeleted?:boolean}>} [opts.polls]
 * @returns {{state:'pending'|'shown'|'timeout'|'offline', text:string, canRetry:boolean, continuePolling:boolean}}
 */
function decide(opts) {
  const o = opts || {}
  const want = o.wantAssetId
  const polls = Array.isArray(o.polls) ? o.polls : []

  /* shown 优先级最高：任一次命中即终态，后续离线也不回退 */
  const hit = polls.some((p) => p && want != null && p.nowShowingAssetId === want)
  if (hit) {
    return { state: 'shown', text: TEXT.shown, canRetry: false, continuePolling: false }
  }

  /* offline：任一次在线判定为假即终态，不许落 timeout */
  const offline = polls.some((p) => p && p.deviceOnline === false)
  if (offline) {
    return { state: 'offline', text: TEXT.offline, canRetry: false, continuePolling: false }
  }

  /* timeout：跑满 4 次、始终在线、仍没命中 */
  const last = polls.length ? polls[polls.length - 1] : null
  const attemptsDone = last && typeof last.attempt === 'number' ? last.attempt : 0
  if (attemptsDone >= MAX_ATTEMPT) {
    return { state: 'timeout', text: TEXT.timeout, canRetry: true, continuePolling: false }
  }

  /* pending：还没出结论，继续等 */
  return {
    state: 'pending',
    text: TEXT.pending,
    canRetry: false,
    continuePolling: true
  }
}

module.exports = {
  deriveDisplayState,
  decide,
  COPY_KEYS,
  STATES,
  TEXT,
  MAX_ATTEMPT,
  TABLE_VERSION: TABLE.version
}
