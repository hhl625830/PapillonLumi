// 月相：纯本地天文计算 —— 无网络、无云函数、无新增定位 scope。
//
// 为什么敢全本地算：
//   · 月相是确定性天体运动，一组截断三角级数算出来的结果，在「展示精度」内与服务端等价；
//   · （2026-10-18 起日出日落也改成同一套本地计算了，见 utils/sun-times.computeSunTimesLocal）
//   · 关键：**月相本身不需要经纬度** —— 只有月出月落需要。所以未授权定位时卡片照样有内容，
//     月出月落两行走 '--:--'，不需要像日出卡那样挂一行定位提示（零新增 UI）。
//
// 算法来源：标准低精度日月位置算法（《Astronomical Algorithms》第 47 章量级），
// 月面经度误差 <0.3°，换算到月出月落约 ±3~5 分钟 —— 展示级足够，
// 但不适合拿去做天文观测或设备行为的精确时控（那是日出卡那套服务端数据的活）。

const {
  clampNumber,
  pad
} = require('./numeric')

const DAY_MS = 86400000

const J1970 = 2440588

const J2000 = 2451545

// 朔望月（天）：由月龄推「下次满月 / 下次新月」的天数
const SYNODIC_MONTH = 29.530588853

// 日地平均距离（km）：算相位角时作为三角形的一条已知边
const SUN_DISTANCE_KM = 149598000

// 月出月落扫描参数：粗扫步长 2 分钟 + 二分 12 次 → 细化到 ~0.5 分钟，早已过剩
const MOON_SCAN_STEP_MS = 2 * 60 * 1000

const MOON_BISECT_TIMES = 12

// 最多向前扫 26 小时：月出间隔最长可达约 25 小时（月球日比太阳日长约 50 分钟），
// 取 26 小时保证「下一次月出」一定能被抓到；抓不到就认 '--:--'（极端纬度）。
const MOON_SCAN_HORIZON_MS = 26 * 3600 * 1000

const DEG2RAD = Math.PI / 180

const AXIAL_TILT = 23.4397 * DEG2RAD

// 月出月落在 10 分钟尺度内几乎不变，而 tick 每分钟都来一次 ——
// 按 10 分钟一档缓存，避免每分钟跑近 1600 次三角函数。
let _eventCache = { key: '', riseMs: 0, setMs: 0 }

function rad(deg) {
  return deg * DEG2RAD
}

function toDays(date) {
  // getTime() 本身就是 UTC 毫秒，所以这里的儒略日换算与时区无关；
  // 显示层才转本地时间（Date 的 getHours 等已经按本地时区）。
  return (date.getTime() / DAY_MS - 0.5 + J1970) - J2000
}

function rightAscension(l, b) {
  return Math.atan2(
    Math.sin(l) * Math.cos(AXIAL_TILT) - Math.tan(b) * Math.sin(AXIAL_TILT),
    Math.cos(l)
  )
}

function declination(l, b) {
  return Math.asin(clampNumber(
    Math.sin(b) * Math.cos(AXIAL_TILT) + Math.cos(b) * Math.sin(AXIAL_TILT) * Math.sin(l),
    -1,
    1
  ))
}

// 太阳（NOAA 低精度算法）：黄经 = 几何平黄经 + 中心差。
// ⚠️ 别把两个版本混着用 —— 曾经在这里写成
//      perihelion = 102.9372 + 0.71953*d（另一个系列里平黄经才带 d 项），
//    叠在带 0.9856*d 的平近点角上，等于把太阳平均运动算成 ~1.705°/天（真值 0.9856），
//    结果相位在一年内漂移半个朔望周期：暑月的满月日算出来才 3%。
//    这两个系数系列二选一完整用其一，绝不要混着写。
function sunCoords(d) {
  const meanLongitude = rad(280.46646 + 0.9856474 * d)
  const meanAnomaly = rad(357.52911 + 0.98560028 * d)
  const center = rad(1.914602 * Math.sin(meanAnomaly) + 0.019993 * Math.sin(2 * meanAnomaly) + 0.000289 * Math.sin(3 * meanAnomaly))
  const l = meanLongitude + center
  return { dec: declination(l, 0), ra: rightAscension(l, 0) }
}

// 月球：黄经 / 黄纬 / 地心距（km）
function moonCoords(d) {
  const L = rad(218.316 + 13.176396 * d)
  const M = rad(134.963 + 13.064993 * d)
  const F = rad(93.272 + 13.229350 * d)
  const l = L + rad(6.289 * Math.sin(M))
  const b = rad(5.128 * Math.sin(F))
  const dist = 385001 - 20905 * Math.cos(M)
  return { ra: rightAscension(l, b), dec: declination(l, b), dist }
}

// 受照比例与月相：
//   fraction = 受照比例（0~1）
//   phase    = 月相（0=朔、0.25=上弦、0.5=望、0.75=下弦）
//   盈亏由「相位角」的符号决定：angle<0 时月球正在追上→追过太阳（递增朝向望）。
function computeMoonIllumination(date) {
  const d = toDays(date)
  const s = sunCoords(d)
  const m = moonCoords(d)
  const phi = Math.acos(clampNumber(
    Math.sin(s.dec) * Math.sin(m.dec) + Math.cos(s.dec) * Math.cos(m.dec) * Math.cos(s.ra - m.ra),
    -1,
    1
  ))
  const inc = Math.atan2(SUN_DISTANCE_KM * Math.sin(phi), m.dist - SUN_DISTANCE_KM * Math.cos(phi))
  const angle = Math.atan2(
    Math.cos(s.dec) * Math.sin(s.ra - m.ra),
    Math.sin(s.dec) * Math.cos(m.dec) - Math.cos(s.dec) * Math.sin(m.dec) * Math.cos(s.ra - m.ra)
  )
  const fraction = (1 + Math.cos(inc)) / 2
  let phase = 0.5 + 0.5 * inc * (angle < 0 ? -1 : 1) / Math.PI
  phase = phase - Math.floor(phase)
  return { fraction, phase, angle, distanceKm: m.dist }
}

function siderealTime(d, lw) {
  return rad(280.16 + 360.9856235 * d) - lw
}

function altitudeAngle(hourAngle, latitudeRad, dec) {
  return Math.asin(clampNumber(
    Math.sin(latitudeRad) * Math.sin(dec) + Math.cos(latitudeRad) * Math.cos(dec) * Math.cos(hourAngle),
    -1,
    1
  ))
}

// 某地某时刻的月球地平高度（弧度），>0 表示在地平线之上。
function moonAltitude(date, lat, lng) {
  const d = toDays(date)
  const c = moonCoords(d)
  const lw = rad(-lng)
  const hourAngle = siderealTime(d, lw) - c.ra
  return altitudeAngle(hourAngle, rad(lat), c.dec)
}

// 从 fromMs 起向前找下一次「地平线穿越」：wantRise=true 找月出，false 找月落。
// 粗扫（2 分钟一步、26 小时内）找到符号翻转的区间后二分细化到 ~0.5 分钟。
// 不用解析迭代：月球一天位置变化很大，粗扫+二分不容易在极值附近漏掉穿越点。
function findNextMoonCrossing(fromMs, lat, lng, wantRise) {
  const stepMs = MOON_SCAN_STEP_MS
  let prev = moonAltitude(new Date(fromMs), lat, lng)
  const limit = fromMs + MOON_SCAN_HORIZON_MS
  for (let t = fromMs + stepMs; t <= limit; t += stepMs) {
    const cur = moonAltitude(new Date(t), lat, lng)
    const crossed = wantRise ? (prev < 0 && cur >= 0) : (prev >= 0 && cur < 0)
    if (crossed) {
      let lo = t - stepMs
      let hi = t
      for (let i = 0; i < MOON_BISECT_TIMES; i += 1) {
        const mid = (lo + hi) / 2
        const alt = moonAltitude(new Date(mid), lat, lng)
        const belowLine = wantRise ? (alt < 0) : (alt >= 0)
        if (belowLine) {
          lo = mid
        } else {
          hi = mid
        }
      }
      return Math.round((lo + hi) / 2)
    }
    prev = cur
  }
  return 0
}

function nextMoonEvents(nowMs, lat, lng) {
  if (!Number.isFinite(lat) || !Number.isFinite(lng)) {
    return { riseMs: 0, setMs: 0 }
  }
  const key = `${Math.round(lat * 100)}|${Math.round(lng * 100)}|${Math.floor(nowMs / 600000)}`
  if (_eventCache.key === key) {
    return { riseMs: _eventCache.riseMs, setMs: _eventCache.setMs }
  }
  // 起点回退 30 分钟：刚发生过（但用户还没看到）的事件也该显示 ——
  // 否则用户在月出后 3 分钟打开小程序，会看到「下一次月出 = 25 小时后」，很荒谬。
  const start = nowMs - 30 * 60 * 1000
  const riseMs = findNextMoonCrossing(start, lat, lng, true)
  const setMs = findNextMoonCrossing(start, lat, lng, false)
  _eventCache = { key, riseMs, setMs }
  return { riseMs, setMs }
}

// 在估算时刻 ±0.6 天内采样求极值，定出「下次朔/望」的准确日期。
// 直接用平均朔望月推算会把日期推错一天 —— 尤其在朔、望附近月相变化最快的那几天。
function refinePhaseMoment(nowMs, targetPhase) {
  const current = computeMoonIllumination(new Date(nowMs))
  const delta = ((targetPhase - current.phase) % 1 + 1) % 1
  const coarseMs = nowMs + delta * SYNODIC_MONTH * DAY_MS
  let bestMs = coarseMs
  let bestScore = -1
  for (let offset = -0.6; offset <= 0.6; offset += 0.05) {
    const probeMs = coarseMs + offset * DAY_MS
    const info = computeMoonIllumination(new Date(probeMs))
    const score = targetPhase === 0.5 ? info.fraction : 1 - info.fraction
    if (score > bestScore) {
      bestScore = score
      bestMs = probeMs
    }
  }
  return bestMs
}

function formatMoonTime(ms) {
  if (!ms) {
    return '--:--'
  }
  const date = new Date(ms)
  return `${pad(date.getHours())}:${pad(date.getMinutes())}`
}

function formatMoonDate(ms, fallback) {
  if (!ms) {
    return fallback
  }
  const date = new Date(ms)
  return `${date.getMonth() + 1}月${date.getDate()}日`
}

function formatMoonDays(ms, nowMs, fallback) {
  if (!ms) {
    return fallback
  }
  const days = Math.max(0, Math.round((ms - nowMs) / DAY_MS))
  if (days <= 0) {
    return '就在今天'
  }
  return `还有 ${days} 天`
}

function formatThousands(value) {
  const rounded = Math.round(value)
  return String(rounded).replace(/\B(?=(\d{3})+(?!\d))/g, ',')
}

// 八相名。朔/望只是瞬间的相：窗口给宽一点（±3.5%），否则刚好卡在那天会在四相之间来回跳。
function moonPhaseName(phase) {
  const p = clampNumber(phase, 0, 0.999999)
  if (p < 0.035 || p >= 0.965) {
    return '新月'
  }
  if (p < 0.215) {
    return '蛾眉月'
  }
  if (p < 0.285) {
    return '上弦月'
  }
  if (p < 0.465) {
    return '盈凸月'
  }
  if (p < 0.535) {
    return '满月'
  }
  if (p < 0.715) {
    return '亏凸月'
  }
  if (p < 0.785) {
    return '下弦月'
  }
  return '残月'
}

// ---------------------------------------------------------------------------
// 月相盘的**真实几何**参数（不是"两个圆错位"那种近似画法）：
//   明暗界线（terminator）在正投影下是一条**椭圆**：半长轴 = 盘半径 R，
//   半短轴 a = R·|1 − 2k|（k = 受照比例）。自检：
//     · k = 0.5 → a = 0     → 界线是一条直线（上下弦，半明半暗）
//     · k → 0   → a → R     → 暗区几乎吞掉整个亮面（蛾眉月）
//     · 组合出来的亮面面积严格等于 k · 圆面积
//   画法（两张贴片）：
//     亮面 = 亮侧半个圆 + 一个半椭圆：
//     · k < 0.5（朔附近）：亮 = 半圆 − 同侧半椭圆 → 先画亮半圆，再画**暗色**半椭圆挖掉；
//     · k > 0.5（望附近）：亮 = 半圆 + 对侧半椭圆 → 先画亮半圆，再画**亮色**半椭圆补上。
//   ⚠️ 北半球视角：盈月光在右、亏月光在左；南半球相反。本项目用户在中国，按北半球。
// ---------------------------------------------------------------------------
function buildMoonDiscPieces(phase, fraction) {
  const litRight = phase < 0.5
  const k = clampNumber(fraction, 0, 1)
  // 半圆永远画在被照亮的那一侧
  const halfClass = litRight ? 'moon-piece-right moon-piece-lit' : 'moon-piece-left moon-piece-lit'
  const halfStyle = litRight ? 'left: 50%; width: 50%;' : 'left: 0; width: 50%;'
  let luneClass = ''
  let luneStyle = ''
  if (k < 0.5) {
    // 挖掉：与亮侧**同侧**的半椭圆，暗色
    const width = (1 - 2 * k) * 50
    luneClass = litRight
      ? 'moon-piece-right moon-piece-dark'
      : 'moon-piece-left moon-piece-dark'
    luneStyle = litRight
      ? `left: 50%; width: ${width.toFixed(2)}%;`
      : `left: ${(50 - width).toFixed(2)}%; width: ${width.toFixed(2)}%;`
  } else {
    // 补上：与亮侧**相反**侧的半椭圆，亮色
    const width = (2 * k - 1) * 50
    luneClass = litRight
      ? 'moon-piece-left moon-piece-lit'
      : 'moon-piece-right moon-piece-lit'
    luneStyle = litRight
      ? `left: ${(50 - width).toFixed(2)}%; width: ${width.toFixed(2)}%;`
      : `left: 50%; width: ${width.toFixed(2)}%;`
  }
  return { halfClass, halfStyle, luneClass, luneStyle }
}

function createDefaultMoonState() {
  return {
    lat: '',
    lng: '',
    geoReady: false
  }
}

function buildMoonViewState(date, lat, lng) {
  const now = date instanceof Date ? date : new Date()
  const nowMs = now.getTime()
  const info = computeMoonIllumination(now)
  const pieces = buildMoonDiscPieces(info.phase, info.fraction)
  const events = nextMoonEvents(nowMs, lat, lng)
  const hasEvents = !!(events.riseMs || events.setMs)
  const nextFullMs = refinePhaseMoment(nowMs, 0.5)
  const nextNewMs = refinePhaseMoment(nowMs, 0)
  const illuminationPercent = Math.round(info.fraction * 100)
  const ageDays = info.phase * SYNODIC_MONTH

  return {
    phaseNameText: moonPhaseName(info.phase),
    illuminationText: `${illuminationPercent}%`,
    illuminationPercent,
    ageText: `月龄 ${ageDays.toFixed(1)} 天`,
    nextFullMoonText: formatMoonDate(nextFullMs, '--'),
    nextFullMoonDaysText: formatMoonDays(nextFullMs, nowMs, '--'),
    nextNewMoonText: formatMoonDate(nextNewMs, '--'),
    distanceText: `${formatThousands(info.distanceKm)} 公里`,
    nextMoonriseText: hasEvents ? formatMoonTime(events.riseMs) : '--:--',
    nextMoonsetText: hasEvents ? formatMoonTime(events.setMs) : '--:--',
    // 未定位时月出月落拿不到。这是「还没坐标」而不是「算不出来」，
    // 所以走安静的降级，不上错误色。
    geoReady: hasEvents,
    halfClass: pieces.halfClass,
    halfStyle: pieces.halfStyle,
    luneClass: pieces.luneClass,
    luneStyle: pieces.luneStyle
  }
}

module.exports = {
  SYNODIC_MONTH,
  buildMoonDiscPieces,
  buildMoonViewState,
  computeMoonIllumination,
  createDefaultMoonState,
  findNextMoonCrossing,
  formatMoonDate,
  formatMoonDays,
  formatMoonTime,
  formatThousands,
  moonAltitude,
  moonPhaseName,
  nextMoonEvents,
  refinePhaseMoment
}
