/**
 * ble-info.js — 相框 GATT INFO 的解析（页面与测试共用同一份）
 *
 * 固件 INFO 的字段顺序曾把 sn/fw/model 放在前面，整串 81B，超过微信小程序单次
 * BLE 读能拿到的一帧（安卓 MTU 64 → 61B，iOS 可能只给 20B）。真机症状是
 * JSON.parse 直接失败，报「相框返回的信息无法识别」，但设备侧一切正常。
 *
 * 因此这里不只做 JSON.parse：当文本明确是"被截断的 JSON 前缀"时，用严格正则
 * 抠出字段。只在 paired/wifi 都存在时才接受，其它情况一律抛原始错误，
 * 绝不把无关响应猜成 INFO。
 */

/** 从一段可能被截断的 INFO 文本里取布尔量；取不到就抛 err */
function pickFlag(text, key, err) {
  const m = new RegExp('"' + key + '"\\s*:\\s*([01])').exec(text)
  if (!m) throw err
  return m[1] === '1'
}

/**
 * @param {string} text INFO 特征解码后的文本
 * @returns {{sn:string, paired:boolean, wifi:boolean, truncated?:boolean}}
 */
function parseFrameInfo(text) {
  if (typeof text !== 'string' || !text.trim()) throw new Error('INFO 为空')
  try {
    const info = JSON.parse(text)
    // 数组/基本类型虽然能 JSON.parse，但不是 INFO；不能让 `[1,2,3]` 伪装成 paired=0
    if (!info || typeof info !== 'object' || Array.isArray(info)) {
      throw new Error('INFO 不是对象')
    }
    return {
      sn: String(info.sn || ''),
      paired: !!info.paired,
      wifi: !!info.wifi,
      // nonce 是扫码绑定的在场凭证（BLE 近场才读得到）。老固件没有这个字段，
      // 留空串让调用方走 6 位码降级，不因为它缺失就判 INFO 非法。
      nonce: /^[0-9a-f]{16}$/i.test(info.n || '') ? String(info.n).toLowerCase() : ''
    }
  } catch (err) {
    // 只救 JSON 前缀截断：必须以 { 开头，且 paired/wifi 两个决定流程的字段都在
    if (!/^\s*\{/.test(text)) throw err
    const paired = pickFlag(text, 'paired', err)
    const wifi = pickFlag(text, 'wifi', err)
    const sn = /"sn"\s*:\s*"([^"]*)"/.exec(text)
    const nonce = /"n"\s*:\s*"([0-9a-f]{16})"/i.exec(text)
    return {
      sn: sn ? sn[1] : '',
      paired,
      wifi,
      nonce: nonce ? nonce[1].toLowerCase() : '',
      truncated: true
    }
  }
}

module.exports = { parseFrameInfo }
