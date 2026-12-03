/**
 * provision.js — A08 扫码配网的最小设备侧协议。
 *
 * 云端换码仍走 album/utils/request.js（会话鉴权、household 由服务端派生）；
 * 连上 192.168.4.1 后，手机已不在家庭网络，不能复用那个网络层。
 * 因此这里只封装「设备热点」上的三个确定性动作，不持有 token、不猜归属。
 */
const PROVISION_URL = 'http://192.168.4.1/provision'
const REQUEST_TIMEOUT_MS = 15000

function callWifi(method, options) {
  return new Promise((resolve, reject) => {
    if (typeof wx === 'undefined' || typeof wx[method] !== 'function') {
      reject(Object.assign(new Error('当前微信版本不支持 Wi-Fi 配网'), { code: 'WIFI_UNSUPPORTED' }))
      return
    }
    wx[method](Object.assign({}, options, {
      success: resolve,
      fail: (err) => reject(err || new Error(method + ' failed'))
    }))
  })
}

/** form-urlencoded；SSID/密码可能含 +、&、% 或中文，必须逐字段编码。 */
function encodeProvisionBody(ssid, psk, claimCode) {
  if (typeof ssid !== 'string' || !ssid) {
    throw Object.assign(new Error('缺少 Wi-Fi 名称'), { code: 'BAD_WIFI' })
  }
  if (!/^\d{6}$/.test(claimCode || '')) {
    throw Object.assign(new Error('配对码格式异常'), { code: 'BAD_CODE' })
  }
  return [
    'ssid=' + encodeURIComponent(ssid),
    'psk=' + encodeURIComponent(typeof psk === 'string' ? psk : ''),
    'claim_code=' + encodeURIComponent(claimCode)
  ].join('&')
}

function postProvision(body, requestImpl) {
  const request = requestImpl || (typeof wx !== 'undefined' ? wx.request : null)
  if (typeof request !== 'function') {
    return Promise.reject(Object.assign(new Error('当前环境不支持设备请求'), { code: 'PROVISION_UNSUPPORTED' }))
  }
  return new Promise((resolve, reject) => {
    request({
      url: PROVISION_URL,
      method: 'POST',
      data: body,
      header: { 'Content-Type': 'application/x-www-form-urlencoded' },
      timeout: REQUEST_TIMEOUT_MS,
      success: (res) => {
        if (res && res.statusCode >= 200 && res.statusCode < 300) {
          resolve(res.data)
          return
        }
        reject(Object.assign(new Error('相框没有接受配网信息'), {
          code: 'PROVISION_REJECTED',
          statusCode: res && res.statusCode
        }))
      },
      fail: (err) => reject(Object.assign(new Error('连接相框热点失败'), {
        code: 'PROVISION_NETWORK',
        raw: err
      }))
    })
  })
}

async function connectWifi(ssid, password) {
  // connectWifi 前先启动 Wi-Fi；部分 Android ROM 不调用 startWifi 会直接失败。
  if (typeof wx !== 'undefined' && typeof wx.startWifi === 'function') {
    await callWifi('startWifi', {})
  }
  return callWifi('connectWifi', { SSID: ssid, password: password || '' })
}

function disconnectWifi() {
  if (typeof wx === 'undefined' || typeof wx.disconnectWifi !== 'function') {
    return Promise.resolve()
  }
  return callWifi('disconnectWifi', {}).catch(() => {})
}

module.exports = {
  PROVISION_URL,
  encodeProvisionBody,
  postProvision,
  connectWifi,
  disconnectWifi
}
