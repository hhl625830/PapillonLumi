/**
 * ble-write-cred.test.js — 写 Wi-Fi 凭据必须扛住 iOS 微信的 10008
 *
 * 真机 2026-12-04：INFO 通了之后，写凭据直接 10008「系统异常」，字节没出手机，
 * 随后手机主动断链（固件 reason=531）。同项目 page-ble.js / nest-provision 的
 * 成熟口径是两条：
 *   1. writeType 失败时 write ⇄ writeNoResponse 换档重试一次；
 *   2. 分片之间留间隔，避免 iOS 微信连续无间隔写触发 10008。
 * 这里静态锁定，防止回归成「只试一种 writeType + 连续快写」。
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

test('writeOne 对 10008/10007 换 writeNoResponse 重试', () => {
  const wo = body(BLE, 'async function writeOne(')
  assert.match(wo, /writeType:\s*'write'/)
  assert.match(wo, /errCode === 10008 \|\| err\.errCode === 10007/)
  assert.match(wo, /writeType:\s*'writeNoResponse'/)
  // 换档只针对写类型异常，不能吞掉断链
  assert.match(wo, /if \(!\(err && \(err\.errCode/)
  assert.match(wo, /throw err/)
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
