const cloud = require('wx-server-sdk')
// 兼容 Node 16 缺全局 fetch:用 node-fetch 兜底,Node 18/20 也照常工作
const fetch = require('node-fetch')

cloud.init({ env: cloud.DYNAMIC_CURRENT_ENV })

const ENDPOINT = 'https://api.sunrise-sunset.org/json'

// 主用:高德地图(个人开发者每日 ~5000 次免费逆地址解析,中文城市名)。
// 备用:腾讯地图(老 key 仍可用,作为兜底,避免单点故障)。
const AMAP_REGEO_ENDPOINT = 'https://restapi.amap.com/v3/geocode/regeo'
const TENCENT_GEOCODER_ENDPOINT = 'https://apis.map.qq.com/ws/geocoder/v1/'

// 从高德 addressComponent 挑出「市级」名字：
// - 普通地级市: ac.city = ["杭州市"] -> 取第一项
// - 直辖市: ac.city = []，但 ac.province 本身就是市名（上海市/北京市），把它当市级
// - 两者都拿不到才降级到区/省
function pickCityName(ac) {
  const city = Array.isArray(ac.city) ? ac.city[0] : (typeof ac.city === 'string' ? ac.city : '')
  const district = Array.isArray(ac.district) ? ac.district[0] : (typeof ac.district === 'string' ? ac.district : '')
  const province = Array.isArray(ac.province) ? ac.province[0] : (typeof ac.province === 'string' ? ac.province : '')
  if (city) {
    return city
  }
  if (province && /^(北京市|天津市|上海市|重庆市)$/.test(province)) {
    return province
  }
  return district || province || ''
}

// 高德逆地址:GCJ-02 坐标 -> 中文行政区。location 顺序是 经度,纬度。
async function resolveCityViaAmap(lat, lng, key) {
  const url = `${AMAP_REGEO_ENDPOINT}?location=${lng},${lat}&key=${encodeURIComponent(key)}&output=json&radius=1000&extensions=base`
  const resp = await fetch(url, { method: 'GET' })
  const json = await resp.json()
  if (json && json.status === '1' && json.regeocode && json.regeocode.addressComponent) {
    const cityName = pickCityName(json.regeocode.addressComponent)
    if (cityName) {
      return { name: cityName, debug: 'amap_ok' }
    }
    return { name: '', debug: 'amap_empty_address' }
  }
  const errInfo = (json && (json.info || json.infocode)) || 'unknown'
  return { name: '', debug: `amap_status_${json && json.status}_${errInfo}` }
}

// 腾讯逆地址:GCJ-02 坐标 -> 中文行政区(老配置兜底)。
async function resolveCityViaTencent(lat, lng, key) {
  const url = `${TENCENT_GEOCODER_ENDPOINT}?location=${lat},${lng}&key=${encodeURIComponent(key)}&get_poi=0`
  const resp = await fetch(url, { method: 'GET' })
  const json = await resp.json()
  if (json && json.status === 0 && json.result && json.result.address_component) {
    const ac = json.result.address_component
    return {
      name: ac.city || ac.province || ac.district || '',
      debug: 'qq_ok'
    }
  }
  return {
    name: '',
    debug: `qq_status_${json && json.status}_${json && json.message ? json.message : 'unknown'}`
  }
}

async function resolveCityName(lat, lng) {
  const amapKey = process.env.AMAP_WEB_KEY || process.env.AMAP_KEY || ''
  const tencentKey = process.env.TENCENT_MAP_KEY || process.env.TENCENT_LBS_KEY || ''
  if (!amapKey && !tencentKey) {
    return { name: '', debug: 'missing_key' }
  }
  // 主用高德,失败再降级腾讯(配额用完、key 失效、网络异常都触发降级)。
  if (amapKey) {
    try {
      const r = await resolveCityViaAmap(lat, lng, amapKey)
      if (r.name) {
        return r
      }
      // 高德没拿到名字,记下来,再试腾讯(如果腾讯 key 也在)
      if (tencentKey) {
        try {
          const r2 = await resolveCityViaTencent(lat, lng, tencentKey)
          if (r2.name) {
            return { name: r2.name, debug: `${r.debug}|fallback_qq_ok` }
          }
          return { name: '', debug: `${r.debug}|fallback_${r2.debug}` }
        } catch (err) {
          return { name: '', debug: `${r.debug}|fallback_failed` }
        }
      }
      return r
    } catch (err) {
      if (tencentKey) {
        try {
          const r2 = await resolveCityViaTencent(lat, lng, tencentKey)
          if (r2.name) {
            return { name: r2.name, debug: `amap_request_failed|fallback_qq_ok` }
          }
        } catch (err2) {
          // ignore
        }
      }
      return { name: '', debug: 'amap_request_failed' }
    }
  }
  // 只有腾讯 key
  try {
    return await resolveCityViaTencent(lat, lng, tencentKey)
  } catch (err) {
    // ignore
  }
  return { name: '', debug: 'request_failed' }
}

exports.main = async (event) => {
  const lat = Number(event && event.lat)
  const lng = Number(event && event.lng)
  const date = typeof (event && event.date) === 'string' && event.date ? event.date : 'today'
  const resolveCity = !!(event && event.resolveCity)
  if (!Number.isFinite(lat) || !Number.isFinite(lng)) {
    return { errMsg: '经纬度缺失' }
  }
  if (lat < -90 || lat > 90 || lng < -180 || lng > 180) {
    return { errMsg: '经纬度超出范围' }
  }

  const url = `${ENDPOINT}?lat=${lat}&lng=${lng}&formatted=0&date=${encodeURIComponent(date)}`
  try {
    const resp = await fetch(url, { method: 'GET' })
    const json = await resp.json()
    if (json && json.status === 'OK' && json.results) {
      const location = resolveCity ? await resolveCityName(lat, lng) : { name: '', debug: 'disabled' }
      return {
        sunrise: json.results.sunrise,
        sunset: json.results.sunset,
        solar_noon: json.results.solar_noon,
        day_length: json.results.day_length,
        civil_twilight_begin: json.results.civil_twilight_begin,
        civil_twilight_end: json.results.civil_twilight_end,
        timezone: json.results.timezone || 'UTC',
        locationName: location.name,
        locationDebug: location.debug
      }
    }
    return { errMsg: (json && json.status) || 'API 返回异常' }
  } catch (err) {
    return { errMsg: (err && err.message) || '网络异常' }
  }
}