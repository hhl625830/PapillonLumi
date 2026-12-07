/**
 * chat.js — 文字找照片 + 让相框显示这张
 *
 * 设计规格：V1.4 §3.3（找照片页）。检索契约：POST /v1/dialog/query，top_k 固定 4
 * （与 4 格结果卡对齐）；下发契约：POST /v1/devices/{device_id}/display → 202 受理。
 *
 * 为什么是**单轮**（D14）：原来每发一轮就往上叠一个气泡 + 一张结果卡 + 一个同名按钮，
 * 屏幕越用越长，长辈要在多个一模一样的「让相框显示这张」之间分辨谁是谁。
 * 现在新一次检索**替换**上一张结果卡，上方留一枚「我找过的」灰 chip 记录这次的短语。
 * 页面上永远只有一张结果卡、一个主按钮。
 *
 * 文案纪律（D15 / P5）：本页没有录音入口，也没有录音能力，所以任何一处的文案
 * 都不得暗示"可以用声音找图"（这类词在 V1.4 里被逐条点名删除）。
 * placeholder 是「写下想找什么照片…」。
 *
 * 状态纪律（§7）：`POST /display` 只回 202，那是受理不是上屏。按钮态一律来自
 * `utils/display-state.js` 的纯函数 decide()，本页只负责 +2/+6/+14/+30s 的时序。
 */
const { API } = require('../../utils/constants')
const { post, get } = require('../../utils/request')
const command = require('../../utils/command')
const { resolveMediaUrl } = require('../../utils/media-url')
const { preload } = require('../../utils/media-loader')
const { decide, MAX_ATTEMPT } = require('../../utils/display-state')

/**
 * 主按钮文案。五态与预览页同源（§7.5），外加「未绑定」这个 reject 分支 ——
 * 它不是 decide() 的状态，是 pushDisplay() 的失败原因。
 */
const BTN_TEXT = {
  idle: '让相框显示这张',
  pending: '正在发送…',
  shown: '✓ 相框正在显示这张',
  offline: '相框离线，等联网后显示',
  timeout: '没发出去，点这里再试',
  unbound: '绑定相框后才会显示'
}

/** 对账时刻：下发受理后 +2 / +6 / +14 / +30s（§7.2，共 4 次 GET） */
const POLL_OFFSETS_MS = [2000, 6000, 14000, 30000]

/**
 * 给结果补上按钮与计数文案。
 * 只在「当前选中的就是被下发的那张」时才显示下发态 —— 换选一张必须是可点的新命令。
 */
function decorate(reply) {
  const items = reply.items || []
  const selected = reply.selected || ''
  const count = items.length
  const state =
    reply.pushedAssetId && reply.pushedAssetId === selected ? reply.pushState || 'pending' : 'idle'

  return Object.assign({}, reply, {
    countText: count > 1 ? '共 ' + count + ' 张 · 点一下换一张' : '共 ' + count + ' 张',
    btnText: BTN_TEXT[state] || BTN_TEXT.idle,
    /* 只有空闲与「没发出去」可点，其余四态都没有可做的事 */
    btnDisabled: state !== 'idle' && state !== 'timeout'
  })
}

Page({
  data: {
    inputValue: '',
    sending: false,
    /** 当前结果卡对应的短语，同时就是上方那枚「我找过的」chip 的内容 */
    query: '',
    /** 单张结果卡：{ kind, items, selected, ambiguous, degraded, pushedAssetId, pushState, ... } */
    reply: null,
    suggests: ['去年生日的照片', '在海边拍的', '全家福']
  },

  onLoad() {
    /** 一次点击只允许一条命令在途，防连点堆 generation */
    this._pushing = false
    this._pollTimers = []
    this._polls = []
    // 预取设备摘要：点按钮时才取会让用户多等一个 RTT，且失败时错误归因不清
    command.ensureDevice().catch(() => {})
  },

  onUnload() {
    /*
     * 检索请求没法在这里 abort（RequestTask 只存在于 request.js 内部），
     * 但卸载后回调里的 setData 会打到已销毁的页面并刷警告。
     * 记个标记，晚到的回调什么都不做；对账定时器一并了断。
     */
    this._destroyed = true
    this.stopTracking()
  },

  onHide() {
    this.stopTracking()
  },

  onInput(e) {
    this.setData({ inputValue: e.detail.value })
  },

  useSuggest(e) {
    const text = e.currentTarget.dataset.text
    this.setData({ inputValue: text }, () => this.send())
  },

  /** 重发：失败态那一张卡上的〔重发〕，用同一个短语再检一次 */
  resend() {
    if (this.data.sending) return
    this.setData({ inputValue: this.data.query }, () => this.send())
  },

  /**
   * 发起一次检索。
   * 单轮替换的关键就在这里：先清掉旧结果（reply: null），再发请求 ——
   * 不新起一张卡，页面高度永远不增长。
   */
  async send() {
    const text = (this.data.inputValue || '').trim()
    if (!text || this.data.sending) return

    this.stopTracking()
    this.setData({ inputValue: '', sending: true, query: text, reply: null })

    try {
      const res = await post(API.dialogQuery, {
        text: text,
        input_modality: 'text',
        // top_k=4：结果卡固定 4 格，多返回的项无处显示
        top_k: 4
      })
      if (this._destroyed) return
      this.setData({ reply: decorate(this.normalizeReply(res)) })
      this.fillLocals()
    } catch (err) {
      if (this._destroyed) return
      console.error('[chat] 检索失败', err)
      /* 两种失败必须分开说（§3.3 状态矩阵）：
       * 「没找到服务」是后端不可达，让用户去查自己的网络只会白折腾。 */
      const code = (err && err.code) || ''
      const network = code === 'NETWORK' || /^BACKEND_/.test(code)
      this.setData({
        reply: decorate({
          kind: network ? 'network' : 'error',
          items: [],
          selected: '',
          turnId: '',
          ambiguous: false,
          degraded: false,
          pushedAssetId: '',
          pushState: ''
        })
      })
    } finally {
      if (!this._destroyed) this.setData({ sending: false })
    }
  },

  /**
   * 把这一轮结果的缩略图下载成本地文件（utils/media-loader.js）。
   *
   * 与列表页同一通道：真机上 `<image>` 加载 http 网络图片会失败且不报错，
   * `wx.downloadFile` 落到本地再显示才稳定。结果卡只有 4 格，并发上限对这里等于不限。
   *
   * 按 asset_id 合并，不按位置回填：下载在途时用户可能又发了一轮，位置早就过期。
   */
  async fillLocals() {
    const reply = this.data.reply
    const items = (reply && reply.items) || []
    if (!items.length) return

    try {
      const loaded = await preload(items, 'thumb_url')
      if (this._destroyed || !this.data.reply) return

      const map = {}
      loaded.forEach((it) => {
        if (it && it.asset_id && it.thumb_local) map[it.asset_id] = it.thumb_local
      })
      if (!Object.keys(map).length) return

      const next = this.data.reply.items.map((it) =>
        map[it.asset_id] ? Object.assign({}, it, { thumb_local: map[it.asset_id] }) : it
      )
      this.setData({ reply: decorate(Object.assign({}, this.data.reply, { items: next })) })
    } catch (err) {
      console.error('[chat] 缩略图本地化失败', err)
    }
  },

  normalizeReply(res) {
    const result = (res && res.result) || {}
    /* 结果缩略图同样是 PUBLIC_BASE 绝对地址，归一化规则与列表页一致，
     * 否则「检索出来的 4 张全灰」而列表页正常 —— 更让人确认不了到底哪层坏了 */
    const items = (result.items || []).slice(0, 4).map((it) =>
      Object.assign({}, it, {
        thumb_url: resolveMediaUrl(it.thumb_url),
        preview_url: resolveMediaUrl(it.preview_url)
      })
    )
    return {
      kind: items.length ? 'results' : 'empty',
      /* degraded 时结果仍展示，只是加提示条 */
      degraded: !!res.degraded_from,
      /* 「不太确定，这是最接近的几张」只在 ambiguous 时出现 */
      ambiguous: result.status === 'ambiguous',
      items: items,
      turnId: res.turn_id || '',
      selected: items.length ? items[0].asset_id : '',
      pushedAssetId: '',
      pushState: ''
    }
  },

  /** `<image>` 加载失败：与其它页同一行格式，便于一眼看出是哪一层断的 */
  onImgError(e) {
    const ds = (e && e.currentTarget && e.currentTarget.dataset) || {}
    const errMsg = (e && e.detail && e.detail.errMsg) || 'unknown'
    console.error('[chat] 图片加载失败 asset=' + (ds.id || '?') + ' err=' + errMsg + ' src=' + (ds.src || ''))
  },

  /**
   * 点缩略图换选中项。
   * 选中态有三个载体（§6.6）：4rpx 描边 + 右上角「已选」徽标 + 未选中格压暗，
   * 颜色不是唯一载体。
   */
  selectPhoto(e) {
    const id = e.currentTarget.dataset.id
    const reply = this.data.reply
    if (!id || !reply || !reply.items) return
    if (reply.selected === id) return
    this.setData({ reply: decorate(Object.assign({}, reply, { selected: id })) })
  },

  /* ================= 下发 + 对账 ================= */

  patchReply(patch) {
    if (this._destroyed || !this.data.reply) return
    this.setData({ reply: decorate(Object.assign({}, this.data.reply, patch)) })
  },

  /**
   * 让相框显示这张。
   * 成功 = 服务端受理（拿到 command_id），不等于相框已亮 —— 上屏由 decide() 判定。
   */
  async setCurrent() {
    const reply = this.data.reply
    if (!reply || this._pushing) return
    if (!reply.selected || reply.btnDisabled) return

    const assetId = reply.selected
    this._pushing = true
    this._trackAssetId = assetId
    this._polls = []
    /* 立刻进「正在发送…」：这是本机事实（请求在路上），不是对相框的猜测 */
    this.patchReply({ pushedAssetId: assetId, pushState: 'pending' })

    try {
      const res = await command.pushDisplay({ assetId, turnId: reply.turnId })
      if (this._destroyed) return
      wx.showToast({ title: command.toastFor(res), icon: 'none', duration: 2000 })
      if (res.deviceOnline === false) {
        this.applyDisplayState({ state: 'offline', canRetry: false, continuePolling: false })
        return
      }
      this.startTracking(assetId)
    } catch (err) {
      if (this._destroyed) return
      console.error('[chat] 下发失败', err)
      const d = command.describeError(err)
      wx.showToast({ title: d.toast, icon: 'none' })
      if (d.code === 'NO_DEVICE' || d.code === 'DEVICE_NOT_FOUND') {
        this.patchReply({ pushedAssetId: assetId, pushState: 'unbound' })
        // 设备不存在多半是刚被解绑，清缓存让下次点击重新取摘要
        if (d.code === 'DEVICE_NOT_FOUND') command.resetCache()
      } else {
        this.patchReply({ pushedAssetId: assetId, pushState: 'timeout' })
      }
    } finally {
      this._pushing = false
    }
  },

  startTracking(wantAssetId) {
    this.stopTracking()
    this._trackAssetId = wantAssetId
    this._pollTimers = POLL_OFFSETS_MS.map((offset, i) =>
      setTimeout(() => this.pollDisplay(wantAssetId, i + 1), offset)
    )
  },

  stopTracking() {
    ;(this._pollTimers || []).forEach((t) => clearTimeout(t))
    this._pollTimers = []
  },

  /**
   * 第 attempt 次对账。单次请求失败不改判（下一轮再试），跑满 4 次仍失败才落 timeout。
   */
  async pollDisplay(wantAssetId, attempt) {
    if (this._destroyed || this._trackAssetId !== wantAssetId) return

    let poll = null
    try {
      const household = await get(API.householdMe)
      const device = ((household && household.devices) || [])[0]
      poll = {
        attempt,
        nowShowingAssetId: (device && device.now_showing && device.now_showing.asset_id) || '',
        /* 没有 devices[] 就没有「在线」可言；那属于未绑定，不在这里猜 */
        deviceOnline: device ? !!device.online : false
      }
    } catch (err) {
      console.error('[chat] 对账失败 attempt=' + attempt, (err && err.code) || err)
    }

    if (this._destroyed || this._trackAssetId !== wantAssetId) return

    if (!poll) {
      if (attempt >= MAX_ATTEMPT) {
        this.applyDisplayState({ state: 'timeout', canRetry: true, continuePolling: false })
      }
      return
    }

    this._polls.push(poll)
    this.applyDisplayState(decide({ wantAssetId, polls: this._polls }))
  },

  /** decide() 的结论 → 按钮文案。纯渲染映射（§7.5），不新增任何判定条件 */
  applyDisplayState(verdict) {
    const state = (verdict && verdict.state) || 'timeout'
    this.patchReply({ pushedAssetId: this._trackAssetId || '', pushState: state })
    if (!verdict || !verdict.continuePolling) this.stopTracking()

    /* S-B / S-C 结论写进 globalData，任何页面 onShow 都能读到（§7.2） */
    const app = typeof getApp === 'function' ? getApp() : null
    if (app && app.globalData) {
      app.globalData.displayState = {
        assetId: this._trackAssetId || '',
        state,
        at: Date.now()
      }
    }
  }
})
