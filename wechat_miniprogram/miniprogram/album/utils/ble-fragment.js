/**
 * ble-fragment.js — 相框 BLE 凭据分片的 v2 编码与 ACK 解析（纯逻辑）
 *
 * 与固件 firmware/components/app_ble/ble_frag.c 逐字节对应，两端共用同一口径：
 *
 *   v1（老固件/老小程序）：[总长 u8][body 15B] [body 15B] ...
 *   v2（本版）：            [A5][seq][total][body ≤15B] ...
 *
 * body 在两版里都是同一串：`SSID\0PSK\0BASE_URL`（第三段可选）或
 * `device_id\0device_secret`，不含"总长"头 —— v2 的 total 字节就是 body 长度。
 * 第三段是接口基址，老固件按 C 字符串读 PSK 读完第二个 NUL 就停，所以它不可见。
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

/**
 * 把「小程序实际在用的接口基址」追加成凭据体的第三段：`SSID\0PSK\0BASE`。
 *
 * 为什么要带这段：设备把 base_url 存 NVS，NVS 值**永久覆盖**编译期默认值，且只有
 * 串口 `url` 命令能改。Mac 换了 IP / 换了路由器之后，设备表现是「一切正常但云端
 * 永远离线」——心跳不上报、送图命令永远排队，屏上和日志都看不出来（2026-12-10 踩过）。
 * 小程序本来就知道自己连的是哪个后端，顺手写给设备，用户重配一次网就自愈。
 *
 * 兼容性：老固件按 C 字符串读 PSK，读完第二个 NUL 就停，第三段对它不可见 ——
 * 所以不需要能力协商。但**整包长度必须还在 BODY_MAX 内**，否则老固件会按
 * 「总长非法」回 BAD_CRED，反而把配网搞坏。放不下就退回两段体，让设备继续用
 * 原有地址（至少 Wi-Fi 能连上）。
 */
function appendBaseUrl(body, baseUrl) {
  const view = body instanceof Uint8Array ? body : new Uint8Array(body || [])
  if (!view.length) return view
  const base = String(baseUrl || '').trim()
  // 只接受完整 URL：设备侧 net_set_base_url 也只认 http(s)://
  if (!/^https?:\/\/[^\s]+$/i.test(base)) return view
  const bytes = asciiBytes(base)
  if (!bytes) return view
  if (view.length + 1 + bytes.length > BODY_MAX) {
    console.warn('[album-ble][diag] 基址放不进凭据体，退回两段 body', 'base_len=' + bytes.length)
    return view
  }
  const out = new Uint8Array(view.length + 1 + bytes.length)
  out.set(view, 0)
  out[view.length] = 0
  out.set(bytes, view.length + 1)
  return out
}

/** URL 只可能是 ASCII；出现非 ASCII 说明配置写错了，宁可不带也别写进设备 */
function asciiBytes(str) {
  const out = new Uint8Array(str.length)
  for (let i = 0; i < str.length; i += 1) {
    const c = str.charCodeAt(i)
    if (c > 0x7f) return null
    out[i] = c
  }
  return out
}

module.exports = {
  MAGIC,
  PAYLOAD_MAX,
  BODY_MAX,
  ACK,
  makeV2Chunks,
  bodyFromV1Payload,
  parseAck,
  appendBaseUrl
}
