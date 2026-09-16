#!/usr/bin/env node
/**
 * 第二阶段：把 pages/index/index.js 里 Page({...}) 的方法按职责拆到 miniprogram/mixins/ 下，
 * index.js 只保留核心（data / 生命周期 / 视图同步 / 日志 / 导航），再用 Object.assign 合回来。
 *
 * 用法：
 *   node tools/split-page.js --check   只检查分组完整性，不写文件
 *   node tools/split-page.js           实际写出
 */
const fs = require('fs')
const path = require('path')

const ROOT = path.resolve(__dirname, '..')
const SRC = path.join(ROOT, 'miniprogram/pages/index/index.js')
const MIXINS = path.join(ROOT, 'miniprogram/mixins')
const lines = fs.readFileSync(SRC, 'utf8').split('\n')

// ---------------------------------------------------------------------------
// 分组表
// ---------------------------------------------------------------------------
const G = {}
const put = (mod, names) => { names.split(/\s+/).filter(Boolean).forEach(n => { G[n] = mod }) }

put('page-ble', `
ensurePrivacyAuthorized closeScanList startScan scanDevices handleDeviceFound connectDevice
finalizeConnectedSession discoverServices discoverCharacteristics enableNotify enableAckNotify
readFirmwareVersion readDeviceInfo handleBleValueChange handleAdapterStateChange
handleConnectionStateChange parseAck parseStatus parseDeviceInfo parseFirmwareVersion
writeCommandToDevice writeCommandToTargets disconnectTargets sendSimpleCommand sendColor
requestStatus clearLightSyncTimer clearLightSyncSoon stateTransitionLog
`)

put('page-ota', `
startOta triggerOta monitorOtaConnection startOtaReconnect startOtaDiscoveryFallback
stopOtaDiscovery resolveOtaReconnect stopOtaReconnect startOtaElapsedTicker
stopOtaElapsedTicker markOtaProgress markOtaSuccess markOtaFailed refreshLatestFromCloud
`)

put('page-wifi', `
fillCurrentWifi writeWifiCredentials writeWifiCredChunks
onWifiSsidInput onWifiPasswordInput onWifiPasswordToggle
`)

put('page-sun', `
syncSunCityName applySunGeo fallbackSunGeo resolveSunGeo retrySunLocate
ensureSunTimesOnConnect fetchSunTimesNow onSunEventTap triggerSunriseEffect triggerSunsetEffect
buildSunTimesFrame canSendClockOnlyFrame flushPendingClockSync syncClockToButterfly
pushSunTimesToButterfly pushSunScheduleToButterfly restoreSunBooking bookTomorrowSun
sendSunEffectCmd startSunTickTimer stopSunTickTimer tickSunWindow recomputeSunView
`)

put('page-light', `
sendSelectedColor updateSelectedColor updatePaletteColor updateColorFromWheelPoint
onColorWheelTouch onColorWheelEnd onBrightnessRingTouch onBrightnessRingEnd
effectFrameFor simulationStateFor buildBoardDots buildButterflyStage refreshSimulation
onTemperatureInput onHumidityInput applyTemperatureCalibration applyHumidityCalibration
resetCalibration
`)

// ---------------------------------------------------------------------------
// 解析 Page 成员
// ---------------------------------------------------------------------------
const pageStart = lines.findIndex(l => /^Page\(\{/.test(l))
const pageEnd = lines.findIndex((l, i) => i > pageStart && /^\}\)/.test(l))
if (pageStart < 0 || pageEnd < 0) throw new Error('找不到 Page({ ... })')
const isComment = l => /^\s*(\/\/|\/\*|\*)/.test(l)

const members = []
for (let i = pageStart + 1; i < pageEnd; i += 1) {
  const m = /^ {2}([A-Za-z_$][\w$]*)\s*[:(]/.exec(lines[i])
  if (!m) continue
  let start = i
  while (start - 1 > pageStart && isComment(lines[start - 1])) start -= 1
  members.push({ name: m[1], start: start + 1, end: null })
}
members.forEach((d, i) => {
  const next = members[i + 1]
  let end = (next ? next.start : pageEnd + 1) - 1
  while (end > d.start && lines[end - 1].trim() === '') end -= 1
  d.end = end
})

const allNames = new Set(members.map(m => m.name))
const missing = Array.from(allNames).filter(n => !G[n])
const ghost = Object.keys(G).filter(n => !allNames.has(n))
if (missing.length) { console.error('未分组的 Page 成员（会留在 index.js）:\n  ' + missing.join('\n  ')) }
if (ghost.length) { console.error('分组表里写了不存在的成员: ' + ghost.join(', ')); process.exit(1) }

// 顶部已 require 进来的名字 -> 来源模块
const header = lines.slice(0, pageStart).join('\n')
// 用无原型对象，避免 importMap['toString'] 命中 Object.prototype 上的原生属性
const importMap = Object.create(null)
const hasImport = n => Object.prototype.hasOwnProperty.call(importMap, n)
{
  const re = /const\s*\{([^}]+)\}\s*=\s*require\('([^']+)'\)/g
  let m
  while ((m = re.exec(header))) m[1].split(',').forEach(n => { importMap[n.trim()] = m[2] })
}

const stats = {}
members.forEach(d => { const g = G[d.name] || 'core'; stats[g] = stats[g] || { n: 0, lines: 0 }; stats[g].n += 1; stats[g].lines += d.end - d.start + 1 })
console.log('=== 第二阶段分组 ===')
Object.keys(stats).sort().forEach(g => console.log(`${g.padEnd(14)} 成员 ${String(stats[g].n).padStart(3)} 个 / ${String(stats[g].lines).padStart(4)} 行`))
console.log('未分组（留在 index.js）:', missing.length)
if (process.argv.includes('--check')) return

// ---------------------------------------------------------------------------
// 写出 mixin
// ---------------------------------------------------------------------------
if (!fs.existsSync(MIXINS)) fs.mkdirSync(MIXINS, { recursive: true })

const HEAD = '// 由 tools/split-page.js 从 pages/index/index.js 拆出。方法体内的 this 指向 Page 实例。\n'

function chunkOf(d) {
  let text = lines.slice(d.start - 1, d.end).join('\n')
  // 去掉对象字面量成员末尾的逗号
  text = text.replace(/,\s*$/, '')
  return text
}

const mods = Object.keys(stats).filter(g => g !== 'core')
const IDENT = /\b[A-Za-z_$][\w$]*\b/g
mods.forEach(g => {
  const own = members.filter(d => G[d.name] === g)
  const used = new Set()
  own.forEach(d => {
    let m
    const text = chunkOf(d)
    while ((m = IDENT.exec(text))) if (hasImport(m[0])) used.add(m[0])
  })
  const bySrc = {}
  used.forEach(n => { const s = importMap[n]; (bySrc[s] = bySrc[s] || []).push(n) })
  const reqs = Object.keys(bySrc).sort().map(s => {
    // 来源路径是相对 pages/index/ 的，mixin 在 miniprogram/mixins/ 下，要少一层
    const p = s.replace('../../utils/', '../utils/')
    return `const {\n  ${bySrc[s].sort().join(',\n  ')}\n} = require('${p}')`
  })
  // 每个成员块末尾的逗号先抹掉，再统一补回（最后一块不补）
  const parts = own.map(chunkOf)
  const body = parts.map((t, i) => {
    const s = t.replace(/,\s*$/, '')
    return i < parts.length - 1 ? s + ',' : s
  }).join('\n\n')
  const content = HEAD + '\n' + (reqs.length ? reqs.join('\n') + '\n\n' : '') +
    'module.exports = {\n' + body.split('\n').map(l => (l.trim() ? l : '')).join('\n') + '\n}\n'
  fs.writeFileSync(path.join(MIXINS, g + '.js'), content)
  console.log('写出 miniprogram/mixins/' + g + '.js (' + content.split('\n').length + ' 行)')
})

// ---------------------------------------------------------------------------
// 重写 index.js
// ---------------------------------------------------------------------------
const core = members.filter(d => !G[d.name])
const mixinNames = mods.map(g => ({ varName: g.replace(/^page-/, '') + 'Mixin', file: g }))
const coreBody = core.map(chunkOf).join(',\n')

// 保留原有头部（data 初始化与核心方法仍要用 utils 里的常量），只在 Page 之前追加 mixin 引入
const headLines = lines.slice(0, pageStart)
while (headLines.length && headLines[headLines.length - 1].trim() === '') headLines.pop()
const head = []
head.push('// Page 的方法按职责拆分到 miniprogram/mixins/（由 tools/split-page.js 生成）：')
head.push('//   page-ble   扫描 / 连接 / 发现 / 读写 / 状态包解析')
head.push('//   page-ota   OTA 全流程与重连兜底')
head.push('//   page-wifi  Wi-Fi 凭据下发')
head.push('//   page-sun   日出日落：定位、云函数、时钟同步、预约')
head.push('//   page-light 颜色 / 亮度 / 灯效模拟 / 校准')
head.push('// 本文件保留 data、生命周期与跨模块的视图同步。')
head.push('')
mixinNames.forEach(m => head.push(`const ${m.varName} = require('../../mixins/${m.file}')`))
head.push('')

const newContent = headLines.join('\n') + '\n' + head.join('\n') + '\nPage(Object.assign({\n' + coreBody + '\n}, ' +
  mixinNames.map(m => m.varName).join(', ') + '))\n' +
  lines.slice(pageEnd + 1).join('\n')
fs.writeFileSync(SRC, newContent)
console.log('\n重写 index.js：' + newContent.split('\n').length + ' 行')
