/**
 * household.js — 多家庭身份：列表 / 显式切换 / 邀请加入 / 当前家文案
 *
 * 边界（与后端契约一一对应）：
 *   · GET  /v1/households/mine           → { households, active_household_id, needs_selection }
 *   · POST /v1/households/switch         → SessionOut（含新 token 与 household_name）
 *   · POST /v1/households/invites/:code/accept → 重签会话
 *
 * 三条纪律：
 *   1. **绝不自动挑户**。needs_selection 为真时只有用户点击才能定当前户。
 *   2. body 里永远不出现 household_id —— NoHouseholdIdGuard 会 400；切换写的是
 *      target_household_id，列表里读到的 household_id 只用于展示与点击定位。
 *   3. 切换是「换手机上下文」，不是搬数据：不动相框、不动云端照片，只换会话票。
 *      换票前先掐断在途 PUT，换票后清设备缓存与续传记录 —— 否则界面已是新家，
 *      后台还在把上一家的照片 confirm 进这一家。
 */
const { API } = require('./constants')
const auth = require('./auth')
const request = require('./request')
const command = require('./command')
const uploader = require('./uploader')
const resume = require('./resume')

const ROLE_TEXT = Object.freeze({ owner: '户主', member: '成员' })

function fail(code, message) {
  const e = new Error(message || code)
  e.code = code
  return e
}

function app() {
  return typeof getApp === 'function' ? getApp() : null
}

/** 后端给的是 ISO8601，界面只展示到日；不本地化到「今天/昨天」，避免时区误读 */
function formatJoinedAt(value) {
  if (!value) return ''
  const d = new Date(value)
  if (isNaN(d.getTime())) return ''
  const pad = (n) => (n < 10 ? '0' + n : String(n))
  return d.getFullYear() + '.' + pad(d.getMonth() + 1) + '.' + pad(d.getDate())
}

/** 把一行后端事实翻成视图字段；判定只在服务端的 is_current，前端不重新推「最早那户」 */
function decorate(row) {
  const r = row || {}
  const names = Array.isArray(r.device_names) ? r.device_names.filter(Boolean) : []
  const count = typeof r.device_count === 'number' ? r.device_count : names.length
  return {
    householdId: r.household_id || '',
    name: r.name || '我的家',
    role: r.role || '',
    roleText: ROLE_TEXT[r.role] || '成员',
    joinedAt: r.joined_at || '',
    joinedText: formatJoinedAt(r.joined_at),
    memberCount: typeof r.member_count === 'number' ? r.member_count : 0,
    deviceCount: count,
    deviceNames: names,
    deviceText: count > 0 ? count + ' 台相框 · ' + names.join('、') : '还没有相框',
    isCurrent: !!r.is_current
  }
}

/** 未选定当前家：只有服务端说 needs_selection 才算，前端不靠「列表长度 > 1」自行判断 */
function needsSelection(session) {
  const s = session || auth.getSession() || {}
  return !!(s.needsSelection || s.needs_selection)
}

/** 常驻显示文案；没拿到名字时返回空串，页面据此隐藏而不是显示「当前：undefined」 */
function currentText() {
  const a = app()
  const g = (a && a.globalData) || {}
  const session = auth.getSession() || {}
  const name = g.activeHouseholdName || session.householdName || ''
  return name ? '当前：' + name : ''
}

/** 会话事实写进 globalData，首页/上传页/设置页共用一份，不各存一份名字 */
function syncSessionToApp(session) {
  const a = app()
  if (!a || !a.globalData) return
  const s = session || auth.getSession() || {}
  /* 页面单例在 app.js 里；测试里的轻量 getApp 桩可能没有这个方法，故做能力检测 */
  if (typeof a.syncHousehold === 'function') {
    a.syncHousehold(s, auth.getEpoch())
    return
  }
  a.globalData.activeHouseholdId = s.householdId || ''
  a.globalData.activeHouseholdName = s.householdName || ''
  a.globalData.currentHouseholdText = currentText()
  a.globalData.household = null
}

/** 切换成功后的收尾：在途 PUT 掐断、设备缓存作废、旧户续传记录清空 */
function resetAfterSwitch() {
  uploader.abortAll()
  command.resetCache()
  resume.clear()
}

/**
 * 拉我的家列表。供选择页使用；这里只做字段归一，不决定选哪一户。
 */
function loadMine() {
  return request.get(API.householdsMine).then((res) => {
    const body = res || {}
    const list = Array.isArray(body.households) ? body.households : []
    return {
      households: list.map(decorate),
      activeHouseholdId: body.active_household_id || '',
      needsSelection: !!body.needs_selection
    }
  })
}

/**
 * 显式切换当前家。
 * 成功后返回新会话事实；失败时 token / epoch / 缓存一律不动。
 */
function switchTo(targetHouseholdId) {
  const targetId = String(targetHouseholdId || '')
  /* 6/12/32 位都不猜格式，这里只挡空值；格式由服务端校验并返回明确错误码 */
  if (!targetId) return Promise.reject(fail('INVALID_HOUSEHOLD', '没有选择家庭'))

  return request
    .post(API.householdSwitch, { target_household_id: targetId })
    .then((res) => {
      const tokens = res && (res.tokens || res)
      if (!tokens || !tokens.token) throw fail('SERVER', '切换响应缺少会话令牌')
      /* 先掐网，再换票：换票之后旧在途请求会被 epoch 门禁拒绝，双重保险 */
      resetAfterSwitch()
      const session = auth.applySwitch(res)
      syncSessionToApp(session)
      return {
        householdId: session.householdId,
        householdName: session.householdName,
        epoch: auth.getEpoch()
      }
    })
}

/**
 * 凭邀请码加入并重签会话。
 * 后端当前把令牌放在 res.tokens（auth.sessionFrom 同时兼容顶层 token），
 * household_name 若后端尚未下发，回执退到会话里的名字，不捏造户名。
 */
function acceptInvite(code) {
  const raw = String(code || '').trim()
  if (!/^\d{6}$/.test(raw)) return Promise.reject(fail('INVALID_INVITE_CODE', '邀请码是 6 位数字'))

  return request
    .post(API.inviteAccept(raw), {})
    .then((res) => {
      resetAfterSwitch()
      const session = auth.applyInviteAccept(res)
      syncSessionToApp(session)
      return {
        householdId: session.householdId,
        householdName: (res && res.household_name) || session.householdName || '这个家',
        joined: !res || res.joined !== false
      }
    })
}

module.exports = {
  ROLE_TEXT,
  decorate,
  formatJoinedAt,
  needsSelection,
  currentText,
  syncSessionToApp,
  loadMine,
  switchTo,
  acceptInvite
}
