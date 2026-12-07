/**
 * home.js — 相册页（V1.4 合并 home + gallery，唯一的照片主页）
 *
 * 设计真源：docs/design/V1.4-小程序相册UI与交互重构.md
 *   §2.3  为什么合并（同一份 /v1/assets 不该有两套渲染）
 *   §3.1  线框图与控件清单；§3.1.1 相框条九态 S0–S8；§3.1.2 照片区状态矩阵
 *   §3.1.7 多台相框的最小方案；§5 删除清单 D1–D9 / D18；§7 状态可见性
 *
 * 页面结构（自上而下，与 §3.1 一一对应）：
 *   相框条（686×168，整条不可点，只有箭头 88×88 可点）
 *   → 动作行（传照片 / 找照片）
 *   → 筛选条（position: sticky; top: 0，滚动时始终可见）
 *   → 照片网格（218×218，无限滚动）
 *   → 底部状态行
 *
 * 数据来源：
 *   GET /v1/households/me     设备摘要（唯一绑定/在线判据，见 H-R1 / M4）
 *   GET /v1/assets            照片流（游标分页，一页 30）
 *   GET /v1/albums/templates  六个固定规则视图（筛选条，纯增强）
 *
 * 三条硬纪律（改这个文件前先读）：
 *   1. 相框条缩略图**永远**等于 device.now_showing（M3）。点了按钮也不乐观替换，
 *      没有 now_showing 就用占位灰，绝不拿「最近上传的一张」冒充相框画面。
 *   2. 离线（S3）与未绑定（S4）判据完全独立：devices[] 非空 + online===false → S3；
 *      devices[] 为空 → S4。离线时禁止把用户引向配网（H-R5）。
 *   3. 全页无长按手势（M2）。收藏/删除/上屏都在大图预览页的可见控件上。
 */
const { API, ENV } = require('../../utils/constants')
const { get } = require('../../utils/request')
const { formatBytes, formatRelative, resolveAssetBadge } = require('../../utils/format')
const store = require('../../utils/store')
const { openPreview } = require('../../utils/preview-nav')
const { resolveMediaUrl } = require('../../utils/media-url')
const { preload, downloadToLocal } = require('../../utils/media-loader')
const command = require('../../utils/command')
const { decide } = require('../../utils/display-state')

/** 切回页面的刷新节流，避免反复 onShow 打爆接口（E-07） */
const REFRESH_THROTTLE = 30 * 1000

/** 一页 30：3 列网格正好 10 行，超一屏再触发加载，不会空着一大片 */
const PAGE_SIZE = 30

/**
 * 「本机记得连过哪台相框」的本地键（§3.1.1 硬规定 2）。
 *
 * 只存 `{name, lastSeenAt}`，**不上传、不作为绑定判据**（判据永远只有 devices[]），
 * 唯一用途是选文案：devices[] 为空但本机有记忆时，说「没找到之前那台相框」而不是
 * 「还没有连接相框」——后者会误导（会话/账号变化会让 household 变空）。
 */
const LAST_FRAME_KEY = 'last_known_frame'

/** S6「已经显示在相框上」的可见窗口：5s 之后由 now_showing 自己说话（S1） */
const SHOWN_WINDOW_MS = 5000

/** 切换相框后状态位短暂显示「已切到 {name}」 */
const SWITCH_HINT_MS = 2000

/**
 * §7.2 轮询时序：+2/+6/+14/+30s，最多 4 次 GET。
 * 只在「重发」后跑这一串，onHide 立即停 —— 不做常驻轮询（§7.6 边界 3）。
 */
const POLL_DELAYS = [2000, 6000, 14000, 30000]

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

/* ------------------------------------------------------------ 本地存储（带护栏）
 * 测试桩与部分宿主环境不提供 setStorageSync；缺一个方法不该让整页崩掉 ——
 * 本地记忆只影响「说哪句文案」，不是主路径。
 */
function safeGetStorage(key) {
  if (typeof wx === 'undefined' || typeof wx.getStorageSync !== 'function') return ''
  try {
    return wx.getStorageSync(key)
  } catch (err) {
    return ''
  }
}

function safeSetStorage(key, value) {
  if (typeof wx === 'undefined' || typeof wx.setStorageSync !== 'function') return
  try {
    wx.setStorageSync(key, value)
  } catch (err) {
    /* 写失败只影响下一次的文案分支，不值得打断当前渲染 */
  }
}

/** 读本机历史记忆；没有 / 形状不对一律返回 null（不猜、不继承半个对象） */
function readLastKnownFrame() {
  const raw = safeGetStorage(LAST_FRAME_KEY)
  if (!raw || typeof raw !== 'object' || !raw.name) return null
  return { name: String(raw.name), lastSeenAt: raw.lastSeenAt || 0 }
}

/** 记住这台相框（只用于选文案，不上传、不作为绑定判据） */
function rememberLastKnownFrame(device) {
  if (!device) return
  safeSetStorage(LAST_FRAME_KEY, { name: device.name || '相框', lastSeenAt: Date.now() })
}

/**
 * 相框条的展示态（§3.1.1 九态）。
 * 用一个工厂而不是散落的 9 个字段：状态是一个整体，wxml 只读 `frame.*`，
 * 漏改一处的概率从 5 处降到 1 处。
 *
 * @param {string} state  S0–S8
 * @param {string} line1  文字行 1
 * @param {string} line2  文字行 2（空则不渲染）
 * @param {string} pill   '' | 'online' | 'offline'
 * @param {string} thumb  镜像缩略图地址（空 = 占位灰）
 * @param {string} variant S4 的子形态：'none' 从未连过 / 'lost' 本机有记忆
 */
function frameOf(state, line1, line2, pill, thumb, variant) {
  return {
    state: state,
    line1: line1 || '',
    line2: line2 || '',
    pill: pill || '',
    thumb: thumb || '',
    variant: variant || ''
  }
}

Page({
  data: {
    /** loading | ready | unbound | error（页面级骨架，照片区据此切态） */
    scene: 'loading',
    /** 仅开发版的错误诊断（真实地址 / 错误码），正式版恒为空 */
    errHint: '',
    /** 错误态正文。正式版恒为通用文案，开发版按原因区分 */
    errDesc: '网络或服务异常，下拉可重试',

    /** 相框条九态（§3.1.1）。S0 是首屏默认值，不等数据 */
    frame: frameOf('S0', '相框正在显示', '', '', ''),

    /* 相框条数据。deviceName / online / coverUrl / fw / cacheCount / cacheText 是
     * 摘要的扁平投影：D7 已把「固件 / 已缓存 / 缓存占用」三列从首屏删除（数据在设置页
     * 完整存在），字段保留是为了不打断既有契约与测试，界面不再渲染它们。 */
    deviceName: '',
    online: false,
    coverUrl: '',
    /** 镜像缩略图下载到本地后的临时路径；优先用于 <image src>（见 utils/media-loader.js） */
    coverLocal: '',
    fw: '—',
    cacheCount: '0 张',
    cacheText: '0 MB',

    /* §3.1.7 多台相框：N=1 时 multiDevice=false，整块不渲染（默认路径零变化） */
    devices: [],
    deviceCount: 0,
    multiDevice: false,
    currentDeviceId: '',
    /** 切换成功后状态位短暂显示的「已切到 {name}」，2s 后清空 */
    switchHint: '',

    /** S4 的两种文案（§3.1.1 硬规定 2） */
    unboundLost: false,
    lastKnownName: '',

    /* 照片区（§3.1.2 状态矩阵） */
    photos: [],
    templates: [],
    /** A03 六个固定规则视图；空字符串 = 全部照片 */
    activeTemplate: '',
    noMore: false,
    loadingMore: false,
    /** 已有照片但这次没加载成功 → 仅底部一条提示，照片照常可看（§3.1.2） */
    staleError: false
  },

  _lastLoadAt: 0,
  _loading: false,
  /** 游标分页：相册顶部随时插入新照片，offset 分页必然重复/漏行 */
  _cursor: null,
  /** 当前相框的设备摘要（切换相框时替换） */
  _device: null,
  /** 当前摘要里 now_showing 的 asset_id（格内 ✓ 角标的服务端判据） */
  _nowShowingId: '',
  /** 重发单飞：连点「再发一次」不能连发多条 show_assets */
  _pushing: false,
  /** 重发目标（S7 整条可点时重发的那一张） */
  _pendingAssetId: '',
  _polls: [],
  _pollTimers: [],
  _hintTimer: null,

  onLoad() {
    this._pollTimers = []
    this._polls = []
    this.loadTemplates()
    this.load(true)
  },

  onShow() {
    /*
     * 先按 globalData 里的下发状态刷一遍：从预览页返回时，那边可能刚发过命令，
     * 相框条要立刻从 S1 变 S5/S6，而不是等一次网络往返（§7.3 同屏闭环）。
     */
    this.syncDisplayState()

    /*
     * 刚在预览页删过图、或刚传完一张：本地列表已经过期，30s 节流必须让路 ——
     * 否则用户删掉一张返回首页，那张还挂在照片流里，看着像没删成功。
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

  onReachBottom() {
    this.loadMore()
  },

  onHide() {
    /* §7.2：切到后台立即停轮询，不在离线设备上耗满 30s */
    this.stopPolling()
  },

  onUnload() {
    this.stopPolling()
    if (this._hintTimer) {
      clearTimeout(this._hintTimer)
      this._hintTimer = null
    }
  },

  /* ------------------------------------------------------------ 加载 */

  /**
   * 拉第一屏：家庭摘要 + 照片流首页。
   *
   * 两件事必须同一个 Promise.all：相框条的「有几台 / 在不在线」与照片流是同一屏的
   * 两个区域，分两次渲染会出现「相框在线但照片区转圈」的中间态。
   *
   * @param {boolean} showSkeleton true 时把照片区切成骨架屏（首次进入 / 重试）
   */
  async load(showSkeleton) {
    if (this._loading) return
    this._loading = true
    this._lastLoadAt = Date.now()
    if (showSkeleton) {
      this.setData({ scene: 'loading', frame: frameOf('S0', '相框正在显示', '', '', '') })
    }

    try {
      const path = this.data.activeTemplate ? API.albumItems(this.data.activeTemplate) : API.assets
      const [household, assets] = await Promise.all([get(API.householdMe), get(path, { limit: PAGE_SIZE })])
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
      const patch = {
        errDesc: noBackend
          ? '连不上后端服务，确认已启动'
          : badBackend
          ? occupied
            ? '该端口被其它服务占用，或地址填错'
            : '后端有响应，但健康检查未通过'
          : '网络或服务异常，下拉可重试',
        errHint: isDev ? describeError(err) : '',
        /* S8：接口失败。相框条只陈述「连不上服务」，不说成未绑定（H-R2） */
        frame: frameOf('S8', '连不上服务', '下拉可以重试', '', '')
      }
      /* 已有数据时不要把整页打成错误态：用户正看着照片，失败只需底部一行提示 */
      if (this.data.photos.length > 0) {
        patch.scene = 'ready'
        patch.staleError = true
      } else {
        patch.scene = 'error'
        patch.staleError = false
      }
      this.setData(patch)
    } finally {
      this._loading = false
    }
  },

  /**
   * 把家庭摘要 + 照片流落到 data 上。
   *
   * 形状校验必须排在一切判断之前：`/v1/households/me` 回了 200，但对面根本不是相册
   * 后端（端口被别的应用占着 / 中间有代理错误页）时，`household` 是字符串，
   * `(household && household.devices) || []` 得到空数组，界面就显示「还没有连接相框」
   * ——**把「地址错了」说成「你去配对设备」**。这里不抛异常（抛出去会被 catch 当成
   * 网络错误，分类又错一层），直接在原地定成 error 态并返回。
   *
   * @param {object} household GET /v1/households/me 响应体
   * @param {object} assets    GET /v1/assets（或规则相册）响应体
   */
  applyData(household, assets) {
    if (!isPlainObject(household) || !isPlainObject(assets)) {
      this.setData({
        scene: 'error',
        staleError: false,
        errDesc: '网络或服务异常，下拉可重试',
        errHint: ENV !== 'prod' ? '后端返回了无法识别的数据，请确认地址指向相册后端' : '',
        frame: frameOf('S8', '连不上服务', '下拉可以重试', '', '')
      })
      return
    }

    /*
     * 把摘要写进 globalData —— utils/command.js 早就在读这个位置（「复用首页已拉到的
     * 缓存」），写在这里而不是写进 app.js：只有真正拉到数据的地方才知道数据是什么。
     */
    const app = typeof getApp === 'function' ? getApp() : null
    if (app && app.globalData) app.globalData.household = household

    const devices = (household && household.devices) || []
    const rawItems = (assets && assets.items) || []
    this._cursor = (assets && assets.next_cursor) || null

    const photos = this.decorate(rawItems)

    /* ── S4 未绑定：只认 devices[] 为空（H-R1）────────────────────────── */
    if (devices.length === 0) {
      const memory = readLastKnownFrame()
      this._device = null
      this._nowShowingId = ''
      const lost = !!memory
      const lastKnownName = memory ? memory.name : ''
      this.setData({
        scene: 'unbound',
        staleError: false,
        unboundLost: lost,
        lastKnownName: lastKnownName,
        devices: [],
        deviceCount: 0,
        multiDevice: false,
        currentDeviceId: '',
        photos: this.markDisplayBadges(photos),
        noMore: !this._cursor,
        loadingMore: false,
        frame: this.resolveFrame({ unbound: true, unboundLost: lost, lastKnownName: lastKnownName })
      })
      this.fillLocal(photos, '')
      return
    }

    /* ── S1/S2/S3：devices[] 非空 ──────────────────────────────────── */
    const device = this.resolveDevice(devices)
    rememberLastKnownFrame(device)
    this._device = device
    this.applyDevice(device, devices, photos)
    this.fillLocal(photos, this.data.coverUrl)
  },

  /**
   * 把某一台设备投影成「相框条 + 网格角标」。
   * 切换相框（§3.1.7）走同一条路径，保证「换设备」不会漏刷某个字段。
   *
   * @param {object} device 当前查看的设备摘要
   * @param {Array}  devices 全部设备（决定「共 N 台」是否出现）
   * @param {Array}  [photos] 新照片列表；不传则沿用当前 photos
   */
  applyDevice(device, devices, photos) {
    const d = device || {}
    const list = devices || []
    const showing = d.now_showing || null
    const cache = d.cache || {}
    /*
     * M3：缩略图永远来自 now_showing（相框已 ack 的事实的镜像）。
     * 没有 now_showing 就是占位灰（S2），**不拿「最近上传的一张」冒充相框画面** ——
     * 那会让用户对着小程序看到一张相框上根本没有的图。
     */
    const coverUrl = resolveMediaUrl((showing && showing.thumb_url) || '')
    this._nowShowingId = (showing && showing.asset_id) || ''

    const gridPhotos = photos || this.data.photos

    this.setData({
      scene: 'ready',
      staleError: false,
      deviceName: d.name || '相框',
      online: !!d.online,
      /* 每次换数据都把本地路径清空：旧的临时文件可能已被回收，留着会让 <image>
       * 指向一个不存在的文件（同样是灰块，且更难查）。 */
      coverLocal: '',
      coverUrl: coverUrl,
      fw: d.fw || '—',
      cacheCount: (cache.count || 0) + ' 张',
      cacheText: formatBytes(cache.bytes || 0),
      devices: list,
      deviceCount: list.length,
      multiDevice: list.length > 1,
      currentDeviceId: d.device_id || '',
      unboundLost: false,
      lastKnownName: '',
      photos: this.markDisplayBadges(gridPhotos),
      noMore: !this._cursor,
      loadingMore: false,
      frame: this.resolveFrame({ device: d, displayState: this.currentDisplayState() })
    })
  },

  async loadMore() {
    if (this._loading || this.data.loadingMore) return
    if (!this._cursor || this.data.noMore) return
    this._loading = true
    this.setData({ loadingMore: true })

    try {
      const path = this.data.activeTemplate ? API.albumItems(this.data.activeTemplate) : API.assets
      const res = await get(path, { limit: PAGE_SIZE, cursor: this._cursor })
      const more = this.decorate((res && res.items) || [])
      this._cursor = (res && res.next_cursor) || null
      this.setData({
        photos: this.markDisplayBadges(this.data.photos.concat(more)),
        noMore: !this._cursor,
        loadingMore: false,
        staleError: false
      })
      this.fillLocal(more)
    } catch (err) {
      console.error('[home] 翻页失败', err)
      /* 翻页失败只影响「还有没有下一页」，不把已经渲染的照片流打散 */
      this.setData({ loadingMore: false, staleError: true })
    } finally {
      this._loading = false
    }
  },

  /* ------------------------------------------------------------ 筛选条 */

  async loadTemplates() {
    try {
      const res = await get(API.albumTemplates)
      this.setData({ templates: (res && res.items) || [] })
    } catch (err) {
      /* 规则相册只是筛选增强：拉不到时保留「全部」，主路径不受影响 */
      console.error('[home] 相册模板加载失败', err)
    }
  },

  /**
   * 切换筛选视图。分段由服务端决定（规则只在云端，用户零配置），
   * 所以切一次就要重取首页并把游标归零。
   */
  switchTemplate(e) {
    const ds = (e && e.currentTarget && e.currentTarget.dataset) || {}
    const id = ds.id || ''
    if (id === this.data.activeTemplate) return
    this._cursor = null
    this.setData({ activeTemplate: id, photos: [], scene: 'loading', noMore: false }, () => this.load(false))
  },

  /* ------------------------------------------------------------ 展示字段 */

  /**
   * 挂上展示字段。三件事集中在这一处，wxml 里就只剩 `src="{{item.thumb_url}}"`
   * （wxml 不支持任意函数调用）：
   *
   *   1. 胶囊判定走 format.resolveAssetBadge —— V1.4 D3 之后它**只返回异常态**
   *      （上传失败 / 搜不到），正常态返回 null，格子上不出任何标签；
   *   2. 媒体地址归一化（utils/media-url.js）：后端给的是 PUBLIC_BASE 绝对 URL，
   *      与本机探测到的接口基址是两份配置，不归一化会出现「接口通、图全灰」；
   *   3. showBadge 是「下发状态」角标，由 markDisplayBadges 统一补。
   *
   * @param {Array} list 资产 DTO 列表
   * @returns {Array} 带 badgeKey / badgeText 归一化地址的新列表
   */
  decorate(list) {
    return (list || []).map((item) => {
      const badge = resolveAssetBadge(item)
      return Object.assign({}, item, {
        badgeKey: badge ? badge.key : null,
        badgeText: badge ? badge.text : null,
        thumb_url: resolveMediaUrl(item.thumb_url),
        preview_url: resolveMediaUrl(item.preview_url)
      })
    })
  },

  /**
   * 补「下发状态」角标（§3.1 控件清单：格内状态角标只两种）。
   *
   *   'shown'   → ✓ 在相框上：服务端 now_showing.asset_id 命中，或 §7 状态机判为 shown
   *   'pending' → ⏳ 待显示：刚受理 / 超时未上屏（都还没上屏，所以同一个角标）
   *   ''        → 不渲染
   *
   * 与异常胶囊是两个独立载体：右上角是下发状态，左下角是这张照片自身能不能用。
   *
   * @param {Array} photos 当前照片列表
   * @returns {Array} 每项多一个 showBadge 字段
   */
  markDisplayBadges(photos) {
    const list = photos || []
    const nowId = this._nowShowingId || ''
    const ds = this.currentDisplayState()
    return list.map((it) => {
      const item = it || {}
      const id = item.asset_id || ''
      let show = ''
      if (id && id === nowId) show = 'shown'
      else if (ds && ds.assetId && ds.assetId === id) show = ds.state === 'shown' ? 'shown' : 'pending'
      return Object.assign({}, item, { showBadge: show })
    })
  },

  /* ------------------------------------------------------------ 相框条九态 */

  /**
   * 读 §7 状态机写进 globalData 的那份结论。
   * `app.globalData.displayState = { assetId, state, at }`，state ∈ pending|shown|timeout|offline。
   *
   * S6（✓ 已经显示在相框上）只保留 5s：之后相框条本来就该由 now_showing 自己说话（S1），
   * 一直挂着「刚刚显示了」反而会把更重要的相对时间挤掉。
   *
   * @returns {object|null}
   */
  currentDisplayState() {
    const app = typeof getApp === 'function' ? getApp() : null
    const ds = app && app.globalData ? app.globalData.displayState : null
    if (!ds || typeof ds !== 'object' || !ds.assetId || !ds.state) return null
    if (ds.state === 'shown' && ds.at && Date.now() - ds.at > SHOWN_WINDOW_MS) return null
    return ds
  },

  /**
   * **相框条九态的唯一判定入口（§3.1.1 S0–S8）**。
   *
   * 判定顺序即优先级，不可调换：
   *   S8 接口失败 > S0 数据未到 > S4 未绑定 > S3 离线
   *   > S5 发送中 > S6 已上屏 > S7 超时 > S1 在线有图 > S2 在线无图
   *
   * 为什么 S3 排在 S5/S6/S7 之前：§7.5 里 offline 是终态，设备不在线时「没换图」
   * 是必然结果而不是故障，相框条必须说「相框离线」而不是「相框还没换图」。
   *
   * @param {object} input { loading, error, unbound, unboundLost, lastKnownName, device, displayState }
   * @returns {{state:string, line1:string, line2:string, pill:string, thumb:string, variant:string}}
   */
  resolveFrame(input) {
    const i = input || {}

    /* S8 接口失败（H-R2：请求失败只能是「状态未知」，绝不说成未绑定） */
    if (i.error) return frameOf('S8', '连不上服务', '下拉可以重试', '', '')

    /* S0 数据未到 */
    if (i.loading) return frameOf('S0', '相框正在显示', '', '', '')

    /* S4 未绑定：只认 devices[] 为空，且分「从未连过」与「本机有记忆」两种文案 */
    if (i.unbound) {
      if (i.unboundLost) {
        const name = i.lastKnownName || ''
        return frameOf(
          'S4',
          '没找到之前那台相框',
          name ? '之前连过「' + name + '」，可以重新确认或换一台' : '可以重新确认，或连接一台新相框',
          '',
          '',
          'lost'
        )
      }
      return frameOf('S4', '还没有连接相框', '点右边「连接相框」，跟着屏幕提示做', '', '', 'none')
    }

    const device = i.device || this._device || {}
    const online = !!device.online
    const showing = device.now_showing || null
    const thumb = resolveMediaUrl((showing && showing.thumb_url) || '')

    /* S3 离线：常态，不是错误。禁止出现「重新配网」类文案（H-R5） */
    if (!online) return frameOf('S3', '相框离线', '照片会在相框联网后送达', 'offline', thumb)

    /* S5 / S6 / S7：§7 状态机的渲染映射（不是新状态，页面不自造文案） */
    const ds = i.displayState !== undefined ? i.displayState : this.currentDisplayState()
    if (ds && ds.state === 'offline') return frameOf('S3', '相框离线', '照片会在相框联网后送达', 'offline', thumb)
    if (ds && ds.state === 'pending') return frameOf('S5', '正在发送…', '相框几秒内换图', 'online', thumb)
    if (ds && ds.state === 'shown') return frameOf('S6', '✓ 已经显示在相框上', '', 'online', thumb)
    if (ds && ds.state === 'timeout') return frameOf('S7', '相框还没换图', '点这里再发一次 →', 'online', thumb)

    /* S1 在线且有 now_showing */
    if (thumb) {
      const since = (showing && (showing.since || showing.acked_at || showing.at)) || ''
      return frameOf('S1', '相框正在显示', formatRelative(since), 'online', thumb)
    }

    /* S2 在线但从未显示过照片 */
    return frameOf('S2', '相框还没显示过照片', '点开任意照片，选「让相框显示这张」', 'online', '')
  },

  /* ------------------------------------------------------------ 多台相框（§3.1.7） */

  /**
   * 当前查看的那台：`app.globalData.currentDeviceId` 命中则用它，否则 devices[0]
   * （与后端排序一致）。会话级，不落盘；页面重进回到 devices[0]。
   */
  resolveDevice(devices) {
    const list = devices || []
    if (!list.length) return null
    const app = typeof getApp === 'function' ? getApp() : null
    const wanted = (app && app.globalData && app.globalData.currentDeviceId) || ''
    const hit = wanted ? list.find((d) => d && d.device_id === wanted) : null
    return hit || list[0]
  },

  /**
   * 「共 N 台 ›」→ 原生选择器切换。
   * 这是**可见入口触发的原生选择器**，不是隐藏手势（M2 不冲突：用户先看到
   * 「共 2 台」才知道能点）。
   */
  onSwitchDevice() {
    const devices = this.data.devices || []
    if (devices.length < 2) return
    wx.showActionSheet({
      itemList: devices.map((d) => (d.name || '相框') + (d.online ? '（在线）' : '（离线）')),
      success: (res) => {
        const device = devices[res.tapIndex]
        if (!device) return
        const app = typeof getApp === 'function' ? getApp() : null
        if (app && app.globalData) app.globalData.currentDeviceId = device.device_id || ''
        /*
         * command.js 把选中的设备缓存了 5min：不作废就会把照片推到**上一台** ——
         * 这正是 §3.1.7 标为「真 bug」的那条，切换后必须让缓存重新取摘要。
         */
        command.resetCache()
        this._device = device
        this.applyDevice(device, devices)
        /* 换了设备就换了 now_showing：镜像缩略图要重新本地化（真机 <image> 读不了远程 URL）。
         * 传空数组 = 只处理相框条那一张，不为切换动作把整屏缩略图重下一遍。 */
        this.fillLocal([], this.data.coverUrl)
        if (this._hintTimer) clearTimeout(this._hintTimer)
        this.setData({ switchHint: '已切到 ' + (device.name || '相框') })
        this._hintTimer = setTimeout(() => {
          this._hintTimer = null
          this.setData({ switchHint: '' })
        }, SWITCH_HINT_MS)
      },
      fail: () => {}
    })
  },

  /* ------------------------------------------------------------ 下发状态（§7） */

  /** 相框条：只有 S7（超时未上屏）整条可点，其余状态一律不响应（D8） */
  onFrameTap() {
    if (this.data.frame.state !== 'S7') return
    this.retrySend()
  },

  /** 把 §7 状态机的新结论写回 globalData，并立刻刷新相框条与格内角标 */
  setDisplayState(ds) {
    const app = typeof getApp === 'function' ? getApp() : null
    if (app && app.globalData) app.globalData.displayState = ds
    this._pendingAssetId = ds && ds.assetId ? ds.assetId : ''
    this.syncDisplayState()
  },

  /** 按 globalData 里的结论重算相框条与角标（不发起网络请求） */
  syncDisplayState() {
    if (!this._device) return
    const ds = this.currentDisplayState()
    /* 从预览页返回时，S5/S7 可能是那边写的：把重发目标接过来，
     * 否则「点这里再发一次」会因为没有 assetId 而静默失效 */
    if (ds && ds.assetId) this._pendingAssetId = ds.assetId
    this.setData({
      frame: this.resolveFrame({ device: this._device, displayState: ds }),
      photos: this.markDisplayBadges(this.data.photos)
    })
  },

  /**
   * S7「点这里再发一次」。
   * 重发后进入 S5（正在发送…），并用 §7.2 的时序去对账，直到落到 shown / offline / timeout。
   */
  async retrySend() {
    const assetId = this._pendingAssetId
    if (!assetId || this._pushing) return
    this._pushing = true
    this.setDisplayState({ assetId: assetId, state: 'pending', at: Date.now() })
    if (typeof wx.showLoading === 'function') wx.showLoading({ title: '正在发送', mask: true })

    try {
      await command.pushDisplay({ assetId: assetId })
      if (typeof wx.hideLoading === 'function') wx.hideLoading()
    } catch (err) {
      if (typeof wx.hideLoading === 'function') wx.hideLoading()
      console.error('[home] 重发失败', err)
      wx.showToast({ title: command.describeError(err).toast, icon: 'none', duration: 2000 })
      this.setDisplayState({ assetId: assetId, state: 'timeout', at: Date.now() })
      this._pushing = false
      return
    }

    this._pushing = false
    this.startPolling(assetId)
  },

  startPolling(assetId) {
    this.stopPolling()
    /* attempt 0 = 刚受理、尚无轮询结果；deviceOnline 取当前摘要，发送时离线就直接 S-C */
    this._polls = [{ attempt: 0, deviceOnline: !!this.data.online }]
    POLL_DELAYS.forEach((delay, idx) => {
      const timer = setTimeout(() => this.pollOnce(assetId, idx + 1), delay)
      this._pollTimers.push(timer)
    })
  },

  async pollOnce(assetId, attempt) {
    try {
      const household = await get(API.householdMe)
      const devices = (household && household.devices) || []
      const device = this.resolveDevice(devices) || {}
      const showing = device.now_showing || null
      this._polls.push({
        attempt: attempt,
        nowShowingAssetId: (showing && showing.asset_id) || '',
        deviceOnline: !!device.online
      })

      const verdict = decide({ wantAssetId: assetId, polls: this._polls })

      /* 先把最新事实换到相框条上（now_showing 变了就换图 —— 这不是乐观替换，
       * 是服务端已 ack 的事实），再落状态机结论。两步读同一份响应，没有中间态。 */
      this._device = device
      this._nowShowingId = (showing && showing.asset_id) || ''
      this.applyDevice(device, devices)
      this.setDisplayState({ assetId: assetId, state: verdict.state, at: Date.now() })
      /* 新的 now_showing 要重新本地化：真机上 <image> 读不了远程 URL */
      this.fillLocal([], this.data.coverUrl)

      if (!verdict.continuePolling) this.stopPolling()
    } catch (err) {
      console.error('[home] 上屏对账失败', err)
      this.stopPolling()
    }
  },

  stopPolling() {
    (this._pollTimers || []).forEach((t) => clearTimeout(t))
    this._pollTimers = []
  },

  /* ------------------------------------------------------------ 图片 */

  /**
   * 把缩略图下载成本地临时文件再显示（utils/media-loader.js）。
   *
   * 为什么必须这样：真机上服务端/网络/URL 全部正常（手机浏览器打开同一张 L2 签名 URL
   * 能出图），但微信 `<image>` 加载 http 网络图片这一层就是不出图且不报错。
   * `wx.downloadFile` 走原生下载绕开这一层，`<image>` 只读本地文件。
   *
   * 两处刻意的写法：
   *   · **不 await**（调用方直接 this.fillLocal(...)）：本地化是增强，不能让「图出现」
   *     依赖 30 次下载全部完成；
   *   · 结果按 **asset_id** 合并回当前列表，不按下标回填 —— 下载期间可能翻页、切筛选、
   *     下拉刷新，下标早就错位了，按下标回填会出现「A 的图显示在 B 的格子里」。
   *
   * 失败全部只留日志、不抛错 —— 页面继续用远程 URL 兜底，不许因为下载失败变空页。
   *
   * @param {Array}  list     刚刚渲染的那批照片
   * @param {string} coverUrl 相框条镜像缩略图的远程地址（可空）
   */
  async fillLocal(list, coverUrl) {
    try {
      const items = list || []
      const [loaded, coverLocal] = await Promise.all([
        items.length ? preload(items, 'thumb_url') : Promise.resolve([]),
        coverUrl ? downloadToLocal(coverUrl) : Promise.resolve('')
      ])

      const map = {}
      loaded.forEach((it) => {
        if (it && it.asset_id && it.thumb_local) map[it.asset_id] = it.thumb_local
      })

      const patch = {}
      if (Object.keys(map).length) {
        patch.photos = this.data.photos.map((it) =>
          map[it.asset_id] ? Object.assign({}, it, { thumb_local: map[it.asset_id] }) : it
        )
      }
      if (coverLocal) patch.coverLocal = coverLocal
      if (Object.keys(patch).length) this.setData(patch)
    } catch (err) {
      /* 只留痕、不外抛：本地化失败不能影响已经渲染的内容，
       * 也不能让 unhandled rejection 污染唯一的诊断渠道（Console） */
      console.error('[home] 图片本地化失败', err)
    }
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
    console.error('[home] 图片加载失败 asset=' + (ds.id || '?') + ' err=' + errMsg + ' src=' + (ds.src || ''))
  },

  /**
   * 第一张缩略图加载成功时打一行。与上面的失败日志配成一对：
   * **两条都没有**说明 `<image>` 根本没发起请求（懒加载在零高度容器里不会触发），
   * 只有失败说明地址不对，有成功说明图片链路已经通了。
   */
  onImgLoad() {
    if (this._imgLoadLogged) return
    this._imgLoadLogged = true
    console.log('[home] 图片链路正常：缩略图已成功加载')
  },

  /* ------------------------------------------------------------ 导航与动作 */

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

  /** 次按钮「找照片」（D9：旧文案在暗示本页能"说话"，而本页没有麦克风） */
  goChat() {
    wx.navigateTo({ url: '/album/pages/chat/chat' })
  },

  /** 未绑定态 / S4 的第二个出口：去配网页（只能由用户点击进入，H-R3） */
  goBind() {
    wx.navigateTo({ url: '/album/pages/bind/bind' })
  },

  /** 相框条箭头 88×88：进设置（解绑、隐私、版本） */
  goSettings() {
    wx.navigateTo({ url: '/album/pages/settings/settings' })
  },

  /**
   * 点任意照片格 → 大图预览（底部三个可见控件：让相框显示这张 / 收藏 / 删除）。
   *
   * 先判**点中的这一张**有没有图，而不是「整个列表里有没有图」：索引中的照片
   * thumb_url 是空的，若只判列表非空就会打开预览器并跳去第一张 ——
   * 用户点的是 A 的占位块，看到的是 B 的大图。
   */
  onPreview(e) {
    const ds = (e && e.currentTarget && e.currentTarget.dataset) || {}
    const index = typeof ds.index === 'number' ? ds.index : parseInt(ds.index, 10)
    const current = this.data.photos[index] || {}
    if (!current.thumb_url) {
      wx.showToast({ title: '这张照片还在处理中', icon: 'none' })
      return
    }
    openPreview(this.data.photos, current.asset_id)
  },

  /** 重试（错误态按钮 / S4 归属不明的「重新确认」） */
  retry() {
    this.load(true)
  }
})
