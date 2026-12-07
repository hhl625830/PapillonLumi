/**
 * cloud-call.js — wx.cloud.callContainer 统一封装
 *
 * 微信云托管的私有链路，免域名/免备案。这里是小程序侧唯一的 host 边界：
 *   · 注入 config.env（云托管环境 ID）与必填 header['X-WX-SERVICE']（服务名）；
 *   · timeout 固定 15000ms —— 平台硬上限，传更大值会被截断；
 *   · 返回与 wx.request 对齐的 {statusCode, header, data}，让下游改动最小；
 *   · path 原样透传（含 `?op=put&key=...%2F...&exp=...&sig=...`），**不做二次 encodeURIComponent**。
 *
 * 老基础库 / 蝴蝶 BLE 页面没有 wx.cloud 时只 reject 一个带 code 的错误，不抛到模块加载期。
 */

const { CLOUD_ENV, CLOUD_SERVICE } = require('./constants')

/** 平台硬上限：15 秒。别从这里调大，callContainer 会直接截断 */
const CONTAINER_TIMEOUT_MS = 15000
/** 控制台偶发「Cloud API isn't enabled」时的重试口径（官方样例：300ms × 3） */
const ENABLE_RETRY_MS = 300
const ENABLE_RETRY_TIMES = 3

function unavailable(message) {
  const err = new Error(message || '云托管不可用')
  err.code = 'CLOUD_UNAVAILABLE'
  err.statusCode = 0
  return err
}

function networkFailure(errMsg) {
  const err = new Error('云托管请求失败')
  err.code = 'NETWORK'
  err.statusCode = 0
  err.errMsg = errMsg || ''
  return err
}

/** 去掉调用方可能带来的大小写变体，保证只有一个规范的 X-WX-SERVICE */
function withServiceHeader(header) {
  const out = {}
  Object.keys(header || {}).forEach((k) => {
    if (String(k).toLowerCase() !== 'x-wx-service') out[k] = header[k]
  })
  out['X-WX-SERVICE'] = CLOUD_SERVICE || 'album-backend'
  return out
}

/**
 * 调用云托管服务。
 *
 * @param {object} opts
 * @param {string} opts.path        业务路径 + query，原样透传
 * @param {string} [opts.method]    GET / POST / PUT / DELETE，默认 GET
 * @param {*} [opts.data]           string / object / ArrayBuffer
 * @param {object} [opts.header]    自定义头，JWT 的 Authorization 由调用方从这里传
 * @param {string} [opts.responseType] 'arraybuffer' 时取二进制
 * @returns {Promise<{statusCode:number, header:object, data:*}>}
 */
function callContainer(opts) {
  const options = opts || {}
  const path = String(options.path || '')
  if (!path) return Promise.reject(unavailable('callContainer 缺少 path'))

  const payload = {
    config: { env: CLOUD_ENV },
    path,
    method: options.method || 'GET',
    header: withServiceHeader(options.header),
    timeout: CONTAINER_TIMEOUT_MS
  }
  if (options.data !== undefined) payload.data = options.data
  if (options.responseType) payload.responseType = options.responseType

  return new Promise((resolve, reject) => {
    const attempt = (left) => {
      if (typeof wx === 'undefined' || !wx || !wx.cloud || typeof wx.cloud.callContainer !== 'function') {
        reject(unavailable('当前基础库不支持 wx.cloud.callContainer'))
        return
      }
      wx.cloud.callContainer(
        Object.assign({}, payload, {
          success: (res) => {
            resolve({
              statusCode: res && typeof res.statusCode === 'number' ? res.statusCode : 200,
              header: (res && res.header) || {},
              data: res && res.data
            })
          },
          fail: (err) => {
            const msg = (err && err.errMsg) || (err && err.message) || ''
            if (/Cloud API isn't enabled/i.test(msg) && left > 1) {
              setTimeout(() => attempt(left - 1), ENABLE_RETRY_MS)
              return
            }
            reject(/Cloud API isn't enabled/i.test(msg) ? unavailable(msg) : networkFailure(msg))
          }
        })
      )
    }
    attempt(ENABLE_RETRY_TIMES)
  })
}

module.exports = {
  callContainer,
  CONTAINER_TIMEOUT_MS,
  CLOUD_ENV,
  CLOUD_SERVICE
}
