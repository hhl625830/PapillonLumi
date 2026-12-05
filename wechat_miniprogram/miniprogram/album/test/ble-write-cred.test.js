/**
 * ble-write-cred.test.js — 写 Wi-Fi 凭据必须扛住 iOS 微信的 10008
 *
 * 真机 2026-12-04：INFO 通了之后，写凭据直接 10008「系统异常」，字节没出手机，
 * 随后手机主动断链（固件 reason=531）。
 *
 * 2026-12-05 定论：官方文档写明 10008 = 从机回包 ATT_ERR_INVALID_VALUE_SIZE，
 * 且「notify 订阅成功后立即写」是该错误的已知触发场景。电子蝴蝶（量产、配网稳定）
 * 的做法是：**先写凭据、写完再订阅状态**，且凭据分片 writeNoResponse 优先。
 * album 原来恰好相反（先订阅 → 立即写、write 优先），这就是根因。
 * 这里静态锁定三件事，防止再改回旧顺序：
 *   1. 写类型按设备实际属性选，noResponse 优先；
 *   2. submitWifi 必须先 writeCredentials 再 subscribeStatus；
 *   3. 片间留间隔。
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

test('writeOne 按设备实际属性选 writeType（noResponse 优先，照抄蝴蝶）', () => {
  const pick = body(BLE, 'function pickWriteType(')
  // 电子蝴蝶量产口径：凭据分片 writeNoResponse 优先，其次 write
  assert.match(pick, /if \(hasNoRsp\) return 'writeNoResponse'/)
  assert.match(pick, /if \(hasWrite\) return 'write'/)

  const wo = body(BLE, 'async function writeOne(')
  // 写类型来自 pickWriteType，不再硬编码 'write'
  assert.match(wo, /const primary = pickWriteType\(cid\)/)
  assert.match(wo, /writeType: primary/)
  assert.match(wo, /errCode === 10008 \|\| err\.errCode === 10007/)
  assert.match(wo, /writeType: 'writeNoResponse'/)
  // 换档只针对写类型异常，不能吞掉断链
  assert.match(wo, /throw err/)
})

test('submitWifi 先写凭据再订阅 STATUS（避开订阅后立即写触发 10008）', () => {
  const bind = fs.readFileSync(
    path.join(__dirname, '..', 'pages', 'bind', 'bind.js'), 'utf8')
  const submit = bind.slice(bind.indexOf('async submitWifi()'),
    bind.indexOf('async submitWifiScan'))
  const iWrite = submit.indexOf('writeCredentials(')
  const iSub = submit.indexOf('subscribeStatus(')
  assert.ok(iWrite >= 0 && iSub >= 0, '两处调用都要在')
  assert.ok(iWrite < iSub, '必须先写凭据、后订阅 STATUS；反过来就是官方点名的 10008 场景')
})

test('writeChunks 逐片串行 + 片间 sleep + 复用 writeOne', () => {
  const wc = body(BLE, 'async function writeChunks(')
  assert.match(wc, /await writeOne\(/)
  assert.match(wc, /await sleep\(WRITE_CHUNK_GAP_MS\)/)
  // 最后一片后不留间隔（条件里带 `< view.length`）
  assert.match(wc, /offset \+ chunkSize < view\.length/)
})

test('固件 WRITE_CHR 有 cred_write 日志，可区分「手机没发」与「固件拼错」', () => {
  assert.match(BLE_C, /APP_LOGI\(TAG, "cred_write"/)
  assert.match(BLE_C, /cred_append\(tmp, len\)/)
})
