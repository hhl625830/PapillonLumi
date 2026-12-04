/**
 * ble-info-read.test.js — INFO 读取链路必须抗住「空 change 帧抢跑」
 *
 * 真机 2026-12-04：固件 INFO 只有 READ 无 NOTIFY，iOS 微信 read 结果不上报，
 * 只推一个 value 为空的 change 事件。原实现第一次匹配就 resolve → INFO len=0。
 * 这里静态锁定三条不变量，防止回归：
 *   1. waitValue 空值不 settle（继续等真值）；
 *   2. readInfo 的 success 回调用 waiter.feed() 接直出值；
 *   3. 固件 INFO 带 NOTIFY，且读回调里主动 notify。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')
const fs = require('node:fs')
const path = require('node:path')

const BLE = fs.readFileSync(path.join(__dirname, '..', 'utils', 'ble.js'), 'utf8')
const BLE_C = fs.readFileSync(
    path.join(__dirname, '..', '..', '..', '..', '..', 'album_firmware',
    'firmware', 'components', 'app_ble', 'app_ble.c'),
  'utf8'
)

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

test('waitValue 空值不 settle，finish 有 byteLength 门禁', () => {
  const wv = body(BLE, 'function waitValue(')
  assert.match(wv, /finish\(buffer\)/)
  assert.match(wv, /!buffer\.byteLength.*return|!buffer\s*\|\|\s*!buffer\.byteLength/)
  assert.match(wv, /promise\.feed\s*=/)
})

test('readInfo 先挂 waiter，再订阅 notify，最后 read', () => {
  const ri = body(BLE, 'async function readInfo()')
  assert.match(ri, /notifyBLECharacteristicValueChange/)
  assert.match(ri, /waiter\.feed\(res\.value\)/)
  // 固件在订阅瞬间就推 INFO：waiter 必须最先挂，否则首帧丢失 → 3s 超时
  assert.ok(ri.indexOf('waitValue(') < ri.indexOf('call(wx.notifyBLECharacteristicValueChange'),
    'waiter 必须早于 notify 订阅')
  assert.ok(ri.indexOf('call(wx.notifyBLECharacteristicValueChange') <
    ri.indexOf('call(wx.readBLECharacteristicValue'), '订阅必须早于 read')
})

test('toBuffer 不靠 instanceof 判 ArrayBuffer', () => {
  const tb = body(BLE, 'function toBuffer(')
  assert.match(tb, /byteLength/)
  assert.match(tb, /ArrayBuffer\.isView/)
})

test('固件 INFO 带 NOTIFY、读回调主动 notify、订阅时再推一份', () => {
  const defs = BLE_C.slice(BLE_C.indexOf('static const struct ble_gatt_svc_def'),
    BLE_C.indexOf('/* ---------------------------------------------------------------- 广播 */'))
  assert.match(defs, /BLE_GATT_CHR_F_READ\s*\|\s*BLE_GATT_CHR_F_NOTIFY/)
  assert.match(BLE_C, /ble_gatts_notify_custom\(s_conn, s_h_info, om\)/)
  assert.match(BLE_C, /BLE_GAP_EVENT_SUBSCRIBE/)
  // 前面有 gap_event 的前置声明，必须取定义（后面带参数列表和换行大括号）
  const gap = body(BLE_C, 'static int gap_event(struct ble_gap_event *event, void *arg)\n{')
  assert.match(gap, /BLE_GAP_EVENT_SUBSCRIBE[\s\S]*info_notify\(\)/)
})
