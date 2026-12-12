/**
 * settings.js — 设置
 *
 * 只有四件事，且都有真实支撑：
 *   相框管理  GET /v1/households/me + PUT /v1/devices/{id} + POST /v1/devices/{id}/unbind
 *   照片维护  GET /v1/assets/duplicate-candidates + DELETE /v1/assets/{id}（V1.4 §3.5）
 *   解除绑定  POST /v1/devices/{id}/unbind
 *   隐私指引  wx.openPrivacyContract
 *
 * 为什么一页列**全部**相框，而不是只显示 `devices[0]`：
 *   原来固定取第一台，用户在家里的第二台相框上看到「已连接」，进设置页却是第一台
 *   的名字/固件/缓存，点解绑解的也是第一台 —— 两个页面各讲各的，这就是「界面在说谎」。
 *   现在每台一张卡，信息与管理动作同属一台，不存在"这行到底指谁"的歧义。
 *
 * 不做静音 / 缓存策略：设备端 audio 未落地、后端无 set_mute 命令类型，
 * 给了开关也只会变成「点了没反应」。
 */
const { API } = require('../../utils/constants')
const { get, post, put, del } = require('../../utils/request')
const { formatBytes } = require('../../utils/format')
const { planDuplicateRemoval } = require('../../utils/duplicate')
const store = require('../../utils/store')
const privacy = require('../../utils/privacy')
const command = require('../../utils/command')
const place = require('../../utils/place')

/** 与后端 `NAME_MAX` 同一个数。名字是给家人看的，不是标识符，16 字足够 */
const NAME_MAX = 16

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
    /** 每台相框一份，wxml 直接 wx:for。单台时就是长度为 1 的数组，视觉与原来一致 */
    devices: [],
    /** 当前那台（首页正在查看的那台）的镜像，供默认操作对象与旧调用方使用 */
    deviceId: '',
    deviceName: '',
    online: false,
    fw: '—',
    cacheText: '—',
    version: versionText(),
    /** V1.6：地点索引开关；默认开，关闭后清空已落库粗地名 */
    placeIndexEnabled: true,
    placeState: 'enabled',
    placeError: ''
  },

  /** 解绑是网络写操作，防连点（第二次一定会 404，用户会看到莫名报错） */
  _unbinding: false,

  /** 改名同理：连点会并发发两次 PUT，第二次大概率 304 前就有一次网络毛刺 */
  _renaming: false,

  /** 重复照片是「逐组串行确认」的长流程，防重入（否则会并行弹出两个 modal） */
  _dupBusy: false,

  onLoad() {
    this.syncPlaceState()
    this.load()
  },

  onShow() {
    this.syncPlaceState()
  },

  syncPlaceState() {
    const state = place.getState()
    const placeState = state.storageError
      ? 'storage_error'
      : state.clearing
      ? 'clearing'
      : state.cleanupPending
      ? 'failed'
      : state.enabled
      ? 'enabled'
      : 'disabled'
    this.setData({
      placeIndexEnabled: state.enabled,
      placeState,
      placeError: state.storageError ? '无法读取地点设置，当前按关闭处理。' : ''
    })
  },

  /** 地点索引开关：确认后关闭并等待旧地点清理完成。 */
  onPlaceToggle(e) {
    const on = !!(e && e.detail && e.detail.value)
    if (on) {
      if (this._placeBusy) return this.syncPlaceState()
      place
        .setEnabled(true)
        .then(() => this.syncPlaceState())
        .catch((err) => {
          console.error('[settings] 开启地点索引失败', err)
          this.syncPlaceState()
          wx.showToast({ title: '地点索引暂时无法开启', icon: 'none' })
        })
      return
    }
    this.syncPlaceState()
    wx.showModal({
      title: '关闭地点索引',
      content: '关闭后，新照片不再记录城市/区县，已记录的地点会被清空。照片本身不会删除。',
      confirmText: '关闭并清空',
      cancelText: '取消',
      success: (res) => {
        if (res.confirm) this.closePlaceIndex()
        else this.syncPlaceState()
      },
      fail: (err) => {
        this.syncPlaceState()
        console.warn('[settings] 关闭地点索引确认弹窗失败', (err && err.errMsg) || err)
        wx.showToast({ title: '无法打开确认窗口', icon: 'none' })
      }
    })
  },

  async closePlaceIndex() {
    if (this._placeBusy) return
    this._placeBusy = true
    this.setData({
      placeIndexEnabled: false,
      placeState: 'clearing',
      placeError: ''
    })
    try {
      await place.setEnabled(false)
      this.syncPlaceState()
    } catch (err) {
      console.error('[settings] 地点清理失败', err)
      this.setData({
        placeIndexEnabled: false,
        placeState: 'failed',
        placeError: (err && err.message) || '清除地点失败，请重试。'
      })
      wx.showToast({ title: '地点清理未完成', icon: 'none' })
    } finally {
      this._placeBusy = false
    }
  },

  async retryPlaceClear() {
    if (this._placeBusy || this.data.placeState !== 'failed') return
    this._placeBusy = true
    this.setData({ placeState: 'clearing', placeError: '' })
    try {
      await place.setEnabled(false)
      this.syncPlaceState()
    } catch (err) {
      console.error('[settings] 重试地点清理失败', err)
      this.setData({
        placeIndexEnabled: false,
        placeState: 'failed',
        placeError: (err && err.message) || '清除地点失败，请重试。'
      })
      wx.showToast({ title: '地点清理未完成', icon: 'none' })
    } finally {
      this._placeBusy = false
    }
  },

  retryPlaceState() {
    this.syncPlaceState()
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
      const raw = (household && household.devices) || []
      if (raw.length === 0) {
        this.setData({ scene: 'unbound', deviceId: '', deviceName: '', devices: [] })
        return
      }

      /*
       * 每台的展示字段在 JS 里算好：wxml 只能拼字符串，做不了「张数 + 字节数」这种
       * 条件拼接。设备顺序沿用后端 `ORDER BY bound_at`（最早绑的在前），不重排 ——
       * 重排会让用户昨天记的"第二台"今天变成第一台。
       */
      const devices = raw.map((d) => {
        const cache = d.cache || {}
        return {
          device_id: d.device_id,
          name: d.name || '相框',
          online: !!d.online,
          onlineText: d.online ? '在线' : '离线',
          fw: d.fw || '—',
          cacheText: cache.count
            ? `${cache.count} 张 · ${formatBytes(cache.bytes || 0)}`
            : formatBytes(cache.bytes || 0)
        }
      })

      /*
       * 当前那台 = 首页正在查看的那台（用户点过「共 N 台」切换），否则第一台。
       * 不清一次缓存会踩到 5min 的 `command` 设备摘要：改了名/换了台，命令还发给旧 id。
       */
      const app = typeof getApp === 'function' ? getApp() : null
      const wanted = (app && app.globalData && app.globalData.currentDeviceId) || ''
      const cur = devices.find((d) => d.device_id === wanted) || devices[0]

      this.setData({
        scene: 'ready',
        devices,
        deviceId: cur.device_id,
        deviceName: cur.name,
        online: cur.online,
        fw: cur.fw,
        cacheText: cur.cacheText
      })
    } catch (err) {
      console.error('[settings] 加载失败', err)
      this.setData({ scene: 'error' })
    }
  },

  /* ------------------------------------------------------------ 相框命名 */

  /**
   * 点名字行 → 改名。
   *
   * 用 `wx.showModal({ editable: true })` 而不是自绘弹层：原生输入框有键盘避让、
   * 中文输入法候选、粘贴与撤销，自绘一个都比它差，而且这一页只有这一个输入场景。
   * 该能力 2.17.1+，老版本直接说清楚而不是点了没反应。
   */
  onRenameTap(e) {
    const id = e && e.currentTarget && e.currentTarget.dataset.id
    const d = (this.data.devices || []).find((x) => x.device_id === id)
    if (!d) return
    if (!wx.canIUse || !wx.canIUse('showModal.object.editable')) {
      wx.showToast({ title: '微信版本过低，升级后才能改名', icon: 'none', duration: 2200 })
      return
    }
    wx.showModal({
      title: '给这台相框改名',
      editable: true,
      placeholderText: '例如：客厅、爸妈家',
      content: d.name,
      confirmText: '保存',
      success: (res) => {
        if (!res.confirm) return
        this.doRename(id, String(res.content == null ? '' : res.content).trim())
      }
    })
  },

  async doRename(deviceId, name) {
    /* trim 放在这里而不是只放在 onRenameTap：doRename 是唯一的写入口，
     * 任何调用方（未来的快捷改名、批量改名）都不该能存进一个带前后空格的名字 */
    const clean = String(name == null ? '' : name).trim()
    if (!clean) {
      wx.showToast({ title: '名字不能是空的', icon: 'none' })
      return
    }
    if (clean.length > NAME_MAX) {
      wx.showToast({ title: `名字最多 ${NAME_MAX} 个字`, icon: 'none' })
      return
    }
    /* 没改就别发请求：用户点开看了一眼又保存，不该产生一次写操作 */
    const d = (this.data.devices || []).find((x) => x.device_id === deviceId)
    if (d && d.name === clean) return
    if (this._renaming) return

    this._renaming = true
    wx.showLoading({ title: '正在保存', mask: true })
    try {
      await put(API.deviceRename(deviceId), { name: clean })
      wx.hideLoading()
      wx.showToast({ title: '已改名', icon: 'none' })
      /* 命令模块缓存了设备摘要（含 name），不清会继续用旧名字做提示 */
      command.resetCache()
      /* await：改名成功 = 云端已写入 + 本页已显示新名字。不 await 的话调用方
       * 拿到 resolve 时页面还是旧名字，「成功了但没变」是最容易让人再点一次的状态 */
      await this.load()
    } catch (err) {
      wx.hideLoading()
      console.error('[settings] 改名失败', err)
      const msg = err && err.statusCode === 404 ? '这台相框已经不在了' : '改名失败，请检查网络后重试'
      wx.showToast({ title: msg, icon: 'none', duration: 2200 })
      if (err && err.statusCode === 404) await this.load()
    } finally {
      this._renaming = false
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
          title: failed ? `已移出 ${remove.length - failed} 张，${failed} 张失败` : '已移出重复照片，保留期内可恢复',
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
   * 二次确认是必须的：这是本页唯一的破坏性写操作，且后果在相框那边（屏幕回配对页），
   * 误触之后用户在小程序里看不到任何异常，只会觉得「相框怎么不换图了」。
   *
   * 多台时必须点名是哪一台 —— 只说「解除绑定」而不带名字，用户点完才发现弄错了。
   */
  onUnbind(e) {
    if (this._unbinding) return
    const t = this._target(e)
    if (!t.id) return
    wx.showModal({
      title: '解除绑定',
      content: `解除后「${t.name}」需要重新输入配对码才能收照片。屏幕上的照片会保留。`,
      confirmText: '解除',
      confirmColor: '#D70015',
      success: (res) => {
        if (res.confirm) this.doUnbind(false, t.id)
      }
    })
  },

  /** 转赠不是改归属：先从当前家庭解除，再由新用户扫码/蓝牙重新绑定。 */
  onGift(e) {
    if (this._unbinding) return
    const t = this._target(e)
    if (!t.id) return
    wx.showModal({
      title: '转赠相框',
      content: `转赠后「${t.name}」会回到未配对状态。照片仍留在当前家庭，新用户需要重新连接这台相框。`,
      confirmText: '继续转赠',
      confirmColor: '#D70015',
      success: (res) => {
        if (res.confirm) this.doUnbind(true, t.id)
      }
    })
  },

  /**
   * 从事件里取目标设备；没有事件（老调用方/测试）时退回当前那台。
   * 两条路径都必须能回答「解的是哪一台」，否则多台场景下就是随机解绑。
   */
  _target(e) {
    const ds = (e && e.currentTarget && e.currentTarget.dataset) || {}
    const id = ds.id || this.data.deviceId
    const hit = (this.data.devices || []).find((d) => d.device_id === id)
    return { id, name: ds.name || (hit && hit.name) || this.data.deviceName || '相框' }
  },

  async doUnbind(gift, deviceId) {
    const targetId = deviceId || this.data.deviceId
    if (this._unbinding || !targetId) return
    this._unbinding = true
    wx.showLoading({ title: '正在解除', mask: true })

    try {
      await post(API.deviceUnbind(targetId), {})
      // 模块级设备摘要缓存 5min，不清掉会在 5min 内重绑新相框时把命令发给旧 device_id
      command.resetCache()

      /*
       * 只剩这一台时才清「连过哪台相框」的本机记忆。
       * 家里还有别的相框时清掉是错的：首页只要 devices[] 非空就走不到那条文案，
       * 而一旦明天全解绑了，记忆本该还在 —— 用户是丢了一台，不是删了一台。
       */
      const remain = (this.data.devices || []).filter((d) => d.device_id !== targetId).length
      if (remain === 0) store.clearLastFrame()

      wx.hideLoading()
      wx.showToast({ title: gift ? '已转赠' : '已解除绑定', icon: 'none', duration: 1500 })
      /*
       * 收尾分两种：
       *   还有别的相框 → 留在本页刷新。把用户甩回首页/绑定页，等于逼他再点回来
       *     才能管第二台；
       *   一台不剩     → reLaunch（首页 onShow 有 30s 刷新节流，退回去很可能还显示
       *     着「在线」的旧卡片，用户会以为解绑失败）。转赠直接进连接页，让接收人
       *     可以在当前手机上完成重新绑定。
       */
      this._relaunchTimer = setTimeout(() => {
        this._relaunchTimer = null
        if (remain > 0) {
          this._unbinding = false
          this.load()
          return
        }
        wx.reLaunch({
          url: gift ? '/album/pages/bind/bind' : '/album/pages/home/home'
        })
      }, 600)
    } catch (err) {
      wx.hideLoading()
      console.error('[settings] 解绑失败', err)
      this._unbinding = false
      const msg = err && err.statusCode === 404 ? '这台相框已经不在了' : '解除失败，请检查网络后重试'
      wx.showToast({ title: msg, icon: 'none', duration: 2200 })
      // 404 说明服务端已无此设备，本地状态是过期的，重拉一次让页面与云端对齐
      if (err && err.statusCode === 404) await this.load()
    }
  },

  openPrivacy() {
    privacy.openContract()
  },

  goBind() {
    wx.navigateTo({ url: '/album/pages/bind/bind' })
  }
})
