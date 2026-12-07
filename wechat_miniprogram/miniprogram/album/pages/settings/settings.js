/**
 * settings.js — 设置
 *
 * 只有四件事，且都有真实支撑：
 *   设备信息  GET /v1/households/me（与首页同一接口，不新增契约）
 *   照片维护  GET /v1/assets/duplicate-candidates + DELETE /v1/assets/{id}（V1.4 §3.5）
 *   解除绑定  POST /v1/devices/{id}/unbind
 *   隐私指引  wx.openPrivacyContract
 *
 * 不做静音 / 缓存策略：设备端 audio 未落地、后端无 set_mute 命令类型，
 * 给了开关也只会变成「点了没反应」。
 */
const { API } = require('../../utils/constants')
const { get, post, del } = require('../../utils/request')
const { formatBytes } = require('../../utils/format')
const { planDuplicateRemoval } = require('../../utils/duplicate')
const store = require('../../utils/store')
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

  /** 重复照片是「逐组串行确认」的长流程，防重入（否则会并行弹出两个 modal） */
  _dupBusy: false,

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
   * A06 重复照片：本页是唯一归口（V1.4 §3.5）。
   *
   * 原本挂在相册页 banner 上（`gallery.wxml:16`），进页就可能触发一次候选择请求，
   * 且占了首屏黄金位；「删除整理」也不属于用户要做的三件事。gallery 页删除后
   * 这个入口归口到设置 → 照片维护，逻辑从 gallery.js 原样迁入。
   *
   * 只建议、不自动删：用户逐组确认，删除复用既有 DELETE /v1/assets/{id}。
   */
  async openDuplicates() {
    if (this._dupBusy) return
    this._dupBusy = true
    try {
      const res = await get(API.duplicateCandidates)
      const groups = (res && res.groups) || []
      if (!groups.length) {
        this._dupBusy = false
        wx.showToast({ title: '没有发现重复照片', icon: 'none' })
        return
      }
      this.confirmDuplicateGroup(groups, 0)
    } catch (err) {
      this._dupBusy = false
      console.error('[settings] 重复候选加载失败', err)
      wx.showToast({ title: '重复候选加载失败', icon: 'none' })
    }
  },

  confirmDuplicateGroup(groups, index) {
    const group = groups[index]
    if (!group) {
      this._dupBusy = false
      return
    }
    // 后端 keep_advice 是完整排序，第一项才是最建议保留的一张；不能把整组都当保留集。
    const ids = group.asset_ids || []
    const plan = planDuplicateRemoval(group)
    const remove = plan.remove
    if (!remove.length) {
      this.confirmDuplicateGroup(groups, index + 1)
      return
    }
    wx.showModal({
      title: '发现重复照片',
      content: `这 ${ids.length} 张可能重复。建议保留 1 张，删除其余 ${remove.length} 张？`,
      confirmText: '删除其余',
      confirmColor: '#D70015',
      cancelText: '跳过这组',
      success: async (res) => {
        if (!res.confirm) {
          // 跳过也要走下一组，否则「跳过」等于整体退出
          this.confirmDuplicateGroup(groups, index + 1)
          return
        }
        let failed = 0
        for (const id of remove) {
          try {
            await del(API.assetDelete(id))
          } catch (err) {
            failed += 1
          }
        }
        if (failed < remove.length) store.markAssetsChanged()
        wx.showToast({
          title: failed ? `已删除 ${remove.length - failed} 张，${failed} 张失败` : '已删除重复照片',
          icon: 'none'
        })
        // 相框缓存张数变了，顺手把本页设备信息刷新一次
        this.load()
        this.confirmDuplicateGroup(groups, index + 1)
      }
    })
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
      // 本机「连过哪台相框」的记忆也要清：解绑是用户主动删的，不是丢了一台相框。
      // 留着的话回首页会看到「没找到之前那台相框」—— 等于替他记错了他自己做过的事。
      // 转赠同理（接收人在另一台手机上重新绑）。
      store.clearLastFrame()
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
