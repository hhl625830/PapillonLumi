// 由 tools/split-page.js 从 pages/index/index.js 拆出。方法体内的 this 指向 Page 实例。

const {
  SUNRISE_CMD,
  SUNSET_CMD,
  SUN_CLOCK_ONLY_STATUS_VERSION
} = require('../utils/ble-protocol')
const {
  pad
} = require('../utils/numeric')
const {
  SUN_DEFAULT_LOCATION,
  SUN_RESOLVE_CITY,
  SUN_TICK_MS,
  SUN_TIMES_CACHE_KEY,
  addDaysToDateKey,
  buildSunViewState,
  computeDayLengthSeconds,
  createDefaultSunState,
  fetchSunTimesViaCloud,
  formatDateKey,
  formatDayLength,
  formatTimeOfDay,
  getCachedSunCity,
  getLocationAuthState,
  locationErrorText,
  parseSunIso,
  readCachedBookingTimes,
  readCachedGeo,
  readCachedSunTimes,
  readLastKnownSunTimes,
  requestFuzzyLocation,
  resolveSunFetchDateKey,
  setCachedSunCity,
  sunFetchErrorText,
  writeCachedBookingTimes,
  writeCachedGeo,
  writeCachedSunTimes,
  writeLastKnownSunTimes
} = require('../utils/sun-times')

module.exports = {
  // 日出日落视图记忆化：buildSunViewState 含日期运算，稳态（canControl 未变）下不重算，
  // 仅在设备连接/断开导致 canControl 变化时由 buildViewState 重算一次。
  recomputeSunView(canControl, overrideState) {
    const cc = (typeof canControl === 'boolean') ? canControl : this.data.canControl
    const state = overrideState || this._sunState || createDefaultSunState()
    const next = buildSunViewState(state, new Date(), cc)
    this._sunView = next
    this._sunViewCanControl = cc
    return next
  },

  startSunTickTimer() {
    if (this._sunTickTimer || this._unloaded) {
      return
    }
    this._sunTickTimer = setInterval(() => {
      if (this._pageVisible) {
        this.tickSunWindow()
      }
    }, SUN_TICK_MS)
  },

  stopSunTickTimer() {
    if (this._sunTickTimer) {
      clearInterval(this._sunTickTimer)
      this._sunTickTimer = null
    }
  },

  tickSunWindow() {
    if (!this._sunState) {
      return
    }
    const next = this.recomputeSunView(this.data.canControl)
    this.setData({ sun: next })
  },

  syncSunCityName(locationName) {
    const nextName = typeof locationName === 'string' && locationName.trim() ? locationName.trim() : ''
    if (!nextName) {
      return
    }
    this._sunState.locationName = nextName
    this.setData({ 'sun.locationName': nextName })
  },

  // ---------------------------------------------------------------------------
  // 定位（模糊定位）→ 日出日落坐标（2026-09-14）
  //   之前坐标写死上海，全国用户都拿上海时间。现在改为：
  //   用户手势（点扫描）内申请模糊定位 → 坐标落 storage（TTL 12h）→ 喂给云函数。
  //   失败三级降级：TTL 内缓存 → 忽略 TTL 的旧缓存 → 默认城市，并挂一行可点提示。
  // ---------------------------------------------------------------------------
  // 把坐标落到 _sunState 并同步视图。hintText 非空时显示提示行（定位不可用的解释）。
  applySunGeo(lat, lng, hintText) {
    const state = this._sunState
    if (!state) {
      return
    }
    state.lat = String(lat)
    state.lng = String(lng)
    state.geoReady = true
    state.locateHintText = hintText || ''
    // 必须让 sun 视图记忆化失效：buildViewState 在 canControl 未变时会直接复用
    // this._sunView 旧对象并把整个 sun 重新 setData，会把这里刚写的坐标/提示行冲回旧值。
    // 坐标变更只在定位成功/降级时发生（一天至多几次），重算一次日期运算的代价可忽略。
    this._sunView = null
    this.setData({
      'sun.lat': state.lat,
      'sun.lng': state.lng,
      'sun.locateHintText': state.locateHintText
    })
  },

  // 定位不可用时的降级：优先用旧缓存坐标（再差也比默认城市准），最后才退到默认城市。
  fallbackSunGeo(reasonText) {
    const stale = readCachedGeo(true)
    const lat = stale ? stale.lat : SUN_DEFAULT_LOCATION.lat
    const lng = stale ? stale.lng : SUN_DEFAULT_LOCATION.lng
    const suffix = stale ? '沿用上次位置' : `当前按${SUN_DEFAULT_LOCATION.name}计算`
    const hint = reasonText ? `${reasonText} · ${suffix} · 点击重试` : '点击获取所在位置，按当地计算日出日落'
    this.applySunGeo(lat, lng, hint)
    if (reasonText) {
      this.addLog(`${reasonText}，${suffix}`)
    }
    return false
  },

  // 取得可用坐标。userTriggered=true 表示处于用户手势内（可弹授权框）。
  // 返回 Promise<boolean>：true=拿到了真实定位坐标，false=走的降级。
  resolveSunGeo(userTriggered) {
    if (this._sunGeoPromise) {
      return this._sunGeoPromise // 已有在飞请求，复用，避免连点/并发重复弹窗
    }
    const cached = readCachedGeo(false)
    if (cached) {
      this.applySunGeo(cached.lat, cached.lng, '')
      return Promise.resolve(true)
    }
    this._sunGeoPromise = getLocationAuthState()
      .then(state => {
        if (state === 'denied') {
          // 明确拒绝过：此时调用必然立刻失败，不浪费一次调用，交给提示行 + openSetting 恢复。
          return this.fallbackSunGeo('未获得定位授权')
        }
        if (state === 'unasked' && !userTriggered) {
          // 合规：非用户手势内不弹授权框。先用降级坐标出数，提示行等用户来点。
          return this.fallbackSunGeo('')
        }
        return requestFuzzyLocation()
          .then(res => {
            writeCachedGeo(res.lat, res.lng)
            this.applySunGeo(res.lat, res.lng, '')
            this.addLog(`已定位 ${res.lat.toFixed(2)}, ${res.lng.toFixed(2)}`)
            return true
          })
          .catch(err => this.fallbackSunGeo(locationErrorText(err && err.reason, err && err.errMsg)))
      })
      .then(ok => {
        this._sunGeoPromise = null
        return ok
      })
    return this._sunGeoPromise
  },

  // 点提示行 → 重新定位。已明确拒绝过时先引导到设置页（openSetting 必须在点击手势内调用）。
  retrySunLocate() {
    if (this._sunGeoPromise) {
      return
    }
    const proceed = () => {
      this._sunView = null // 同上：避免记忆化的 sun 对象把提示行冲回旧值
      this.setData({ 'sun.locateHintText': '正在获取位置…' })
      this.resolveSunGeo(true).then(() => {
        if (this.data.connectedDeviceCount > 0) {
          // 坐标可能变了 → 重取时间（内部按 0.25° 容差命中缓存则不会真请求云函数）
          this.fetchSunTimesNow({ silent: true, deviceId: this.data.activeDeviceId })
        } else {
          // 未连蝴蝶：只把提示行按新坐标刷新（此时没有时间可取）
          this.setData({ sun: this.recomputeSunView(this.data.canControl) })
        }
      })
    }
    getLocationAuthState().then(state => {
      if (state !== 'denied') {
        proceed()
        return
      }
      wx.openSetting({
        success: res => {
          const granted = !!(res && res.authSetting && res.authSetting['scope.userFuzzyLocation'])
          if (granted) {
            proceed()
            return
          }
          wx.showToast({ title: '仍未获得定位授权', icon: 'none', duration: 1500 })
        },
        fail: () => wx.showToast({ title: '请在设置中开启定位权限', icon: 'none', duration: 1500 })
      })
    })
  },

  // 蝴蝶接入小程序时自动确保当日同区域日出日落已就绪：
  // 未获取过（或仅占位）就取一次；命中区域缓存则只读缓存、不请求云函数。
  // 「首只接入→拉取并缓存，后续同区域接入→读缓存」由 fetchSunTimesNow 内部的
  // readCachedSunTimes / writeCachedSunTimes（按 dateKey + 经纬度 0.25° 容差）保证。
  // 已用云函数取到今日同区域时间则跳过，避免每次连接都刷日志。
  ensureSunTimesOnConnect(deviceId) {
    if (!this._sunState) {
      return
    }
    if (this._sunState.fetched && !this._sunState.isManual) {
      // 已取得当日时间：直接下发给这只刚接入的蝴蝶（帧里带新 epoch，时钟一起校准）。
      // 完整帧带的是真时刻，老固件也吃得下，不需要版本门禁。
      this._pendingClockSync = null
      this.pushSunScheduleToButterfly(deviceId)
      return
    }
    // 时刻还没就绪，但时钟不能等 —— 这一步是"每次连接都校准一次时钟"的真正落点：
    // 定位可能被拒、云函数可能没部署、也可能没网，任何一步失败都不能让蝴蝶的
    // 软时钟停在出厂值，否则日出日落全部算错。
    // 但此刻还没收到过状态包，不知道固件协议版本，而「时刻省略」帧必须按版本
    // 门禁（见 canSendClockOnlyFrame）—— 所以先挂起，由 parseStatus 拿到版本后
    // 呼叫 flushPendingClockSync 补发。
    this._pendingClockSync = { deviceId, at: Date.now() }
    // 坐标没定下来就先定坐标再取时间 —— 否则会拿默认城市算出别处的日出日落。
    // 这里不是用户手势（BLE 事件回调），所以绝不会弹授权框，只会走降级 + 提示行。
    this.resolveSunGeo(false).then(() => {
      this.fetchSunTimesNow({ silent: true, deviceId })
    })
  },

  fetchSunTimesNow(options = {}) {
    if (!this._sunState) {
      return
    }
    const deviceId = options.deviceId
    const lat = Number(this._sunState.lat)
    const lng = Number(this._sunState.lng)
    const now = new Date()
    const dateKey = resolveSunFetchDateKey(this._sunState, now) || formatDateKey(now)
    if (!Number.isFinite(lat) || !Number.isFinite(lng) || lat < -90 || lat > 90 || lng < -180 || lng > 180) {
      this._sunState.errorText = '经纬度格式无效'
      this.setData({ 'sun.errorText': this._sunState.errorText })
      wx.showToast({ title: '经纬度格式无效', icon: 'none', duration: 1200 })
      return
    }

    // 同一天 + 同一区域 → 直接用缓存，不再请求云函数（每天每区域只请求一次）。
    // 这样一天之内连多少只蝴蝶都只有首次真正发请求，隔天 dateKey 变化自动失效重取。
    const cachedSun = readCachedSunTimes(dateKey, lat, lng)
    if (cachedSun) {
      this._sunState.fetching = false
      this._sunState.fetched = true
      this._sunState.isManual = false
      this._sunState.sunDateKey = dateKey
      this._sunState.sunriseIso = cachedSun.sunriseIso
      this._sunState.sunsetIso = cachedSun.sunsetIso
      if (cachedSun.locationName) {
        this._sunState.locationName = cachedSun.locationName
      }
      this._sunState.dayLengthSeconds = computeDayLengthSeconds(cachedSun.sunriseIso, cachedSun.sunsetIso, now)
      this._sunState.dayLengthText = cachedSun.dayLengthText || formatDayLength(this._sunState.dayLengthSeconds)
      this._sunState.lastFetchedAt = cachedSun.ts || Date.now()
      this._sunState.errorText = ''
      this.addLog(`日出日落取自当日缓存（${dateKey}）`)
      const cachedView = this.recomputeSunView(this.data.canControl)
      this.setData({ sun: { ...cachedView, fetching: false, fetched: true, errorText: '' } })
      if (deviceId) {
        this.pushSunScheduleToButterfly(deviceId)
      }
      return
    }

    this._sunState.fetching = true
    this._sunState.errorText = ''
    this.setData({
      'sun.fetching': true,
      'sun.errorText': ''
    })

    // 城市名逆地址解析已降级为「备用」：日出日落时间直接按手机所在地的经纬度获取，
    // 界面不再展示城市名，故默认不再调用高德/腾讯逆地址解析（省每日配额）。
    const cachedCity = SUN_RESOLVE_CITY ? getCachedSunCity(lat, lng) : ''
    const resolveCity = SUN_RESOLVE_CITY && !cachedCity
    if (cachedCity) {
      this._sunState.locationName = cachedCity
    }

    fetchSunTimesViaCloud(lat, lng, dateKey, resolveCity)
      .then(res => {
        this._sunState.fetching = false
        this._sunState.fetched = true
        this._sunState.isManual = false
        this._sunState.sunDateKey = dateKey
        this._sunState.sunriseIso = res.sunrise
        this._sunState.sunsetIso = res.sunset
        this.syncSunCityName(cachedCity || res.locationName)
        if (res.locationName) {
          setCachedSunCity(res.locationName, lat, lng)
        }
        if (!cachedCity && !res.locationName && this._sunState.locationName === '城市识别中') {
          this._sunState.locationName = '已定位'
          this.setData({ 'sun.locationName': this._sunState.locationName })
          if (res.locationDebug) {
            this.addLog(`城市名解析失败：${res.locationDebug}`)
          }
        }
        this._sunState.dayLengthText = res.dayLength || formatDayLength(computeDayLengthSeconds(res.sunrise, res.sunset, new Date()))
        this._sunState.dayLengthSeconds = computeDayLengthSeconds(res.sunrise, res.sunset, new Date())
        this._sunState.lastFetchedAt = Date.now()
        this._sunState.errorText = ''
        // 写入当日缓存：之后同区域再连接任何蝴蝶都直接命中，不再请求云函数；
        // 隔天 dateKey 变化即失效，自动重新获取。
        writeCachedSunTimes({
          dateKey,
          lat,
          lng,
          sunriseIso: res.sunrise,
          sunsetIso: res.sunset,
          dayLengthText: this._sunState.dayLengthText,
          locationName: this._sunState.locationName,
          ts: Date.now()
        })
        this.addLog(`日出 ${this._sunState.sunriseIso} · 日落 ${this._sunState.sunsetIso}${dateKey ? ` · ${dateKey}` : ''}`)
        const next = this.recomputeSunView(this.data.canControl)
        this.setData({ sun: { ...next, fetching: false, fetched: true, errorText: '' } })
        if (deviceId) {
          this.pushSunScheduleToButterfly(deviceId)
        }
      })
      .catch(err => {
        this._sunState.fetching = false
        this._sunState.errorText = sunFetchErrorText(err)
        this.addLog(`获取日出日落失败：${(err && err.errMsg) || this._sunState.errorText}`)
        this.setData({
          sun: this.recomputeSunView(this.data.canControl, { ...this._sunState, fetching: false })
        })
        if (!options.silent) {
          wx.showModal({
            title: this._sunState.errorText,
            content: '请先在微信开发者工具里上传部署 getSunTimes 云函数后再试。',
            confirmText: '我知道了',
            showCancel: false
          })
        }
      })
  },

  // 点击卡片内的日出 / 日落文字（大时间、SUNSET / SUNRISE 标注）→ 立即播放对应灯效。
  // 原「立即日出 / 立即日落」两个按钮已并入此处。
  onSunEventTap(event) {
    const dataset = (event && event.currentTarget && event.currentTarget.dataset) || {}
    const which = dataset.event || ''
    if (which === 'sunrise') {
      this.triggerSunriseEffect()
    } else if (which === 'sunset') {
      this.triggerSunsetEffect()
    }
  },

  triggerSunriseEffect() {
    this.sendSunEffectCmd(SUNRISE_CMD, '日出灯效', 'sunrise', {})
  },

  triggerSunsetEffect() {
    this.sendSunEffectCmd(SUNSET_CMD, '日落灯效', 'sunset', {})
  },

  // 组 0x23 帧：[0x23][sr_h][sr_m][ss_h][ss_m][epoch ×4 LE]。
  // 时刻未知时四个时刻字节全发 0 —— 固件把「全 0」读作**时刻省略**标记，
  // 只校准软时钟、不排日程（见 papillon_sun_schedule.c 的 clock-only 分支）。
  // 这一个约定同时保住了两件事：没定位也要能把时钟送过去，以及绝不拿
  // 一个假时刻去排日程（假时刻会让设备在大白天熄灯）。
  buildSunTimesFrame(sunriseIso, sunsetIso) {
    const sunrise = parseSunIso(sunriseIso)
    const sunset = parseSunIso(sunsetIso)
    const hasTimes = !!(sunrise && sunset)
    const srH = hasTimes ? sunrise.getHours() : 0
    const srM = hasTimes ? sunrise.getMinutes() : 0
    const ssH = hasTimes ? sunset.getHours() : 0
    const ssM = hasTimes ? sunset.getMinutes() : 0
    const epoch = Math.floor(Date.now() / 1000)
    return {
      hasTimes,
      srH,
      srM,
      ssH,
      ssM,
      frame: [
        0x23,
        srH, srM, ssH, ssM,
        epoch & 0xff, (epoch >> 8) & 0xff, (epoch >> 16) & 0xff, (epoch >> 24) & 0xff
      ]
    }
  },

  // 蝴蝶连接就绪后立刻校准一次软时钟（"每次连接都校准"的快路径）。
  // 刻意不等定位、不等云函数：这两步都可能失败（未授权定位 / 云函数没部署 /
  // 没网），而时钟是昼夜作息唯一的输入，拿不到等于整套作息失效。
  // 时刻取 lastKnown；一份都没有就发纯时钟帧（时刻字节全 0）。
  // 这台设备能不能接受「时刻省略」帧（0x23 四个时刻字节全 0）？
  // 判据是状态包第 0 字节的协议版本 —— 它比 semver 更早可用（10 字节包就有，
  // semver 要 19 字节），且语义上就是为能力协商准备的。
  canSendClockOnlyFrame(deviceId, knownVersion) {
    const session = this.sessions[deviceId]
    const fromSession = session && session.status ? Number(session.status.version) : 0
    const version = typeof knownVersion === 'number' ? knownVersion : fromSession
    return version >= SUN_CLOCK_ONLY_STATUS_VERSION
  },

  // 连接就绪那一刻还不知道固件协议版本（状态包要等第一次 notify / read 才到），
  // 但「时刻省略」帧必须按版本门禁，又不能干等 —— 所以先挂起，等第一个状态包
  // 把版本带回来再决定发不发。状态轮询每 2 秒一次，最坏延迟 2 秒。
  flushPendingClockSync(deviceId, statusVersion) {
    const pending = this._pendingClockSync
    if (!pending || pending.deviceId !== deviceId) {
      return
    }
    // 超过 1 分钟才回来的状态包就不认了：那已经不是"连接后的第一个包"，
    // 期间可能断连重连过，设备还是不是同一台都说不清。
    if (Date.now() - pending.at > 60000) {
      this._pendingClockSync = null
      return
    }
    this._pendingClockSync = null
    this.syncClockToButterfly(deviceId, statusVersion)
  },

  syncClockToButterfly(deviceId, knownVersion) {
    if (!deviceId) {
      return
    }
    const last = readLastKnownSunTimes()
    const built = this.buildSunTimesFrame(last && last.sunriseIso, last && last.sunsetIso)
    if (!built.hasTimes && !this.canSendClockOnlyFrame(deviceId, knownVersion)) {
      // 老固件会把全 0 时刻当成"日出 = 日落 = 午夜"，每天半夜放一次日出。
      // 宁可这一次不校时钟，也不能配一个假时刻上去。
      this.addLog('固件不支持「时刻省略」时钟帧，已跳过；请升级到 1.4.0 以上')
      return
    }
    this.addLog(built.hasTimes
      ? `校准蝴蝶时钟（沿用上次时刻 ${pad(built.srH)}:${pad(built.srM)} / ${pad(built.ssH)}:${pad(built.ssM)}）`
      : '校准蝴蝶时钟（尚未取得日出日落时刻，昼夜作息暂不可用）')
    this.writeCommandToTargets([deviceId], built.frame, '时钟校准')
  },

  // 把指定日出/日落本地时间 + 当前 Unix epoch 组帧下发给单只蝴蝶，
  // 蝴蝶据此维护软时钟并在到点时自主播放（见固件 papillon_sun_schedule）。
  // 缺时刻时不再直接 return：退回 lastKnown 补上时刻，仍把新 epoch 送过去。
  pushSunTimesToButterfly(deviceId, sunriseIso, sunsetIso, label) {
    if (!deviceId) {
      return
    }
    let srIso = sunriseIso
    let ssIso = sunsetIso
    if (!parseSunIso(srIso) || !parseSunIso(ssIso)) {
      const last = readLastKnownSunTimes()
      srIso = (last && last.sunriseIso) || ''
      ssIso = (last && last.sunsetIso) || ''
    }
    const built = this.buildSunTimesFrame(srIso, ssIso)
    const tag = label || '日出日落'
    if (built.hasTimes) {
      // 记下这次真正下发成功的时刻，供以后无网 / 未授权定位时兜底带时钟。
      writeLastKnownSunTimes({ sunriseIso: srIso, sunsetIso: ssIso, ts: Date.now() })
    } else if (!this.canSendClockOnlyFrame(deviceId)) {
      this.addLog('固件不支持「时刻省略」时钟帧，已跳过；请升级到 1.4.0 以上')
      return
    }
    this.writeCommandToTargets([deviceId], built.frame, `下发${tag}时间`, {
      onComplete: () => {
        this.addLog(built.hasTimes
          ? `已下发${tag}时间至蝴蝶（${pad(built.srH)}:${pad(built.srM)} / ${pad(built.ssH)}:${pad(built.ssM)}）`
          : `已下发${tag}时间至蝴蝶（时刻缺失，仅校准时钟）`)
      }
    })
  },

  // 蝴蝶连接就绪后自动下发：若已预约明日则优先下发明日时间，否则下发当日时间。
  pushSunScheduleToButterfly(deviceId) {
    const s = this._sunState
    if (!s || !s.fetched || !deviceId) {
      return
    }
    const todayKey = formatDateKey(new Date())
    if (s.bookedDateKey && todayKey && s.bookedDateKey > todayKey &&
        s.tomorrowSunriseIso && s.tomorrowSunsetIso) {
      this.pushSunTimesToButterfly(deviceId, s.tomorrowSunriseIso, s.tomorrowSunsetIso, '明日日出日落')
      return
    }
    this.pushSunTimesToButterfly(deviceId, s.sunriseIso, s.sunsetIso, '日出日落')
  },

  // 启动时从缓存恢复「明日已预约」状态，使「一天只能点一次」跨重启仍然生效。
  restoreSunBooking() {
    const s = this._sunState
    if (!s) {
      return
    }
    try {
      const store = wx.getStorageSync(SUN_TIMES_CACHE_KEY)
      if (!store || typeof store !== 'object' || Array.isArray(store)) {
        return
      }
      const cache = store.booking
      if (!cache || typeof cache !== 'object') {
        return
      }
      const todayKey = formatDateKey(new Date())
      if (!todayKey || cache.bookedOnKey !== todayKey) {
        return
      }
      if (!cache.sunriseIso || !cache.sunsetIso) {
        return
      }
      s.bookedOnKey = todayKey
      s.bookedDateKey = cache.dateKey || ''
      s.tomorrowSunriseIso = cache.sunriseIso
      s.tomorrowSunsetIso = cache.sunsetIso
    } catch (e) {
      // 读取失败不影响主流程
    }
  },

  // 「预约明日」：今日日出日落都结束后（日落已过）才可用；一天只能点一次。
  // 取明日日出日落（缓存优先，未命中再走云函数）→ 下发给已连接的蝴蝶，并在卡片下方显示明日时间。
  bookTomorrowSun() {
    const s = this._sunState
    if (!s) {
      return
    }
    const now = new Date()
    const todayKey = formatDateKey(now)
    const tomorrowKey = addDaysToDateKey(todayKey, 1)
    const sunset = parseSunIso(s.sunsetIso)
    const dayAdvanced = !!s.sunDateKey && !!todayKey && s.sunDateKey > todayKey
    const todaySunDone = !!sunset && now.getTime() >= sunset.getTime()
    if (!tomorrowKey || !(todaySunDone || dayAdvanced)) {
      wx.showToast({ title: '今日日落后方可预约明日', icon: 'none', duration: 1500 })
      return
    }
    // 一天只能点一次：当日已预约过则直接忽略
    if (s.bookedOnKey && todayKey && s.bookedOnKey === todayKey) {
      wx.showToast({ title: '今日已预约明日', icon: 'none', duration: 1200 })
      return
    }
    const lat = Number(s.lat)
    const lng = Number(s.lng)
    if (!Number.isFinite(lat) || !Number.isFinite(lng)) {
      wx.showToast({ title: '经纬度格式无效', icon: 'none', duration: 1200 })
      return
    }

    const finalize = (sunriseIso, sunsetIso, fromCache) => {
      s.tomorrowSunriseIso = sunriseIso
      s.tomorrowSunsetIso = sunsetIso
      s.bookedOnKey = todayKey
      s.bookedDateKey = tomorrowKey
      s.booking = false
      this.setData({ sun: { ...this.recomputeSunView(this.data.canControl), booking: false } })
      const ids = this.controlTargetIds()
      if (!ids.length) {
        wx.showToast({ title: '已取到明日时间，连接蝴蝶后自动下发', icon: 'none', duration: 1800 })
        this.addLog('预约明日：已取到明日时间，但蝴蝶未连接，未下发')
        return
      }
      ids.forEach(id => this.pushSunTimesToButterfly(id, sunriseIso, sunsetIso, '明日日出日落'))
      wx.showToast({ title: '明日时间已下发至蝴蝶', icon: 'success', duration: 1500 })
      const sr = parseSunIso(sunriseIso)
      const ss = parseSunIso(sunsetIso)
      this.addLog(`预约明日：日出 ${sr ? formatTimeOfDay(sr) : '--:--'} · 日落 ${ss ? formatTimeOfDay(ss) : '--:--'}${fromCache ? '（缓存）' : ''}`)
    }

    // 日落后自动获取的「当日」槽位可能已经是明日时间（resolveSunFetchDateKey 会把日期推到明日），
    // 这种情况直接复用，避免为同一份明日时间重复请求云函数。
    if (s.sunDateKey === tomorrowKey && s.sunriseIso && s.sunsetIso) {
      finalize(s.sunriseIso, s.sunsetIso, true)
      return
    }

    const cached = readCachedBookingTimes(tomorrowKey, lat, lng)
    if (cached) {
      finalize(cached.sunriseIso, cached.sunsetIso, true)
      return
    }

    s.booking = true
    this.setData({ 'sun.booking': true })
    fetchSunTimesViaCloud(lat, lng, tomorrowKey, false)
      .then(res => {
        writeCachedBookingTimes({
          dateKey: tomorrowKey,
          lat,
          lng,
          sunriseIso: res.sunrise,
          sunsetIso: res.sunset,
          dayLengthText: res.dayLength || '',
          locationName: s.locationName || '',
          bookedOnKey: todayKey,
          ts: Date.now()
        })
        finalize(res.sunrise, res.sunset, false)
      })
      .catch(err => {
        s.booking = false
        const msg = sunFetchErrorText(err)
        this.setData({ sun: { ...this.recomputeSunView(this.data.canControl), booking: false } })
        wx.showToast({ title: msg, icon: 'none', duration: 1500 })
        this.addLog(`预约明日失败：${(err && err.errMsg) || msg}`)
      })
  },

  sendSunEffectCmd(bytes, label, mode, options = {}) {
    const targetIds = this.controlTargetIds()
    if (!targetIds.length) {
      this.addLog('设备还未准备好，无法下发日出/日落灯效')
      wx.showToast({ title: '请先连接电子蝴蝶', icon: 'none', duration: 1200 })
      return
    }
    this.track('sun_effect_trigger', { mode })
    const sessions = { ...this.sessions }
    targetIds.forEach(deviceId => {
      const session = sessions[deviceId]
      if (session && session.status) {
        session.status = {
          ...session.status,
          mode: mode === 'sunrise' ? 16 : 17,
          modeText: mode === 'sunrise' ? '日出' : '日落'
        }
      }
    })
    this.syncSessionsToView(sessions, this.data.activeDeviceId, {
      pendingCommand: mode,
      lightSyncState: 'syncing',
      lightSyncText: `${label}下发中`
    })
    this.writeCommandToTargets(targetIds, bytes, label, {
      onComplete: result => {
        this.setData({
          pendingCommand: '',
          lightSyncState: result.failed ? 'fail' : 'success',
          lightSyncText: result.failed ? `${label}失败` : `${label}已启动`
        })
        this.clearLightSyncSoon()
        wx.showToast({
          title: result.failed ? `${mode === 'sunrise' ? '日出' : '日落'}灯效失败` : `${mode === 'sunrise' ? '日出' : '日落'}灯效已启动`,
          icon: result.failed ? 'none' : 'success',
          duration: 1500
        })
      }
    })
  }
}
