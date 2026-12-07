/**
 * preview.js — 单张照片大图 + 「设为相框当前照片」
 *
 * 为什么要有这一页：原来「设为当前」只藏在**相册列表的长按菜单**里，
 * 而长按是隐藏手势 —— 用户看到照片只会点，点开是系统 previewImage，
 * 里面没有任何按钮可加。结果就是「找不到入口」。
 *
 * 这一页只做一件事：看大图、把它推到相框。所以底栏只有一个按钮，
 * 不放收藏/删除/分享 —— 那些属于列表页的长按菜单，混在一起会让人不敢点。
 *
 * 数据由列表页通过 app.globalData.albumPreview 传入（{ list, index }），
 * 不走 URL 参数：assets 数组塞进 query 会超长，且中文文件名需要反复编解码。
 */
const command = require('../../utils/command')
const { resolveMediaUrl } = require('../../utils/media-url')
const { downloadToLocal } = require('../../utils/media-loader')

Page({
  data: {
    list: [],
    index: 0
  },

  _pushing: false,

  onLoad() {
    const app = typeof getApp === 'function' ? getApp() : null
    const payload = (app && app.globalData && app.globalData.albumPreview) || {}
    /* 上游（gallery / home）已经归一化过，这里再做一次是**兜底**而不是重复：
     * 本页也可能由别的入口装入列表，而 resolveMediaUrl 是幂等的，不会叠加。 */
    const list = (payload.list || [])
      .filter((it) => it && it.thumb_url)
      .map((it) =>
        Object.assign({}, it, {
          thumb_url: resolveMediaUrl(it.thumb_url),
          preview_url: resolveMediaUrl(it.preview_url)
        })
      )
    const index = Math.min(Math.max(payload.index || 0, 0), Math.max(list.length - 1, 0))
    this.setData({ list, index })
    this.loadLocal(index)
  },

  /**
   * 把当前这一张下载成本地临时文件（utils/media-loader.js）。
   *
   * 只下「正在看的那一张」而不是整个列表：swiper 里可能挂着一百多张，
   * 全下先把带宽吃满，用户还停在第一张。翻页时 onSwiperChange 再按需下。
   * 失败只留日志、不改 data —— `<image>` 继续用远程 URL 兜底。
   */
  async loadLocal(index) {
    const item = this.data.list[index]
    if (!item || item.preview_local) return
    const url = item.preview_url || item.thumb_url
    if (!url) return

    const local = await downloadToLocal(url)
    /* 下载在途时用户可能已经返回列表：对已销毁页面 setData 只会打警告，
     * 而 Console 是这条链路唯一的诊断渠道，不该被自己的噪音占满 */
    if (!local || this._destroyed) return
    /* 用带下标的 data 路径，而不是整体替换 list：整体替换会让 swiper 重建、
     * 正在滑动的手势被打断。下标是下载开始时的那个，target 就是那一项。 */
    const patch = {}
    patch['list[' + index + '].preview_local'] = local
    this.setData(patch)
  },

  onSwiperChange(e) {
    this.setData({ index: e.detail.current })
    this.loadLocal(e.detail.current)
  },

  /** `<image>` 加载失败：大图这一层失败时用户看到的是纯白/纯灰，必须留下日志 */
  onImgError(e) {
    const ds = (e && e.currentTarget && e.currentTarget.dataset) || {}
    const errMsg = (e && e.detail && e.detail.errMsg) || 'unknown'
    console.error('[preview] 图片加载失败 asset=' + (ds.id || '?') + ' err=' + errMsg + ' src=' + (ds.src || ''))
  },

  onUnload() {
    this._destroyed = true
    /* 取出即用，不留在 globalData 里 —— 下次进别的入口会带着旧列表 */
    const app = typeof getApp === 'function' ? getApp() : null
    if (app && app.globalData) app.globalData.albumPreview = null
  },

  async onSetCurrent() {
    /* 单飞：连点会连发多条命令，每条都带新 generation，相框会来回翻图 */
    if (this._pushing) return
    const item = this.data.list[this.data.index]
    if (!item || !item.asset_id) return

    this._pushing = true
    wx.showLoading({ title: '正在发送', mask: true })
    try {
      const res = await command.pushDisplay({ assetId: item.asset_id })
      wx.hideLoading()
      wx.showToast({ title: command.pushedText(res), icon: 'none', duration: 2000 })
    } catch (err) {
      wx.hideLoading()
      const d = command.describeError(err)
      wx.showToast({ title: d.toast, icon: 'none', duration: 2200 })
      /* 设备不存在多半是刚被解绑：清缓存，下次点击重新取家庭摘要 */
      if (d.code === 'DEVICE_NOT_FOUND' || d.code === 'NO_DEVICE') command.resetCache()
    } finally {
      this._pushing = false
    }
  }
})
