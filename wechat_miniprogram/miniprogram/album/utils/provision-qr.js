/**
 * provision-qr.js — A08 配网二维码载荷编解码**契约骨架**
 *
 * 设备屏显载荷（架构 §4.6）：
 *   LAPB1|<sn>|<nonce>|<ap_ssid>
 *
 * 只定形状与校验，不做 UI、不做网络协议：
 *   - 不含 Wi-Fi 密码、设备令牌、household_id、GET URL；
 *   - nonce 是一次性 8 字节 hex（16 位），服务端按 sn+nonce 去重防重放（5min 窗口）
 *     —— 本模块只校验形状，重放判定属服务端 claim 链路（T02/T04 接入）；
 *   - sn 取不到时设备不显示二维码，绝不编造；这里也不给默认值。
 */
const PREFIX = 'LAPB1'
const NONCE_BYTES = 8
const NONCE_RE = /^[0-9a-f]{16}$/i
const SN_RE = /^[A-Za-z0-9._:-]{1,64}$/

function fail(reason) {
  const err = new Error('invalid provision payload: ' + reason)
  err.code = 'INVALID_PROVISION_PAYLOAD'
  throw err
}

/** 校验三项载荷；纯函数，编解码共用一份口径 */
function validate(sn, nonce, apSsid) {
  if (typeof sn !== 'string' || !SN_RE.test(sn)) fail('sn')
  if (typeof nonce !== 'string' || !NONCE_RE.test(nonce)) fail('nonce')
  if (typeof apSsid !== 'string' || apSsid.length === 0 || apSsid.length > 32) fail('ap_ssid')
  // 分隔符与换行会破坏定长分段；SSID 里真有 '|' 时设备侧应换一个热点名，而不是转义
  if (apSsid.includes('|') || /[\r\n]/.test(apSsid)) fail('ap_ssid delimiter')
}

/**
 * 编码为设备二维码字符串。
 * @param {{sn:string, nonce:string, ap_ssid:string}} payload
 * @returns {string} LAPB1|<sn>|<nonce>|<ap_ssid>
 */
function encode(payload) {
  if (!payload || typeof payload !== 'object') fail('payload')
  const { sn, nonce, ap_ssid: apSsid } = payload
  validate(sn, nonce, apSsid)
  return [PREFIX, sn, nonce.toLowerCase(), apSsid].join('|')
}

/**
 * 解码并校验。任何不合法输入都抛 `INVALID_PROVISION_PAYLOAD`，不返回半截结果。
 * @param {string} payload
 * @returns {{sn:string, nonce:string, ap_ssid:string}}
 */
function decode(payload) {
  if (typeof payload !== 'string') fail('payload')
  const parts = payload.split('|')
  if (parts.length !== 4) fail('segment count')
  if (parts[0] !== PREFIX) fail('prefix')
  const out = { sn: parts[1], nonce: parts[2], ap_ssid: parts[3] }
  validate(out.sn, out.nonce, out.ap_ssid)
  out.nonce = out.nonce.toLowerCase()
  return out
}

module.exports = { PREFIX, NONCE_BYTES, encode, decode }
