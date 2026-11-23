/**
 * bind.js — 连接相框（小程序出码 / 相框输码）
 *
 * 方向由后端决定：`POST /v1/devices/claim-code` 是**家庭会话**发起的，所以是「小程序出码、
 * 相框输码」。反过来（相框出码、小程序输码）需要设备侧先有屏幕键盘，属于固件 M0 的事。
 *
 * 三个必须守住的点：
 *   1. 码只用于「给人看」，页面不参与 claim —— claim 是设备端匿名请求，前端插手只会多一个能伪造归属的地方。
 *   2. 绑定结果靠轮询 `/v1/households/me` 确认，不猜「点了就算绑定」。
 *   3. 定时器全部在 onHide/onUnload 清掉；页面藏起来还在打接口是纯粹的浪费。
 */
const { API } = require('../../utils/constants')
const { get, post } = require('../../utils/request')

/** 轮询确认绑定的间隔：相框输完 6 位大约 1s 内完成 claim，3s 足够快又不至于打爆接口 */
const POLL_INTERVAL = 3 * 1000
/** 兜底上限：码本身的 TTL 是 600s，超过就说明这轮已经没意义了 */
const POLL_MAX = 10 * 60 * 1000
/**
 * 等待多久开始给排查提示。
 *
 * 40s 是个折中：相框输完 6 位到 claim 完成通常 1~2s，留 20 倍余量足够；
 * 再晚就变成「用户已经怀疑坏了，页面才开始解释」，那时候他已经退出去了。
 */
const STALL_MS = 40 * 1000

function pad2(n) {
  return n < 10 ? '0' + n : '' + n
}

Page({
  data: {
    /** loading | ready | bound | error */
    scene: 'loading',
    digits: [],
    countdownText: '10:00',
    expired: false,
    waitingText: '正在等相框输入…',
    /** 超过 STALL_MS 仍无绑定：展开排查提示（见 bind.wxml 的 stall 块） */
    stalled: false,
    deviceName: '',
    errorText: ''
  },

  _expiresAt: 0,
  _tick: null,
  _poll: null,
  _pollStartedAt: 0,
  _bound: false,
  _requesting: false,

  onLoad() {
    this.generate()
  },

  onHide() {
    this.stopTimers()
  },

  onShow() {
    // 从后台回来：码还在有效期内就继续等，过期了就停着等用户点「重新生成」
    if (this.data.scene === 'ready' && !this.data.expired) this.startTimers()
  },

  onUnload() {
    this.stopTimers()
  },

  /* ------------------------------------------------------------ 出码 */

  async generate() {
    if (this._requesting) return
    this._requesting = true
    this._bound = false
    // 重新生成是一轮新的等待，上一轮的排查提示不该留在屏幕上
    this.setData({
      scene: 'loading',
      expired: false,
      errorText: '',
      stalled: false,
      waitingText: '正在等相框输入…'
    })

    try {
      const res = await post(API.deviceClaimCode, {})
      const code = (res && res.code) || ''
      if (!/^\d{6}$/.test(code)) {
        // 码不是 6 位数字就说明契约变了，当失败处理，别把脏数据渲染到屏幕上
        throw Object.assign(new Error('配对码格式异常'), { code: 'BAD_CODE' })
      }
      // 服务端给 expires_at（绝对时间）与 expires_in；优先用绝对值，本机时钟被改过也不会错得太离谱
      const serverAt = res.expires_at ? new Date(res.expires_at).getTime() : 0
      const ttl = (res.expires_in || 600) * 1000
      this._expiresAt = serverAt > 0 ? serverAt : Date.now() + ttl

      this.setData({
        scene: 'ready',
        // 拆成 [{i,c}] 而不是裸字符数组：wx:key 只会认 item 的属性名或 *this，
        // 裸数组里有重复数字时 wx:key 无解，包一层才有稳定 key
        digits: code.split('').map((c, i) => ({ i: i, c: c })),
        countdownText: this.formatRemain(this._expiresAt - Date.now())
      })
      this.startTimers()
    } catch (err) {
      console.error('[bind] 生成配对码失败', err)
      this.setData({
        scene: 'error',
        errorText:
          err && err.code === 'CLAIM_CODE_EXHAUSTED'
            ? '系统繁忙，请稍后重试'
            : '网络或服务异常，请稍后重试'
      })
    } finally {
      this._requesting = false
    }
  },

  regenerate() {
    this.stopTimers()
    this.generate()
  },

  /* ------------------------------------------------------------ 倒计时 */

  formatRemain(ms) {
    const total = Math.max(0, Math.ceil(ms / 1000))
    return pad2(Math.floor(total / 60)) + ':' + pad2(total % 60)
  },

  startTimers() {
    this.stopTimers()

    this._tick = setInterval(() => {
      const remain = this._expiresAt - Date.now()
      if (remain <= 0) {
        // 码过期：停掉一切，改文案等用户手动重新生成（自动重生成会让屏幕上的数字自己跳，很吓人）
        this.stopTimers()
        this.setData({ countdownText: '00:00', expired: true, waitingText: '' })
        return
      }

      /*
       * 40 秒还没绑上，就该给点说法了。
       *
       * 到这时候用户已经输完码（或者根本没找到输码的地方），页面却只会转圈，
       * 一直转到 10 分钟倒计时结束、显示「这串数字已失效」——然后他再生成一个、
       * 再等十分钟，循环下去。而最常见的原因根本不在这个页面上：
       * 相框还绑在别人的微信里，或者压根没联网。
       */
      if (!this.data.stalled && Date.now() - this._pollStartedAt > STALL_MS) {
        this.setData({ stalled: true, waitingText: '相框还没有响应' })
      }

      this.setData({ countdownText: this.formatRemain(remain) })
    }, 1000)

    this._pollStartedAt = Date.now()
    this._poll = setInterval(() => this.checkBound(), POLL_INTERVAL)
  },

  stopTimers() {
    if (this._tick) {
      clearInterval(this._tick)
      this._tick = null
    }
    if (this._poll) {
      clearInterval(this._poll)
      this._poll = null
    }
  },

  /* ------------------------------------------------------------ 确认绑定 */

  async checkBound() {
    if (this._bound) return
    if (Date.now() - this._pollStartedAt > POLL_MAX) {
      this.stopTimers()
      return
    }

    try {
      const household = await get(API.householdMe)
      const devices = (household && household.devices) || []
      if (devices.length === 0) return

      // 一旦确认绑定就立刻停轮询：多打一次就可能读到「刚解绑」的中间态
      this._bound = true
      this.stopTimers()
      this.setData({
        scene: 'bound',
        deviceName: devices[0].name || '相框'
      })
    } catch (err) {
      // 轮询失败不改场景：网络抖一下就把用户从「等着」打成「失败」是最烦人的体验
      console.warn('[bind] 轮询失败，下一轮再试', err)
    }
  },

  /* ------------------------------------------------------------ 交互 */

  copyCode() {
    if (this.data.scene !== 'ready' || this.data.expired) return
    const code = this.data.digits.map((d) => d.c).join('')
    if (!code) return
    wx.setClipboardData({
      data: code,
      success: () => wx.showToast({ title: '已复制', icon: 'none' })
    })
  },

  finish() {
    /*
     * 绑定成功后直接进传图页。
     * 用 redirectTo 而非 navigateTo：绑定页已经完成使命，留在栈里用户从传图页
     * 返回时会看到一张「码已用过」的过期页面。也非 switchTab —— upload 不再是 tab 页。
     */
    wx.redirectTo({ url: '/album/pages/upload/upload' })
  }
})
