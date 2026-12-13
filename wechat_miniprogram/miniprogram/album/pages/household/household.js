/**
 * household.js — 我的家列表 / 显式切换当前家
 *
 * 什么时候会进这一页：
 *   1. 登录响应 needs_selection=true（多户且没有上次选择）→ auth.js 强制跳这里；
 *   2. 用户主动进来切换（设置页/上传页入口）。
 *
 * 纪律：本页**不挑户、不排序、不合并字段**。后端给的顺序就是展示顺序，
 * is_current 是唯一「当前家」判据；点选只发 target_household_id，不发 household_id。
 */
const auth = require('../../utils/auth')
const household = require('../../utils/household')

/** 失败文案集中在这里，页面不自己造业务解释 */
const ERROR_TEXT = {
  NETWORK: '网络中断，请重试',
  SERVER: '服务暂时不可用，请稍后再试',
  INVALID_HOUSEHOLD: '没有选择家庭',
  NEED_SELECTION: '请先选择当前家',
  DEFAULT: '操作失败，请重试'
}

function errorText(err) {
  const code = (err && err.code) || ''
  return ERROR_TEXT[code] || ERROR_TEXT.DEFAULT
}

/** 后端名字可能自带「家」，界面不再补一个，避免「王家家」 */
function displayName(name) {
  const s = String(name || '').trim()
  return /家$/.test(s) ? s : s + '家'
}

Page({
  data: {
    loading: true,
    households: [],
    activeHouseholdId: '',
    needsSelection: false,
    switchingId: '',
    errorText: ''
  },

  onLoad() {
    this.reload()
  },

  onShow() {
    /* 从邀请页返回时列表可能变了（刚加入了一户），静默重拉一次 */
    if (!this.data.loading && !this.data.switchingId) this.reload(true)
  },

  async reload(silent) {
    if (!silent) this.setData({ loading: true, errorText: '' })
    try {
      const res = await household.loadMine()
      this.setData({
        loading: false,
        errorText: '',
        households: res.households,
        activeHouseholdId: res.activeHouseholdId,
        needsSelection: res.needsSelection || household.needsSelection()
      })
    } catch (err) {
      this.setData({ loading: false, errorText: errorText(err) })
    }
  },

  /** 点选一户 = 显式切换；连点由 switchingId 单飞挡住 */
  async onSelect(e) {
    if (this.data.switchingId) return
    const id = (e && e.currentTarget && e.currentTarget.dataset.id) || ''
    const target = this.data.households.find((h) => h.householdId === id)
    if (!id || !target) return

    this.setData({ switchingId: id, errorText: '' })
    try {
      const res = await household.switchTo(id)
      wx.showToast({ title: '已切到 ' + displayName(res.householdName || target.name), icon: 'none' })
      this.setData({ switchingId: '', activeHouseholdId: res.householdId, needsSelection: false })
      wx.switchTab({ url: '/album/pages/home/home' })
    } catch (err) {
      /* 切户失败：token / epoch 都没动，列表继续可用 */
      this.setData({ switchingId: '', errorText: errorText(err) })
    }
  },

  goInvite() {
    wx.navigateTo({ url: '/album/pages/invite/invite' })
  }
})
