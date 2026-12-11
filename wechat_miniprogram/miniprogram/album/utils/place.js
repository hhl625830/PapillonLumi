/**
 * place.js — 粗地点元数据及地点索引开关。
 *
 * 坐标只用于 reverse() 的请求体；票据只可包含城市/区县文本。
 */
const { API } = require('./constants')
const { post, del } = require('./request')

const KEY = 'place_index_enabled'
const CLEAR_PENDING_KEY = 'place_index_clear_pending'

let clearPromise = null
let runtimeDisabled = false
const placeTickets = new Set()

function isTrue(value) {
  return value === true || value === 'true' || value === 1 || value === '1'
}

function getState() {
  try {
    const cleanupPending = runtimeDisabled || isTrue(wx.getStorageSync(CLEAR_PENDING_KEY))
    const stored = wx.getStorageSync(KEY)
    return {
      enabled: !cleanupPending && stored !== false && stored !== 'false' && stored !== 0,
      cleanupPending,
      clearing: !!clearPromise,
      storageError: false
    }
  } catch (error) {
    console.error('[place] 读取地点索引状态失败，按关闭处理', error)
    return {
      enabled: false,
      cleanupPending: true,
      clearing: !!clearPromise,
      storageError: true,
      error
    }
  }
}

function isEnabled() {
  return getState().enabled
}

function writeStorage(key, value) {
  try {
    wx.setStorageSync(key, value)
  } catch (cause) {
    const error = new Error('地点索引设置无法保存')
    error.code = 'PLACE_STORAGE_FAILED'
    error.cause = cause
    throw error
  }
}

/**
 * Creates a ticket request with a last-moment preference check.
 * Enabled requests are registered synchronously before their network work starts,
 * so a close operation can wait for them before clearing server-side locations.
 */
function withTicket(send) {
  if (typeof send !== 'function') {
    return Promise.reject(new TypeError('地点 ticket 请求必须是函数'))
  }

  const request = Promise.resolve().then(() => send(isEnabled()))
  placeTickets.add(request)
  return request.finally(() => placeTickets.delete(request))
}

function setEnabled(on) {
  if (on) {
    const state = getState()
    if (state.storageError) return Promise.reject(state.error)
    if (state.cleanupPending || clearPromise) {
      const error = new Error('地点清理完成前不能重新开启')
      error.code = 'PLACE_CLEAR_PENDING'
      return Promise.reject(error)
    }

    try {
      writeStorage(KEY, true)
    } catch (error) {
      return Promise.reject(error)
    }
    runtimeDisabled = false
    return Promise.resolve({ cleared: 0 })
  }

  runtimeDisabled = true
  if (clearPromise) return clearPromise

  try {
    // The pending bit is the fail-closed guard if either synchronous write fails.
    writeStorage(CLEAR_PENDING_KEY, true)
    writeStorage(KEY, false)
  } catch (error) {
    return Promise.reject(error)
  }

  const operation = (async () => {
    const settledTickets = Array.from(placeTickets, (request) =>
      Promise.resolve(request).then(
        () => undefined,
        () => undefined
      )
    )
    await Promise.all(settledTickets)
    const result = await del(API.geoPlaces)
    writeStorage(CLEAR_PENDING_KEY, false)
    runtimeDisabled = false
    return result || { cleared: 0 }
  })()

  clearPromise = operation.finally(() => {
    clearPromise = null
  })
  return clearPromise
}

/**
 * EXIF GPS → { name, city, district }.
 * Missing/invalid GPS, a disabled setting, or a reverse-lookup failure returns null.
 */
async function reverse(gps) {
  if (!gps || !isEnabled()) return null
  const lat = Number(gps.lat)
  const lng = Number(gps.lng)
  if (!Number.isFinite(lat) || !Number.isFinite(lng)) return null
  if (lat < -90 || lat > 90 || lng < -180 || lng > 180) return null

  try {
    const res = await post(API.geoReverse, { lat, lng })
    const name = res && typeof res.name === 'string' ? res.name.trim() : ''
    const city = res && typeof res.city === 'string' ? res.city.trim() : ''
    const district = res && typeof res.district === 'string' ? res.district.trim() : ''
    if (!name && !city && !district) return null
    return { name: name || city + district, city, district }
  } catch (error) {
    console.warn('[place] 逆地理失败，照片照常上传', (error && error.message) || error)
    return null
  }
}

/** Result metadata line: capture month and coarse place, omitting missing values. */
function formatMeta(captureTime, placeName) {
  const parts = []
  if (captureTime) {
    const date = new Date(captureTime)
    if (!isNaN(date.getTime())) parts.push(`${date.getFullYear()}年${date.getMonth() + 1}月`)
  }
  if (placeName) parts.push(String(placeName).trim())
  return parts.filter(Boolean).join(' · ')
}

module.exports = {
  KEY,
  CLEAR_PENDING_KEY,
  getState,
  isEnabled,
  setEnabled,
  withTicket,
  reverse,
  formatMeta
}
