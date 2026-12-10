/**
 * ble-write-cred.test.js — 写 Wi-Fi 凭据必须扛住 iOS 微信的 10008 与「静默失败」
 *
 * 真机 2026-12-04~05 排查结论：
 *   - 10008 = 从机回包 ATT_ERR_INVALID_VALUE_SIZE，出现在「带响应写落到错误句柄」
 *     时（固件给 INFO 补 NOTIFY 后 ATT 句柄整体位移，iOS 微信缓存了旧句柄表）；
 *   - 换 writeNoResponse 后 API 报成功但字节不出手机、串口无 cred_write —— 静默失败，
 *     比报 10008 更难排查。
 *
 * 修复口径照抄 papillon_nest 终端（量产、配网稳定，pages/nest-provision/index.js:753）：
 *   凭据分片**带响应写优先**，只有设备「只」声明无响应写时才退 writeNoResponse；
 *   写前重发现特征表刷新 iOS 句柄缓存。
 * 这里静态锁定：
 *   1. pickWriteType 优先 'write'；
 *   2. writeOne 单次直写、失败即抛，不再退 writeNoResponse 制造"假成功"；
 *   3. writeChunks 写前重发现特征表（refreshCharacteristics）；
 *   4. submitWifi 先写凭据再订阅 STATUS（订阅内部 read 拿当前值，不漏 CRED_OK）；
 *   5. 片间留间隔。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')
const fs = require('node:fs')
const path = require('node:path')

const BLE = fs.readFileSync(path.join(__dirname, '..', 'utils', 'ble.js'), 'utf8')
const BLE_C = fs.readFileSync(
  path.join(__dirname, '..', '..', '..', '..', '..', 'album_firmware',
  'firmware', 'components', 'app_ble', 'app_ble.c'),
'utf8')

function body(src, signature) {
  const start = src.indexOf(signature)
  assert.notEqual(start, -1, '找不到 ' + signature)
  const open = src.indexOf('{', start)
  let depth = 0
  for (let i = open; i < src.length; i += 1) {
    if (src[i] === '{') depth += 1
    if (src[i] === '}') {
      depth -= 1
      if (depth === 0) return src.slice(open, i + 1)
    }
  }
  throw new Error('括号不闭合: ' + signature)
}

test('分片间隔常量存在且与成熟实现同值 50ms', () => {
  assert.match(BLE, /WRITE_CHUNK_GAP_MS\s*=\s*50/)
})

test('pickWriteType 带响应 write 优先（照抄 nest-provision，不再 writeNoResponse 优先）', () => {
  const pick = body(BLE, 'function pickWriteType(')
  // papillon_nest 量产口径：带响应写优先，只有「只」声明无响应写时才退 writeNoResponse
  assert.match(pick, /if \(hasWrite\) return 'write'/)
  assert.match(pick, /if \(hasNoRsp\) return 'writeNoResponse'/)
  // 先判 hasWrite，再判 hasNoRsp：顺序不能颠倒（颠倒就是静默失败的旧口径）
  assert.ok(pick.indexOf('hasWrite') < pick.indexOf('hasNoRsp'), 'hasWrite 分支必须先于 hasNoRsp')
})

test('writeOne 单次直写、失败即抛，不再退 writeNoResponse 制造"假成功"', () => {
  const wo = body(BLE, 'async function writeOne(')
  assert.match(wo, /const writeType = pickWriteType\(cid\)/)
  assert.match(wo, /writeType\s*$|writeType\n/, 'writeType 必须作为 wx 参数传入')
  // 函数体内不得再出现退档到 writeNoResponse 的写法（那是静默失败）
  assert.doesNotMatch(wo, /writeType:\s*'writeNoResponse'/)
  assert.doesNotMatch(wo, /errCode === 10008/, '不再按 10008 退 writeNoResponse')
})

test('writeChunks 写前重发现特征表刷新 iOS 句柄缓存', () => {
  const wc = body(BLE, 'async function writeChunks(')
  assert.match(wc, /await refreshCharacteristics\(\)/)
  // 重发现在 charId 之前：先刷新 discoveredChr，再取原值 UUID
  assert.ok(wc.indexOf('refreshCharacteristics()') < wc.indexOf('charId('),
    'refreshCharacteristics 必须先于 charId')
})

test('refreshCharacteristics 重发现失败保留 discover 缓存（不判整次写入失败）', () => {
  const rf = body(BLE, 'async function refreshCharacteristics(')
  assert.match(rf, /getBLEDeviceCharacteristics/)
  assert.match(rf, /catch/)
  assert.match(rf, /discoveredChr = next/)
})

test('submitWifi 先写凭据再订阅 STATUS（订阅内部 read 拿当前值）', () => {
  const bind = fs.readFileSync(
    path.join(__dirname, '..', 'pages', 'bind', 'bind.js'), 'utf8')
  const submit = bind.slice(bind.indexOf('async submitWifi()'),
    bind.indexOf('async submitWifiScan'))
  const iWrite = submit.indexOf('writeCredentials(')
  const iSub = submit.indexOf('subscribeStatus(')
  assert.ok(iWrite >= 0 && iSub >= 0, '两处调用都要在')
  assert.ok(iWrite < iSub, '必须先写凭据、后订阅 STATUS')
})

test('同一连接只绑一次：守卫在 bindByQr 内部，doPair 与 submitWifi 都覆盖', () => {
  const bind = fs.readFileSync(
    path.join(__dirname, '..', 'pages', 'bind', 'bind.js'), 'utf8')
  /* 守卫必须在 bindByQr 里。真机 2026-12-10 日志证明：只写在 submitWifi 不够 ——
   * NET_UP 会把 doPair 又叫一遍，bindByQr 照样再写一轮 6 片（220643 与 223763 两次）。 */
  const fn = bind.slice(bind.indexOf('async bindByQr(session)'),
    bind.indexOf('async doPair()'))
  assert.match(fn, /if \(this\._boundSession && this\._boundSession === session\) return true/)
  // 判重按连接对象，不按 device_id/SN：换一台相框（新 session）必须能重新绑
  assert.doesNotMatch(fn, /if \(this\._boundId/)
  // 两个调用点都必须走同一个入口
  const doPair = bind.slice(bind.indexOf('async doPair()'), bind.indexOf('async awaitBound'))
  assert.match(doPair, /await this\.bindByQr\(session\)/)
  const submit = bind.slice(bind.indexOf('async submitWifi()'),
    bind.indexOf('async submitWifiScan'))
  assert.match(submit, /await this\.bindByQr\(session\)/)
})

test('writeChunks 逐片串行 + 片间 sleep + 复用 writeOne', () => {
  const wc = body(BLE, 'async function writeChunks(')
  assert.match(wc, /await writeOne\(/)
  assert.match(wc, /await sleep\(WRITE_CHUNK_GAP_MS\)/)
  // 最后一片后不留间隔（条件里带 `< view.length`）
  assert.match(wc, /offset \+ chunkSize < view\.length/)
})

test('writeCredentials 走可靠分片入口，不走 20B 自适应切分', () => {
  const wc = body(BLE, 'async function writeCredentials(')
  // v2 序号分片 + ACK 重传；降级用的 v1 chunkWifiCredentials 在 writeV1 内，
  // 不再是 writeCredentials 的直接实现细节。
  assert.match(wc, /await writeReliable\(ALBUM_CRED_UUID/)
  assert.match(wc, /bodyFromV1Payload\(payload\)/)
  // 凭据分片不得再走 writeChunks 的 20B 切分（iOS 微信 20B 临界片撞 GATT Prepare Write 队列 → 10008）
  assert.doesNotMatch(wc, /writeChunks\(ALBUM_CRED_UUID/)
})

test('writeOne 失败把 errMsg 打全（10008 的真实原因在 errMsg）', () => {
  const wo = body(BLE, 'async function writeOne(')
  assert.match(wo, /err && err\.raw && err\.raw\.errMsg/)
})

test('固件 WRITE_CHR 有 cred_write 日志，可区分「手机没发」与「固件拼错」', () => {
  assert.match(BLE_C, /APP_LOGI\(TAG, "cred_write"/)
  assert.match(BLE_C, /cred_append\(tmp, len\)/)
})
