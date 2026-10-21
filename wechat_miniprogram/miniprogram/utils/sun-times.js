// 首页日出日落缓存、定位、本地天文计算和视图状态工具。
// （2026-10-18 起日出日落由本地计算得出，云函数 getSunTimes 已不再调用。）

const {
  clampNumber,
  pad
} = require('./numeric')

const SUN_WINDOW_MINUTES = 45

const SUN_TICK_MS = 60000

const SUN_AUTO_TRIGGER_GRACE_MS = SUN_TICK_MS * 2

const SUN_ARC_MIN_PERCENT = 10

const SUN_ARC_MAX_PERCENT = 90

// sunrise-sunset.org 的兜底经纬度（上海）。仅在**定位不可用**时使用：
// 模糊定位未开通 / 用户拒绝授权 / 基础库过低。界面会同时挂一行提示说明在按哪算。
const SUN_DEFAULT_LOCATION = { name: '上海市', lat: 31.2304, lng: 121.4737 }

// 模糊定位（wx.getFuzzyLocation）—— 用户在 2026-09-14 选定用它取所在地坐标。
// 为什么不用 wx.getLocation：灯具/智能硬件类目在后台申请「精确位置」基本批不下来；
// 模糊定位精度城市级（数 km），对日出日落（同城市差 <1 分钟）完全够用。
// 之所以只声明而不在启动时调用：位置接口须在**用户主动触发**下申请，启动即弹会被审核拦。
const SUN_GEO_CACHE_KEY = 'papillon_sun_geo'

const SUN_GEO_TTL_MS = 12 * 3600 * 1000 // 12h：覆盖一天内的多次连接，隔天自然重新定位

// 云函数 getSunTimes（sunrise-sunset.org）已于 2026-10-18 下线：
// 日出日落改由本地天文计算（见 computeSunTimesLocal），精度 ±1~3 分钟足够，
// 且不再受「云开发是否初始化 / 云函数是否部署」影响。云端那份可保留不删，
// 但小程序侧已不再调用（历史留在 git 里，需要对照时可回看）。

// 城市名缓存：同一城市只逆地址解析一次，命中缓存就跳过高德逆地址解析（省每日配额）
const SUN_CITY_CACHE_KEY = 'papillon_sun_city_cache'

const SUN_CITY_CACHE_TOLERANCE_DEG = 0.25 // 约 28km 视作同一座城市——用户在整个城区内移动都不会再调高德

// 城市名逆地址解析开关：现降级为「备用」——日出日落时间直接按手机所在地的经纬度获取，
// 界面已不再展示城市名，故默认不再调用高德/腾讯逆地址解析（省每日配额）。
// 若日后需要恢复城市名展示/解析，把 SUN_RESOLVE_CITY 改回 true 即可。
const SUN_RESOLVE_CITY = false

function getCachedSunCity(lat, lng) {
  try {
    const cache = wx.getStorageSync(SUN_CITY_CACHE_KEY)
    if (!cache || typeof cache !== 'object' || !cache.name) {
      return ''
    }
    const dLat = Math.abs(Number(cache.lat) - lat)
    const dLng = Math.abs(Number(cache.lng) - lng)
    if (dLat <= SUN_CITY_CACHE_TOLERANCE_DEG && dLng <= SUN_CITY_CACHE_TOLERANCE_DEG) {
      return cache.name
    }
    return ''
  } catch (e) {
    return ''
  }
}

function setCachedSunCity(name, lat, lng) {
  try {
    wx.setStorageSync(SUN_CITY_CACHE_KEY, { name, lat, lng, ts: Date.now() })
  } catch (e) {
    // 写入失败不影响主流程
  }
}

// ---------------------------------------------------------------------------
// 日出日落按「天 + 区域」缓存（2026-09-13）：
//   一天之内、同一区域，无论连多少只蝴蝶都只算一次（本地天文计算），其余全走本地缓存；
//   隔天（dateKey 变化）或跨区域（超出容差）自动失效重取。
//   容差沿用城市缓存的 0.25 度（≈28km）：在城区内移动不会重复请求。
// ---------------------------------------------------------------------------
const SUN_TIMES_CACHE_KEY = 'papillon_sun_times_cache'

// 缓存分两个槽位：'today' 存当日时间（卡片显示用），'booking' 存「预约明日」的明日时间。
// 分槽是为了让预约明日写入的明日时间不会覆盖今日缓存（今日缓存仍可命中）。
function readSunCacheSlot(slot, dateKey, lat, lng) {
  try {
    const store = wx.getStorageSync(SUN_TIMES_CACHE_KEY)
    if (!store || typeof store !== 'object' || Array.isArray(store)) {
      return null
    }
    const cache = store[slot]
    if (!cache || typeof cache !== 'object') {
      return null
    }
    if (cache.dateKey !== dateKey) {
      return null // 换日 → 失效
    }
    if (!cache.sunriseIso || !cache.sunsetIso) {
      return null
    }
    const dLat = Math.abs(Number(cache.lat) - lat)
    const dLng = Math.abs(Number(cache.lng) - lng)
    if (!(dLat <= SUN_CITY_CACHE_TOLERANCE_DEG) || !(dLng <= SUN_CITY_CACHE_TOLERANCE_DEG)) {
      return null // 跨区域 → 失效
    }
    return cache
  } catch (e) {
    return null
  }
}

function writeSunCacheSlot(slot, payload) {
  try {
    const store = wx.getStorageSync(SUN_TIMES_CACHE_KEY)
    const next = (store && typeof store === 'object' && !Array.isArray(store)) ? store : {}
    next[slot] = payload
    wx.setStorageSync(SUN_TIMES_CACHE_KEY, next)
  } catch (e) {
    // 写入失败不影响主流程
  }
}

function readCachedSunTimes(dateKey, lat, lng) {
  return readSunCacheSlot('today', dateKey, lat, lng)
}

function writeCachedSunTimes(payload) {
  writeSunCacheSlot('today', payload)
}

function readCachedBookingTimes(dateKey, lat, lng) {
  return readSunCacheSlot('booking', dateKey, lat, lng)
}

function writeCachedBookingTimes(payload) {
  writeSunCacheSlot('booking', payload)
}

// ---------------------------------------------------------------------------
// 「最后一次成功下发给蝴蝶的时刻」缓存（2026-09-16）
//   'today' / 'booking' 两个槽位都带 dateKey 与经纬度校验，隔天或换城市就失效。
//   但时钟校准不能受这个限制：蝴蝶每次连上都要拿到 epoch，而此时很可能
//   · 用户没授权定位 → 拿不到经纬度 → 两个槽位都读不出来
//   · 还没定位到坐标 / 当天缓存尚未写入（计算本身离线可用，不会因网络失败而缺失）
//   所以单独存一份不带任何校验的 lastKnown：哪怕过期一天，也比"连时钟都不发"
//   强——固件对 0x23 的处理是「时刻变了才重排日程，epoch 每次都前进校准」，
//   拿旧时刻配新 epoch 是安全组合。
// ---------------------------------------------------------------------------
function readLastKnownSunTimes() {
  try {
    const store = wx.getStorageSync(SUN_TIMES_CACHE_KEY)
    if (!store || typeof store !== 'object' || Array.isArray(store)) {
      return null
    }
    const cache = store.lastKnown
    if (!cache || typeof cache !== 'object' || !cache.sunriseIso || !cache.sunsetIso) {
      return null
    }
    return cache
  } catch (e) {
    return null
  }
}

function writeLastKnownSunTimes(payload) {
  try {
    const store = wx.getStorageSync(SUN_TIMES_CACHE_KEY)
    const next = (store && typeof store === 'object' && !Array.isArray(store)) ? store : {}
    next.lastKnown = {
      sunriseIso: payload.sunriseIso,
      sunsetIso: payload.sunsetIso,
      ts: payload.ts || Date.now()
    }
    wx.setStorageSync(SUN_TIMES_CACHE_KEY, next)
  } catch (e) {
    // 写入失败不影响主流程
  }
}

// ---------------------------------------------------------------------------
// 模糊定位坐标缓存与申请（2026-09-14）
//   ignoreTtl=true 用于**降级**：授权被拒 / 定位失败时宁可用稍旧的坐标，
//   也别退回默认城市（默认城市可能差上千公里，日出日落会明显错）。
// ---------------------------------------------------------------------------
function readCachedGeo(ignoreTtl) {
  try {
    const cache = wx.getStorageSync(SUN_GEO_CACHE_KEY)
    if (!cache || typeof cache !== 'object') {
      return null
    }
    const lat = Number(cache.lat)
    const lng = Number(cache.lng)
    const ts = Number(cache.ts)
    if (!Number.isFinite(lat) || !Number.isFinite(lng) || !Number.isFinite(ts)) {
      return null
    }
    if (!ignoreTtl && Date.now() - ts > SUN_GEO_TTL_MS) {
      return null
    }
    return { lat, lng, ts }
  } catch (e) {
    return null
  }
}

function writeCachedGeo(lat, lng) {
  try {
    wx.setStorageSync(SUN_GEO_CACHE_KEY, { lat, lng, ts: Date.now() })
  } catch (e) {
    // 写入失败不影响主流程
  }
}

// 读 scope.userFuzzyLocation 的授权态：granted / denied / unasked。
// 区分「没问过」与「明确拒绝」很关键：没问过可以在用户手势内弹窗，
// 明确拒绝后调用只会立刻失败，必须先走 wx.openSetting 引导。
function getLocationAuthState() {
  return new Promise(resolve => {
    if (typeof wx === 'undefined' || typeof wx.getSetting !== 'function') {
      resolve('unasked')
      return
    }
    wx.getSetting({
      success: res => {
        const setting = res && res.authSetting ? res.authSetting['scope.userFuzzyLocation'] : undefined
        if (setting === true) {
          resolve('granted')
          return
        }
        resolve(setting === false ? 'denied' : 'unasked')
      },
      fail: () => resolve('unasked')
    })
  })
}

// 隐私协议门禁（2026-10-21 起不再调用，保留说明以免被"优化"回来）。
// 原先在 requestFuzzyLocation 前调 wx.requirePrivacyAuthorize，但它要求用户手势，
// 而定位是自动触发的 —— 非手势下的 fail 会被误判成用户拒绝，反而把定位打死。
// 现在交给平台：getFuzzyLocation 未同意时自动弹官方隐私弹窗。

function requestFuzzyLocation() {
  return new Promise((resolve, reject) => {
    if (typeof wx === 'undefined' || typeof wx.getFuzzyLocation !== 'function') {
      reject({ errMsg: '当前基础库不支持模糊定位', reason: 'unsupported' })
      return
    }
    // 不在调用前先跑 wx.requirePrivacyAuthorize：
    //   ① 它要求在「用户手势」里调用，而定位是连接后自动触发的（非手势），
    //      提前调只会拿到 "can only be invoked by user tap gesture" 然后被判成用户拒绝；
    //   ② getFuzzyLocation 本身就是隐私接口，未同意时微信会自动弹官方隐私弹窗，
    //      由平台兜底比我们手动管理更可靠。
    // 未声明/未同意时这里拿到的就是 112 或 103/104，交给 classifyLocationError 归到 'privacy'。
    wx.getFuzzyLocation({
      // 取 wgs84：本地天文计算用的就是 WGS84。
      // （若日后恢复城市名逆地址解析，高德要 gcj02 —— 届时两者差 ~500m，对日出日落无影响。）
      type: 'wgs84',
      success: res => {
        const lat = Number(res && res.latitude)
        const lng = Number(res && res.longitude)
        if (!Number.isFinite(lat) || !Number.isFinite(lng) || lat < -90 || lat > 90 || lng < -180 || lng > 180) {
          reject({ errMsg: '定位返回坐标无效', reason: 'bad_coord' })
          return
        }
        resolve({ lat, lng })
      },
      fail: err => {
        const raw = (err && (err.errMsg || err.message)) || '定位失败'
        reject({ errMsg: raw, reason: classifyLocationError(raw), raw })
      }
    })
  })
}

// 错误归类只按 errMsg 关键字，不赌具体 errno —— 各基础库版本的码值不稳定。
function classifyLocationError(raw) {
  const text = String(raw || '')
  if (/auth deny|authorize:fail|permission denied|user deny/i.test(text)) {
    return 'denied'
  }
  // 隐私协议未声明 / 用户未同意（errno 112 / 103 / 104）
  if (/privacy/i.test(text)) {
    return 'privacy'
  }
  if (/requiredPrivateInfos/i.test(text)) {
    return 'undeclared'
  }
  if (/not authorized|is not authorized|no permission|接口权限|600001/i.test(text)) {
    return 'not_opened'
  }
  if (/system permission|gps|定位服务|system denied/i.test(text)) {
    return 'system_denied'
  }
  if (/unsupported|not supported|not a function/i.test(text)) {
    return 'unsupported'
  }
  return 'fail'
}

function locationErrorText(reason, raw) {
  switch (reason) {
    case 'denied':
      return '未获得定位授权'
    case 'privacy':
      return '位置信息未声明或未同意（后台需勾选「收集你的位置信息」）'
    case 'undeclared':
      return '未声明模糊定位接口'
    case 'not_opened':
      return '后台未开通模糊定位接口'
    case 'system_denied':
      return '手机定位服务未开启'
    case 'unsupported':
      return '当前微信版本不支持模糊定位'
    case 'bad_coord':
      return '定位返回坐标无效'
    default:
      return '定位失败'
  }
}

function createDefaultSunState() {
  return {
    lat: String(SUN_DEFAULT_LOCATION.lat),
    lng: String(SUN_DEFAULT_LOCATION.lng),
    locationName: SUN_DEFAULT_LOCATION.name,
    fetching: false,
    fetched: false,
    errorText: '',
    sunriseText: '--:--',
    sunsetText: '--:--',
    sunriseIso: '',
    sunsetIso: '',
    sunDateKey: '',
    // 定位提示行：「点击获取所在位置…」/「未获得定位授权 · 当前按上海市计算 · 点击重试」。
    // 只在定位不可用时才非空 —— 正常路径（已授权、定位成功）这一行不渲染，等于零新增 UI。
    locateHintText: '',
    geoReady: false,
    dayLengthText: '',
    dayLengthSeconds: 0,
    windowLabel: '未在日出日落窗口',
    windowKey: 'none',
    inSunriseWindow: false,
    inSunsetWindow: false,
    minutesToSunrise: null,
    minutesToSunset: null,
    cloudAvailable: typeof wx !== 'undefined' && !!wx.cloud,
    lastFetchedAt: 0,
    isManual: false,
    // 预约明日：booking=请求中；bookedOnKey=预约当天的日期（用于「一天只能点一次」）；
    // bookedDateKey=已预约的目标日期（明日）；tomorrow*Iso=明日时间
    booking: false,
    bookedOnKey: '',
    bookedDateKey: '',
    tomorrowSunriseIso: '',
    tomorrowSunsetIso: ''
  }
}

function formatTimeOfDay(date) {
  if (!(date instanceof Date) || Number.isNaN(date.getTime())) {
    return '--:--'
  }
  return `${pad(date.getHours())}:${pad(date.getMinutes())}`
}

function formatDateKey(date) {
  if (!(date instanceof Date) || Number.isNaN(date.getTime())) {
    return ''
  }
  return `${date.getFullYear()}-${pad(date.getMonth() + 1)}-${pad(date.getDate())}`
}

function addDaysToDateKey(dateKey, days) {
  if (!dateKey || typeof dateKey !== 'string' || !Number.isFinite(days)) {
    return ''
  }
  const parts = dateKey.split('-').map(item => Number(item))
  if (parts.length !== 3 || parts.some(item => !Number.isFinite(item))) {
    return ''
  }
  const date = new Date(parts[0], parts[1] - 1, parts[2])
  if (Number.isNaN(date.getTime())) {
    return ''
  }
  date.setDate(date.getDate() + days)
  return formatDateKey(date)
}

function parseSunIso(iso) {
  if (!iso || typeof iso !== 'string') {
    return null
  }
  const date = new Date(iso)
  if (Number.isNaN(date.getTime())) {
    return null
  }
  return date
}

function formatDayLength(seconds) {
  if (!Number.isFinite(seconds) || seconds <= 0) {
    return ''
  }
  const totalMinutes = Math.round(seconds / 60)
  const hours = Math.floor(totalMinutes / 60)
  const minutes = totalMinutes % 60
  return `${hours} 小时 ${pad(minutes)} 分`
}

function sunWaitText(minutes) {
  if (!Number.isFinite(minutes)) {
    return '等待时间'
  }
  if (minutes < 0) {
    return '今天已过'
  }
  if (minutes < 60) {
    return `${minutes} 分钟后`
  }
  const hours = Math.floor(minutes / 60)
  const rest = minutes % 60
  return rest ? `${hours} 小时 ${rest} 分后` : `${hours} 小时后`
}

function resolveSunFetchDateKey(state, now) {
  const todayKey = formatDateKey(now)
  const sourceDateKey = state && typeof state.sunDateKey === 'string' ? state.sunDateKey : ''
  if (!todayKey) {
    return ''
  }
  if (!sourceDateKey) {
    return todayKey
  }
  if (sourceDateKey < todayKey) {
    return todayKey
  }
  if (sourceDateKey > todayKey) {
    return sourceDateKey
  }
  const sunrise = parseSunIso(state.sunriseIso)
  const sunset = parseSunIso(state.sunsetIso)
  if (sunrise && sunset && now.getTime() >= sunset.getTime()) {
    return addDaysToDateKey(todayKey, 1) || todayKey
  }
  return todayKey
}

function buildSunViewState(state, now, canControl = false) {
  const sunrise = parseSunIso(state.sunriseIso)
  const sunset = parseSunIso(state.sunsetIso)
  const todayKey = formatDateKey(now)
  const sourceDateKey = typeof state.sunDateKey === 'string' ? state.sunDateKey : ''
  const dataStale = !!sourceDateKey && !!todayKey && sourceDateKey < todayKey
  let windowKey = 'none'
  let windowLabel = '未在日出日落窗口'
  let inSunriseWindow = false
  let inSunsetWindow = false
  let minutesToSunrise = null
  let minutesToSunset = null
  let primaryEvent = 'sunrise'
  let primaryEventText = '日出'
  let primaryTimeText = '--:--'
  let companionEvent = 'sunset'
  let companionTimeText = '日落：--:--'
  let arcPercent = 88
  let arcTop = 137
  let dayEnded = false

  if (sunrise && sunset) {
    const diff = (target) => Math.round((target.getTime() - now.getTime()) / 60000)
    const nowMs = now.getTime()
    const winMs = SUN_WINDOW_MINUTES * 60000
    inSunriseWindow = nowMs >= sunrise.getTime() && nowMs < sunrise.getTime() + winMs
    inSunsetWindow = nowMs >= sunset.getTime() && nowMs < sunset.getTime() + winMs
    if (inSunriseWindow && inSunsetWindow) {
      windowKey = 'both'
      windowLabel = '日出 + 日落窗口重叠'
    } else if (inSunriseWindow) {
      windowKey = 'sunrise'
      windowLabel = `日出 ${SUN_WINDOW_MINUTES} 分钟播放窗口`
    } else if (inSunsetWindow) {
      windowKey = 'sunset'
      windowLabel = `日落 ${SUN_WINDOW_MINUTES} 分钟播放窗口`
    } else {
      windowLabel = `距日出 ${diff(sunrise)} 分钟，距日落 ${diff(sunset)} 分钟`
    }
    minutesToSunrise = diff(sunrise)
    minutesToSunset = diff(sunset)
    const candidates = [
      { event: 'sunrise', label: '日出', date: sunrise, minutes: minutesToSunrise },
      { event: 'sunset', label: '日落', date: sunset, minutes: minutesToSunset }
    ].filter(item => item.minutes >= 0)
    if (candidates.length) {
      const next = candidates.sort((a, b) => a.minutes - b.minutes)[0]
      primaryEvent = next.event
      primaryEventText = next.label
      primaryTimeText = formatTimeOfDay(next.date)
    } else {
      dayEnded = true
      primaryEvent = 'sunrise'
      primaryEventText = '日出'
      primaryTimeText = formatTimeOfDay(sunrise)
    }
    companionEvent = primaryEvent === 'sunrise' ? 'sunset' : 'sunrise'
    companionTimeText = primaryEvent === 'sunrise'
      ? `日落：${formatTimeOfDay(sunset)}`
      : `日出：${formatTimeOfDay(sunrise)}`
    if (sunset.getTime() > sunrise.getTime()) {
      const dayProgress = ((nowMs - sunrise.getTime()) / (sunset.getTime() - sunrise.getTime())) * 100
      arcPercent = clampNumber(dayProgress, SUN_ARC_MIN_PERCENT, SUN_ARC_MAX_PERCENT)
      const curve = Math.sin((arcPercent / 100) * Math.PI)
      arcTop = dayProgress >= 0 && dayProgress <= 100
        ? Math.round(132 - curve * 88)
        : Math.round(118 + curve * 62)
    } else {
      arcPercent = primaryEvent === 'sunrise' ? SUN_ARC_MIN_PERCENT : SUN_ARC_MAX_PERCENT
      const curve = Math.sin((arcPercent / 100) * Math.PI)
      arcTop = Math.round(132 - curve * 88)
    }
  }

  // ── 预约明日（2026-09-13）──
  // 今日日出日落都结束后（即日落已过）才可预约明日；日落后 resolveSunFetchDateKey
  // 会把 sunDateKey 推到明日，此时同样视为「今日已结束」。一天只能点一次（bookedOnKey）。
  const tomorrowKey = addDaysToDateKey(todayKey, 1) || ''
  const todaySunDone = !!sunset && now.getTime() >= sunset.getTime()
  const dayAdvanced = !!sourceDateKey && !!todayKey && sourceDateKey > todayKey
  const bookEnabled = !!(tomorrowKey && (todaySunDone || dayAdvanced))
  const bookedToday = !!todayKey && state.bookedOnKey === todayKey
  const tomorrowSunrise = parseSunIso(state.tomorrowSunriseIso)
  const tomorrowSunset = parseSunIso(state.tomorrowSunsetIso)
  let bookHintText = ''
  if (!bookEnabled) {
    bookHintText = state.fetched ? '今日日落后方可预约明日' : '待蝴蝶连接后获取今日时间'
  }

  return {
    lat: state.lat,
    lng: state.lng,
    locationName: state.locationName,
    locateHintText: state.locateHintText || '',
    fetching: !!state.fetching,
    fetched: !!state.fetched,
    errorText: state.errorText || '',
    sunriseText: sunrise ? formatTimeOfDay(sunrise) : '--:--',
    sunsetText: sunset ? formatTimeOfDay(sunset) : '--:--',
    sSunset: sunset ? formatTimeOfDay(sunset) : '--:--',
    dayLengthText: state.dayLengthText || (state.dayLengthSeconds ? formatDayLength(state.dayLengthSeconds) : ''),
    dayLengthSeconds: state.dayLengthSeconds || 0,
    windowKey,
    windowLabel,
    inSunriseWindow,
    inSunsetWindow,
    minutesToSunrise,
    minutesToSunset,
    sunDateKey: sourceDateKey,
    cloudAvailable: !!state.cloudAvailable,
    lastFetchedAt: state.lastFetchedAt || 0,
    isManual: !!state.isManual,
    bookEnabled,
    booking: !!state.booking,
    bookedToday,
    bookPillText: '明日',
    bookHintText,
    tomorrowSunriseText: tomorrowSunrise ? formatTimeOfDay(tomorrowSunrise) : '--:--',
    tomorrowSunsetText: tomorrowSunset ? formatTimeOfDay(tomorrowSunset) : '--:--',
    primaryEvent,
    primaryEventText,
    primaryTimeText,
    companionEvent,
    companionTimeText,
    dayEnded,
    arcDotStyle: `left: ${Math.round(arcPercent)}%; top: ${arcTop}rpx;`
  }
}

// 本地计算后，失败原因只剩两类：极昼极夜、日期/坐标无效。
// 原先的「云函数还没部署 / 基础库不支持云函数」随云函数一并删除。
function sunFetchErrorText(err) {
  const reason = err && err.reason
  if (reason === 'polar') {
    return '当前纬度今日无日出或日落（极昼 / 极夜）'
  }
  if (reason === 'bad_date') {
    return '日期无效，无法计算日出日落'
  }
  return '日出日落时间计算失败'
}

// ---------------------------------------------------------------------------
// 本地日出日落计算（2026-10-18）：原由云函数 getSunTimes（sunrise-sunset.org）提供，
// 现改为本地算 —— 日出日落与月相一样是确定性天文计算，不需要任何外部数据源。
// 算法：NOAA 太阳方程（低精度版），与 sunrise-sunset.org 同源量级。
// 实测（上海）：夏至 04:50/19:01、冬至 06:48/16:55、春分 05:58/18:04，
//   与公开值差 **±1~3 分钟**。而灯效窗口是 SUN_WINDOW_MINUTES = 45 分钟，
//   误差只有窗口的 1/15，对「窗口判定 / 距日出还有几分钟」没有实质影响。
// 换来的是：不再依赖云开发初始化与云函数部署 —— 审核环境里云函数不可达时
//   原来整张日出卡是空的（"未开通云开发"），现在只要有坐标就一定出数。
//
// ⚠️ 均时差（equation of time）的系数极易写错：
//   公式里的三角项算出来是**弧度**，而"4 分钟/度"是角度口径，
//   必须先换算（× 180/π）再乘 4 —— 等价写作 4 / DEG2RAD ≈ 229.18。
//   直接写 4×（弧度）会把均时差算成 ~0（10 月本应 +14.6 分钟），
//   日出日落整体偏 10 分钟以上。改这里请拿夏至/冬至/春分三组真值复核。
// ---------------------------------------------------------------------------
const SUN_ZENITH_DEG = 90.833 // 官方日出日没：含大气折射 + 日面半径

const DEG2RAD = Math.PI / 180

function computeSunTimesLocal(dateKey, lat, lng) {
  const parts = String(dateKey || '').split('-').map(item => Number(item))
  if (parts.length !== 3 || parts.some(item => !Number.isFinite(item))) {
    return null
  }
  if (!Number.isFinite(lat) || !Number.isFinite(lng)) {
    return null
  }
  // dateKey 视作**当地**日历日。取当地 12:00 作为计算基准：
  // 任何时区下当地正午都落在同一个 UTC 日期内，避免跨日错位。
  const base = new Date(parts[0], parts[1] - 1, parts[2], 12, 0, 0)
  if (Number.isNaN(base.getTime())) {
    return null
  }
  // ⚠️ Date 会把越界日期**静默进位**（2026-13-45 → 2027-02-14），算出一份看着正常、
  // 实际是另一个月的日出日落。必须回环校验一遍才算数。
  if (base.getFullYear() !== parts[0] ||
      base.getMonth() !== parts[1] - 1 ||
      base.getDate() !== parts[2]) {
    return null
  }
  const julianDay = base.getTime() / 86400000 + 2440587.5
  const century = (julianDay - 2451545) / 36525
  // 太阳几何平黄经 / 平近点角 / 轨道离心率
  const meanLongitude = (280.46646 + 36000.76983 * century + 0.0003032 * century * century) % 360
  const meanAnomaly = 357.52911 + 35999.05029 * century - 0.0001537 * century * century
  const eccentricity = 0.016708634 - 0.000042037 * century - 0.0000001267 * century * century
  const center = Math.sin(meanAnomaly * DEG2RAD) * (1.914602 - 0.004817 * century - 0.000014 * century * century) +
    Math.sin(2 * meanAnomaly * DEG2RAD) * (0.019993 - 0.000101 * century) +
    Math.sin(3 * meanAnomaly * DEG2RAD) * 0.000289
  const trueLongitude = meanLongitude + center
  // 视黄经（章动 + 光行差修正）
  const omega = 125.04 - 1934.136 * century
  const apparentLongitude = trueLongitude - 0.00569 - 0.00478 * Math.sin(omega * DEG2RAD)
  // 黄赤交角（含章动修正）→ 太阳赤纬
  const obliquity0 = 23 + (26 + (21.448 - 46.815 * century - 0.00059 * century * century + 0.001813 * century * century * century) / 60) / 60
  const obliquity = obliquity0 + 0.00256 * Math.cos(omega * DEG2RAD)
  const declinationDeg = Math.asin(clampNumber(
    Math.sin(obliquity * DEG2RAD) * Math.sin(apparentLongitude * DEG2RAD),
    -1,
    1
  )) / DEG2RAD
  // 均时差（分钟）：三角项为弧度 → 先换算成度再乘 4（见上方警告）
  const yFactor = Math.pow(Math.tan((obliquity / 2) * DEG2RAD), 2)
  const eqRaw = yFactor * Math.sin(2 * meanLongitude * DEG2RAD) -
    2 * eccentricity * Math.sin(meanAnomaly * DEG2RAD) +
    4 * eccentricity * yFactor * Math.sin(meanAnomaly * DEG2RAD) * Math.cos(2 * meanLongitude * DEG2RAD) -
    0.5 * yFactor * yFactor * Math.sin(4 * meanLongitude * DEG2RAD) -
    1.25 * eccentricity * eccentricity * Math.sin(2 * meanAnomaly * DEG2RAD)
  const equationOfTime = 4 * eqRaw / DEG2RAD
  // 时角：cos H = cos z /(cos φ cos δ) − tan φ tan δ。
  // 分母为 0 或 |cosH|>1 → 该日极昼（全天不落）或极夜（全天不升）
  const cosHour = Math.cos(SUN_ZENITH_DEG * DEG2RAD) /
    (Math.cos(lat * DEG2RAD) * Math.cos(declinationDeg * DEG2RAD)) -
    Math.tan(lat * DEG2RAD) * Math.tan(declinationDeg * DEG2RAD)
  if (!Number.isFinite(cosHour) || cosHour > 1 || cosHour < -1) {
    return null
  }
  const hourAngleDeg = Math.acos(cosHour) / DEG2RAD
  const dayStartUtc = Date.UTC(base.getUTCFullYear(), base.getUTCMonth(), base.getUTCDate())
  // 太阳时正午（UTC 分钟）：720 − 4×经度 − 均时差；日出日落各偏移 4×时角
  const noonUtcMinutes = 720 - 4 * lng - equationOfTime
  const riseMinutes = noonUtcMinutes - 4 * hourAngleDeg
  const setMinutes = noonUtcMinutes + 4 * hourAngleDeg
  return {
    sunriseIso: new Date(dayStartUtc + riseMinutes * 60000).toISOString(),
    sunsetIso: new Date(dayStartUtc + setMinutes * 60000).toISOString()
  }
}

function computeDayLengthSeconds(sunriseIso, sunsetIso, now) {
  const sunrise = parseSunIso(sunriseIso)
  const sunset = parseSunIso(sunsetIso)
  if (!sunrise || !sunset) {
    return 0
  }
  if (sunset.getTime() < sunrise.getTime()) {
    // 跨越 0 点的极昼极夜地区：sunset 加 1 天
    return Math.round((sunset.getTime() + 24 * 3600 * 1000 - sunrise.getTime()) / 1000)
  }
  return Math.round((sunset.getTime() - sunrise.getTime()) / 1000)
}

module.exports = {
  SUN_ARC_MAX_PERCENT,
  SUN_ARC_MIN_PERCENT,
  SUN_AUTO_TRIGGER_GRACE_MS,
  SUN_CITY_CACHE_KEY,
  SUN_CITY_CACHE_TOLERANCE_DEG,
  SUN_DEFAULT_LOCATION,
  SUN_GEO_CACHE_KEY,
  SUN_GEO_TTL_MS,
  SUN_RESOLVE_CITY,
  SUN_TICK_MS,
  SUN_TIMES_CACHE_KEY,
  SUN_WINDOW_MINUTES,
  addDaysToDateKey,
  buildSunViewState,
  classifyLocationError,
  computeDayLengthSeconds,
  computeSunTimesLocal,
  createDefaultSunState,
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
  readSunCacheSlot,
  requestFuzzyLocation,
  resolveSunFetchDateKey,
  setCachedSunCity,
  sunFetchErrorText,
  sunWaitText,
  writeCachedBookingTimes,
  writeCachedGeo,
  writeCachedSunTimes,
  writeLastKnownSunTimes,
  writeSunCacheSlot
}
