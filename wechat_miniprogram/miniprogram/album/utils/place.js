/**
 * place.js — V1.6 照片粗地名
 *
 * 边界：
 *   - 坐标只在 reverse() 的请求体里出现一次，不写 storage、不进 ticket、不进日志；
 *   - 逆地理失败返回 null，绝不阻断上传；
 *   - 用户关闭地点索引后，新照片不再请求逆地理，并清空服务端已落库地名。
 */
const { API } = require('./constants')
const { post, del } = require('./request')

const KEY = 'place_index_enabled'

function isEnabled() {
  try {
    const v = wx.getStorageSync(KEY)
    return v !== false && v !== 'false' && v !== 0
  } catch (e) {
    return true
  }
}

function setEnabled(on) {
  const enabled = !!on
  try {
    wx.setStorageSync(KEY, enabled)
  } catch (e) {
    /* 存储不可用不阻断开关本身；本页仍按本次选择工作 */
  }
  if (enabled) return Promise.resolve({ cleared: 0 })
  // 关闭时清空已落库地名；失败不回滚开关，下次再清
  return del(API.geoPlaces).catch(() => ({ cleared: 0 }))
}

/**
 * EXIF GPS → { name, city, district }。
 * 无 GPS / 开关关闭 / 请求失败 / 返回空 → null。
 */
async function reverse(gps) {
  if (!gps || !isEnabled()) return null
  const lat = Number(gps.lat)
  const lng = Number(gps.lng)
  if (!Number.isFinite(lat) || !Number.isFinite(lng)) return null
  if (lat < -90 || lat > 90 || lng < -180 || lng > 180) return null

  try {
    const res = await post(API.geoReverse, { lat, lng })
    const name = typeof res?.name === 'string' ? res.name.trim() : ''
    const city = typeof res?.city === 'string' ? res.city.trim() : ''
    const district = typeof res?.district === 'string' ? res.district.trim() : ''
    if (!name && !city && !district) return null
    return { name: name || city + district, city, district }
  } catch (e) {
    console.warn('[place] 逆地理失败，照片照常上传', (e && e.message) || e)
    return null
  }
}

/** 结果副行/卡片用：2024年5月 · 杭州市西湖区；缺一省一，都缺为空串 */
function formatMeta(captureTime, placeName) {
  const parts = []
  if (captureTime) {
    const d = new Date(captureTime)
    if (!isNaN(d.getTime())) parts.push(`${d.getFullYear()}年${d.getMonth() + 1}月`)
  }
  if (placeName) parts.push(String(placeName).trim())
  return parts.filter(Boolean).join(' · ')
}

module.exports = {
  KEY,
  isEnabled,
  setEnabled,
  reverse,
  formatMeta
}
