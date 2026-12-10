/**
 * ble-retransmit.test.js — 丢片重传的**行为**验证（不是源码文本断言）。
 *
 * 真机上人为制造「某一片恰好丢、其余片正常」不可控：把手机拿远会整段断链，
 * 断链走的是 closeAckSession 全清、整包重来，根本不是逐片 ACK 重传路径。
 * 所以这里用最小的 wx BLE mock 驱动**真实** ble.js 的 connect→discover→writeCredentials，
 * 在虚拟固件里精确吞掉某片 ACK / 回 OUT_OF_ORDER，然后断言：
 *   - 丢的那片被重写（重传发生）；
 *   - 没有退化成 v1（v1 首片首字节是 total，不是 A5）；
 *   - 最终整包 body 无损拼回。
 *
 * 这三条同时成立才叫「丢片重传验证通过」，比 grep 源码里的 continue 有意义。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

const {
  ALBUM_SVC_UUID, ALBUM_INFO_UUID, ALBUM_CRED_UUID,
  ALBUM_STATUS_UUID, ALBUM_PAIR_UUID, ALBUM_NONCE_UUID
} = require('../../utils/ble-protocol')
const { makeV2Chunks, MAGIC, ACK: FRAG_ACK } = require('../utils/ble-fragment')

const DEV = 'test-device-01'
const SSID = 'HomeNetwork'
const PSK = 'password12345'

/**
 * 装一个可控 wx mock + 虚拟固件，返回 { session, writes, ackPlan }。
 * ackPlan(writeRecord, seq) 决定这一片的 ACK：
 *   { code }        → 回该 code（OK=0 / DUP=1 / OUT_OF_ORDER=2）
 *   { expected }    → OUT_OF_ORDER 时带回的期望 seq
 *   null            → 吞掉 ACK（模拟这一片丢了）
 */
function mountBle(ackPlan) {
  const writes = []
  const handlers = new Set()
  const chars = [ALBUM_INFO_UUID, ALBUM_CRED_UUID, ALBUM_STATUS_UUID,
    ALBUM_PAIR_UUID, ALBUM_NONCE_UUID].map((uuid) => ({
    uuid, properties: { write: true, notify: true }
  }))
  const ok = (o, res) => { if (o && typeof o.success === 'function') o.success(res) }

  const wx = {
    openBluetoothAdapter: (o) => ok(o),
    stopBluetoothDevicesDiscovery: (o) => ok(o),
    closeBLEConnection: (o) => ok(o),
    createBLEConnection: (o) => ok(o),
    setBLEMTU: (o) => ok(o, { mtu: 247 }),
    getBLEDeviceServices: (o) => ok(o, { services: [{ uuid: ALBUM_SVC_UUID }] }),
    getBLEDeviceCharacteristics: (o) => ok(o, { characteristics: chars }),
    notifyBLECharacteristicValueChange: (o) => ok(o),
    onBluetoothDeviceFound: () => {},
    onBLEConnectionStateChange: () => {},
    offBLEConnectionStateChange: () => {},
    offBluetoothDeviceFound: () => {},
    onBLECharacteristicValueChange: (h) => handlers.add(h),
    offBLECharacteristicValueChange: (h) => handlers.delete(h),
    writeBLECharacteristicValue: (o) => {
      // toBuffer 对真 ArrayBuffer 直接放行；mock 必须给真 ArrayBuffer，不能用假对象
      const buf = new Uint8Array(o.value)
      const isV2 = buf[0] === MAGIC
      const rec = {
        isV2,
        seq: isV2 ? buf[1] : -1,
        total: isV2 ? buf[2] : buf[0],
        body: Array.from(isV2 ? buf.slice(3) : buf.slice(1))
      }
      writes.push(rec)
      ok(o)
      if (!isV2) return // v1 无 ACK（降级路径，不参与重传统计）

      const plan = ackPlan ? ackPlan(rec, rec.seq, writes) : { code: FRAG_ACK.OK }
      if (!plan) return // 吞 ACK → 触发 700ms 超时重传
      // 异步投递，确保 waitAck 的 waiter 已挂好（真机上 ACK 常早于 write success）
      setTimeout(() => {
        // 必须真 ArrayBuffer：ble.js 的 toBuffer 靠 byteLength/instanceof 判定，
        // 假对象会被吞成空帧，ACK 永远到不了 waiter（第一版就这样假通过了超时路径）。
        const bytes = Uint8Array.from([
          MAGIC,
          plan.expected !== undefined ? plan.expected : rec.seq,
          plan.code
        ])
        handlers.forEach((h) => h({
          deviceId: DEV, characteristicId: ALBUM_STATUS_UUID, value: bytes.buffer
        }))
      }, 0)
    }
  }

  global.wx = wx
  // 清 require 缓存：每个用例都要重新绑定这一个 global.wx
  const blePath = require.resolve('../utils/ble')
  delete require.cache[blePath]
  const { createSession } = require('../utils/ble')
  const session = createSession()
  return { session, writes }
}

async function connectAndDiscover(session) {
  await session.connect(DEV)
  await session.discover()
  assert.equal(session.isConnected(), true)
}

/** body 必须从所有成功片的 body 段无损拼回；按 seq 去重后的 total 决定期望长度 */
function mergedBody(writes) {
  const bySeq = new Map()
  writes.forEach((w) => { if (w.isV2) bySeq.set(w.seq, w.body) })
  const out = []
  for (let s = 0; s < bySeq.size; s += 1) {
    const b = bySeq.get(s)
    assert.ok(b, 'seq ' + s + ' 缺失')
    out.push(...b)
  }
  return Uint8Array.from(out)
}

test('正常链路：每片只写一次，无 v1 降级，body 无损', async () => {
  const { session, writes } = mountBle(null)
  await connectAndDiscover(session)
  await session.writeCredentials(SSID, PSK)

  assert.ok(writes.length >= 2, '凭据应拆成多片')
  assert.ok(writes.every((w) => w.isV2), '正常链路不该出现 v1 片')
  const seqs = writes.map((w) => w.seq)
  assert.deepEqual(seqs, Array.from({ length: seqs.length }, (_, i) => i), '每片恰好一次、顺序递增')
  assert.equal(new TextDecoder().decode(mergedBody(writes)).includes(SSID), true)
})

test('丢一片 ACK：该片被重传、固件回 DUP、不降级 v1、body 无损', async () => {
  const DROP_SEQ = 1
  let droppedOnce = false
  const { session, writes } = mountBle((rec, seq, allWrites) => {
    if (seq === DROP_SEQ && !droppedOnce) {
      droppedOnce = true
      return null // 第一次到这片：吞 ACK → 触发超时重传
    }
    // 重传到达时固件其实已收过这片 → 回 DUP（幂等确认）
    const count = allWrites.filter((x) => x.isV2 && x.seq === seq).length
    return { code: count > 1 ? FRAG_ACK.DUP : FRAG_ACK.OK }
  })
  await connectAndDiscover(session)
  await session.writeCredentials(SSID, PSK)

  assert.equal(droppedOnce, true, '确实制造了一次丢 ACK')
  assert.ok(writes.every((w) => w.isV2), '丢一片不该整包降级 v1')
  const seq1Writes = writes.filter((w) => w.isV2 && w.seq === DROP_SEQ)
  assert.ok(seq1Writes.length >= 2, '被丢的那片必须重传（写了 ' + seq1Writes.length + ' 次）')
  assert.equal(new TextDecoder().decode(mergedBody(writes)).includes(SSID), true, '整包 body 完整')
})

test('跳片：固件回 OUT_OF_ORDER 带回期望 seq，小程序回退重传该片', async () => {
  // 让 seq=1 的第一次 ACK 回 OUT_OF_ORDER(expected=0)，模拟「固件没收 seq=0」。
  // 只注入一次：真实固件收到回退的 seq=0 后会前进；若每次都回退，
  // 这里就成无限循环（协议本身没给 OUT_OF_ORDER 留计数，见收尾的风险备注）。
  let injected = false
  const { session, writes } = mountBle((rec, seq) => {
    if (seq === 1 && !injected) {
      injected = true
      return { expected: 0, code: FRAG_ACK.OUT_OF_ORDER }
    }
    return { code: FRAG_ACK.OK }
  })
  await connectAndDiscover(session)
  await session.writeCredentials(SSID, PSK)

  assert.equal(injected, true, '确实注入了一次跳片')
  assert.ok(writes.every((w) => w.isV2), '跳片不该降级 v1')
  // 期望的 seq=0 必须被回退重写，且之后继续把 seq=1 补上
  assert.ok(writes.filter((w) => w.isV2 && w.seq === 0).length >= 2,
    '期望的 seq=0 必须被回退重传')
  assert.ok(writes.filter((w) => w.isV2 && w.seq === 1).length >= 2,
    '回退后 seq=1 必须再写一次')
  assert.equal(new TextDecoder().decode(mergedBody(writes)).includes(SSID), true)
})

test('持续 OUT_OF_ORDER 不无限循环：总步数超限后降级 v1', async () => {
  // 模拟 ACK 帧被损坏成「永远回退」：固件每一片都说期望 seq=0。
  // 若不封顶，writeReliable 会永远在 seq=0 上打转，用户永久卡在配网页。
  const { session, writes } = mountBle(() => ({ expected: 0, code: FRAG_ACK.OUT_OF_ORDER }))
  await connectAndDiscover(session)
  await session.writeCredentials(SSID, PSK)

  assert.ok(writes.some((w) => !w.isV2), '回退不收敛时必须降级 v1，不能原地打转')
  // 上限 = 片数(2) × 4 + 8 = 16 步；v2 写入次数必须有界
  const v2Count = writes.filter((w) => w.isV2).length
  assert.ok(v2Count <= 16, 'v2 写入次数必须有界（实际 ' + v2Count + '）')
})

test('首片 ACK 全丢 + 重传耗尽：整包降级 v1（老固件兜底仍可用）', async () => {
  const { session, writes } = mountBle(() => null) // 所有 ACK 都吞
  await connectAndDiscover(session)
  await session.writeCredentials(SSID, PSK)

  assert.ok(writes.some((w) => !w.isV2), '重传耗尽必须降级出 v1 片')
  assert.ok(writes.filter((w) => !w.isV2).length >= 2, 'v1 也按多片写')
})

// 清理：避免 global.wx 泄漏到其他测试文件（node:test 每文件独立进程，但保持整洁）
test.after(() => { delete global.wx })
