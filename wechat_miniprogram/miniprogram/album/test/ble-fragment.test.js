/**
 * ble-fragment.test.js — 小程序 BLE 分片 v2 与 Android/iOS 降级契约
 *
 * 覆盖两类错法：
 *   1. 字节格式与固件 ble_frag.c 分叉（total 头多一位/少一位、片长超 20B）；
 *   2. ACK 状态机漏掉降级分支 —— 老固件不回 3 字节 ACK 时必须能整包回 v1，
 *      否则新小程序配老相框会直接卡死在配网页。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')
const fs = require('node:fs')
const path = require('node:path')

const {
  MAGIC, PAYLOAD_MAX, BODY_MAX, ACK,
  makeV2Chunks, bodyFromV1Payload, parseAck, appendBaseUrl
} = require('../utils/ble-fragment')
const BLE = fs.readFileSync(path.join(__dirname, '..', 'utils', 'ble.js'), 'utf8')
const FRAG_C = fs.readFileSync(
  path.join(__dirname, '..', '..', '..', '..', '..', 'album_firmware',
    'firmware', 'components', 'app_ble', 'ble_frag.c'),
'utf8')
const FRAG_H = fs.readFileSync(
  path.join(__dirname, '..', '..', '..', '..', '..', 'album_firmware',
    'firmware', 'components', 'app_ble', 'include', 'ble_frag.h'),
'utf8')

function bodyFromChunks(chunks) {
  const out = []
  chunks.forEach((buf) => {
    const v = new Uint8Array(buf)
    assert.equal(v[0], MAGIC, '片首必须是 A5')
    for (let i = 3; i < v.length; i += 1) out.push(v[i])
  })
  return Uint8Array.from(out)
}

test('协议常量与固件逐字节一致', () => {
  assert.equal(MAGIC, 0xa5)
  assert.equal(PAYLOAD_MAX, 15)
  assert.equal(BODY_MAX, 95)
  assert.match(FRAG_H, /#define BLE_FRAG_MAGIC 0xA5u/)
  assert.match(FRAG_H, /#define BLE_FRAG_PAYLOAD_MAX 15u/)
  assert.deepEqual(ACK, { OK: 0, DUP: 1, OUT_OF_ORDER: 2, BAD_TOTAL: 3 })
  assert.match(FRAG_H, /BLE_FRAG_ACK_OK = 0/)
  assert.match(FRAG_H, /BLE_FRAG_ACK_BAD_TOTAL = 3/)
})

test('makeV2Chunks：片头 [A5][seq][total] + ≤15B body，整包可无损拼回', () => {
  const body = Uint8Array.from('home\0password12345'.split('').map((c) => c.charCodeAt(0)))
  const chunks = makeV2Chunks(body)
  assert.equal(chunks.length, 2)
  const first = new Uint8Array(chunks[0])
  assert.equal(first.length, 18, '首片 3+15=18B，远离微信 20B 临界')
  assert.equal(first[1], 0, '首片 seq=0')
  assert.equal(first[2], body.length, 'total=body 长度，不含头')
  const second = new Uint8Array(chunks[1])
  assert.equal(second[1], 1, '次片 seq=1')
  assert.equal(second[2], body.length, '每片都带 total，便于固件校验')
  assert.deepEqual(Array.from(bodyFromChunks(chunks)), Array.from(body))
})

test('makeV2Chunks：空 body / 超长 body 返回 null，不让半包写出去', () => {
  assert.equal(makeV2Chunks(null), null)
  assert.equal(makeV2Chunks(new Uint8Array(0)), null)
  assert.equal(makeV2Chunks(new Uint8Array(96)), null)
  assert.equal(makeV2Chunks(new Uint8Array(95)).length, 7)
})

test('parseAck：只认 3 字节 A5 帧，2 字节 STATUS 必须忽略', () => {
  assert.deepEqual(parseAck(Uint8Array.from([0xa5, 3, 0])), { seq: 3, code: 0 })
  assert.deepEqual(parseAck(Uint8Array.from([0xa5, 0, 2])), { seq: 0, code: 2 })
  assert.equal(parseAck(Uint8Array.from([1, 0])), null, '普通 stage/code 不是 ACK')
  assert.equal(parseAck(Uint8Array.from([0xa5, 1])), null, '短帧不是 ACK')
  assert.equal(parseAck(Uint8Array.from([0xa5, 1, 0, 9])), null, '长帧不是 ACK')
})

test('bodyFromV1Payload：v1 去总长头后与 v2 body 完全同构（降级不换语义）', () => {
  const body = Uint8Array.from('id-36\0secret-48'.split('').map((c) => c.charCodeAt(0)))
  const v1 = new Uint8Array(body.length + 1)
  v1[0] = body.length
  v1.set(body, 1)
  assert.deepEqual(Array.from(bodyFromV1Payload(v1)), Array.from(body))
  assert.deepEqual(Array.from(bodyFromChunks(makeV2Chunks(body))), Array.from(body))
})

test('ble.js：先挂 ACK waiter 再写、逐片确认、首片超时降级 v1', () => {
  const reliable = BLE.slice(BLE.indexOf('async function writeReliable('),
    BLE.indexOf('async function writeCredentials('))
  assert.match(reliable, /makeV2Chunks\(body\)/, 'v2 优先')
  assert.match(reliable, /waitAck\(seq\)/, '逐片等 ACK')
  assert.ok(reliable.indexOf('waitAck(seq)') < reliable.indexOf('writeOne(cid, chunks[seq])'),
    'waiter 必须先挂，再写')
  assert.match(reliable, /isAckTimeout/, '区分超时与其他错误')
  assert.match(reliable, /seq === 0 && retries === 0/, '首片多试一次排除老固件')
  assert.match(reliable, /降级 v1/, '最终必须能降级')
  assert.match(reliable, /FRAG_ACK\.OUT_OF_ORDER/, '乱序要回退重传期望片')
  assert.match(reliable, /FRAG_ACK\.DUP/, '重片幂等确认')
  assert.match(BLE, /ACK_TIMEOUT_MS = 700/)
  assert.match(BLE, /ACK_RETRY_MAX = 3/)
})

test('ble.js：ACK 帧不泄漏给页面 onStatus，且断链会清 ACK 会话', () => {
  assert.match(BLE, /bytes\.length === 3 && bytes\[0\] === FRAG_MAGIC/)
  const lost = BLE.slice(BLE.indexOf('const onConnectionLost = '),
    BLE.indexOf('async function openAdapter('))
  assert.match(lost, /closeAckSession\(\)/, '断链要清 ACK 会话')
  const closing = BLE.slice(BLE.indexOf('async function close()'))
  assert.match(closing, /closeAckSession\(\)/, 'close() 要清 ACK 会话')
})

test('固件 v1/v2 会话只判一次协议，避免 body 里的 A5 被误判', () => {
  assert.match(FRAG_C, /协议只在会话开始时判一次/)
  assert.match(FRAG_C, /seq < f->next_seq/)
  assert.match(FRAG_C, /seq > f->next_seq/)
})

test('appendBaseUrl：基址作为第三段追加，两段体保持原样', () => {
  const two = new Uint8Array([...Buffer.from('home'), 0, ...Buffer.from('password123')])
  const noBase = appendBaseUrl(two, '')
  assert.deepEqual(Array.from(noBase), Array.from(two), '没基址时一字节都不改')

  const withBase = appendBaseUrl(two, 'http://192.168.1.7:8000')
  assert.equal(withBase.length, two.length + 1 + 'http://192.168.1.7:8000'.length)
  assert.equal(withBase[two.length], 0, '第三段前必须有 NUL 分隔')
  assert.equal(Buffer.from(withBase.subarray(two.length + 1)).toString(), 'http://192.168.1.7:8000')
  // 老固件只读到 PSK 的那个 NUL，所以前两段必须逐字节不变
  assert.deepEqual(Array.from(withBase.subarray(0, two.length)), Array.from(two))
})

test('appendBaseUrl：非法或放不下时宁可不带，绝不把整包撑过 BODY_MAX', () => {
  const two = new Uint8Array([...Buffer.from('home'), 0, ...Buffer.from('password123')])
  assert.equal(appendBaseUrl(two, '192.168.1.7:8000').length, two.length, '缺 scheme 不带')
  assert.equal(appendBaseUrl(two, 'ftp://x').length, two.length, '非 http(s) 不带')
  assert.equal(appendBaseUrl(two, 'http://例子.com').length, two.length, '非 ASCII 不带')
  const longBase = 'http://' + 'a'.repeat(BODY_MAX) + ':8000'
  assert.equal(appendBaseUrl(two, longBase).length, two.length, '放不下必须退回两段体')
  // 正好压线：body + 1 + base == BODY_MAX 允许
  const exact = 'http://' + 'a'.repeat(BODY_MAX - two.length - 1 - 7)
  assert.equal(appendBaseUrl(two, exact).length, BODY_MAX)
})

test('ble.js：writeCredentials 把实际在用的基址随凭据下发', () => {
  const wc = BLE.slice(BLE.indexOf('async function writeCredentials('),
    BLE.indexOf('async function writeBindCredentials('))
  assert.match(wc, /appendBaseUrl\(/, '要经过统一的追加函数')
  assert.match(wc, /getResolvedApiBase\(\)/, '要用探测命中的地址，不能用编译期默认')
  assert.match(wc, /const v1 = new Uint8Array\(body\.length \+ 1\)/, 'v1 降级包要按同一份 body 重建')
})

test('固件：凭据体第三段落到 NVS，并把基址打进开机日志', () => {
  const BLE_C = fs.readFileSync(
    path.join(__dirname, '..', '..', '..', '..', '..', 'album_firmware',
      'firmware', 'components', 'app_ble', 'app_ble.c'), 'utf8')
  assert.match(BLE_C, /cred_body_parse\(/, '切分走纯逻辑模块')
  assert.match(BLE_C, /net_set_base_url\(cb\.base_url\)/, '第三段要落 NVS')
  const NET_C = fs.readFileSync(
    path.join(__dirname, '..', '..', '..', '..', '..', 'album_firmware',
      'firmware', 'components', 'app_net', 'app_net.c'), 'utf8')
  assert.match(NET_C, /"base_url", "url=%s \(source=%s\)"/, '开机必须打印生效的基址')
  assert.match(NET_C, /"open_fail", "len=%u url=%s"/, '连不上时要带目标地址')
})
