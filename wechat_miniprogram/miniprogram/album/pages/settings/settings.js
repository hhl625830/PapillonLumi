/**
 * settings.js — 设置
 *
 * 只有三件事，且都有真实支撑：
 *   设备信息  GET /v1/households/me（与首页同一接口，不新增契约）
 *   解除绑定  POST /v1/devices/{id}/unbind
 *   隐私指引  wx.openPrivacyContract
 *
 * 不做静音 / 缓存策略：设备端 audio 未落地、后端无 set_mute 命令类型，
 * 给了开关也只会变成「点了没反应」。
 */
const { API } = require('../../utils/constants')
const { get, post } = require('../../utils/request')
const { formatBytes } = require('../../utils/format')
const privacy = require('../../utils/privacy')
const command = require('../../utils/command')

/** 版本号：开发版/体验版没有 version 字段，直接显示环境名，别显示空字符串 */
function versionText() {
  try {
    const mp = wx.getAccountInfoSync().miniProgram
    if (mp.envVersion === 'release') return mp.version || '正式版'
    return mp.envVersion === 'trial' ? '体验版' : '开发版'
  } catch (e) {
    return '—'
  }
}

Page({
  data: {
    /** loading | ready | unbound | error */
    scene: 'loading',
    deviceId: '',
    deviceName: '',
    online: false,
    fw: '—',
    cacheText: '—',
    version: versionText()
  },

  /** 解绑是网络写操作，防连点（第二次一定会 404，用户会看到莫名报错） */
  _unbinding: false,

  onLoad() {
    this.load()
  },

  onUnload() {
    // 解绑后 600ms 内用户主动返回时别再 reLaunch 把他拽回首页
    if (this._relaunchTimer) {
      clearTimeout(this._relaunchTimer)
      this._relaunchTimer = null
    }
  },

  async load() {
    this.setData({ scene: this.data.scene === 'ready' ? this.data.scene : 'loading' })
    try {
      const household = await get(API.householdMe)
      const devices = (household && household.devices) || []
      if (devices.length === 0) {
        this.setData({ scene: 'unbound', deviceId: '' })
        return
      }

      const d = devices[0]
      const cache = d.cache || {}
      this.setData({
        scene: 'ready',
        deviceId: d.device_id,
        deviceName: d.name || '相框',
        online: !!d.online,
        fw: d.fw || '—',
        cacheText: cache.count ? `${cache.count} 张 · ${formatBytes(cache.bytes || 0)}` : formatBytes(cache.bytes || 0)
      })
    } catch (err) {
      console.error('[settings] 加载失败', err)
      this.setData({ scene: 'error' })
    }
  },

  /**
   * 解除绑定。
   *
   * 二次确认是必须的：这是本页唯一的写操作，且后果在相框那边（屏幕回配对页），
   * 误触之后用户在小程序里看不到任何异常，只会觉得「相框怎么不换图了」。
   */
  onUnbind() {
    if (this._unbinding) return
    wx.showModal({
      title: '解除绑定',
      content: `解除后「${this.data.deviceName}」需要重新输入配对码才能收照片。屏幕上的照片会保留。`,
      confirmText: '解除',
      confirmColor: '#D70015',
      success: (res) => {
        if (res.confirm) this.doUnbind(false)
      }
    })
  },

  /** 转赠不是改归属：先从当前家庭解除，再由新用户扫码/蓝牙重新绑定。 */
  onGift() {
    if (this._unbinding) return
    wx.showModal({
      title: '转赠相框',
      content: `转赠后「${this.data.deviceName}」会回到未配对状态。照片仍留在当前家庭，新用户需要重新连接这台相框。`,
      confirmText: '继续转赠',
      confirmColor: '#D70015',
      success: (res) => {
        if (res.confirm) this.doUnbind(true)
      }
    })
  },

  async doUnbind(gift) {
    if (this._unbinding || !this.data.deviceId) return
    this._unbinding = true
    wx.showLoading({ title: '正在解除', mask: true })

    try {
      await post(API.deviceUnbind(this.data.deviceId), {})
      // 模块级设备摘要缓存 5min，不清掉会在 5min 内重绑新相框时把命令发给旧 device_id
      command.resetCache()
      wx.hideLoading()
      wx.showToast({ title: gift ? '已转赠' : '已解除绑定', icon: 'none', duration: 1500 })
      // 用 reLaunch 而不是 navigateBack：首页 onShow 有 30s 刷新节流，
      // 退回去很可能还显示着「在线」的旧卡片，用户会以为解绑失败。
      // 转赠直接进连接页，让接收人可以在当前手机上完成重新绑定。
      // eslint-disable-next-line no-undef
      this._relaunchTimer = setTimeout(() => wx.reLaunch({
        url: gift ? '/album/pages/bind/bind' : '/album/pages/home/home'
      }), 600)
    } catch (err) {
      wx.hideLoading()
      console.error('[settings] 解绑失败', err)
      this._unbinding = false
      const msg = err && err.statusCode === 404 ? '这台相框已经不在了' : '解除失败，请检查网络后重试'
      wx.showToast({ title: msg, icon: 'none', duration: 2200 })
      // 404 说明服务端已无此设备，本地状态是过期的，重拉一次让页面与云端对齐
      if (err && err.statusCode === 404) this.load()
    }
  },

  openPrivacy() {
    privacy.openContract()
  },

  goBind() {
    wx.navigateTo({ url: '/album/pages/bind/bind' })
  }
})
