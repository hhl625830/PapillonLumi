#!/usr/bin/env node
/**
 * 把 pages/index/index.js 的模块级声明（Page({ 之前的部分）按职责拆到 miniprogram/utils/ 下，
 * 并重写 index.js 顶部为对应的 require。Page 主体一行不动。
 *
 * 用法：
 *   node tools/split-index.js --check   只做分组/循环依赖检查，不写文件
 *   node tools/split-index.js            实际写出
 */
const fs = require('fs')
const path = require('path')

const ROOT = path.resolve(__dirname, '..')
const SRC = path.join(ROOT, 'miniprogram/pages/index/index.js')
const UTILS = path.join(ROOT, 'miniprogram/utils')
const original = fs.readFileSync(SRC, 'utf8')
const lines = original.split('\n')

const pageLine = lines.findIndex(l => /^Page\(\{/.test(l)) + 1
if (!pageLine) throw new Error('找不到 Page({')

// ---------------------------------------------------------------------------
// 分组表：名字 -> 目标模块。改这里即可调整拆分方案。
// ---------------------------------------------------------------------------
const G = {}
const put = (mod, names) => { names.split(/\s+/).filter(Boolean).forEach(n => { G[n] = mod }) }

put('ble-protocol', `
DEVICE_NAME SERVICE_UUID STATUS_UUID COMMAND_UUID ACK_UUID DEVICE_INFO_UUID
WIFI_CRED_UUID FW_VERSION_UUID
NEST_PROV_SERVICE_UUID NEST_PROV_CRED_UUID NEST_PROV_STATUS_UUID NEST_PROV_SSID_UUID
COMMANDS PARAM_COMMANDS ACK_STATUS_TEXT MODE_TEXT MODE_BY_COMMAND
STATUS_FLAGS ENV_ALERT_FLAGS WIFI_STATUS CONTROL_SCOPES
OTA_CMD SUNRISE_CMD SUNSET_CMD BLE_TARGET_MTU
OTA_REBOOT_WAIT_MS OTA_TIMEOUT_MS OTA_RECONNECT_INTERVAL_MS OTA_RECONNECT_MAX_MS
OTA_RESCAN_AFTER_FAILS OTA_RESOLVE_SCAN_MS OTA_ELAPSED_TICK_MS
OTA_FALLBACK_LATEST_VERSION LATEST_FIRMWARE_CACHE_MS
LOG_MAX_LINES ALERT_LOG_COOLDOWN_MS SUN_CLOCK_ONLY_STATUS_VERSION
normalizeUuid bytesToBuffer bufferToHex describeProperties
`)

put('color', `
bytesToHex componentToHex rgbToHex rgbToCss hsvToRgb rgbToHsv
scaleRgb scaleRgbValue triangleWave alertIntensity
colorForStops TEMPERATURE_ALERT_COLORS HUMIDITY_ALERT_COLORS
temperatureAlertColor humidityAlertColor
cloneColor PREVIEW_LED_MIN_VISIBLE_CHANNEL
`)

// 色盘 / 亮度环 / 触摸取点：纯 UI 控件状态，与会话无关
put('ui-control', `
QUICK_COLORS
COLOR_WHEEL_MARKER_RADIUS_PERCENT COLOR_WHEEL_CENTER_RADIUS_RATIO
BRIGHTNESS_RING_MARKER_RADIUS_PERCENT
touchPointFromEvent frameFromElapsed
colorWheelMarkerStyle brightnessDegrees brightnessRingMarkerStyle brightnessRingStyle
brightnessControlState colorControlState
`)

put('led-scene', `
LED_COUNT_PER_WING BOARD_LED_POSITIONS
PLANET_GLOW_SEQUENCE PLANET_COL PLANET_ORBIT_CENTER_X PLANET_ORBIT_CENTER_Y
PLANET_BREATH_MIN PLANET_BREATH_MAX PLANET_SPEED PLANET_TAIL
PLANET_EFFECT_OPTIONS BASIC_EFFECT_OPTIONS sceneDot planetIconPath
DEFAULT_BREATH_FRAMES DEFAULT_BREATH_HALF_FRAMES DEFAULT_BREATH_MIN_VALUE DEFAULT_BREATH_MAX_VALUE
RAINBOW_FRAME_MS DEMO_FRAME_MS PLANET_FRAME_MS DEFAULT_FRAME_MS
JELLYFISH_FRAME_MS AURORA_FRAME_MS METEOR_FRAME_MS SIMULATION_INTERVAL_MS
defaultBreathState planetIndexFromMode planetLedState jellyfishLedState
auroraLedState meteorLedState ledPackageStyle ledGlowStyle computeCurrentPlanetColor
`)

put('environment', `
TEMPERATURE_COLD_C TEMPERATURE_WARM_C TEMPERATURE_WARNING_C
HUMIDITY_DRY_PERCENT HUMIDITY_WARNING_PERCENT
formatLed formatSigned parseDecimal clampOffset offsetTextFromX100 toSignedOffsetBytes
temperatureStateText temperatureStateTone humidityStateText humidityStateTone
READING_TIER_TEXT readingTierText environmentStateText
gaugeStyle gaugeMarkerStyle temperatureGaugePercent humidityGaugePercent
boardLightSummaryText boardLightItemText alertStageText
`)

put('sun-times', `
SUN_WINDOW_MINUTES SUN_TICK_MS SUN_AUTO_TRIGGER_GRACE_MS
SUN_ARC_MIN_PERCENT SUN_ARC_MAX_PERCENT SUN_DEFAULT_LOCATION
SUN_GEO_CACHE_KEY SUN_GEO_TTL_MS SUN_CITY_CACHE_KEY SUN_CITY_CACHE_TOLERANCE_DEG
SUN_TIMES_CACHE_KEY SUN_CLOUD_FUNCTION_NAME SUN_RESOLVE_CITY
getCachedSunCity setCachedSunCity readSunCacheSlot writeSunCacheSlot
readCachedSunTimes writeCachedSunTimes readCachedBookingTimes writeCachedBookingTimes
readLastKnownSunTimes writeLastKnownSunTimes
readCachedGeo writeCachedGeo getLocationAuthState requestFuzzyLocation
classifyLocationError locationErrorText
formatTimeOfDay formatDateKey addDaysToDateKey parseSunIso formatDayLength sunWaitText
resolveSunFetchDateKey buildSunViewState createDefaultSunState
fetchSunTimesViaCloud sunFetchErrorText computeDayLengthSeconds
`)

put('device-session', `
createDefaultFlags createDefaultStatus createDeviceSession resetSessionConnection
sessionStateText deviceRowFromSession
createDefaultOtaState createDefaultWifiState buildOtaViewState buildWifiViewState
buildWifiStatusText buildWifiStatusTone
compareSemver isValidSemver formatVersionDisplay deviceFirmwareText formatDeviceVersion
butterflySpecimenNo butterflyLightVariant butterflyGlowClass
BUTTERFLY_LIGHT_BY_MODE BUTTERFLY_LIGHT_ALERT BUTTERFLY_LIGHT_DEFAULT
formatUptime looksLikePapillonName syncIdleText
`)

// 纯数值/格式化小工具：被多个模块共用，单独成文件以打断依赖环
put('numeric', `
clampNumber pad
`)

// 由 utils/wifi-cred.js 提供的名字（原始文件顶部那段 require），不随本次拆分搬走
const WIFI_CRED_NAMES = ['WIFI_CRED_MAX_LEN', 'canSubmitWifi', 'stringToUtf8Bytes', 'encodeWifiCredentials', 'chunkWifiCredentials']

// ---------------------------------------------------------------------------
// 解析顶层声明
// ---------------------------------------------------------------------------
const DECL_RE = /^(?:const|let|var)\s+([A-Za-z_$][\w$]*)|^(?:const|let|var)\s*\{|^(?:async\s+)?function\s+([A-Za-z_$][\w$]*)/
const BUILTINS = new Set([
  'Object', 'Array', 'String', 'Number', 'Math', 'Date', 'JSON', 'Promise', 'RegExp',
  'Boolean', 'Error', 'Set', 'Map', 'wx', 'console', 'setTimeout', 'setInterval',
  'clearTimeout', 'clearInterval', 'parseInt', 'parseFloat', 'isNaN', 'NaN', 'Infinity',
  'undefined', 'null', 'true', 'false', 'module', 'require', 'encodeURIComponent'
])
const isComment = l => /^\s*(\/\/|\/\*|\*)/.test(l)

const decls = []
for (let i = 0; i < pageLine - 1; i += 1) {
  const m = DECL_RE.exec(lines[i])
  if (!m) continue
  const src = lines.slice(i, i + 12).join(' ')
  if (/=\s*require\(/.test(lines[i]) || /^const\s*\{/.test(lines[i])) {
    // require 解构语句不搬进新模块，但要记住它占的行，避免被相邻声明的区间吞掉
    let e = i
    while (e < lines.length && !/require\(/.test(lines[e])) e += 1
    decls.push({ skip: true, start: i + 1, codeStart: i + 1, end: e + 1 })
    continue
  }
  const name = m[1] || m[2]
  let start = i
  while (start - 1 >= 0 && isComment(lines[start - 1])) start -= 1
  decls.push({ name, start: start + 1, codeStart: i + 1, end: null })
}
const excluded = new Set()
decls.filter(d => d.skip).forEach(d => { for (let i = d.start; i <= d.end; i += 1) excluded.add(i) })
const real = decls.filter(d => !d.skip)
real.forEach((d, idx) => {
  const next = real[idx + 1]
  let end = (next ? next.start : pageLine) - 1
  while (end > d.codeStart && lines[end - 1].trim() === '') end -= 1
  d.end = end
})

const allNames = new Set(real.map(d => d.name))
const missing = Array.from(allNames).filter(n => !G[n])
const unknownGroup = Object.keys(G).filter(n => !allNames.has(n))
if (missing.length) { console.error('未分组的名字:\n  ' + missing.join('\n  ')); process.exit(1) }
if (unknownGroup.length) { console.error('分组表里写了不存在的名字: ' + unknownGroup.join(', ')); process.exit(1) }

// 引用分析
const IDENT_RE = /\b[A-Za-z_$][\w$]*\b/g
// 剥掉注释再统计引用：否则注释里提到的名字会产生假的依赖边
function stripComments(text) {
  let out = ''
  let q = null
  for (let i = 0; i < text.length; i += 1) {
    const c = text[i]
    const n = text[i + 1]
    if (q) {
      out += c
      if (c === '\\') { out += n || ''; i += 1; continue }
      if (c === q) q = null
      continue
    }
    if (c === '"' || c === "'" || c === '`') { q = c; out += c; continue }
    if (c === '/' && n === '/') { while (i < text.length && text[i] !== '\n') i += 1; out += '\n'; continue }
    if (c === '/' && n === '*') { i += 2; while (i < text.length && !(text[i] === '*' && text[i + 1] === '/')) i += 1; i += 1; continue }
    out += c
  }
  return out
}
function refsOf(raw, exclude) {
  const text = stripComments(raw)
  const out = new Set()
  let m
  while ((m = IDENT_RE.exec(text))) {
    const id = m[0]
    if (allNames.has(id) && !BUILTINS.has(id) && id !== exclude) out.add(id)
    if (WIFI_CRED_NAMES.includes(id)) out.add(id)
  }
  return out
}
// 取某个声明的源码区间，剔除被排除的行（require 解构语句）
function chunkOf(d) {
  const out = []
  for (let i = d.start; i <= d.end; i += 1) if (!excluded.has(i)) out.push(lines[i - 1])
  return out.join('\n')
}
real.forEach(d => { d.refs = refsOf(chunkOf(d), d.name) })

// 每个分组：自身名字集合 / 需要的外部名字
const mods = {}
real.forEach(d => {
  const mod = G[d.name]
  if (!mods[mod]) mods[mod] = { owns: new Set(), need: new Set(), order: [] }
  mods[mod].owns.add(d.name)
  mods[mod].order.push(d)
  d.refs.forEach(r => { if (G[r] !== mod) mods[mod].need.add(r) })
})

// 循环依赖检测（按「模块 -> 它依赖的模块」）
const edges = {}
Object.keys(mods).forEach(m => {
  edges[m] = new Set()
  mods[m].need.forEach(n => {
    if (WIFI_CRED_NAMES.includes(n)) return // 来自 utils/wifi-cred，不参与模块图
    if (G[n] !== m) edges[m].add(G[n])
  })
})
const cycles = []
const state = {}
const stack = []
function dfs(m) {
  state[m] = 1; stack.push(m)
  Array.from(edges[m]).forEach(n => {
    if (state[n] === 1) cycles.push(stack.slice(stack.indexOf(n)).concat(n).join(' -> '))
    else if (!state[n]) dfs(n)
  })
  stack.pop(); state[m] = 2
}
Object.keys(edges).forEach(m => { if (!state[m]) dfs(m) })

console.log('=== 分组结果 ===')
Object.keys(mods).forEach(m => {
  const own = Array.from(mods[m].need)
  console.log(`${m.padEnd(16)} 声明 ${String(mods[m].owns.size).padStart(3)} 个  外部依赖模块: ${Array.from(edges[m]).join(', ') || '（无）'}`)
  if (own.length) console.log(`${''.padEnd(16)}   需要外部名字: ${own.join(', ')}`)
})
if (cycles.length) { console.error('\n发现循环依赖:\n  ' + cycles.join('\n  ')); process.exit(1) }
console.log('\n循环依赖检查：通过')

// Page 主体需要的名字
const pageBody = lines.slice(pageLine - 1).join('\n')
const pageNeed = refsOf(pageBody, null)
const byMod = {}
pageNeed.forEach(n => { const m = G[n]; if (m) { (byMod[m] = byMod[m] || new Set()).add(n) } })

if (process.argv.includes('--check')) {
  console.log('\n=== index.js 需要 re-export 的名字（按模块）===')
  Object.keys(byMod).forEach(m => console.log(`${m}: ${Array.from(byMod[m]).sort().join(' ')}`))
  return
}

// ---------------------------------------------------------------------------
// 写出模块
// ---------------------------------------------------------------------------
const HEADER = '// 本文件由 tools/split-index.js 从 pages/index/index.js 自动拆出，请勿手改内容。\n' +
  '// 需要调整请先改 index.js 后重跑脚本，或直接编辑本文件并从 index.js 摘掉对应片段。\n'

function requireBlock(mod, needed) {
  const wifi = needed.filter(n => WIFI_CRED_NAMES.includes(n))
  const other = needed.filter(n => !WIFI_CRED_NAMES.includes(n))
  const out = []
  if (wifi.length) out.push(`const {\n  ${wifi.join(',\n  ')}\n} = require('./wifi-cred')`)
  Object.keys(mods).forEach(m => {
    const names = other.filter(n => G[n] === m).sort()
    if (!names.length) return
    out.push(`const {\n  ${names.join(',\n  ')}\n} = require('./${m}')`)
  })
  return out.join('\n') + (out.length ? '\n\n' : '')
}

Object.keys(mods).forEach(m => {
  const need = Array.from(mods[m].need)
  const body = mods[m].order
    .map(chunkOf)
    .map(t => t.trim())
    .filter(Boolean)
    .join('\n\n')
  const exports = Array.from(mods[m].owns).sort()
  const content = HEADER + '\n' + requireBlock(m, need) + body + '\n\nmodule.exports = {\n' +
    exports.map(n => `  ${n}`).join(',\n') + '\n}\n'
  fs.writeFileSync(path.join(UTILS, m + '.js'), content)
  console.log('写出', 'miniprogram/utils/' + m + '.js', '(', body.split('\n').length, '行 )')
})

// 重写 index.js 头部
const newHead = [
  '// 模块级常量与纯函数已拆分到 miniprogram/utils/ 下（由 tools/split-index.js 生成）：',
  '//   ble-protocol  协议/UUID/命令表/时序常量',
  '//   color         颜色数学与告警色',
  '//   led-scene     LED 几何、灯效帧计算、行星选项',
  '//   environment   温湿度文案与仪表',
  '//   sun-times     日出日落：缓存、模糊定位、云函数、视图状态',
  '//   device-session 设备会话、OTA / Wi-Fi 视图状态、控件状态',
  ''
]
Object.keys(byMod).sort().forEach(m => {
  const names = Array.from(byMod[m]).sort()
  newHead.push(`const {`)
  newHead.push(`  ${names.join(',\n  ')}`)
  newHead.push(`} = require('../../utils/${m}')`)
})
if (!byMod['device-session']) {
  // 确保 wifi-cred 相关名字仍可用
}
const wifiNeeded = Array.from(pageNeed).filter(n => WIFI_CRED_NAMES.includes(n))
if (wifiNeeded.length) {
  newHead.push(`const {`)
  newHead.push(`  ${wifiNeeded.join(',\n  ')}`)
  newHead.push(`} = require('../../utils/wifi-cred')`)
}
newHead.push('')

const restPage = lines.slice(pageLine - 1).join('\n')
const tail = lines.slice(lines.findIndex(l => /^const MODE_TEXT_BY_COMMAND/.test(l))).join('\n')
const newContent = newHead.join('\n') + '\n' + restPage
fs.writeFileSync(SRC, newContent)
console.log('\n重写 index.js：', newContent.split('\n').length, '行（原', lines.length, '行）')
