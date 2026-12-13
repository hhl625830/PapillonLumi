/**
 * invite.js — 凭 6 位邀请码加入另一个家庭
 *
 * 契约：POST /v1/households/invites/:code/accept。归属由邀请码决定，
 * body 里不带 household_id（全局 guard 会 400），也不让用户手填户名。
 *
 * 成功后必须留下一条**可见回执**：用户刚才还在 A 家，加入 B 家后最容易误以为
 * A 家的照片会跟过来。一句「另一家的照片不会过来」把这个事实说死。
 */
const household = require('../../utils/household')

const ERROR_TEXT = {
  INVALID_INVITE_CODE: '邀请码是 6 位数字',
  INVITE_CODE_INVALID: '邀请码不正确，请让户主重新生成',
  INVITE_CODE_USED: '邀请码已被使用，请让户主重新生成',
  INVITE_CODE_EXPIRED: '邀请码已过期，请让户主重新生成',
  NETWORK: '网络中断，请重试',
  SERVER: '服务暂时不可用，请稍后再试',
  DEFAULT: '加入失败，请重试'
}

function errorText(err) {
  const code = (err && err.code) || ''
  return ERROR_TEXT[code] || ERROR_TEXT.DEFAULT
}

/** 后端名字可能自带「家」，界面不再补一个 */
function displayName(name) {
  const s = String(name || '').trim()
  return /家$/.test(s) ? s : s + '家'
}

Page({
  data: {
    inviteCode: '',
    busy: false,
    errorText: '',
    receipt: ''
  },

  onInput(e) {
    const value = String((e && e.detail && e.detail.value) || '').replace(/\D/g, '').slice(0, 6)
    this.setData({ inviteCode: value, errorText: '' })
  },

  async onAccept() {
    if (this.data.busy) return
    if (!/^\d{6}$/.test(this.data.inviteCode)) {
      this.setData({ errorText: '请填写 6 位邀请码' })
      return
    }
    this.setData({ busy: true, errorText: '', receipt: '' })
    try {
      const res = await household.acceptInvite(this.data.inviteCode)
      const line = '已加入 ' + displayName(res.householdName) + '，另一家的照片不会过来'
      this.setData({ busy: false, receipt: line })
      wx.showToast({ title: line, icon: 'none', duration: 2500 })
    } catch (err) {
      this.setData({ busy: false, errorText: errorText(err) })
    }
  },

  goHousehold() {
    wx.navigateBack()
  }
})
