/**
 * chat.js — 文字找照片
 *
 * 设计规格：V1.7 §2.4（找照片页）。检索契约：POST /v1/dialog/query，top_k 固定 4
 * （与 4 格结果卡对齐）。
 *
 * 为什么是**单轮**（D14）：原来每发一轮就往上叠一个气泡 + 一张结果卡 + 一个同名按钮，
 * 屏幕越用越长，长辈要在多个一模一样的「让相框显示这张」之间分辨谁是谁。
 * 现在新一次检索**替换**上一张结果卡，上方留一枚「我找过的」灰 chip 记录这次的短语。
 * 页面上永远只有一张结果卡；点照片进入预览页查看或执行操作。
 *
 * 文案纪律（D15 / P5）：本页没有录音入口，也没有录音能力，所以任何一处的文案
 * 都不得暗示"可以用声音找图"（这类词在 V1.4 里被逐条点名删除）。
 * placeholder 是「写下想找什么照片…」。
 *
 */
const { API } = require('../../utils/constants')
const { post } = require('../../utils/request')
const { resolveMediaUrl } = require('../../utils/media-url')
const { preload } = require('../../utils/media-loader')
const previewNav = require('../../utils/preview-nav')

function metaOf(item) {
  if (!item) return ''
  const parts = []
  if (item.capture_time) {
    const d = new Date(item.capture_time)
    parts.push(!isNaN(d.getTime()) ? `${d.getFullYear()}年${d.getMonth() + 1}月` : '拍摄时间未知')
  } else parts.push('拍摄时间未知')
  if (item.place_name) parts.push(String(item.place_name).trim())
  return parts.filter(Boolean).join(' · ')
}

Page({
  data: {
    inputValue: '',
    sending: false,
    /** 当前结果卡对应的短语，同时就是上方那枚「我找过的」chip 的内容 */
    query: '',
    /** 单张结果卡：{ kind, items, degraded, ... } */
    reply: null,
    focusInput: false,
    suggests: ['去年生日的照片', '在海边拍的', '全家福']
  },

  onLoad() {
    this._destroyed = false
  },

  onUnload() {
    this._destroyed = true
  },

  decorate(reply) {
    const items = reply.items || []
    return Object.assign({}, reply, {
      countText: '共 ' + items.length + ' 张',
      items: items.map((item) => Object.assign({}, item, { displayMeta: metaOf(item) }))
    })
  },

  onInput(e) {
    this.setData({ inputValue: e.detail.value })
  },

  useSuggest(e) {
    const text = e.currentTarget.dataset.text
    this.setData({ inputValue: text }, () => this.send())
  },

  /** 搜索失败后用原查询重试。 */
  resend() {
    if (this.data.sending) return
    this.setData({ inputValue: this.data.query }, () => this.send())
  },

  editQuery() {
    this.setData({ inputValue: this.data.query, focusInput: true })
  },

  /**
   * 发起一次检索。
   * 单轮替换的关键就在这里：先清掉旧结果（reply: null），再发请求 ——
   * 不新起一张卡，页面高度永远不增长。
   */
  async send() {
    const text = (this.data.inputValue || '').trim()
    if (!text || this.data.sending) return

    this.setData({ inputValue: '', focusInput: false, sending: true, query: text, reply: null })

    try {
      const res = await post(API.dialogQuery, {
        text: text,
        input_modality: 'text',
        // top_k=4：结果卡固定 4 格，多返回的项无处显示
        top_k: 4
      })
      if (this._destroyed) return
      this.setData({ reply: this.decorate(this.normalizeReply(res)) })
      this.fillLocals()
    } catch (err) {
      if (this._destroyed) return
      console.error('[chat] 检索失败', err)
      this.setData({
        reply: this.decorate({
          kind: 'error',
          items: []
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
      this.setData({ reply: this.decorate(Object.assign({}, this.data.reply, { items: next })) })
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
      degraded: !!res.degraded_from || result.status === 'ambiguous',
      items
    }
  },

  /** `<image>` 加载失败：与其它页同一行格式，便于一眼看出是哪一层断的 */
  onImgError(e) {
    const ds = (e && e.currentTarget && e.currentTarget.dataset) || {}
    const errMsg = (e && e.detail && e.detail.errMsg) || 'unknown'
    console.error('[chat] 图片加载失败 asset=' + (ds.id || '?') + ' err=' + errMsg + ' src=' + (ds.src || ''))
  },

  /** 点结果照片进入预览；结果中不预选照片，也不在搜索卡片内直接下发。 */
  openPhoto(e) {
    const index = Number(e.currentTarget.dataset.index)
    const reply = this.data.reply
    if (!reply || !reply.items || !reply.items[index]) return
    previewNav.openPreview(reply.items, reply.items[index].asset_id)
  }
})
