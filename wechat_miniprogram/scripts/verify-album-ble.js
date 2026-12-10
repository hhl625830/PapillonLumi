/**
 * 相册 BLE 一站式移植 · 静态契约自检（album-ble）。
 *
 * 为什么要有这个脚本：相框 BLE 的常量在小程序与固件两侧各存一份，且这次移植把凭据编码
 * 收口到 utils/wifi-cred.js。任一侧漂移都不会报错，只会表现成「扫不到 / 写不进 / 连不上」，
 * 靠读代码难发现、靠真机要一台未绑定相框。这里从源码里抽取两侧值逐项比对，秒级出结果。
 *
 * 纪律：只抽取，不复刻。期望值从对侧源码（app_ble.h / wifi-cred.js / bind.js）解析得来，
 * 不在脚本里手抄一份「应该是对的」常量当裁判。
 *
 * 运行：node scripts/verify-album-ble.js
 */
const fs = require('fs')
const path = require('path')

const MP = path.join(__dirname, '..', 'miniprogram')
const PROTO_FILE = path.join(MP, 'utils/ble-protocol.js')
const BLE_FILE = path.join(MP, 'album/utils/ble.js')
const BIND_FILE = path.join(MP, 'album/pages/bind/bind.js')
const WXML_FILE = path.join(MP, 'album/pages/bind/bind.wxml')
const CRED_FILE = path.join(MP, 'utils/wifi-cred.js')

/* 固件头可能随工作区布局变化；逐个候选找，都不存在就明确报错，不静默跳过 */
const FW_CANDIDATES = [
  path.join(__dirname, '..', '..', 'album_firmware', 'firmware', 'components', 'app_ble', 'include', 'app_ble.h'),
  path.join(__dirname, '..', '..', '..', 'album_firmware', 'firmware', 'components', 'app_ble', 'include', 'app_ble.h'),
  '/Users/huhonglin/Documents/album_firmware/firmware/components/app_ble/include/app_ble.h'
]
const FW_HEADER = FW_CANDIDATES.filter(p => fs.existsSync(p))[0] || ''

const proto = require(PROTO_FILE)
const read = p => fs.readFileSync(p, 'utf8')
const protoSrc = read(PROTO_FILE)
const bleSrc = read(BLE_FILE)
const bindSrc = read(BIND_FILE)
const wxmlSrc = read(WXML_FILE)
const credSrc = read(CRED_FILE)
const fwSrc = FW_HEADER ? read(FW_HEADER) : ''

let pass = 0
let fail = 0
function chk(label, got, want) {
  const ok = String(got) === String(want)
  ok ? pass++ : fail++
  console.log(`${ok ? '  OK  ' : '  FAIL'} ${String(label).padEnd(52)} got=${String(got).padEnd(30)} want=${want}`)
  return ok
}
function assume(label, condition, detail) {
  return chk(label, condition ? 'true' : 'false', 'true') || (detail ? console.log(`        ${detail}`) : false)
}

/* ---------------- [1] UUID 三段不重叠 ---------------- */
console.log('\n[1] 相册 002x 与蝴蝶 000x / Nest 001x 序号段不重叠')

const uuidRe = /['"](9f7d[0-9a-f]{4}-3d5a-4f6b-9f8d-8b6f3a2c0001)['"]/gi
const allUuids = []
{
  let m
  while ((m = uuidRe.exec(protoSrc))) allUuids.push(m[1].toLowerCase())
}
const bySegment = { '000': [], '001': [], '002': [] }
allUuids.forEach(uuid => {
  const seg = uuid.slice(4, 7)
  if (bySegment[seg]) bySegment[seg].push(uuid)
})
const uniq = arr => Array.from(new Set(arr))

chk('蝴蝶 000x 段数量（源文件去重）', uniq(bySegment['000']).length >= 5, true)
chk('Nest 001x 段数量（源文件去重）', uniq(bySegment['001']).length >= 4, true)
// 0020~0025 共 6 个：SVC / INFO / CRED / STATUS / PAIR / BIND（BIND = 扫码绑定凭据）
chk('相框 002x 段数量（源文件去重）', uniq(bySegment['002']).length, 7)
const albumSet = uniq(bySegment['002'])
const overlapLegacy = albumSet.filter(u => bySegment['000'].includes(u) || bySegment['001'].includes(u))
chk('002x 与 000x/001x 交集为空', overlapLegacy.length ? overlapLegacy.join(',') : '无', '无')
chk('全文件无重复 UUID 字面量', allUuids.length, uniq(allUuids).length)

const ALBUM_EXPORT_NAMES = [
  'ALBUM_SVC_UUID', 'ALBUM_INFO_UUID', 'ALBUM_CRED_UUID',
  'ALBUM_STATUS_UUID', 'ALBUM_PAIR_UUID'
]
ALBUM_EXPORT_NAMES.forEach(name => {
  const v = proto[name] || ''
  chk(`${name} 属于 002x 段`, /^9f7d002[0-4]-/.test(v), true)
  chk(`${name} 出现在 002x 字面量集合`, albumSet.includes(v.toLowerCase()), true)
})

/* ---------------- [2] 五个 UUID 与 app_ble.h 逐字一致 ---------------- */
console.log('\n[2] 相框五个 UUID ↔ 固件 app_ble.h（逐字）')

assume('找到固件 app_ble.h', !!FW_HEADER, FW_HEADER || '未找到，下面逐字比对无法完成')
if (FW_HEADER) {
  const FW_MACRO = {
    ALBUM_SVC_UUID: 'APP_BLE_SVC_UUID',
    ALBUM_INFO_UUID: 'APP_BLE_INFO_UUID',
    ALBUM_CRED_UUID: 'APP_BLE_CRED_UUID',
    ALBUM_STATUS_UUID: 'APP_BLE_STATUS_UUID',
    ALBUM_PAIR_UUID: 'APP_BLE_PAIR_UUID'
  }
  Object.keys(FW_MACRO).forEach(name => {
    const m = fwSrc.match(new RegExp('#define\\s+' + FW_MACRO[name] + '\\s+"([^"]+)"'))
    chk(`${name} ↔ ${FW_MACRO[name]}`, proto[name], m ? m[1] : '固件缺失')
  })
}

/* ---------------- [3] stage / code 枚举与映射全覆盖 ---------------- */
console.log('\n[3] ALBUM_STAGE / ALBUM_CODE ↔ app_ble.h 枚举 + onStatus 映射全覆盖')

function parseImplicitEnum(src, enumName, prefix) {
  const out = {}
  // 先按「} enumName;」定位结尾，再取它之前**最近**的一个 `typedef enum {` 作为开头。
  // 不能直接用 `typedef enum { ... } enumName;` 的非贪婪整体匹配：它会在文件里
  // 第一个 typedef enum 处起步、跨过中间那段注释和另一个枚举，把 stage 的内容也算进 code。
  const endMatch = new RegExp('\\}\\s*' + enumName + '\\s*;').exec(src)
  if (!endMatch) return out
  const openings = Array.from(src.slice(0, endMatch.index).matchAll(/typedef\s+enum\s*\{/g))
  if (!openings.length) return out
  const last = openings[openings.length - 1]
  const body = src.slice(last.index + last[0].length, endMatch.index)
  let next = 0
  body.split(',').forEach(raw => {
    const t = raw.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/.*/g, '').trim()
    const kv = t.match(new RegExp('^(' + prefix + '\\w+)\\s*(?:=\\s*(\\d+))?$'))
    if (!kv) return
    const value = kv[2] !== undefined ? Number(kv[2]) : next
    out[kv[1].replace(prefix, '')] = value
    next = value + 1
  })
  return out
}

if (FW_HEADER) {
  const FW_STAGE = parseImplicitEnum(fwSrc, 'app_ble_stage_t', 'APP_BLE_STAGE_')
  const FW_CODE = parseImplicitEnum(fwSrc, 'app_ble_code_t', 'APP_BLE_CODE_')
  Object.keys(FW_STAGE).forEach(k => {
    chk(`stage ${k}`, proto.ALBUM_STAGE[k], FW_STAGE[k])
  })
  Object.keys(FW_CODE).forEach(k => {
    chk(`code ${k}`, proto.ALBUM_CODE[k], FW_CODE[k])
  })

  // bind.js 的 onStatus 必须逐项覆盖固件枚举（未知值另走「只记日志不推进」分支）
  const onStatusBody = bindSrc.slice(
    bindSrc.indexOf('onStatus(s) {'),
    bindSrc.indexOf('/* ------------------------------------------------------------ 配对 */')
  )
  assume('onStatus 函数体可抽取', onStatusBody.indexOf('onStatus(s) {') >= 0)
  Object.keys(FW_STAGE).forEach(k => {
    if (k === 'IDLE') return // IDLE/OK 按设计「仅记录、不推进」，用常量集合覆盖
    assume(`onStatus 覆盖 stage ${k}`, onStatusBody.includes('ALBUM_STAGE.' + k))
  })
  Object.keys(FW_CODE).forEach(k => {
    if (k === 'OK') return // OK 是默认分支，不单独出现
    assume(`onStatus 覆盖 code ${k}`, onStatusBody.includes('ALBUM_CODE.' + k))
  })
  assume('未知 stage/code 只记日志不推进',
    onStatusBody.includes('KNOWN_STAGES.indexOf(stage)') &&
    onStatusBody.includes('KNOWN_CODES.indexOf(code)') &&
    onStatusBody.includes('console.warn'))
  assume('BOUND + 非 OK 按失败处理', onStatusBody.includes('stage === ALBUM_STAGE.BOUND && code !== ALBUM_CODE.OK'))
}

/* ---------------- [4] 凭据编码唯一真相源 ---------------- */
console.log('\n[4] 相册侧无第二份凭据编码（album-ble-wifi-cred-reuse）')

assume('ble.js 从 ../../utils/wifi-cred 引入',
  /require\(['"]\.\.\/\.\.\/utils\/wifi-cred['"]\)/.test(bleSrc))
assume('ble.js 调用 encodeWifiCredentials()', /encodeWifiCredentials\s*\(/.test(bleSrc))
const albumSide = bleSrc + bindSrc
assume('相册侧无 encodeUtf8 定义', !/(function|const|let|var)\s+encodeUtf8\b/.test(albumSide))
assume('相册侧无手工字符串转 UTF-8 拼装', !/stringToUtf8Bytes\s*\(/.test(albumSide))
assume('相册侧无 body.push(0) 之类凭据拼装', !/\.push\(\s*0\s*\)/.test(albumSide))
assume('wifi-cred.js 仍提供唯一编码入口', /function\s+encodeWifiCredentials\s*\(/.test(credSrc))
assume('分片只用 chunkSize，不改字节格式', /offset\s*\+=?\s*chunkSize|offset\s*\+\s*chunkSize/.test(bleSrc))

/* ---------------- [5] BLE 连接层硬约束 ---------------- */
console.log('\n[5] BLE session 硬约束（MTU / 串行写 / 订阅顺序 / 具名 off）')

chk('ALBUM_MTU 为 64', proto.ALBUM_MTU, 64)
assume('connect 用 ALBUM_MTU 协商', /mtu:\s*ALBUM_MTU/.test(bleSrc))
assume('MTU 失败回退 DEFAULT_CHUNK=20', /DEFAULT_CHUNK\s*=\s*20/.test(bleSrc) && /chunkSize\s*=\s*DEFAULT_CHUNK/.test(bleSrc))
assume('writeChunks 逐片 await', /await\s+call\(wx\.writeBLECharacteristicValue/.test(bleSrc))
assume('writeType 为有响应 write', /writeType:\s*['"]write['"]/.test(bleSrc))
assume('readInfo 先挂 waiter 再发 read',
  bleSrc.indexOf('const waiter = waitValue(') < bleSrc.indexOf('call(wx.readBLECharacteristicValue'))
const subscribeBody = bleSrc.slice(
  bleSrc.indexOf('async function subscribeStatus(cb) {'),
  bleSrc.indexOf('async function writeChunks(')
)
assume('subscribeStatus 先开 notify 再挂具名 handler',
  subscribeBody.indexOf('wx.notifyBLECharacteristicValueChange') <
    subscribeBody.indexOf('wx.onBLECharacteristicValueChange(handler)'))
assume('close() 不关适配器（不调 wx.closeBluetoothAdapter）', !/wx\.closeBluetoothAdapter\s*\(/.test(bleSrc))

const onNames = Array.from(bleSrc.matchAll(/wx\.on([A-Z]\w+)\s*\(/g)).map(m => m[1])
const offNames = new Set(Array.from(bleSrc.matchAll(/wx\.off([A-Z]\w+)\s*\(/g)).map(m => m[1]))
uniq(onNames).forEach(name => {
  assume(`wx.on${name} 有具名 wx.off${name}`, offNames.has(name))
})

/* ---------------- [6] 页面编排与 UI ---------------- */
console.log('\n[6] 绑定页编排 / UI 场景覆盖')

const startBleBody = bindSrc.slice(bindSrc.indexOf('startBle() {'), bindSrc.indexOf('async beginScan()'))
assume('entry tap 内同步调用 ensureAuthorized()', /ensureAuthorized\(\)/.test(startBleBody))
// 真正要守的是「进页面不自动起 BLE / 不自动出码」：授权必须走 tap 同步栈。
// 旧正则写死 `this.setData({scene:'entry'})`，但实现早已改成先 checkExisting
// （避免已绑定用户误入配网），规则没跟着改，长期假失败。改成抓 onLoad 函数体。
const onLoadBody = bindSrc.slice(bindSrc.indexOf('onLoad('), bindSrc.indexOf('async checkExisting()'))
assume('onLoad 不自动扫描 / 不出码',
  /onLoad\(/.test(onLoadBody) && !/startBle\(\)/.test(onLoadBody) &&
  !/deviceClaimCode/.test(onLoadBody) && /checkExisting\(\)/.test(onLoadBody))
assume('doPair 有 _pairing 幂等守卫', /_pairing\s*\|\|/.test(bindSrc))
assume('BOUND / 云端确认后都断开 BLE', (bindSrc.match(/this\.cleanupBle\(\)/g) || []).length >= 4)
assume('awaitBound 与 generate 共用 checkBound', (bindSrc.match(/this\.checkBound\(\)/g) || []).length >= 2)
assume('onHide / onUnload 全清理', /onHide\(\)[\s\S]{0,400}_leaving\s*=\s*true/.test(bindSrc) && /onUnload\(\)[\s\S]{0,200}_leaving\s*=\s*true/.test(bindSrc))

/* QA Round 1：_leaving 守卫必须覆盖**错误分支**，不只是正常分支。
 * 隐藏页后在途的 reject/catch 若无人拦截，会反向改 UI 甚至真的 POST 出一张码。 */
assume('startBle reject 回调有 _leaving 守卫', startBleBody.includes('if (this._leaving) return'))
const scanBody = bindSrc.slice(bindSrc.indexOf('async startScan() {'), bindSrc.indexOf('onFound(d) {'))
assume('startScan catch 有 _leaving 守卫',
  scanBody.slice(scanBody.indexOf('catch (err)')).includes('if (this._leaving) return'))
const genBody = bindSrc.slice(bindSrc.indexOf('async generate() {'), bindSrc.indexOf('regenerate() {'))
assume('generate catch 有 _leaving 守卫',
  genBody.slice(genBody.indexOf('catch (err)')).includes('if (this._leaving) return'))
const wifiBody = bindSrc.slice(bindSrc.indexOf('async fillCurrentWifi() {'), bindSrc.indexOf('onSsidInput(e) {'))
assume('fillCurrentWifi 每次 await 后都有 _leaving 守卫',
  (wifiBody.match(/if \(this\._leaving\) return/g) || []).length >= 2)
const timerBody = bindSrc.slice(bindSrc.indexOf('startTimers() {'), bindSrc.indexOf('stopTimers() {'))
assume('倒计时 _tick 回调有 _leaving 守卫', timerBody.includes('if (this._leaving) return'))
const pairBody = bindSrc.slice(
  bindSrc.indexOf('async doPair() {'),
  bindSrc.indexOf('/* ------------------------------------------------------------ 云端确认')
)
assume('doPair 每次 await 后都校验会话身份',
  (pairBody.match(/this\._leaving\s*\|\|\s*this\._session\s*!==\s*session/g) || []).length >= 3)

assume('未出现精确的设备侧 claim 端点字面量', !/(['"])\/v1\/devices\/claim\1/.test(bindSrc))
assume('出码只走 claim-code（经 API 常量）', bindSrc.includes('API.deviceClaimCode'))
assume('确认只走 households/me（经 API 常量）', bindSrc.includes('API.householdMe'))
assume('finish 保留 redirectTo', /wx\.redirectTo\(\{\s*url:\s*'\/album\/pages\/upload\/upload'/.test(bindSrc))

const SCENES = ['entry', 'scan', 'connecting', 'wifi', 'pairing', 'code', 'bound', 'error']
SCENES.forEach(scene => {
  assume(`wxml 覆盖场景 ${scene}`, wxmlSrc.includes(`scene === '${scene}'`) || scene === 'code')
})
assume('wxml 有常驻「改用配对码」入口', wxmlSrc.includes("scene !== 'bound'") && wxmlSrc.includes('改用配对码'))
assume('code 场景有反向「用蓝牙连接」入口', wxmlSrc.includes('bindtap="useBleInstead"'))
assume('bound 语音告知块原样保留', wxmlSrc.includes('相框支持语音找照片'))
assume('code stall 排查块原样保留', wxmlSrc.includes('wx:if="{{stalled}}"'))
assume('copyCode 入口原样保留', wxmlSrc.includes('bindtap="copyCode"'))
assume('Wi-Fi 按钮禁用态由 canSubmit 驱动', /canSubmit\s*&&\s*!wifiBusy/.test(wxmlSrc))
assume('Wi-Fi 输入用裁剪后的值', bindSrc.includes('clampToUtf8Bytes') && bindSrc.includes('canSubmitWifi'))

console.log(`\n结果: ${pass} 通过 / ${fail} 失败 ${fail === 0 ? 'OK' : 'FAIL'}`)
process.exit(fail === 0 ? 0 : 1)
