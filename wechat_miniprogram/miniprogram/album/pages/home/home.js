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
const { resolveMediaUrl } = require('../../utils/media-url')
const { preload, downloadToLocal } = require('../../utils/media-loader')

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
  /*
   * 地址探测全灭：这不是「网络中断」，而是「没找到后端」。
   * 把试过的地址全列出来，用户/开发者一眼就能判断是「后端没启动」还是「IP 变了」，
   * 下一步动作也只有两个：启动后端，或改覆盖地址。
   */
  if (err.code === 'BACKEND_UNREACHABLE') {
    const tried = err.tried || []
    if (!tried.length) return '没找到后端服务'
    return '没找到后端：' + tried.join(' / ') + ' 均无响应'
  }
  /*
   * 有人在应答但健康检查没过。和「没找到后端」必须分开讲：这时候让用户去启动后端
   * 是错的方向 —— 后端起了，坏的是它自己（或这个端口被别的应用占了）。
   */
  if (err.code === 'BACKEND_UNHEALTHY') {
    const reached = err.reached || err.tried || []
    return '后端有响应但健康检查未通过：' + reached.join(' / ')
  }
  if (err.statusCode) {
    return String(err.statusCode) + (err.code ? ' ' + err.code : '')
  }
  return err.message || ''
}

/** 普通对象判定：null / 数组 / 字符串 / 数字 都不算（用来挡住 HTML 错误页与原始文本） */
function isPlainObject(v) {
  return !!v && typeof v === 'object' && !Array.isArray(v)
}

Page({
  data: {
    /** loading | ready | unbound | error */
    scene: 'loading',
    /** 仅开发版的错误诊断（真实地址 / 错误码），正式版恒为空 */
    errHint: '',
    /** 错误态正文。正式版恒为通用文案，开发版按原因区分 */
    errDesc: '网络或服务异常，下拉可重试',
    deviceName: '',
    online: false,
    coverUrl: '',
    /** 封面图下载到本地后的临时路径；优先用于 <image src>（见 utils/media-loader.js） */
    coverLocal: '',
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
      /* 正式版只给通用文案：用户没有「启动后端」这个选项，给可执行提示等于误导。
       * 开发版才把「没找到后端」和「网络中断」分开讲。 */
      const isDev = ENV !== 'prod'
      const code = (err && err.code) || ''
      const noBackend = isDev && code === 'BACKEND_UNREACHABLE'
      const badBackend = isDev && code === 'BACKEND_UNHEALTHY'
      /* 回 4xx 的多半是端口被别的应用占着，4xx-less 的多半是后端自己坏了 ——
       * 两种排查动作不同（查端口占用 vs 看后端日志/数据库），正文就分开说。 */
      const occupied = badBackend && (err.alien || []).length > 0
      this.setData({
        scene: 'error',
        errDesc: noBackend
          ? '连不上后端服务，确认已启动'
          : badBackend
          ? occupied
            ? '该端口被其它服务占用，或地址填错'
            : '后端有响应，但健康检查未通过'
          : '网络或服务异常，下拉可重试',
        errHint: isDev ? describeError(err) : ''
      })
    } finally {
      this._loading = false
    }
  },

  applyData(household, assets) {
    /*
     * 形状校验必须排在一切判断之前。
     *
     * 为什么会拿到非对象：`/v1/households/me` 回了 200，但对面根本不是相册后端 ——
     * 端口被别的应用占着（catch-all 回一张 HTML 页面），或者中间有代理/网关的错误页。
     * 此时 `household` 是字符串，`(household && household.devices) || []` 得到空数组，
     * 界面就显示「还没有连接相框 / 去连接」——**把「地址错了」说成「你去配对设备」**。
     * 用户按提示去配对，当然配不上，而且再也回不到真正的原因。
     *
     * 这里不抛异常：抛出去会被 load 的 catch 当成网络错误，错误分类又错一层。
     * 直接在原地定成 error 态并返回。
     */
    if (!isPlainObject(household) || !isPlainObject(assets)) {
      this.setData({
        scene: 'error',
        errDesc: '网络或服务异常，下拉可重试',
        errHint: ENV !== 'prod' ? '后端返回了无法识别的数据，请确认地址指向相册后端' : ''
      })
      return
    }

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
        badgeText: badge.text,
        /* 媒体地址归一化：见 utils/media-url.js。后端给的是 PUBLIC_BASE 绝对地址，
         * 与本机探测到的接口基址未必同源；不改 origin 会出现「接口通、图全灰」。 */
        thumb_url: resolveMediaUrl(item.thumb_url),
        preview_url: resolveMediaUrl(item.preview_url)
      })
    })

    /*
     * 「当前展示」取 device.now_showing —— 设备 ack 过的最后一张，不是「最近上传的一张」。
     * 两者在「传了新照片但没推给相框」时完全不同，用后者等于给用户看一个假的相框画面。
     * now_showing 为空（从未成功下发过）才退到最近一张：卡片上的小图只是视觉填充，
     * 不是「相框正在显示这张」的声明，所以兜底不会误导人。
     */
    const showing = device.now_showing || null
    /* 封面与网格走同一条归一化：两者的 URL 来自不同字段（now_showing / items），
     * 漏掉任何一处都会留下一个恒灰的位置。 */
    const coverUrl = resolveMediaUrl((showing && showing.thumb_url) || '')

    const finalCover = coverUrl || (photos.length && photos[0].thumb_url) || ''

    this.setData({
      scene: 'ready',
      deviceName: device.name || '相框',
      online: !!device.online,
      /* 每次换数据都把本地路径清空：旧的临时文件可能已被回收，
       * 留着它会让 <image> 指向一个不存在的文件（同样是灰块，且更难查）。 */
      coverLocal: '',
      coverUrl: finalCover,
      fw: device.fw || '—',
      cacheCount: (cache.count || 0) + ' 张',
      cacheText: formatBytes(cache.bytes || 0),
      /* 本地路径同样要清：photos 是整份新对象，旧的 *_local 不会带过来，
       * 但显式写空让「先远程、后本地」的两段式行为在代码上一眼可见 */
      photos: photos.map((it) => Object.assign({}, it, { thumb_local: '' }))
    })
    this.fillLocal(photos, finalCover)
  },

  /**
   * 把封面与网格图下载成本地临时文件（utils/media-loader.js）。
   *
   * 为什么必须这样：真机上服务端/网络/URL 全部正常（手机浏览器打开同一张 L2 签名 URL
   * 能出图），但微信 `<image>` 加载 http 网络图片这一层就是不出图且不报错。
   * `wx.downloadFile` 走原生下载绕开这一层，`<image>` 只读本地文件。
   *
   * 不 await（调用方直接调）：本地化是增强，不能让首屏等下载。
   * 失败全部只留日志、不抛错 —— 页面继续用远程 URL 兜底，不许因为下载失败变空页。
   */
  async fillLocal(photos, coverUrl) {
    try {
      const [loaded, coverLocal] = await Promise.all([
        preload(photos || [], 'thumb_url'),
        coverUrl ? downloadToLocal(coverUrl) : Promise.resolve('')
      ])

      const map = {}
      loaded.forEach((it) => {
        if (it && it.asset_id && it.thumb_local) map[it.asset_id] = it.thumb_local
      })

      const patch = {}
      if (Object.keys(map).length) {
        /* 按 asset_id 合并回**当前** photos：下载期间列表可能已被新一次 load 替换，
         * 按下标回填会把 A 的图放到 B 的格子里 */
        patch.photos = this.data.photos.map((it) =>
          map[it.asset_id] ? Object.assign({}, it, { thumb_local: map[it.asset_id] }) : it
        )
      }
      if (coverLocal) patch.coverLocal = coverLocal
      if (Object.keys(patch).length) this.setData(patch)
    } catch (err) {
      /* 只留痕、不外抛：本地化失败不能影响首页已经渲染的内容，
       * 也不能让 unhandled rejection 污染唯一的诊断渠道（Console） */
      console.error('[home] 图片本地化失败', err)
    }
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

  /**
   * `<image>` 加载失败（封面与网格共用一个处理函数）。
   *
   * 首页同样没有别的可观测出口：图裂了就是一块灰。errMsg 在真机上只有一句
   * load image failed，所以把 src 一起打出来，才能和「接口基址对不对」对上号。
   */
  onImgError(e) {
    const ds = (e && e.currentTarget && e.currentTarget.dataset) || {}
    const errMsg = (e && e.detail && e.detail.errMsg) || 'unknown'
    console.error('[home] 图片加载失败 asset=' + (ds.id || '?') + ' err=' + errMsg + ' src=' + (ds.src || ''))
  },

  retry() {
    this.load(true)
  }
})
