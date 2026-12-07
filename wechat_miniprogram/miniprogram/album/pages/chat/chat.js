/**
 * chat.js — 文字对话找图 + 设为相框当前照片
 *
 * 设计规格：docs/design/pages/chat-v1.0.md（V1.1）
 * 检索契约：POST /v1/dialog/query，top_k 固定 4（与 4 格结果卡对齐）
 * 下发契约：POST /v1/devices/{device_id}/display → 202 受理
 *           → 设备 GET /v1/devices/pending 取命令（见 utils/command.js 头注释）
 *
 * 结果卡是多选一的：接口给 4 张，用户真正想推上屏的可能不是第一张。
 * 所以「选中」是显式状态，默认第一张，点缩略图切换；按钮只认 selected。
 */
const { API } = require('../../utils/constants')
const { post } = require('../../utils/request')
const command = require('../../utils/command')
const { resolveMediaUrl } = require('../../utils/media-url')
const { preload } = require('../../utils/media-loader')

/**
 * 轮次计数器。用对象而不是裸数字：页面可能被重复装载（热重载 / 断言台），
 * 模块级 `let` 在多实例之间共享会让 turn_id 串台，包一层每次装载都是新计数。
 */
const turnSeq = { n: 0 }

/** 给结果补上按钮态：文案由「是否已推送 + 是否离线排队」决定，不靠 wxml 里三元表达式拼 */
function decorate(reply) {
  const items = reply.items || []
  const selected = reply.selected || ''
  const pushed = !!selected && reply.pushedAssetId === selected
  const count = items.length

  let btnText = '设为相框当前照片'
  if (pushed) btnText = reply.pushOffline ? '已排队，等相框上线' : '已设为相框当前照片'

  return Object.assign({}, reply, {
    btnText,
    btnDisabled: pushed || !selected,
    // 一张时提示无意义，多张才提示「可点选」——否则这句会变成噪音
    countText: count > 1 ? '共 ' + count + ' 张 · 点选一张' : '共 ' + count + ' 张'
  })
}

Page({
  data: {
    inputValue: '',
    sending: false,
    turns: [],
    scrollTarget: '',
    suggests: ['去年生日的照片', '在海边拍的', '全家福']
  },

  onLoad() {
    /** 一次点击只允许一条命令在途，防连点堆 generation */
    this._pushing = false
    // 预取设备摘要：点按钮时才取会让用户多等一个 RTT，且失败时错误归因不清
    command.ensureDevice().catch(() => {})
  },

  onUnload() {
    /*
     * 检索请求没法在这里 abort（RequestTask 只存在于 request.js 内部），
     * 但卸载后回调里的 setData 会打到已销毁的页面并刷警告。
     * 记个标记，晚到的回调什么都不做。
     */
    this._destroyed = true
  },

  onInput(e) {
    this.setData({ inputValue: e.detail.value })
  },

  useSuggest(e) {
    const text = e.currentTarget.dataset.text
    this.setData({ inputValue: text }, () => this.send())
  },

  async send() {
    const text = (this.data.inputValue || '').trim()
    if (!text || this.data.sending) return

    turnSeq.n += 1
    const id = 'turn_' + turnSeq.n
    const turns = this.data.turns.concat([{ id, text, reply: null, pending: true }])

    this.setData({ turns, inputValue: '', sending: true }, () => this.scrollToBottom(id))

    try {
      const res = await post(API.dialogQuery, {
        text: text,
        input_modality: 'text',
        // top_k=4：结果卡固定 4 格，多返回的项无处显示
        top_k: 4
      })
      this.updateTurn(id, { reply: decorate(this.normalizeReply(res)), pending: false })
      this.fillTurnLocals(id)
    } catch (err) {
      console.error('[chat] 检索失败', err)
      this.updateTurn(id, {
        reply: { status: 'error', message: '发送失败' },
        pending: false
      })
    } finally {
      if (!this._destroyed) this.setData({ sending: false })
    }
  },

  /**
   * 把这一轮结果的缩略图下载成本地文件（utils/media-loader.js）。
   *
   * 与列表页同一通道：真机上 `<image>` 加载 http 网络图片会失败且不报错，
   * `wx.downloadFile` 落到本地再显示才稳定。结果卡只有 4 格，`preload` 的并发上限
   * 对这里等于不限。
   *
   * 按 turn id + asset_id 合并，不按位置回填：下载在途时用户可能又发了一轮，
   * 位置信息早就过期（上一轮的结果被新气泡挤到了别处）。
   * 页面已卸载（_destroyed）时直接丢弃，避免对已销毁页面 setData。
   */
  async fillTurnLocals(turnId) {
    const turn = this.data.turns.filter((t) => t.id === turnId)[0]
    const items = (turn && turn.reply && turn.reply.items) || []
    if (!items.length) return

    try {
      const loaded = await preload(items, 'thumb_url')
      if (this._destroyed) return

      const map = {}
      loaded.forEach((it) => {
        if (it && it.asset_id && it.thumb_local) map[it.asset_id] = it.thumb_local
      })
      if (!Object.keys(map).length) return

      const turns = this.data.turns.map((t) => {
        if (t.id !== turnId || !t.reply || !t.reply.items) return t
        const next = t.reply.items.map((it) =>
          map[it.asset_id] ? Object.assign({}, it, { thumb_local: map[it.asset_id] }) : it
        )
        return Object.assign({}, t, { reply: Object.assign({}, t.reply, { items: next }) })
      })
      this.setData({ turns })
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
      status: result.status || 'not_found',
      // degraded 时结果仍展示，只是加提示
      degraded: !!res.degraded_from,
      items: items,
      turnId: res.turn_id || '',
      selected: items.length ? items[0].asset_id : '',
      pushedAssetId: '',
      pushOffline: false
    }
  },

  /** `<image>` 加载失败：与其它页同一行格式，便于一眼看出是哪一层断的 */
  onImgError(e) {
    const ds = (e && e.currentTarget && e.currentTarget.dataset) || {}
    const errMsg = (e && e.detail && e.detail.errMsg) || 'unknown'
    console.error('[chat] 图片加载失败 asset=' + (ds.id || '?') + ' err=' + errMsg + ' src=' + (ds.src || ''))
  },

  /** 点缩略图换选中项；已推送那张被重新选中时按钮保持完成态 */
  selectPhoto(e) {
    const { turn, id } = e.currentTarget.dataset
    if (!turn || !id) return
    const turns = this.data.turns.map((t) => {
      if (t.id !== turn || !t.reply || !t.reply.items) return t
      return Object.assign({}, t, {
        reply: decorate(Object.assign({}, t.reply, { selected: id }))
      })
    })
    this.setData({ turns })
  },

  updateTurn(id, patch) {
    if (this._destroyed) return
    const turns = this.data.turns.map((t) => (t.id === id ? Object.assign({}, t, patch) : t))
    this.setData({ turns }, () => this.scrollToBottom(id))
  },

  scrollToBottom(id) {
    if (this._destroyed) return
    this.setData({ scrollTarget: 'anchor_' + id })
  },

  /**
   * 设为相框当前展示：写一条 show_assets 命令，设备自行拉取。
   * 成功 = 服务端受理（拿到 command_id），不等于相框已亮 —— 这一点在离线时尤其要分清。
   */
  async setCurrent(e) {
    const turnId = e.currentTarget.dataset.turn
    const turn = this.data.turns.filter((t) => t.id === turnId)[0]
    if (!turn || !turn.reply || this._pushing) return

    const assetId = turn.reply.selected
    if (!assetId || turn.reply.btnDisabled) return

    this._pushing = true
    wx.showLoading({ title: '发送中', mask: true })

    try {
      const res = await command.pushDisplay({ assetId, turnId: turn.reply.turnId })
      wx.hideLoading()

      this.updateTurn(turnId, {
        reply: decorate(
          Object.assign({}, turn.reply, {
            pushedAssetId: assetId,
            pushOffline: res.deviceOnline === false
          })
        )
      })
      wx.showToast({ title: command.toastFor(res), icon: 'none' })
    } catch (err) {
      wx.hideLoading()
      console.error('[chat] 下发失败', err)
      const d = command.describeError(err)
      wx.showToast({ title: d.toast, icon: 'none' })
      // 设备不存在多半是刚被解绑，清缓存让下次点击重新取摘要
      if (d.code === 'DEVICE_NOT_FOUND') command.resetCache()
    } finally {
      this._pushing = false
    }
  }
})
