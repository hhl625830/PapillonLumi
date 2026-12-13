/**
 * upload.js — 选图上传页
 *
 * 设计规格：V1.4 §3.2（传照片页；原 upload-v1.0.md 的底部栏与状态词汇已被本版取代）
 *
 * 链路：选图 → 隐私闸门 → 三层转码（串行，单 canvas）→ 申请票 → 三层 PUT（并发单位=照片，≤3）
 *      → confirm 回填 etags → 已收到
 *
 * 续传（开发文档 §6.3）：每层 PUT 成功即把 ETag 落盘，重进页面按 upload_id 还原，
 * 已完成的层直接跳过。票过期则降级为普通重传 —— 契约没有续签接口，不假装能续。
 *
 * 三条 V1.4 结构改动（都在这一个文件里落地）：
 *   D10 列表态不再有顶部 176 高的选图大卡，加图入口是底栏常驻的「＋」；
 *   D12 没有「完成」按钮，成功后不要求任何点击；
 *   D13 删掉从未被 wxml 绑定的 goBack()。
 */
const {
  UPLOAD_ERROR_TEXT,
  UPLOAD_ERROR_RETRYABLE,
  exifStageText,
  LIMITS
} = require('../../utils/constants')
const { formatBytes } = require('../../utils/format')
const privacy = require('../../utils/privacy')
const { transcode } = require('../../utils/transcode')
const uploader = require('../../utils/uploader')
const auth = require('../../utils/auth')
const household = require('../../utils/household')
const resume = require('../../utils/resume')
const place = require('../../utils/place')
const store = require('../../utils/store')

let seq = 0

Page({
  data: {
    items: [],
    /** 当前家常驻条；切户后由 utils/household.js 的会话事实刷新 */
    currentHouseholdText: '',
    /** idle | uploading | done */
    phase: 'idle',
    doneCount: 0,
    failedCount: 0,
    btnText: '请先选择照片',
    btnDisabled: true,
    /** noop | upload —— 不靠文案判断点击行为，改文案不会把逻辑改坏（「完成」态已删，见 D12） */
    btnMode: 'noop',
    /** 续传提示条（upload-v1.0.md §6 变体）：{ visible, text } */
    resumeBanner: { visible: false, text: '' },
    /** 仅用于部分成功提示；设备展示状态由首页/预览页负责。 */
    statusBar: { visible: false, kind: '', text: '' },
    /** 当前批次有照片缺少可搜索信息时，给一次可跳过的批量补录。 */
    metaPrompt: {
      visible: false,
      date: '',
      city: '',
      cityVisible: false,
      cityError: '',
      applyDisabled: true
    }
  },

  onLoad() {
    /** 上传是否正在进行：防止重复点主按钮起第二条流水线 */
    this._uploading = false
    /**
     * 三层剥离后的字节按 item.id 持有，直到这张照片上传结束。
     * 不进 data：MB 级 ArrayBuffer 过 setData 的 JS-native 桥会明显卡顿；
     * 也不依赖 exif.js 的模块级缓存 —— 连续选两批照片就会触发它的淘汰上限。
     */
    this._layerBuffers = {}
    this._householdEpoch = auth.getEpoch()
    this.setData({ currentHouseholdText: household.currentText() })
    this.restore()
  },

  onShow() {
    /*
     * 切户可能发生在页面还在栈里的时候（从「我的家」切回来）。
     * epoch 一变，旧照片必须当场作废 —— 它们的图层字节属于上一户。
     */
    const epoch = auth.getEpoch()
    if (this._householdEpoch === undefined) this._householdEpoch = epoch
    else if (epoch !== this._householdEpoch) this.handleHouseholdSwitch()
    this.setData({ currentHouseholdText: household.currentText() })
    if (!this.data.metaPrompt.visible) return
    const cityVisible = place.isEnabled()
    const prompt = this.data.metaPrompt
    const date = String(prompt.date || '').trim()
    const city = cityVisible ? String(prompt.city || '').trim() : ''
    const cityTooLong = cityVisible && Array.from(city).length > 32
    this.setData({
      'metaPrompt.cityVisible': cityVisible,
      'metaPrompt.applyDisabled': cityTooLong || (!date && !city)
    })
  },

  /**
   * 家庭已切换：把这一页里所有「还属于旧家」的照片当场作废。
   *
   * 不做「传给一半就算了」——那批字节已经按上一户的 sha256 申请过票，
   * 换票重发等于把上一户的照片写进这一户。只能掐断在途 PUT、清掉内存字节，
   * 让用户在新家重新选图。已 done 的行不动：那是既成事实，不属于任何待传任务。
   */
  handleHouseholdSwitch() {
    uploader.abortAll()
    resume.clear()
    this._layerBuffers = {}
    this._uploading = false
    this._tcRunning = false
    this._householdEpoch = auth.getEpoch()

    const active = ['transcoding', 'pending', 'queued', 'uploading']
    const items = (this.data.items || []).map((it) =>
      active.indexOf(it.status) >= 0
        ? Object.assign({}, it, {
            status: 'failed',
            errorCode: 'HOUSEHOLD_SWITCHED',
            errorText: UPLOAD_ERROR_TEXT.HOUSEHOLD_SWITCHED,
            retryable: false,
            progress: 0,
            layers: null
          })
        : it
    )
    this.setData(
      { items, currentHouseholdText: household.currentText() },
      () => this.refreshButton()
    )
  },

  /** 常驻条上的切换入口：不弹窗、不改上传逻辑，只走既有的家列表页 */
  goHousehold() {
    wx.navigateTo({ url: '/album/pages/household/household' })
  },

  onReady() {
    // 提前取一次 canvas 节点：缺节点要在进入页面时就暴露，不能等用户选完图才报错
    this.getCanvasNode().catch(() => {
      wx.showToast({ title: '图片处理组件未就绪', icon: 'none' })
    })
  },

  onUnload() {
    /*
     * E-09：页面销毁必须了断在途请求。
     * 只清定时器不够 —— 真实 PUT 是长连接，不 abort 会一直占着连接继续跑，
     * 用户已离开页面却还在消耗流量，且回调回来时 setData 会打到一个已销毁的页面。
     * 这里按 item.id 令牌全部中止。
     */
    const items = this.data.items || []
    items.forEach((it) => uploader.abort(it.id))
    this._layerBuffers = {}
    this._destroyed = true
  },

  /**
   * 恢复上次未完成的上传（开发文档 §6.3）。
   *
   * 三种落点，界面必须分清：
   *   1. 票还在有效期内 → 真续传：跳过已完成层，进度从已完成字节起算
   *   2. 票已过期       → 仍进列表「待上传」，点上传会重新申请票走完整链路
   *   3. 本地文件被回收 → 单独一行「原图已失效」，只给「移除」，不静默消失
   */
  restore() {
    /*
     * ⚠️ 必须先把 resume.load() 包进 promise 链，不能直接 `return resume.load().then(...)`。
     * resume 内部读 wx.getStorageSync，存储不可用时它是**同步抛**的 —— 那样 restore() 本身就
     * 抛了，onLoad 里没有 catch，页面直接白屏、用户连重新选图的机会都没有。
     * 包一层之后，同步抛与异步 reject 都走同一个 .catch。
     */
    return Promise.resolve()
      .then(() => resume.load())
      .then(({ restorable, lost }) => {
        if (!restorable || restorable.length === 0) {
          if (lost && lost.length) {
            this.setData({ items: lost.map((r) => this.buildLostItem(r)) }, () =>
              this.refreshButton()
            )
          }
          return
        }

        const items = restorable.map((r) => resume.toItem(r))
        const lostItems = (lost || []).map((r) => this.buildLostItem(r))
        // 只有带有效票的才自动接着传：续传用的是原票面 URL，不产生新资产
        const auto = items.filter((it) => it.ticket)

        this.setData(
          {
            items: items.concat(lostItems),
            resumeBanner: this.bannerOf(items, auto.length > 0)
          },
          () => {
            this.refreshButton()
            if (auto.length > 0) this.startUpload()
          }
        )
      })
      .catch((e) => {
        // 恢复失败不能挡住用户重新选图
        console.error('[upload] 恢复续传记录失败', (e && e.message) || e)
      })
  },

  /**
   * 续传提示条文案。
   *
   * 「原图已失效」不进提示条：它们已经是列表里的独立行、行内自带原因，
   * 再塞进提示条会让单行文案超宽（设计稿限定 ≤560 宽、单行 44 高）。
   */
  bannerOf(items, willAuto) {
    const n = items.length
    if (n === 0) return { visible: false, text: '' }
    return {
      visible: true,
      text: willAuto
        ? '上次有 ' + n + ' 张没传完，已为你继续'
        : '上次有 ' + n + ' 张没传完，点「上传 ' + n + ' 张」继续'
    }
  },

  dismissBanner() {
    // 只关提示条，不中断上传
    this.setData({ resumeBanner: { visible: false, text: '' } })
  },

  /** 本地三层文件已被系统回收：既不能续也不能重传，只能请用户重新选图 */
  buildLostItem(record) {
    return {
      id: 'r_' + record.key,
      resumeKey: record.key,
      name: record.name || '照片',
      path: '',
      size: record.originSize || 0,
      sizeText: formatBytes(record.originSize || 0),
      status: 'failed',
      errorCode: 'SOURCE_LOST',
      errorStage: '',
      errorText: UPLOAD_ERROR_TEXT.SOURCE_LOST,
      retryable: false,
      progress: 0,
      layers: null,
      derivedText: '',
      contentSha256: '',
      capturedAt: '',
      placeName: '',
      placeCity: '',
      placeDistrict: '',
      placeSource: '',
      metaText: ''
    }
  },

  /**
   * 选择照片：必须 original，否则拿不到 ≥1024px 的原图做 L0。
   *
   * 注意：chooseMedia 是隐私接口，未同意隐私指引时调用会直接 fail，
   * 因此必须先过 privacy.ensureAuthorized() 这道闸门，不能让用户点了没反应。
   */
  chooseImages() {
    privacy
      .ensureAuthorized()
      .then(() => this.doChooseImages())
      .catch(() => {
        wx.showToast({ title: '未同意隐私指引，无法访问相册', icon: 'none' })
      })
  },

  doChooseImages() {
    wx.chooseMedia({
      count: 9,
      mediaType: ['image'],
      sourceType: ['album'],
      sizeType: ['original'],
      success: (res) => {
        const added = res.tempFiles.map((f) => this.buildItem(f))
        this._batchIds = added.map((it) => it.id)
        this._metaPromptShown = false
        this.setData(
          {
            items: this.data.items.concat(added),
            statusBar: { visible: false, kind: '', text: '' }
          },
          () => {
            this.refreshButton()
            // canvas 只有一个，转码必须串行，不能并发
            this.runTranscode()
          }
        )
      },
      fail: (err) => {
        const msg = (err && err.errMsg) || ''
        // 用户主动取消不提示
        if (/cancel/.test(msg)) return
        // 兜底：授权状态被用户在其他入口改掉时，平台也会在这里拒绝
        if (/privacy/i.test(msg)) {
          privacy.refreshSetting()
          wx.showToast({ title: '未同意隐私指引，无法访问相册', icon: 'none' })
          return
        }
        wx.showToast({ title: '无法访问相册，请检查权限', icon: 'none' })
      }
    })
  },

  buildItem(file) {
    seq += 1
    const size = file.size || 0
    const tooLarge = size > LIMITS.ORIGIN_MAX_BYTES
    const name = (file.tempFilePath || '').split('/').pop() || '照片'
    return {
      id: 'local_' + seq,
      /* 续传记录的本地键：一旦生成就不再变，换票也不会换键 */
      resumeKey: resume.makeKey(),
      name: name,
      path: file.tempFilePath,
      size: size,
      sizeText: formatBytes(size),
      /*
       * 选完图先入 transcoding，不是直接进 pending。
       * 转码没跑完就允许上传，等于把原图和元数据一起发出去 —— 违反「本期不上传原始原图」。
       * 界面上 transcoding / queued / pending 三个内部态合并为「准备照片」。
       */
      status: tooLarge ? 'failed' : 'transcoding',
      errorCode: tooLarge ? 'TOO_LARGE' : '',
      errorStage: '',
      errorText: tooLarge ? UPLOAD_ERROR_TEXT.TOO_LARGE : '',
      retryable: tooLarge ? UPLOAD_ERROR_RETRYABLE.TOO_LARGE : true,
      progress: 0,
      /* 转码产物，成功后才有值 */
      layers: null,
      derivedText: '',
      contentSha256: '',
      capturedAt: '',
      placeName: '',
      placeCity: '',
      placeDistrict: '',
      placeSource: '',
      metaText: ''
    }
  },

  /** 取离屏 canvas 节点，供三层转码使用 */
  getCanvasNode() {
    if (this._canvasNode) return Promise.resolve(this._canvasNode)
    return new Promise((resolve, reject) => {
      wx.createSelectorQuery()
        .in(this)
        .select('#tc-canvas')
        .fields({ node: true })
        .exec((res) => {
          const node = res && res[0] && res[0].node
          if (!node) {
            reject(new Error('canvas node missing'))
            return
          }
          this._canvasNode = node
          resolve(node)
        })
    })
  },

  /**
   * 串行转码队列。canvas 只有一个实例，并发绘制会互相覆盖，
   * 因此一次只处理一张，处理完再取下一张。
   */
  runTranscode() {
    if (this._tcRunning) return

    const next = this.data.items.find((it) => it.status === 'transcoding')
    if (!next) {
      this.refreshButton()
      this.maybePromptMeta()
      return
    }

    this._tcRunning = true
    this.getCanvasNode()
      .then((canvas) =>
        transcode(
          { path: next.path, size: next.size, name: next.name },
          canvas
        )
      )
      .then(async (res) => {
        /* 转码这几秒里用户可能切了家：这份字节属于旧户，连判断都不做，直接作废 */
        if (this._householdEpoch !== undefined && auth.getEpoch() !== this._householdEpoch) {
          this.handleHouseholdSwitch()
          return
        }
        /*
         * ---- V1.8 T09 · GPS 残留闸门（fail-closed，且只对 GPS） ----
         *
         * 判定规则不在这里，在 transcode.js 的 stripVerdictOf：三值结论由转码层
         * 唯一给出，本页只负责处置，避免两处各写一套口径。
         *
         * 为什么必须在**拿 buffer / 起票 / PUT 之前**就拦：
         *   一旦进入 uploadOne，字节就已经在发往服务端的路上，坐标收不回来。
         *   所以这里直接 return，连 _layerBuffers 都不登记 —— 既不发请求，
         *   也不把这 MB 级产物留在内存里。
         *
         * 为什么 metadata_residual 照常上传：
         *   iOS 的 canvas 必然写回一个只含色彩空间/尺寸的 APP1，一刀切会让
         *   iPhone 全量照片传不上去。那不是「更安全」，那是功能废掉。
         */
        if (res.stripVerdict === 'gps_residual') {
          console.error('[upload] L0 仍含 GPS，已拒绝上传', next.name)
          this.patchItem(next.id, {
            status: 'failed',
            errorCode: 'PRIVACY_STRIP_FAILED',
            errorStage: '',
            errorText: UPLOAD_ERROR_TEXT.PRIVACY_STRIP_FAILED,
            /* 不可重试：重试只会再走一遍同一条链路，产物还是同一份字节 */
            retryable: false,
            layers: null,
            progress: 0
          })
          return
        }
        if (res.stripVerdict === 'metadata_residual') {
          console.warn('[upload] L0 残留非 GPS 的 APP1，继续上传', next.name)
        }

        // buffer 留在实例字段，setData 的 layers 只带路径/尺寸/字节，避免大对象过桥
        const buffers = {}
        const viewLayers = {}
        Object.keys(res.layers).forEach((name) => {
          const layer = res.layers[name]
          buffers[name] = layer.buffer
          viewLayers[name] = {
            path: layer.path,
            width: layer.width,
            height: layer.height,
            bytes: layer.bytes
          }
        })
        this._layerBuffers[next.id] = buffers
        // V1.6：只尝试一次逆地理；失败返回 null，照片照常上传
        const geo = await place.reverse(res.gps)
        this.patchItem(next.id, {
          status: 'pending',
          layers: viewLayers,
          contentSha256: res.contentSha256,
          mediaType: res.mediaType,
          perceptualHash: res.perceptualHash,
          capturedAt: res.capturedAt || '',
          placeName: geo ? geo.name : '',
          placeCity: geo ? geo.city : '',
          placeDistrict: geo ? geo.district : '',
          placeSource: geo ? 'exif' : '',
          metaText: place.formatMeta(res.capturedAt, geo && geo.name),
          derivedText: '三层 ' + formatBytes(res.totalBytes),
          exifFree: res.exifFree
        })
        if (res.sourceHadGps) {
          console.info('[upload] 原图含 GPS，已在 L0 中剥离', next.name)
        }
        /*
         * 原来这里还有一句 `if (!res.exifFree) console.error(...)`。
         * V1.8 T09 之后日志由 stripVerdict 分支按严重程度分开打（GPS → error，
         * 非 GPS 残留 → warn），留着它会让 iOS 的正常情况也打出一条 error 级
         * 「元数据未剥净」，把真正该看的告警埋掉。
         * `exifFree` 仍照旧写进 item，供排查时读，语义一个字没改。
         */
      })
      .catch((err) => {
        /*
         * 错误码不能被兜底成 EXIF_INVALID。
         *
         * EXIF_INVALID 文案是「照片信息损坏，无法读取」且不可重试——转码基础设施
         * 的失败（canvas 解码、导出、节点缺失、未知异常）一旦被兜到这个码，用户就
         * 会把一张完好的照片当成坏图直接移除，排查也永远只会指向「文件损坏」。
         * 真机证据正是如此：缩略图正常显示，列表却报「照片信息损坏」。
         * 只有转码链路明确抛出的契约码才原样透传，其余一律归为可重试的本地处理失败。
         */
        const raw = (err && err.code) || ''
        const code = UPLOAD_ERROR_TEXT[raw] ? raw : 'DECODE_FAIL'
        /*
         * EXIF_INVALID 的失败阶段只有前端知道。stage 是 transcode 打在错误对象上的
         * 自有诊断字段，服务端契约码仍是 EXIF_INVALID，一个码都没新增。
         * 把它翻成列表可见的短文案，用户下次真机只要看一眼列表就能告诉我们
         * 卡在读尺寸 / 解码 / L0 导出的哪一步，不用再往返开 Console。
         */
        const stage = (err && err.stage) || ''
        const detail = (err && err.detail) || (err && err.message) || err
        const visibleText = (code === 'EXIF_INVALID' ? exifStageText(stage) : '') ||
          UPLOAD_ERROR_TEXT[code]
        console.error('[upload] 转码失败', next.name, raw || '(no code)', stage || '(no stage)', detail)
        this.patchItem(next.id, {
          status: 'failed',
          errorCode: code,
          errorStage: stage,
          errorText: visibleText,
          retryable: UPLOAD_ERROR_RETRYABLE[code] !== false
        })
      })
      .then(() => {
        this._tcRunning = false
        this.runTranscode()
      })
  },

  /** 移除一项（不可重试的失败项走这里） */
  removeItem(e) {
    const id = e.currentTarget.dataset.id
    const target = this.data.items.find((it) => it.id === id)
    // 用户主动放弃这张：续传记录一并清掉，否则下次进页面又「恢复」出来了
    if (target && target.resumeKey) resume.remove(target.resumeKey)
    const items = this.data.items.filter((it) => it.id !== id)
    this.setData({ items }, () => {
      this.refreshButton()
      /* 移除最后一条失败项后，重新检查当前批次是否已结束。 */
      this.checkAllDone()
    })
  },

  /** 重试单项：转码没成过的走转码，转码成了的才走上传 */
  retryItem(e) {
    const id = e.currentTarget.dataset.id
    const target = this.data.items.find((it) => it.id === id)
    if (!target) return

    const backTo = target.layers ? 'pending' : 'transcoding'
    const items = this.data.items.map((it) =>
      it.id === id
        ? Object.assign({}, it, {
            status: backTo,
            // 保留起点进度：已完成层的 ETag 还在，进度不该退回 0
            progress: backTo === 'transcoding' ? 0 : it.progress || 0,
            errorCode: '',
            errorStage: '',
            errorText: ''
          })
        : it
    )
    this.setData({ items }, () => {
      this.refreshButton()
      if (backTo === 'transcoding') this.runTranscode()
      else this.startUpload()
    })
  },

  /**
   * 底栏「重试 N 张」：先把失败项复位，再走既有转码/上传队列。
   * 以前底栏和行内「重试」文案一样，却直接调 startUpload()——它只认 pending，
   * 失败项仍是 failed，于是按钮看起来能点却什么都不做。这里与 retryItem 同一口径。
   */
  retryAll() {
    const failed = this.data.items.filter((it) => it.status === 'failed' && it.retryable)
    if (failed.length === 0) return

    const items = this.data.items.map((it) =>
      it.status === 'failed' && it.retryable
        ? Object.assign({}, it, {
            status: it.layers ? 'pending' : 'transcoding',
            progress: it.layers ? (it.progress || 0) : 0,
            errorCode: '',
            errorStage: '',
            errorText: ''
          })
        : it
    )
    this.setData({ items }, () => {
      this.refreshButton()
      if (items.some((it) => it.status === 'transcoding')) this.runTranscode()
      else this.startUpload()
    })
  },

  /**
   * 起一批上传。
   * 并发单位是照片（≤3），一张内部三层串行：
   * 平台侧在途 PUT 峰值就是 3，既不触发域名并发限制，也让进度逐张推进。
   */
  startUpload() {
    /* 起批前再看一次 epoch：转码期间用户可能去了「我的家」切户 */
    const epoch = auth.getEpoch()
    if (this._householdEpoch === undefined) this._householdEpoch = epoch
    else if (epoch !== this._householdEpoch) {
      this.handleHouseholdSwitch()
      return
    }
    if (this._uploading) return

    const targets = this.data.items.filter((it) => it.status === 'pending')
    if (targets.length === 0) return

    this._uploading = true
    // 先把全部待传项标成 queued，再由并发池把前 3 张转成 uploading。
    const queued = this.data.items.map((it) =>
      it.status === 'pending' ? Object.assign({}, it, { status: 'queued' }) : it
    )
    this.setData({ items: queued, phase: 'uploading' }, () => this.refreshButton())

    // 用刚算出的数组，不回头读 this.data：setData 的视图更新是异步的，回读会踩空
    const list = queued.filter((it) => it.status === 'queued')

    uploader
      .runPool(list, LIMITS.CONCURRENT_UPLOAD, (item) => this.uploadOne(item))
      .then(() => {
        this._uploading = false
        // 上一轮进行中点过「重试」的项会落在 pending，这里接着传，不让它卡住
        if (this.data.items.some((it) => it.status === 'pending')) {
          this.startUpload()
          return
        }
        this.checkAllDone()
      })
  },

  /**
   * 单张：票 → 三层 PUT → confirm。
   *
   * 续传在这一层收口：`resume.ticket` 存在就从已完成层之后接着 PUT，
   * 每层成功立刻落盘 ETag —— 进程被杀也不会丢掉「已传完」这个事实。
   */
  uploadOne(item) {
    const key = item.resumeKey
    this.patchItem(item.id, {
      status: 'uploading',
      progress: item.progress || 0,
      errorCode: '',
      errorText: ''
    })

    return uploader
      .uploadAsset({
        item: item,
        buffers: (this._layerBuffers || {})[item.id],
        token: item.id,
        keys: uploader.makeKeys(),
        resume: item.ticket ? { ticket: item.ticket, etags: item.etags || {} } : null,
        onProgress: (pct) => this.patchItem(item.id, { progress: pct }),
        onTicket: (ticket, ctx) => {
          // 续传用的是原记录，不必重写；只有新票/换票才落盘（换票 = 新 upload_id，ETag 作废）
          if (ctx.resuming) return
          resume.save(resume.fromTicket(item, key, ticket, ctx.etags, resume.find(key)))
        },
        onLayerDone: (layer, etags) => resume.patch(key, { etags })
      })
      .then((res) => {
        /*
         * confirm 成功只代表「传完了」，不代表「能搜到」。
         * 索引是另一条状态机，这里如实把 index_status 显示出来，
         * 不能让用户以为传完就能立刻用文字把它找出来。
         */
        // 落库了，续传记录没有存在价值，删掉避免下次误恢复成待上传
        resume.remove(key)
        const indexText =
          res.indexStatus === 'ready'
            ? '可搜索'
            : res.deduped
            ? '已在相册中'
            : '索引中'
        this.patchItem(item.id, {
          status: 'done',
          progress: 100,
          assetId: res.assetId,
          indexStatus: res.indexStatus,
          derivedText: item.derivedText ? item.derivedText + ' · ' + indexText : indexText
        })
        // 首页的「最近照片」是另一份数据拷贝：不标记的话传完切回首页看不到这张
        store.markAssetsChanged()
      })
      .catch((err) => {
        // 页面已卸载导致的 abort 不是失败，不该在界面上留一条红字；
        // 记录保留，下次进页面继续续传
        if (err && err.aborted) return
        if (err && err.staleTicket) {
          // 两轮票都过期：手上的 ETag 属于已作废的 upload_id，不清掉下次会拿它配新票
          resume.patch(key, { etags: {} })
          this.patchItem(item.id, { progress: 0, etags: {}, ticket: null })
        }
        this.markFailed(item.id, err)
      })
      .then(() => {
        // 成功、失败、abort 都要释放：成功已落库，失败下次会重新转码
        if (this._layerBuffers) delete this._layerBuffers[item.id]
      })
  },

  /** 错误归类：契约 5 类原样透传，服务端故障单独一类（不伪装成网络问题） */
  markFailed(id, err) {
    const raw = (err && err.code) || ''
    const known = !!UPLOAD_ERROR_TEXT[raw]
    const code = known ? raw : 'SERVER'
    this.patchItem(id, {
      status: 'failed',
      errorCode: code,
      errorText: UPLOAD_ERROR_TEXT[code],
      retryable: UPLOAD_ERROR_RETRYABLE[code] !== false
      /*
       * 不把 progress 清零：失败的这张已完成层的字节还在，ETag 也还在记录里，
       * 下次续传的起点就是它。清零会让「续传」看起来像从头开始。
       */
    })
    if (!known) {
      console.error('[upload] 服务端失败', raw, (err && err.message) || '')
    }
  },

  patchItem(id, patch) {
    const items = this.data.items.map((it) => (it.id === id ? Object.assign({}, it, patch) : it))
    this.setData({ items }, () => this.refreshButton())
  },

  checkAllDone() {
    const active = this.data.items.filter(
      (it) =>
        it.status === 'pending' ||
        it.status === 'queued' ||
        it.status === 'uploading' ||
        it.status === 'transcoding'
    )
    if (active.length === 0) {
      this.setData({ phase: 'done' })
      this.refreshButton()
    }
  },

  /**
   * 整批都没有 EXIF（iPhone 微信会清掉拍摄时间与 GPS）时，给一次可跳过的批量补录。
   * 只补当前批次、只在用户点「应用」时写；不点不拦上传。
   */
  maybePromptMeta() {
    if (this._metaPromptShown || !this._batchIds || this._batchIds.length === 0) return
    const placeEnabled = place.isEnabled()
    const batch = this.data.items.filter((it) => this._batchIds.indexOf(it.id) >= 0)
    const missing = batch.filter(
      (it) =>
        it.status === 'pending' &&
        it.layers &&
        (!it.capturedAt ||
          (placeEnabled && !it.placeName && !it.placeCity && !it.placeDistrict))
    )
    if (missing.length === 0) return
    this._metaPromptShown = true
    this._metaMissingIds = missing.map((it) => it.id)
    this.setData({
      metaPrompt: {
        visible: true,
        date: '',
        city: '',
        cityVisible: placeEnabled,
        cityError: '',
        applyDisabled: true
      }
    })
  },

  onMetaDateChange(e) {
    const date = (e && e.detail && e.detail.value) || ''
    const cityEnabled = place.isEnabled()
    const city = cityEnabled ? String(this.data.metaPrompt.city || '').trim() : ''
    const cityTooLong = cityEnabled && Array.from(city).length > 32
    this.setData({
      'metaPrompt.date': date,
      'metaPrompt.applyDisabled': cityTooLong || (!date && !city)
    })
  },

  onMetaCityInput(e) {
    const city = (e && e.detail && e.detail.value) || ''
    const cityEnabled = place.isEnabled()
    const tooLong = cityEnabled && Array.from(String(city).trim()).length > 32
    this.setData({
      'metaPrompt.city': city,
      'metaPrompt.cityError': tooLong ? '城市名称不能超过 32 个字' : '',
      'metaPrompt.applyDisabled':
        tooLong ||
        (!String(this.data.metaPrompt.date || '').trim() &&
          (!cityEnabled || !String(city).trim()))
    })
  },

  skipMetaPrompt() {
    this._metaMissingIds = []
    this.setData({
      metaPrompt: {
        visible: false,
        date: '',
        city: '',
        cityVisible: false,
        cityError: '',
        applyDisabled: true
      }
    })
  },

  applyMetaPrompt() {
    const ids = this._metaMissingIds || []
    if (!ids.length) return this.skipMetaPrompt()
    const dateStr = String(this.data.metaPrompt.date || '').trim()
    const placeEnabled = place.isEnabled()
    const city = placeEnabled ? String(this.data.metaPrompt.city || '').trim() : ''
    if (Array.from(city).length > 32) {
      this.setData({ 'metaPrompt.cityError': '城市名称不能超过 32 个字' })
      return
    }
    if (!dateStr && !city) return

    let iso = ''
    const m = /^(\d{4})-(\d{2})-(\d{2})$/.exec(dateStr)
    if (m) {
      // 取当天中午，避免 UTC 边界把「5月1日」显示成 4月30日
      const dt = new Date(+m[1], +m[2] - 1, +m[3], 12, 0, 0, 0)
      if (
        !isNaN(dt.getTime()) &&
        dt.getFullYear() === Number(m[1]) &&
        dt.getMonth() === Number(m[2]) - 1 &&
        dt.getDate() === Number(m[3])
      ) {
        iso = dt.toISOString()
      }
    }
    if (dateStr && !iso) {
      wx.showToast({ title: '日期无效，请重新选择', icon: 'none' })
      return
    }

    const items = this.data.items.map((it) => {
      if (ids.indexOf(it.id) < 0) return it
      const capturedAt = !it.capturedAt && iso ? iso : it.capturedAt
      const hasPlace = !!(it.placeName || it.placeCity || it.placeDistrict)
      const appliedCity = city && !hasPlace ? city : ''
      return Object.assign({}, it, {
        capturedAt,
        placeName: it.placeName,
        placeCity: appliedCity || it.placeCity,
        placeDistrict: appliedCity ? '' : it.placeDistrict,
        placeSource: appliedCity ? 'manual' : it.placeSource,
        metaText: place.formatMeta(capturedAt, it.placeName || appliedCity)
      })
    })
    this._metaMissingIds = []
    this.setData(
      {
        items,
        metaPrompt: {
          visible: false,
          date: '',
          city: '',
          cityVisible: false,
          cityError: '',
          applyDisabled: true
        }
      },
      () => this.refreshButton()
    )
  },

  refreshButton() {
    const items = this.data.items || []
    const total = items.length
    const done = items.filter((it) => it.status === 'done').length
    const failed = items.filter((it) => it.status === 'failed').length
    // 不可重试的失败（如原图已失效）不能算进「重试 N 张」，否则点了没反应
    const retryableFailed = items.filter((it) => it.status === 'failed' && it.retryable).length
    const transcoding = items.filter((it) => it.status === 'transcoding').length
    const active = items.filter(
      (it) => it.status === 'pending' || it.status === 'queued' || it.status === 'uploading'
    ).length

    let btnText = ''
    let btnDisabled = false
    let btnMode = 'noop'

    if (total === 0) {
      btnText = '请先选择照片'
      btnDisabled = true
    } else if (transcoding > 0) {
      /*
       * 转码未完成不允许上传：此时还没有 L0/L1/L2，也没有 content_sha256。
       * 内部状态 transcoding / queued / pending 对用户是同一件事，不能暴露内部机制。
       */
      btnText = '准备照片'
      btnDisabled = true
    } else if (this.data.phase === 'uploading' && active > 0) {
      /*
       * 进度取各张进度的平均，而不是「已 confirm 张数 / 总数」。
       * 后者在第一张落库前恒为 0%，用户会觉得卡住了；
       * 而 confirm 之前 PUT 其实已经传完 —— 进度该反映传输，落库与否由每张的状态行表达。
       * 分母排除已失败项，否则失败一张就永远到不了 100%。
       */
      const live = Math.max(1, total - failed)
      const sum = items.reduce((s, it) => {
        if (it.status === 'done') return s + 100
        if (it.status === 'uploading' || it.status === 'queued') return s + (it.progress || 0)
        return s
      }, 0)
      btnText = '正在上传 ' + Math.round(sum / live) + '%'
      btnDisabled = true
    } else if (retryableFailed > 0 && active === 0) {
      btnText = '重试 ' + retryableFailed + ' 张'
      btnDisabled = false
      btnMode = 'retry'
    } else if (active > 0) {
      btnText = '上传 ' + active + ' 张'
      btnDisabled = false
      btnMode = 'upload'
    } else {
      /*
       * 没有可做的事：全部完成，或剩余项都不可重试。
       *
       * D12：这里原来是一个可点的「完成」按钮（点了 switchTab 回首页）。照片已经存好、
       * 也已经自动推给相框，却还要点一下才回去 —— 这一步对用户零收益，纯属流程尾巴。
       * 现在只陈述事实，返回靠系统返回键/侧滑；底栏仍保留「＋」，让他能继续加照片。
       */
      btnText = done > 0 ? '已收到 ' + done + ' 张' : '请先选择照片'
      btnDisabled = true
    }

    const showPartialResult = this.data.phase === 'done' && done > 0 && failed > 0
    this.setData({
      doneCount: done,
      failedCount: failed,
      btnText,
      btnDisabled,
      btnMode,
      statusBar: showPartialResult
        ? {
            visible: true,
            kind: 'partial',
            text: '已收到 ' + done + ' 张，' + failed + ' 张未成功'
          }
        : { visible: false, kind: '', text: '' }
    })
  },

  onMainTap() {
    if (this.data.btnDisabled) return
    if (this.data.btnMode === 'retry') this.retryAll()
    else if (this.data.btnMode === 'upload') this.startUpload()
  }
})
