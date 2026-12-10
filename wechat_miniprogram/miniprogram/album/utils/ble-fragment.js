/**
 * ble-fragment.js — 相框 BLE 凭据分片的 v2 编码与 ACK 解析（纯逻辑）
 *
 * 与固件 firmware/components/app_ble/ble_frag.c 逐字节对应，两端共用同一口径：
 *
 *   v1（老固件/老小程序）：[总长 u8][body 15B] [body 15B] ...
 *   v2（本版）：            [A5][seq][total][body ≤15B] ...
 *
 * body 在两版里都是同一串：`SSID\0PSK` 或 `device_id\0device_secret`，
 * 不含"总长"头 —— v2 的 total 字节就是 body 长度。
 *
 * ACK 走 STATUS 特征（0023）的 3 字节帧：[A5][seq][code]，与 2 字节
 * [stage, code] 按首字节区分。code 见固件 ble_frag.h：
 *   0 OK / 1 DUP / 2 OUT_OF_ORDER（seq 带回期望值）/ 3 BAD_TOTAL。
 *
 * 单独成模块的理由和 wifi-cred.js 一样：字节格式只留一份真相，
 * 且能在 node:test 里不依赖 wx.* 穷举丢片/重片/降级。
 */
const MAGIC = 0xa5
const PAYLOAD_MAX = 15
/** 两张凭据特征里更小的那个（BIND_CAP=96），留一字节给固件的 NUL。 */
const BODY_MAX = 95

const ACK = {
  OK: 0,
  DUP: 1,
  OUT_OF_ORDER: 2,
  BAD_TOTAL: 3
}

/**
 * body → v2 分片数组（每片都是独立 ArrayBuffer）。
 * 每片 3 + ≤15 = ≤18 字节，远离 iOS 微信 20B 临界（撞 GATT Prepare Write 队列 → 10008）。
 */
function makeV2Chunks(body) {
  const view = body instanceof Uint8Array ? body : new Uint8Array(body || [])
  if (!view.length || view.length > BODY_MAX) return null
  const total = view.length
  const out = []
  for (let offset = 0, seq = 0; offset < total; offset += PAYLOAD_MAX, seq += 1) {
    const len = Math.min(PAYLOAD_MAX, total - offset)
    const chunk = new Uint8Array(3 + len)
    chunk[0] = MAGIC
    chunk[1] = seq & 0xff
    chunk[2] = total & 0xff
    chunk.set(view.subarray(offset, offset + len), 3)
    out.push(chunk.buffer)
  }
  return out
}

/** 从 v1 payload（首字节为总长）里取出 body；供降级重发与测试对账。 */
function bodyFromV1Payload(payload) {
  const view = payload instanceof Uint8Array ? payload : new Uint8Array(payload || [])
  if (!view.length || view[0] === 0) return null
  return view.subarray(1, 1 + view[0])
}

/** 判断是不是 ACK 帧。STATUS 的 2 字节 [stage,code] 一律不是。 */
function parseAck(value) {
  if (!value) return null
  const view = value instanceof Uint8Array ? value : new Uint8Array(value)
  if (view.length !== 3 || view[0] !== MAGIC) return null
  return { seq: view[1], code: view[2] }
}

module.exports = {
  MAGIC,
  PAYLOAD_MAX,
  BODY_MAX,
  ACK,
  makeV2Chunks,
  bodyFromV1Payload,
  parseAck
}
