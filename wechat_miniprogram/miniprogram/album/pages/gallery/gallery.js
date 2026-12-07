/**
 * gallery.js — 全部照片
 *
 * 分页用游标（`next_cursor`），不用 offset：相册顶部随时会插入新照片，
 * offset 分页在「一边翻页一边有新图」时必然出现重复行或漏行。
 *
 * 三条交互边界：
 *   - 点击 = 预览（只读，不改任何状态）；
 *   - 长按 = 「设为相框当前照片」/「从相册删除」（写操作必须多一步确认手感，
 *     不能和预览共用单击）；
 *   - 删除是软删：服务端同时作废指向它的未执行命令，但**相框本地缓存不会清**，
 *     屏上那张会一直留到推下一张 —— 文案必须照实说，否则用户会以为屏也黑了。
 */
const { API } = require('../../utils/constants')
const { get, post, del } = require('../../utils/request')
const { resolveAssetBadge, formatRelative } = require('../../utils/format')
const command = require('../../utils/command')
const store = require('../../utils/store')
const { planDuplicateRemoval } = require('../../utils/duplicate')
const { openPreview } = require('../../utils/preview-nav')
const { resolveMediaUrl } = require('../../utils/media-url')
const { preload } = require('../../utils/media-loader')

/** 一页 30：3 列网格正好 10 行，超一屏再触发加载，不会空着一大片 */
const PAGE_SIZE = 30

Page({
  data: {
    /** loading | ready | error */
    scene: 'loading',
    items: [],
    noMore: false,
    loadingMore: false,
    /** A03 六个固定规则视图；空字符串 = 全部照片 */
    templates: [],
    activeTemplate: ''
  },

  _cursor: null,
  _loading: false,
  /** 删除单飞：确认弹窗关掉到请求返回之间，用户可能去长按另一张 */
  _deleting: false,
  /** 下发单飞：见 pushDisplay */
  _pushing: false,

  onLoad() {
    this.loadTemplates().catch(() => {})
    this.refresh()
  },

  onPullDownRefresh() {
    this.refresh().then(() => wx.stopPullDownRefresh())
  },

  onReachBottom() {
    this.loadMore()
  },

  /* ------------------------------------------------------------ 加载 */

  async loadTemplates() {
    const res = await get(API.albumTemplates)
    this.setData({ templates: (res && res.items) || [] })
  },

  switchTemplate(e) {
    const id = e.currentTarget.dataset.id || ''
    if (id === this.data.activeTemplate) return
    this._cursor = null
    this.setData({ activeTemplate: id, items: [], scene: 'loading', noMore: false }, () => this.refresh())
  },

  async refresh() {
    if (this._loading) return
    this._loading = true
    this.setData({ scene: this.data.items.length ? this.data.scene : 'loading' })

    try {
      const path = this.data.activeTemplate ? API.albumItems(this.data.activeTemplate) : API.assets
      const res = await get(path, { limit: PAGE_SIZE })
      const list = this.decorate((res && res.items) || [])
      this._cursor = (res && res.next_cursor) || null
      this.setData({
        scene: 'ready',
        items: list,
        noMore: !this._cursor,
        loadingMore: false
      })
      /* 不 await：首屏先按远程 URL 渲染，本地化只是增强，不能拖住列表出现 */
      this.fillLocal(list)
    } catch (err) {
      console.error('[gallery] 加载失败', err)
      // 已有数据时不要把整页打成错误态：用户正看着照片，翻页失败只需底部提示
      if (this.data.items.length === 0) this.setData({ scene: 'error' })
      else wx.showToast({ title: '加载失败，请重试', icon: 'none' })
    } finally {
      this._loading = false
    }
  },

  async loadMore() {
    if (this._loading || !this._cursor || this.data.noMore) return
    this._loading = true
    this.setData({ loadingMore: true })

    try {
      const path = this.data.activeTemplate ? API.albumItems(this.data.activeTemplate) : API.assets
      const res = await get(path, { limit: PAGE_SIZE, cursor: this._cursor })
      const more = this.decorate((res && res.items) || [])
      this._cursor = (res && res.next_cursor) || null
      this.setData({
        items: this.data.items.concat(more),
        noMore: !this._cursor,
        loadingMore: false
      })
      this.fillLocal(more)
    } catch (err) {
      console.error('[gallery] 翻页失败', err)
      this.setData({ loadingMore: false })
      wx.showToast({ title: '加载失败，请重试', icon: 'none' })
    } finally {
      this._loading = false
    }
  },

  /**
   * 把缩略图下载成本地临时文件再显示（utils/media-loader.js）。
   *
   * 为什么不让 `<image>` 直连远程 URL：真机上服务端/网络/URL 全部正常（手机浏览器能打开
   * 同一张 L2 签名 URL），但微信 `<image>` 加载 http 网络图片这一层就是不出图且不报错。
   * 换 `wx.downloadFile` 走原生下载，再把**本地路径**交给 `<image>`，绕开这一层限制。
   *
   * 两处刻意的写法：
   *   · **不 await**（调用方直接 this.fillLocal(...)）：本地化是增强，不能让「图出现」
   *     依赖 30 次下载全部完成；
   *   · 结果按 **asset_id** 合并回当前列表，不按下标回填 —— 下载期间可能翻页、删图、
   *     下拉刷新，下标早就错位了，按下标回填会出现「A 的图显示在 B 的格子里」。
   */
  async fillLocal(list) {
    if (!list || !list.length) return
    try {
      const loaded = await preload(list, 'thumb_url')
      const map = {}
      loaded.forEach((it) => {
        if (it && it.asset_id && it.thumb_local) map[it.asset_id] = it.thumb_local
      })
      if (!Object.keys(map).length) return
      const items = this.data.items.map((it) =>
        map[it.asset_id] ? Object.assign({}, it, { thumb_local: map[it.asset_id] }) : it
      )
      this.setData({ items })
    } catch (err) {
      /* 本地化成功与否都不该影响列表已经渲染出来的结果，所以只留痕、不外抛
       * （外抛会变成 unhandled rejection，把 Console 刷脏 —— 而 Console 是这条链路上
       * 唯一的诊断渠道，不能被自己的异常噪音占满） */
      console.error('[gallery] 缩略图本地化失败', err)
    }
  },

  /**
   * 挂上展示字段：胶囊判定顺序是契约，统一走 format.resolveAssetBadge，不在这里另写一套。
   *
   * 媒体地址在这里归一化（utils/media-url.js）：后端给的是 **PUBLIC_BASE 绝对 URL**，
   * 与本机 `resolveApiBase()` 探测出来的接口基址是两份配置，不一致时接口通、图全灰。
   * 在赋值时改，wxml 里就还是 `src="{{item.thumb_url}}"`（wxml 不支持任意函数调用），
   * 且预览页拿到的也是归一化后的地址，两处一致。
   */
  decorate(list) {
    return list.map((item) => {
      const badge = resolveAssetBadge(item)
      return Object.assign({}, item, {
        badgeKey: badge.key,
        // 规则相册 DTO 只有 capture_time/upload_time，没有索引状态；不伪造「索引中」
        badgeText: this.data.activeTemplate ? '' : badge.text,
        timeText: formatRelative(item.created_at || item.upload_time),
        thumb_url: resolveMediaUrl(item.thumb_url),
        preview_url: resolveMediaUrl(item.preview_url)
      })
    })
  },

  /**
   * `<image>` 加载失败。**必须有**，这是本页唯一的可观测出口：
   * `<image>` 失败时界面上只是一块灰，没有任何提示，后端也没有 access log ——
   * 不在这里打一行，真机上「图全灰」就只能靠猜是域名、白名单还是地址不对。
   * errMsg 在开发者工具里通常带完整 URL，真机上只有一句 load image failed，
   * 所以把 src 一并打出来。
   */
  onImgError(e) {
    const ds = (e && e.currentTarget && e.currentTarget.dataset) || {}
    const errMsg = (e && e.detail && e.detail.errMsg) || 'unknown'
    console.error('[gallery] 图片加载失败 asset=' + (ds.id || '?') + ' err=' + errMsg + ' src=' + (ds.src || ''))
  },

  /**
   * 第一张缩略图加载成功时打一行。与上面的失败日志配成一对：
   * **两条都没有**说明 `<image>` 根本没发起请求（懒加载在零高度容器里不会触发），
   * 只有失败说明地址不对，有成功说明图片链路已经通了。
   */
  onImgLoad() {
    if (this._imgLoadLogged) return
    this._imgLoadLogged = true
    console.log('[gallery] 图片链路正常：缩略图已成功加载')
  },

  retry() {
    this.refresh()
  },

  /**
   * 空态引导去传图。
   * upload 不是 tab 页（tabBar 已被「蝴蝶 | 相册」占用），switchTab 会失败，改 navigateTo。
   */
  goUpload() {
    wx.navigateTo({ url: '/album/pages/upload/upload' })
  },

  /* ------------------------------------------------------------ 预览 */

  /**
   * 点击预览。
   *
   * 先判**点中的这一张**有没有图，而不是「整个列表里有没有图」：
   * 索引中的照片 thumb_url 是空的，若只判列表非空就会打开预览器并跳去第一张
   * —— 用户点的是 A 的占位块，看到的是 B 的大图。
   *
   * 跳的是自家预览页（不是系统 previewImage）：系统预览器里加不了按钮，
   * 「设为相框当前照片」就只剩长按菜单一条隐藏路径。
   */
  onPreview(e) {
    const index = e.currentTarget.dataset.index
    const current = this.data.items[index] || {}
    if (!current.thumb_url) {
      wx.showToast({ title: '这张照片还在处理中', icon: 'none' })
      return
    }
    openPreview(this.data.items, current.asset_id)
  },

  /* ------------------------------------------------------------ 长按菜单 */

  onActions(e) {
    const index = e.currentTarget.dataset.index
    const item = this.data.items[index]
    if (!item) return

    const actions = ['设为相框当前照片', item.favorite ? '取消收藏' : '收藏', '从相册删除']
    wx.showActionSheet({
      itemList: actions,
      success: (res) => {
        if (res.tapIndex === 0) this.pushDisplay(item)
        else if (res.tapIndex === 1) this.toggleFavorite(item)
        else if (res.tapIndex === 2) this.confirmDelete(item)
      },
      fail: () => {}
    })
  },

  async toggleFavorite(item) {
    if (!item || !item.asset_id) return
    const favorite = !item.favorite
    try {
      await post(API.assetFavorite(item.asset_id), { favorite })
      const items = this.data.items.map((it) => (it.asset_id === item.asset_id ? Object.assign({}, it, { favorite }) : it))
      this.setData({ items })
      if (this.data.activeTemplate === 'favorite' && !favorite) this.dropItem(item.asset_id)
    } catch (err) {
      wx.showToast({ title: '收藏失败，请重试', icon: 'none' })
    }
  },

  /** A06 候选组确认入口：只建议、不自动删；用户逐组确认后复用既有 DELETE */
  async openDuplicates() {
    try {
      const res = await get(API.duplicateCandidates)
      const groups = (res && res.groups) || []
      if (!groups.length) {
        wx.showToast({ title: '没有发现重复照片', icon: 'none' })
        return
      }
      this.confirmDuplicateGroup(groups, 0)
    } catch (err) {
      wx.showToast({ title: '重复候选加载失败', icon: 'none' })
    }
  },

  confirmDuplicateGroup(groups, index) {
    const group = groups[index]
    if (!group) return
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
      success: async (res) => {
        if (!res.confirm) return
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
        this.refresh()
        this.confirmDuplicateGroup(groups, index + 1)
      }
    })
  },

  async pushDisplay(item) {
    /*
     * 单飞：连点或反复长按同一张会连发多条 show_assets 命令。
     * 每条都带新 generation，设备按序执行 —— 屏上会来回翻，
     * 用户以为相框坏了。chat 页早就有 _pushing，这里必须一致。
     */
    if (this._pushing) return
    this._pushing = true
    wx.showLoading({ title: '正在发送', mask: true })
    try {
      const result = await command.pushDisplay({ assetId: item.asset_id })
      wx.hideLoading()
      // 离线不是失败：命令已受理，等相框上线自取（pushedText 把「已设置」与「已排队」分成两句）
      wx.showToast({ title: command.pushedText(result), icon: 'none', duration: 2000 })
    } catch (err) {
      wx.hideLoading()
      console.error('[gallery] 设置失败', err)
      const d = command.describeError(err)
      wx.showToast({ title: d.toast, icon: 'none', duration: 2000 })
      // 设备不存在多半是刚被解绑，清缓存让下次点击重新取摘要
      if (d.code === 'DEVICE_NOT_FOUND') command.resetCache()
    } finally {
      this._pushing = false
    }
  },

  /* ------------------------------------------------------------ 删除 */

  /**
   * 删除前的确认。
   *
   * 文案必须点出「相框上还会显示」—— 删除只改云端，设备本地缓存按容量淘汰，
   * 不会因为云端删了就把屏上的图撤掉。不说这句，用户删完盯着相框会以为没删成功。
   */
  confirmDelete(item) {
    wx.showModal({
      title: '删除这张照片？',
      content: '删除后家里人都看不到这张了。相框上如果正显示它，会留到你推下一张。',
      confirmText: '删除',
      confirmColor: '#D70015',
      success: (res) => {
        if (res.confirm) this.doDelete(item.asset_id)
      }
    })
  },

  async doDelete(assetId) {
    if (this._deleting || !assetId) return
    this._deleting = true
    wx.showLoading({ title: '正在删除', mask: true })

    try {
      await del(API.assetDelete(assetId))
      wx.hideLoading()
      this.dropItem(assetId)
      wx.showToast({ title: '已删除', icon: 'none', duration: 1500 })
    } catch (err) {
      wx.hideLoading()
      // 404 = 服务端已经没有这张（别的成员删过，或上一次请求其实成功了只是没收到回执）。
      // 本地列表是过期视图，按「已删」收尾；提示失败会让用户对着一个点不动的项反复点。
      if (err && err.statusCode === 404) {
        this.dropItem(assetId)
        wx.showToast({ title: '这张已经不在了', icon: 'none', duration: 1500 })
        return
      }
      console.error('[gallery] 删除失败', err)
      wx.showToast({ title: '删除失败，请重试', icon: 'none' })
    } finally {
      this._deleting = false
    }
  },

  /**
   * 从本地列表摘掉一项。
   *
   * 按 asset_id 找，不按长按时记下的下标：请求在途期间列表可能已被下拉刷新替换，
   * 旧下标会指向另一张照片 —— 用户删 A，看到消失的是 B。
   * 也不整页 refresh：会丢滚动位置并重置游标，翻到第 5 页的人会被弹回顶部。
   */
  dropItem(assetId) {
    const items = this.data.items.filter((i) => i.asset_id !== assetId)
    if (items.length === this.data.items.length) return
    this.setData({ items })
    // 首页的「最近照片」和封面是同一份数据的另一份拷贝，不标记的话返回首页还挂着它
    store.markAssetsChanged()
  }
})
