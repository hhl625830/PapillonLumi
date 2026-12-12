/**
 * preview.js — 大图预览 + 两个可见动作（设为当前 / 收藏）
 *
 * 状态纪律（V1.7 §2.5）：`POST /display` 只回 202 + command_id，那是**受理**，不是上屏。
 * 「这张已经在相框上」的唯一证据是目标设备的 `now_showing.asset_id` 命中。判定全部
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
const { get, post } = require('../../utils/request')
const { resolveMediaUrl } = require('../../utils/media-url')
const { downloadToLocal } = require('../../utils/media-loader')
const { createTracker } = require('../../utils/display-poll')
const { COPY_KEYS } = require('../../utils/display-state')

/**
 * 主按钮文案（V1.7 §2.5），命令受理与服务端确认的状态分开呈现。
 * 展示状态由 display-state 归一；sending/error/unbound 是请求过程的本地状态。
 * unbound 不是判定表的状态，它是 pushDisplay() 的 reject，走 describeError()。
 *
 * 新增的 accepted / not_shown / browsing 三键来自契约 `copy_keys`，逐字一致；
 * 真正的可见文案优先取 `verdict.text`（同一个 copy_keys），这里的键只是
 * 老形状响应没有 verdict 时的兜底。旧键全部保留，老链路逐字节不变。
 */
const BTN_TEXT = {
  idle: '设为相框当前照片',
  sending: '正在发送…',
  pending: '已发送，相框联网后会显示',
  shown: '已在相框上',
  offline: '相框离线，联网后会显示',
  timeout: '相框还没换图',
  error: '发送失败，请重试',
  unbound: '绑定相框后可设置',
  // 这三个键的文案**只**来自 COPY_KEYS（display-state.view()），此处不存第二份字面；
  // 老形状响应没有 verdict 时用空串占位（那时这些 kind 根本不会出现）。
  accepted: '',
  not_shown: '',
  browsing: ''
}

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
    /** idle | sending | pending | shown | offline | timeout | error | unbound */
    btnKind: 'idle',
    btnText: BTN_TEXT.idle,
    btnDisabled: false,
    /** 当前这一张是否已收藏 */
    favOn: false,
    /** 连不上服务时显示提示；收藏仍可用，主按钮按自身状态控制重试。 */
    netBlocked: false,
    /** 服务端说「相框现在显示的是这张」 */
    showingAssetId: '',
    /** 本次会话里被下发的那张 + 它的状态，换张看不会互相污染 */
    pushAssetId: '',
    pushState: '',
    /**
     * 对账器给出的契约视图（copyKey/text/retryable/countsAsFailure/tone）。
     * 有它时按钮文案与可点性一律从它读；没有它（老形状响应/本地态）回退 BTN_TEXT。
     */
    pushVerdict: null,
    /** 契约视图的 tone（muted/progress/success/neutral/warning），只用于视图 class，不参与判定 */
    btnTone: ''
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
    let verdict = null
    if (id && this.data.pushAssetId && id === this.data.pushAssetId && this.data.pushState) {
      kind = this.data.pushState
      verdict = this.data.pushVerdict
    } else if (id && this.data.showingAssetId && id === this.data.showingAssetId) {
      kind = 'shown'
    }

    /*
     * 可点性来自 verdict.retryable，不再靠 kind 名字猜：
     * 契约里 failed / expired / browsing / ignored 都可重试，而 accepted / superseded
     * 不可重试 —— 这些状态旧代码根本没见过，靠枚举 kind 一定会漏。
     * 没有 verdict 的本地态（idle/sending/error/timeout/offline）沿用旧规则。
     */
    const retryable = verdict
      ? !!verdict.retryable
      : kind === 'idle' || kind === 'timeout' || kind === 'error'

    this.setData({
      btnKind: kind,
      /* 文案取 verdict.text（来自 copy_keys）；没有时才用 BTN_TEXT 兜底 */
      btnText: (verdict && verdict.text) || BTN_TEXT[kind] || BTN_TEXT.idle,
      btnDisabled: !retryable,
      btnTone: (verdict && verdict.tone) || '',
      favOn: !!item.favorite
    })
  },

  setPushState(assetId, state, verdict) {
    this.setData(
      { pushAssetId: assetId, pushState: state, pushVerdict: verdict || null },
      () => this.syncButton()
    )
  },

  /**
   * 进页面 / 回前台的一次对账。
   *
   * 只用它识别「这张已经在相框上」这一个既成事实 —— 绝不因为没命中就把按钮说成
   * 「正在发送」，因为此刻什么都没发生（pending 只属于刚受理的命令）。
   */
  async reconcile() {
    try {
      const household = await get(API.householdMe)
      if (this._destroyed) return
      const selected = command.pickDevice(household)
      const device = ((household && household.devices) || [])
        .find((candidate) => candidate && candidate.device_id === selected.deviceId)
      const showing = (device && device.now_showing && device.now_showing.asset_id) || ''
      this.setData({ showingAssetId: showing, netBlocked: false }, () => this.syncButton())
    } catch (err) {
      if (this._destroyed) return
      const code = (err && err.code) || ''
      this.setData({ netBlocked: NET_CODES.indexOf(code) >= 0 })
    }
  },

  /**
   * 对账器（懒建：不依赖 onLoad 是否跑过，测试里也能直接用）。
   *
   * 时序（+2/+6/+14/+30s）与「4 次都失败才算超时」的规则都在
   * `utils/display-poll.js`。本页只提供两件事：
   * 怎么拉数据、拿到结论怎么画。
   */
  tracker() {
    if (!this._tracker) {
      this._tracker = createTracker({
        fetchHousehold: () => get(API.householdMe),
        onVerdict: (verdict) => this.applyDisplayState(verdict),
        tag: 'preview',
        isAlive: () => !this._destroyed
      })
    }
    return this._tracker
  },

  /**
   * createdAt 必须是服务端 202 回执的 `created_at`（duplicate 时回原命令时刻）。
   * 重试会换一条新命令，必须把新的时刻传进来 —— 沿用旧栅栏会把新的 failed
   * 误判成 shown（契约 §6）。
   */
  startTracking(assetId, deviceId, createdAt) {
    this._trackAssetId = assetId
    this.tracker().start(assetId, deviceId, createdAt)
  },

  stopTracking() {
    if (this._tracker) this._tracker.stop()
  },

  /**
   * 把判定器的结论落到界面上。
   * 页面差异只是**渲染映射**（§7.5），不是新状态，所以这里一个 if 都不新增判定条件。
   */
  applyDisplayState(verdict) {
    const state = (verdict && verdict.state) || 'timeout'
    this.setPushState(this._trackAssetId || this.data.pushAssetId, state, verdict)
    if (!verdict || !verdict.continuePolling) this.stopTracking()
    /* globalData 的写入由 utils/display-poll.js 统一做（唯一写者），本页只管画 */
  },

  /* ================= 两个动作 ================= */

  async onSetCurrent() {
    if (this.data.btnDisabled) return
    /* 单飞：连点会连发多条命令，每条都带新 generation，相框会来回翻图 */
    if (this._pushing) return
    const item = this.data.list[this.data.index]
    if (!item || !item.asset_id) return

    this._pushing = true
    this._trackAssetId = item.asset_id
    /* 立刻进「正在发送…」：这是本机事实（请求正在路上），不是对相框的猜测 */
    this.setPushState(item.asset_id, 'sending')

    try {
      const res = await command.pushDisplay({ assetId: item.asset_id })
      if (this._destroyed) return
      /*
       * 202 = 受理。用契约的 accepted 文案占住按钮，直到对账器给出终态；
       * 「已受理」与「已显示」不共用同一个词（PRD §5.2 第 5 行）。
       */
      this.setPushState(item.asset_id, 'pending', {
        state: 'accepted',
        copyKey: 'accepted',
        text: COPY_KEYS.accepted ? COPY_KEYS.accepted.zh : '已受理，正在发送',
        retryable: false,
        countsAsFailure: false,
        tone: 'progress',
        canRetry: false,
        continuePolling: true
      })
      wx.showToast({ title: command.toastFor(res), icon: 'none', duration: 2000 })
      this.setData({ netBlocked: false })
      if (res.deviceOnline === false) {
        /* 发送时就离线：命令已落库排队，直接落 offline，不在离线设备上耗 30s */
        this.applyDisplayState({
          state: 'offline',
          copyKey: null,
          text: '',
          retryable: false,
          countsAsFailure: false,
          tone: 'neutral',
          canRetry: false,
          continuePolling: false
        })
        return
      }
      this.startTracking(item.asset_id, res.deviceId, res.createdAt)
    } catch (err) {
      if (this._destroyed) return
      const d = command.describeError(err)
      if (d.code === 'NO_DEVICE' || d.code === 'DEVICE_NOT_FOUND') {
        this.setPushState(item.asset_id, 'unbound')
        /* 设备不存在多半是刚被解绑：清缓存，下次点重新取家庭摘要 */
        if (d.code === 'DEVICE_NOT_FOUND') command.resetCache()
      } else if (NET_CODES.indexOf(d.code) >= 0) {
        this.setData({ netBlocked: true })
        this.setPushState(item.asset_id, 'error')
      } else {
        this.setData({ netBlocked: false })
        this.setPushState(item.asset_id, 'error')
      }
      wx.showToast({ title: d.toast, icon: 'none', duration: 2200 })
    } finally {
      this._pushing = false
    }
  },

  /**
   * 星标（收藏）。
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

})
