/**
 * home.js — 相框状态页
 *
 * 设计规格：docs/design/pages/home-v1.0.md
 * 数据来源：GET /v1/households/me（设备摘要）、GET /v1/assets?limit=6（最近照片）
 */
const { API, ENV } = require('../../utils/constants')
const { get } = require('../../utils/request')
const { formatBytes, resolveAssetBadge } = require('../../utils/format')
const store = require('../../utils/store')
const { openPreview } = require('../../utils/preview-nav')

/** 切回页面的刷新节流，避免反复 onShow 打爆接口（E-07） */
const REFRESH_THROTTLE = 30 * 1000

/**
 * 开发期诊断文案。正式版不显示（见 load 里的 ENV 判断）。
 *
 * 「网络或服务异常」把三种完全不同的原因合成了一句：后端没启动、后端地址变了、
 * 手机与 Mac 不在同一 Wi-Fi。三者排查方向完全不同，所以这里把**实际用的地址**
 * 和错误码放出来 —— 这行字的存在意义就是让下一次不必再靠猜。
 */
function describeError(err) {
  if (!err) return ''
  if (err.code === 'NETWORK') {
    return err.baseUrl ? '连不上 ' + err.baseUrl : '网络中断'
  }
  if (err.statusCode) {
    return String(err.statusCode) + (err.code ? ' ' + err.code : '')
  }
  return err.message || ''
}

Page({
  data: {
    /** loading | ready | unbound | error */
    scene: 'loading',
    /** 仅开发版的错误诊断（真实地址 / 错误码），正式版恒为空 */
    errHint: '',
    deviceName: '',
    online: false,
    coverUrl: '',
    fw: '—',
    cacheCount: '0 张',
    cacheText: '0 MB',
    photos: []
  },

  _lastLoadAt: 0,
  _loading: false,

  onLoad() {
    this.load(true)
  },

  onShow() {
    /*
     * 刚在照片列表里删过图、或刚传完一张：本地列表已经过期，30s 节流必须让路 ——
     * 否则用户删掉一张返回首页，那张还挂在「最近照片」里，看着像没删成功。
     */
    if (store.assetsChangedAfter(this._lastLoadAt)) {
      this.load(false)
      return
    }
    if (Date.now() - this._lastLoadAt < REFRESH_THROTTLE) return
    this.load(false)
  },

  onPullDownRefresh() {
    this.load(false).then(() => wx.stopPullDownRefresh())
  },

  async load(showSkeleton) {
    if (this._loading) return
    this._loading = true
    this._lastLoadAt = Date.now()
    if (showSkeleton) this.setData({ scene: 'loading' })

    try {
      const [household, assets] = await Promise.all([
        get(API.householdMe),
        get(API.assets, { limit: 6 })
      ])
      this.applyData(household, assets)
    } catch (err) {
      console.error('[home] 加载失败', err)
      this.setData({
        scene: 'error',
        errHint: ENV === 'prod' ? '' : describeError(err)
      })
    } finally {
      this._loading = false
    }
  },

  applyData(household, assets) {
    /*
     * 把摘要写进 globalData —— utils/command.js 早就在读这个位置（「复用首页已拉到的缓存」），
     * 但从来没有人写，那个缓存一直是 null，等于每次下发命令都白打一次 /households/me。
     * 写在这里而不是写进 app.js：只有真正拉到数据的地方才知道数据是什么。
     */
    const app = typeof getApp === 'function' ? getApp() : null
    if (app && app.globalData) app.globalData.household = household

    const devices = (household && household.devices) || []
    if (devices.length === 0) {
      this.setData({ scene: 'unbound' })
      return
    }

    const device = devices[0]
    const cache = device.cache || {}
    const rawPhotos = (assets && assets.items) || []

    const photos = rawPhotos.map((item) => {
      const badge = resolveAssetBadge(item)
      return Object.assign({}, item, {
        badgeKey: badge.key,
        badgeText: badge.text
      })
    })

    /*
     * 「当前展示」取 device.now_showing —— 设备 ack 过的最后一张，不是「最近上传的一张」。
     * 两者在「传了新照片但没推给相框」时完全不同，用后者等于给用户看一个假的相框画面。
     * now_showing 为空（从未成功下发过）才退到最近一张：卡片上的小图只是视觉填充，
     * 不是「相框正在显示这张」的声明，所以兜底不会误导人。
     */
    const showing = device.now_showing || null
    const coverUrl = (showing && showing.thumb_url) || ''

    this.setData({
      scene: 'ready',
      deviceName: device.name || '相框',
      online: !!device.online,
      coverUrl: coverUrl || (photos.length && photos[0].thumb_url) || '',
      fw: device.fw || '—',
      cacheCount: (cache.count || 0) + ' 张',
      cacheText: formatBytes(cache.bytes || 0),
      photos: photos
    })
  },

  /**
   * 主按钮：去传图
   *
   * 相册并入 PAPILLON 后 tabBar 只有「蝴蝶 | 相册」两项，upload 已不是 tab 页。
   * switchTab 跳非 tab 页会直接失败（控制台 not a tabBar page），按钮表现为「点了没反应」，
   * 所以这里必须走 navigateTo。返回时用 navigateBack 即可回到本页。
   */
  goUpload() {
    wx.navigateTo({ url: '/album/pages/upload/upload' })
  },

  /** 次按钮：去对话（同上，chat 亦非 tab 页） */
  goChat() {
    wx.navigateTo({ url: '/album/pages/chat/chat' })
  },

  /** 未绑定态：去配对页（小程序出码 / 相框输码） */
  goBind() {
    wx.navigateTo({ url: '/album/pages/bind/bind' })
  },

  /** 状态卡：进设置（解绑、隐私、版本） */
  goSettings() {
    wx.navigateTo({ url: '/album/pages/settings/settings' })
  },

  /** 「全部」入口：照片列表（游标分页） */
  goAll() {
    wx.navigateTo({ url: '/album/pages/gallery/gallery' })
  },

  /**
   * 点「最近照片」里的一张 → 大图预览（底部有「设为相框当前照片」）。
   *
   * 之前这块网格没有任何点击绑定，点了完全没反应。用户看到首页三张照片、
   * 想让它上屏，却找不到任何入口 —— 只能进列表页长按，而长按是隐藏手势。
   */
  onPhotoTap(e) {
    const index = e.currentTarget.dataset.index
    const current = this.data.photos[index] || {}
    if (!current.thumb_url) {
      wx.showToast({ title: '这张照片还在处理中', icon: 'none' })
      return
    }
    openPreview(this.data.photos, current.asset_id)
  },

  retry() {
    this.load(true)
  }
})
