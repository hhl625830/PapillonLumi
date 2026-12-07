/**
 * preview.js — 大图预览 + 三个可见动作（上屏 / 收藏 / 删除）
 *
 * 为什么这一页是三个动作而不是一个：原来「设为当前 / 收藏 / 删除」全藏在列表页的
 * 长按菜单里（V1.4 §1-P1 / D1），而长辈的心智里只有「点」。三个动作必须同时可见、
 * 每个热区 ≥88×88。
 *
 * 状态纪律（V1.4 §7）：`POST /display` 只回 202 + command_id，那是**受理**，不是上屏。
 * 「这张已经在相框上」的唯一证据是 `devices[0].now_showing.asset_id` 命中。判定全部
 * 交给 `utils/display-state.js` 的纯函数 `decide()`，本页不写第二套状态机。
 *
 * 本页只负责两件时序上的事（§7.4 明确要求时序留在页面里）：
 *   1. 下发成功后的 4 次对账 GET（+2 / +6 / +14 / +30s）；
 *   2. 进页面时的一次对账（只用来识别「这张已经在相框上」，不用来宣称"正在发送"）。
 *
 * 数据由列表页通过 app.globalData.albumPreview 传入（{ list, index }），不走 URL 参数：
 * assets 数组塞进 query 会超长，且中文文件名需要反复编解码。
 */
const command = require('../../utils/command')
const store = require('../../utils/store')
const { API } = require('../../utils/constants')
const { get, post, del } = require('../../utils/request')
const { resolveMediaUrl } = require('../../utils/media-url')
const { downloadToLocal } = require('../../utils/media-loader')
const { decide, MAX_ATTEMPT } = require('../../utils/display-state')

/**
 * 主按钮文案（V1.4 §3.4 五态 + §7.5 的「未绑定」reject 分支）。
 * 五态的 shape：idle / pending / shown / offline / timeout；
 * unbound 不是 decide() 的状态，它是 pushDisplay() 的 reject，走 describeError()。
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

/** 这些码表示「服务连不上」，与「相框离线」是两件事，不能混（§7.5 末行） */
const NET_CODES = ['NETWORK', 'BACKEND_UNREACHABLE', 'BACKEND_UNHEALTHY']

/**
 * dataset 里的 data-index 在不同基础库上可能是数字也可能是字符串，
 * 统一收敛成一个整数；拿不到就返回 -1，让调用方知道「这条事件没有下标」。
 */
function toIndex(raw) {
  const n = Number(raw)
  return Number.isFinite(n) && n >= 0 ? Math.floor(n) : -1
}

Page({
  data: {
    list: [],
    index: 0,
    /** idle | pending | shown | offline | timeout | unbound */
    btnKind: 'idle',
    btnText: BTN_TEXT.idle,
    btnDisabled: false,
    /** 当前这一张是否已收藏（状态双载体：描边星 ☆ / 实心星 ★） */
    favOn: false,
    /** 连不上服务：按钮区整体置灰 + 一行「连不上服务」（§3.4 状态矩阵） */
    netBlocked: false,
    /** 服务端说「相框现在显示的是这张」 */
    showingAssetId: '',
    /** 本次会话里被下发的那张 + 它的状态，换张看不会互相污染 */
    pushAssetId: '',
    pushState: ''
  },

  onLoad() {
    const app = typeof getApp === 'function' ? getApp() : null
    const payload = (app && app.globalData && app.globalData.albumPreview) || {}
    /* 上游（home）已经归一化过，这里再做一次是**兜底**而不是重复：
     * 本页也可能由别的入口装入列表，而 resolveMediaUrl 是幂等的，不会叠加。 */
    const list = (payload.list || [])
      .filter((it) => it && it.asset_id)
      .map((it) =>
        Object.assign({}, it, {
          thumb_url: resolveMediaUrl(it.thumb_url),
          preview_url: resolveMediaUrl(it.preview_url),
          /* 无 L1/L2 = 这张还在处理中：不给 <image> 一个空 src（那会静默白屏） */
          processing: !(it.preview_url || it.thumb_url),
          /* '' = 还在加载；'ok' / 'error' 是终态，由 bindload / binderror 写入 */
          imgState: ''
        })
      )
    const index = Math.min(Math.max(payload.index || 0, 0), Math.max(list.length - 1, 0))
    this.setData({ list, index }, () => this.syncButton())
    this.loadLocal(index)
    this.reconcile()
  },

  /** 从后台回来做一次对账（§7.2：只 1 次，不做常驻轮询） */
  onShow() {
    if (this.data.list.length) this.reconcile()
  },

  /**
   * 把当前这一张下载成本地临时文件（utils/media-loader.js）。
   *
   * 只下「正在看的那一张」：swiper 里可能挂着一百多张，全下先把带宽吃满，
   * 用户还停在第一张。翻页时 onSwiperChange 再按需下。
   * 失败只留日志、不改 data —— `<image>` 继续用远程 URL 兜底。
   */
  async loadLocal(index) {
    const item = this.data.list[index]
    if (!item || item.preview_local || item.processing) return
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
    const index = e.detail.current
    this.setData({ index }, () => this.syncButton())
    this.loadLocal(index)
  },

  /** `<image>` 加载成功：撤掉中央的「正在加载照片」 */
  onImgLoad(e) {
    const ds = (e && e.currentTarget && e.currentTarget.dataset) || {}
    const i = toIndex(ds.index)
    if (i < 0) return
    const item = this.data.list[i]
    if (!item || item.imgState === 'ok') return
    const patch = {}
    patch['list[' + i + '].imgState'] = 'ok'
    this.setData(patch)
  },

  /** `<image>` 加载失败：换成「这张照片暂时打不开」+〔重试〕，并留下可诊断的日志 */
  onImgError(e) {
    const ds = (e && e.currentTarget && e.currentTarget.dataset) || {}
    const errMsg = (e && e.detail && e.detail.errMsg) || 'unknown'
    console.error('[preview] 图片加载失败 asset=' + (ds.id || '?') + ' err=' + errMsg + ' src=' + (ds.src || ''))
    const i = toIndex(ds.index)
    if (i < 0) return
    const item = this.data.list[i]
    if (!item) return
    const patch = {}
    patch['list[' + i + '].imgState'] = 'error'
    /* 清掉本地路径：坏的可能只是本地那份临时文件，退回远程再试一次 */
    patch['list[' + i + '].preview_local'] = ''
    this.setData(patch)
  },

  /** 图片重试：把状态打回「加载中」，并重新走一次本地化 */
  onRetryImage(e) {
    const ds = (e && e.currentTarget && e.currentTarget.dataset) || {}
    const raw = toIndex(ds.index)
    const i = raw >= 0 ? raw : this.data.index
    const patch = {}
    patch['list[' + i + '].imgState'] = ''
    this.setData(patch, () => this.loadLocal(i))
  },

  onUnload() {
    this._destroyed = true
    this.stopTracking()
    /* 取出即用，不留在 globalData 里 —— 下次进别的入口会带着旧列表 */
    const app = typeof getApp === 'function' ? getApp() : null
    if (app && app.globalData) app.globalData.albumPreview = null
  },

  onHide() {
    /* 切后台立即停轮询，不再耗流量（§7.2） */
    this.stopTracking()
  },

  /* ================= 状态 ================= */

  /**
   * 按「当前这一张」算按钮态。
   *
   * 优先级：本次会话下发的那张 > 服务端说正在显示的那张 > 空闲。
   * 换成别的一张看时，按钮立刻回到空闲 —— 不能把 A 的「已上屏」挂到 B 头上。
   */
  syncButton() {
    const item = this.data.list[this.data.index] || {}
    const id = item.asset_id || ''
    let kind = 'idle'
    if (id && this.data.pushAssetId && id === this.data.pushAssetId && this.data.pushState) {
      kind = this.data.pushState
    } else if (id && this.data.showingAssetId && id === this.data.showingAssetId) {
      kind = 'shown'
    }
    this.setData({
      btnKind: kind,
      btnText: BTN_TEXT[kind] || BTN_TEXT.idle,
      /* 只有「空闲」与「发送失败」允许再点：其余四态都没有可做的事 */
      btnDisabled: kind !== 'idle' && kind !== 'timeout',
      favOn: !!item.favorite
    })
  },

  setPushState(assetId, state) {
    this.setData({ pushAssetId: assetId, pushState: state }, () => this.syncButton())
  },

  /**
   * 进页面 / 回前台的一次对账。
   *
   * 只用它识别「这张已经在相框上」这一个既成事实 —— 绝不因为没命中就把按钮说成
   * 「正在发送」，因为此刻什么都没发生（§7.5 的 pending 只属于刚受理的命令）。
   */
  async reconcile() {
    try {
      const household = await get(API.householdMe)
      if (this._destroyed) return
      const device = ((household && household.devices) || [])[0]
      const showing = (device && device.now_showing && device.now_showing.asset_id) || ''
      this.setData({ showingAssetId: showing, netBlocked: false }, () => this.syncButton())
    } catch (err) {
      if (this._destroyed) return
      const code = (err && err.code) || ''
      this.setData({ netBlocked: NET_CODES.indexOf(code) >= 0 })
    }
  },

  startTracking(assetId) {
    this.stopTracking()
    this._trackAssetId = assetId
    this._polls = []
    this._pollTimers = POLL_OFFSETS_MS.map((offset, i) =>
      setTimeout(() => this.pollDisplay(assetId, i + 1), offset)
    )
  },

  stopTracking() {
    ;(this._pollTimers || []).forEach((t) => clearTimeout(t))
    this._pollTimers = []
  },

  /**
   * 第 attempt 次对账（attempt = 1..4，与 decide() 的契约一致）。
   *
   * 单次请求失败不改判：下一轮再试；跑满 4 次仍失败才落 timeout，
   * 否则网络抖动会把一张其实已经上屏的照片说成「没发出去」。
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
        /* 没有 devices[] 就没有「在线」可言；这属于未绑定，交给 reject 分支，不在这里猜 */
        deviceOnline: device ? !!device.online : false
      }
    } catch (err) {
      console.error('[preview] 对账失败 attempt=' + attempt, (err && err.code) || err)
    }

    if (this._destroyed || this._trackAssetId !== wantAssetId) return

    if (!poll) {
      if (attempt >= MAX_ATTEMPT) {
        this.applyDisplayState({
          state: 'timeout',
          text: '',
          canRetry: true,
          continuePolling: false
        })
      }
      return
    }

    this._polls.push(poll)
    const verdict = decide({ wantAssetId, polls: this._polls })
    this.applyDisplayState(verdict)
  },

  /**
   * 把 decide() 的结论落到界面上。
   * 页面差异只是**渲染映射**（§7.5），不是新状态，所以这里一个 if 都不新增判定条件。
   */
  applyDisplayState(verdict) {
    const state = (verdict && verdict.state) || 'timeout'
    this.setPushState(this._trackAssetId || this.data.pushAssetId, state)
    if (!verdict || !verdict.continuePolling) this.stopTracking()

    /* S-B / S-C 结论写进 globalData，任何页面 onShow 都能读到（§7.2 的跨页记忆） */
    const app = typeof getApp === 'function' ? getApp() : null
    if (app && app.globalData) {
      app.globalData.displayState = {
        assetId: this._trackAssetId || this.data.pushAssetId || '',
        state,
        at: Date.now()
      }
    }
  },

  /* ================= 三个动作 ================= */

  async onSetCurrent() {
    if (this.data.btnDisabled) return
    /* 单飞：连点会连发多条命令，每条都带新 generation，相框会来回翻图 */
    if (this._pushing) return
    const item = this.data.list[this.data.index]
    if (!item || !item.asset_id) return

    this._pushing = true
    this._trackAssetId = item.asset_id
    this._polls = []
    /* 立刻进「正在发送…」：这是本机事实（请求正在路上），不是对相框的猜测 */
    this.setPushState(item.asset_id, 'pending')

    try {
      const res = await command.pushDisplay({ assetId: item.asset_id })
      if (this._destroyed) return
      wx.showToast({ title: command.toastFor(res), icon: 'none', duration: 2000 })
      this.setData({ netBlocked: false })
      if (res.deviceOnline === false) {
        /* 发送时就离线：命令已落库排队，直接落 offline，不在离线设备上耗 30s */
        this.applyDisplayState({ state: 'offline', text: '', canRetry: false, continuePolling: false })
        return
      }
      this.startTracking(item.asset_id)
    } catch (err) {
      if (this._destroyed) return
      const d = command.describeError(err)
      if (d.code === 'NO_DEVICE' || d.code === 'DEVICE_NOT_FOUND') {
        this.setPushState(item.asset_id, 'unbound')
        /* 设备不存在多半是刚被解绑：清缓存，下次点重新取家庭摘要 */
        if (d.code === 'DEVICE_NOT_FOUND') command.resetCache()
      } else if (NET_CODES.indexOf(d.code) >= 0) {
        this.setData({ netBlocked: true })
        this.setPushState(item.asset_id, 'timeout')
      } else {
        this.setPushState(item.asset_id, 'timeout')
      }
      wx.showToast({ title: d.toast, icon: 'none', duration: 2200 })
    } finally {
      this._pushing = false
    }
  },

  /**
   * 星标（收藏）。
   * 形状差异是主载体：未收藏是描边星 ☆，已收藏是实心星 ★ —— 不靠颜色区分。
   */
  async onToggleFavorite() {
    const item = this.data.list[this.data.index]
    if (!item || !item.asset_id || this._faving) return
    const favorite = !item.favorite
    this._faving = true
    try {
      await post(API.assetFavorite(item.asset_id), { favorite })
      if (this._destroyed) return
      const list = this.data.list.map((it) =>
        it.asset_id === item.asset_id ? Object.assign({}, it, { favorite }) : it
      )
      this.setData({ list, favOn: favorite })
      /* 收藏是一份规则相册的成员关系，列表页那一份拷贝必须失效 */
      store.markAssetsChanged()
    } catch (err) {
      console.error('[preview] 收藏失败', err)
      wx.showToast({ title: '收藏失败，请重试', icon: 'none' })
    } finally {
      this._faving = false
    }
  },

  /**
   * 删除（二次确认 + 软删）。
   * 弹窗文案必须说明「删除后」的后果：相框上会留到你换下一张（§7.6 边界 2）。
   */
  onDelete() {
    const item = this.data.list[this.data.index]
    if (!item || !item.asset_id || this._deleting) return
    wx.showModal({
      title: '删除这张照片',
      content: '删除后这张照片就不在相册里了，相框上会留到你换下一张。',
      confirmText: '删除',
      confirmColor: '#D70015',
      success: (res) => {
        if (res.confirm) this.doDelete(item)
      }
    })
  },

  async doDelete(item) {
    this._deleting = true
    try {
      await del(API.assetDelete(item.asset_id))
      if (this._destroyed) return
      const list = this.data.list.filter((it) => it.asset_id !== item.asset_id)
      store.markAssetsChanged()
      if (!list.length) {
        /* 最后一张删完就没有可看的东西了，退回列表比停在一块空黑屏上清楚 */
        wx.navigateBack({ delta: 1 })
        return
      }
      const index = Math.min(this.data.index, list.length - 1)
      this.setData({ list, index }, () => {
        this.syncButton()
        this.loadLocal(index)
      })
      wx.showToast({ title: '已删除', icon: 'none' })
    } catch (err) {
      console.error('[preview] 删除失败', err)
      wx.showToast({ title: '删除失败，请重试', icon: 'none' })
    } finally {
      this._deleting = false
    }
  }
})
