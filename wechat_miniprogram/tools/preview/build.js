#!/usr/bin/env node
/**
 * 逐章渲染预览工作台（换皮前后比对用）。
 *
 * 用法：
 *   node tools/preview/build.js <section-id> <state> <out-prefix>
 *     section-id   index.wxml 里的章节 id：papillon / butterfly / experience /
 *                  cosmos / environment / light / nature / device / maintenance
 *     state        default（页面真实默认 data）| connected（默认 + 已连接态覆盖）
 *     out-prefix   输出前缀，产物为 <prefix>.html 与 <prefix>.png
 *
 * 三条纪律：
 *   1. 样式一律由 build_preview.py 从真实 .wxss 抽取（rpx→px，容器 750px ⇒ 1rpx=1px），
 *      本脚本**不碰任何样式数值**。
 *   2. 状态取自页面**自身**的 data 默认值（真跑一次 index.js 读回），不手编。
 *   3. WXML 只做一处机械替换：解析器搞不定的 4 个三元表达式换成对应字面量
 *      （见 TERNARY），替换发生在 /tmp 的副本上，**源文件不动**。
 */
const fs = require('fs')
const path = require('path')
const { execFileSync, spawnSync } = require('child_process')

const ROOT = path.resolve(__dirname, '../..')
const PAGE_DIR = path.join(ROOT, 'miniprogram/pages/index')
const SKILL = '/Users/huhonglin/.workbuddy/skills/wx-page-render-verify/scripts/build_preview.py'
const PY = '/Users/huhonglin/.workbuddy/binaries/python/versions/3.13.12/bin/python3'
const CHROME = '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome'

const tokensArg = process.argv.find(a => a.startsWith('--tokens='))
const TOKEN_OVERRIDE = tokensArg ? JSON.parse(fs.readFileSync(tokensArg.split('=')[1], 'utf8')) : null

const [sectionId, stateName, outPrefix] = process.argv.slice(2).filter(a => !a.startsWith('--tokens='))
if (!sectionId || !stateName || !outPrefix) {
  console.error('用法: node tools/preview/build.js <section-id> <state> <out-prefix>')
  process.exit(1)
}

// ---------------------------------------------------------------------------
// 1. 取页面真实 data 默认值
// ---------------------------------------------------------------------------
function dumpPageData() {
  const store = {}
  global.wx = new Proxy({
    getStorageSync: k => store[k], setStorageSync: (k, v) => { store[k] = v },
    getSystemInfoSync: () => ({ SDKVersion: '3.0.0' }),
    getSetting: o => o && o.success && o.success({ authSetting: {} })
  }, { get: (t, p) => (p in t ? t[p] : () => {}) })
  let cap = null
  global.Page = o => { cap = o }
  global.getApp = () => ({ globalData: {} })
  Object.keys(require.cache).forEach(k => { if (k.includes('/miniprogram/')) delete require.cache[k] })
  require(path.join(PAGE_DIR, 'index.js'))
  return JSON.parse(JSON.stringify(cap.data))
}

function deepMerge(base, over) {
  const out = Array.isArray(base) ? base.slice() : Object.assign({}, base)
  Object.keys(over || {}).forEach(k => {
    const v = over[k]
    if (v && typeof v === 'object' && !Array.isArray(v) && base[k] && typeof base[k] === 'object') {
      out[k] = deepMerge(base[k], v)
    } else out[k] = v
  })
  return out
}

// ---------------------------------------------------------------------------
// 2. 已连接态覆盖值
//    只覆盖 WXML 里真正参与条件渲染（wx:if / wx:elif / 三元）或承载颜色的字段。
//    依据 = index.wxml 的 25 个条件表达式 + 各 status/flags 形状，逐条对应。
//    ⚠️ 这是**预览用**状态，不代表真机某个具体时刻，只求把各分支都渲染出来。
// ---------------------------------------------------------------------------
const CONNECTED = {
  connected: true, ready: true, canControl: true,
  connectedDeviceCount: 1, readyDeviceCount: 1,
  deviceId: 'PV-DEVICE-01', activeDeviceId: 'PV-DEVICE-01',
  serviceId: '9f7d0001-3d5a-4f6b-9f8d-8b6f3a2c0001',
  statusCharacteristicId: '9f7d0002-3d5a-4f6b-9f8d-8b6f3a2c0001',
  commandCharacteristicId: '9f7d0003-3d5a-4f6b-9f8d-8b6f3a2c0001',
  commandWriteType: 'write', commandSupportsWrite: true, commandSupportsNoResponse: true,
  commandPropertiesText: 'write | notify',
  devices: [{ deviceId: 'PV-DEVICE-01', name: 'PAPILLON', rssi: -58, stateText: '就绪' }],
  deviceRecord: {
    name: 'PAPILLON', deviceId: 'PV-DEVICE-01', stateText: '已连接', rssi: -58,
    rssiText: '-58 dBm', firmware: '1.2.0 (117)', cloudFirmware: '1.2.1', sensor: '正常'
  },
  status: {
    version: 4, mode: 20, modeText: '海洋水母', brightness: 200, ledA: 186, ledB: 174,
    ledAText: '186', ledBText: '174',
    temperature: 24.6, humidity: 52,
    temperatureText: '24.6°C', humidityText: '52%',
    temperatureStateText: '舒适', humidityStateText: '舒适',
    temperatureStateTone: 'comfort', humidityStateTone: 'comfort',
    temperatureReading: '24.6', humidityReading: '52',
    temperatureStateTier: 'Comfort', humidityStateTier: 'Comfort',
    temperatureGaugeStyle: 'width: 55%;', temperatureGaugeMarkerStyle: 'left: 55%;',
    humidityGaugeStyle: 'width: 52%;', humidityGaugeMarkerStyle: 'left: 52%;',
    environmentStateText: '舒适', boardLightText: '正常',
    blueLed1Text: '亮', blueLed2Text: '灭', alertStageText: '原灯效',
    flags: 15, filterReady: true, deviceVersion: '1.2.0 (117)', wifiStatusText: '已保存'
  },
  flags: {
    sensorAvailable: true, sensorReadOk: true, bleConnected: true, notifyEnabled: true,
    filterReady: true, temperatureWarning: false, humidityWarning: false,
    temperatureAlertActive: false, humidityAlertActive: false, envAlertFastFlash: false,
    nightAsleep: false, wifiCredReceived: true, wifiConnected: true, wifiCredSaved: true,
    wifiError: false, wifiReady: true
  },
  butterflyStage: {
    presence: 'LIVE', visualState: 'SETTLED', specimenNo: 'A3F2-91',
    glowClass: 'glow-moss', lightBase: '0.78'
  },
  actualTemperature: '24.6', actualHumidity: '52',
  temperatureOffset: 0.5, humidityOffset: -1,
  temperatureOffsetText: '+0.50 °C', humidityOffsetText: '-1.00 %',
  offsetSyncText: '已与设备同步',
  lightSyncState: 'done', lightSyncText: '已下发',
  ota: {
    capable: true, unsupported: false, busy: false, state: 'idle', headLive: true,
    canExpand: true, directUpgrade: true, canSubmit: true,
    latestVersion: '1.2.1', forceUpdate: false, releaseNotes: '修复配网偶发失败',
    deviceVersion: '1.2.0 (117)', outdated: true, progressPercent: 42,
    progressTitle: '准备升级', progressFillClass: '', detail: '升级时会临时连接 Wi-Fi',
    headVersionText: '1.2.0 (117)', headLatestText: '最新 1.2.1'
  },
  wifi: {
    ssid: 'PapillonLumi', password: 'papillon-lumi-2026', passwordVisible: false,
    statusText: '凭据已保存', statusTone: 'ok', canSubmit: true, credReady: true,
    busy: false, errorText: '', deliverText: '已下发 1 片'
  },
  wifiConfigExpanded: true, otaExpanded: true, deviceRecordExpanded: true, engineeringExpanded: true,
  sun: {
    fetching: false, fetched: true, errorText: '', sunriseText: '05:42', sunsetText: '18:07',
    sunriseIso: '2026-09-16T05:42:00+08:00', sunsetIso: '2026-09-16T18:07:00+08:00',
    sunDateKey: '2026-09-16', locateHintText: '', geoReady: true,
    dayLengthText: '12 小时 25 分', dayLengthSeconds: 44700,
    windowLabel: '距日落 42 分钟', windowKey: 'sunset',
    inSunriseWindow: false, inSunsetWindow: true,
    minutesToSunrise: 612, minutesToSunset: 42, cloudAvailable: true,
    lastFetchedAt: 1758000000000, isManual: false, booking: false,
    bookedOnKey: '2026-09-16', bookedDateKey: '2026-09-17', bookedToday: true,
    tomorrowSunriseIso: '2026-09-17T05:43:00+08:00', tomorrowSunsetIso: '2026-09-17T18:06:00+08:00',
    bookHintText: '明日日出 05:43 已预约'
  },
  logs: [
    { id: 'l1', time: '18:06:12', text: '已连接 PAPILLON', tone: 'ok' },
    { id: 'l2', time: '18:06:14', service: '', text: 'MTU 已协商到 247', tone: 'info' },
    { id: 'l3', time: '18:06:15', text: '状态包 v4 · 海洋水母', tone: 'info' },
    { id: 'l4', time: '18:06:40', text: '温湿度就绪 24.6°C / 52%', tone: 'ok' },
    { id: 'l5', time: '18:07:02', text: '日落窗口内 · 已下发日落灯效', tone: 'ok' }
  ],
  scanListVisible: false, scanning: false, busy: false,
  scanButtonText: '扫描 PAPILLON'
}

// ---------------------------------------------------------------------------
// 3. 三元表达式机械替换（源文件不动，只改 /tmp 副本）
// ---------------------------------------------------------------------------
const TERNARY = [
  ["connectedDeviceCount > 0 ? 'butterfly-on' : ''", { default: '', connected: 'butterfly-on' }],
  ["connectedDeviceCount > 0 ? '/assets/butterfly-color.png' : '/assets/butterfly-silver.png'",
    { default: '/assets/butterfly-silver.png', connected: '/assets/butterfly-color.png' }],
  ["scanning ? '正在搜索附近的 PAPILLON…' : '未发现设备，请确认电子蝴蝶已通电'",
    { default: '未发现设备，请确认电子蝴蝶已通电', connected: '未发现设备，请确认电子蝴蝶已通电' }],
  ["scanning ? '正在寻找' : '发现'", { default: '发现', connected: '发现' }],
  // 折叠箭头：解析器不认带下划线的变量做三元条件，换成字面量（只是字形，不影响配色）
  ["wifiConfigExpanded ? '↑' : '↓'", { default: '↓', connected: '↑' }],
  ["deviceRecordExpanded ? '↑' : '↓'", { default: '↓', connected: '↑' }],
  ["engineeringExpanded ? '↑' : '↓'", { default: '↓', connected: '↑' }],
  ["otaExpanded ? '↑' : '↓'", { default: '↓', connected: '↑' }],
  ["flags.sensorReadOk ? 'OK' : '—'", { default: '—', connected: 'OK' }],
  ["flags.sensorAvailable ? '就绪' : '—'", { default: '—', connected: '就绪' }],
  ["sun.bookEnabled ? '' : ' sun-book-pill-locked'", { default: '', connected: '' }],
  ["sun.bookedToday ? ' sun-book-pill-done' : ''", { default: '', connected: '' }]
]

// ---------------------------------------------------------------------------
// 执行
// ---------------------------------------------------------------------------
const work = path.join('/tmp', `pv_page_${sectionId}_${stateName}`)
fs.rmSync(work, { recursive: true, force: true })
fs.mkdirSync(work, { recursive: true })

let wxml = fs.readFileSync(path.join(PAGE_DIR, 'index.wxml'), 'utf8')
let patched = 0
TERNARY.forEach(([expr, vals]) => {
  const needle = '{{' + expr + '}}'
  while (wxml.includes(needle)) { wxml = wxml.replace(needle, vals[stateName] ?? ''); patched += 1 }
})
// 副本目录里放 index.wxml + index.wxss（wxss 每次从真实源拷，保证换皮后重跑就是新版）
// sectionId=whole 时整页渲染：给副本外面包一层 id="whole"（生成器只认 id 切片）
fs.writeFileSync(path.join(work, 'index.wxml'),
  sectionId === 'whole' ? '<view id="whole">\n' + wxml + '\n</view>' : wxml)
fs.copyFileSync(path.join(PAGE_DIR, 'index.wxss'), path.join(work, 'index.wxss'))
fs.copyFileSync(path.join(PAGE_DIR, 'index.json'), path.join(work, 'index.json'))

const values = stateName === 'connected'
  ? deepMerge(dumpPageData(), CONNECTED)
  : dumpPageData()
const valuesPath = path.join(work, 'values.json')
fs.writeFileSync(valuesPath, JSON.stringify(values))

const variantsPath = path.join(work, 'variants.json')
fs.writeFileSync(variantsPath, JSON.stringify([{ tag: stateName, name: sectionId, note: '' }]))

// ⚠️ Chrome 无头进程读不到 ~/Documents（系统权限），HTML 与截图都放 /tmp 做，最后拷回项目
const tmpBase = path.join('/tmp', `pv_${sectionId}_${stateName}`)
const htmlPath = tmpBase + '.html'
const py = spawnSync(PY, [SKILL,
  '--page', work,
  '--app-wxss', path.join(ROOT, 'miniprogram/app.wxss'),
  '--assets', path.join(ROOT, 'miniprogram/assets'),
  '--out', htmlPath,
  '--wxml-section', sectionId,
  '--variants', variantsPath,
  '--values', valuesPath,
  '--title', `${sectionId} · ${stateName}`
], { encoding: 'utf8' })
process.stdout.write(py.stdout || '')
if (py.status !== 0) { process.stderr.write(py.stderr || ''); process.exit(py.status || 1) }
console.log(`  三元替换 ${patched} 处（仅 /tmp 副本）`)

// ---- 令牌注入 --------------------------------------------------------------
// ⚠️ 生成器**不会**把 app.wxss 里那段 `page{ --color-*: … }` 映射成 :root（实测只映射了第一个
// page 块），于是换皮后 index.wxss 里的 200 处 var() 会**静默失效** —— 表现是元素"颜色凭空变浅"，
// 不报任何错。这里自己从 app.wxss 抽全部令牌定义并注入，保证预览与真机同源。
{
  const appWxss = fs.readFileSync(path.join(ROOT, 'miniprogram/app.wxss'), 'utf8')
  const toks = {}
  const re = /(--[\w-]+)\s*:\s*([^;}]+)/g
  let m
  while ((m = re.exec(appWxss))) toks[m[1]] = m[2].trim()
  const merged = Object.assign({}, toks, TOKEN_OVERRIDE || {})
  const css = ':root{' + Object.entries(merged).map(([k, v]) => `${k}:${v};`).join('') + '}'
  let html = fs.readFileSync(htmlPath, 'utf8')
  if (!html.includes('</head>')) { console.error('  ✗ 找不到 </head>，无法注入令牌'); process.exit(1) }
  html = html.replace('</head>', `<style>${css}</style>\n</head>`)
  fs.writeFileSync(htmlPath, html)
  console.log(`  令牌注入 ${Object.keys(toks).length} 项` +
    (TOKEN_OVERRIDE ? `，覆盖 ${Object.keys(TOKEN_OVERRIDE).length} 项` : ''))
}

// 自检：确认注入后 index.wxss 用到的每个 var() 都有定义
{
  const html = fs.readFileSync(htmlPath, 'utf8')
  const used = new Set([...html.matchAll(/var\((--[\w-]+)/g)].map(m => m[1]))
  const defined = new Set([...html.matchAll(/(--[\w-]+)\s*:/g)].map(m => m[1]))
  const missing = [...used].filter(v => !defined.has(v))
  if (missing.length) { console.error('  ✗ 未定义的 CSS 变量: ' + missing.join(', ')); process.exit(1) }
  console.log(`  ✓ 令牌自检通过（用到 ${used.size} 个，全部有定义）`)
}

// 截图
const pngPath = tmpBase + '.png'
fs.rmSync(pngPath, { force: true })
const chrome = spawnSync('bash', ['-c',
  `("${CHROME}" --headless=new --disable-gpu --no-first-run --no-default-browser-check ` +
  `--hide-scrollbars --allow-file-access-from-files --user-data-dir=/tmp/chrome_pv_${sectionId}_${stateName} ` +
  `--virtual-time-budget=3000 --window-size=1240,3000 --screenshot=${pngPath} ` +
  `"file://${htmlPath}" >/dev/null 2>&1 &) ; sleep 9; pkill -9 -f "user-data-dir=/tmp/chrome_pv_${sectionId}_${stateName}" 2>/dev/null; true`
], { encoding: 'utf8' })
if (!fs.existsSync(pngPath)) { console.error('  ✗ 截图失败'); process.exit(1) }
fs.mkdirSync(path.dirname(outPrefix), { recursive: true })
fs.copyFileSync(htmlPath, outPrefix + '.html')
fs.copyFileSync(pngPath, outPrefix + '.png')
console.log(`  ✓ ${outPrefix}.png  (${(fs.statSync(outPrefix + '.png').size / 1024).toFixed(0)} KB)`)
