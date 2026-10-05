// Wi-Fi 凭据的字节格式与分片协议 —— 电子蝴蝶（papillon_wing）与终端（papillon_nest）共用。
//
// 为什么抽出来做唯一真相源，而不是两个页面各写一份：
//   格式一旦分叉，症状是「设备把 SSID 首字节当总长 → 判超长 → 中断写入」，
//   表现成「配网看着成功、设备永远连不上 Wi-Fi」——历史上踩过一次（首片丢了 total 头字节），
//   定位成本极高。两个页面必须吃同一份实现。
//
// 设备端约定（见 papillon_nest/main/nest_wifi_prov.c 与 papillon_wing/main/papillon_ble.c）：
//   首片 = [1 字节 total][内容...]，后续片 = 纯内容续接，累计收满 total 字节即算完整。

// 单包内容字节数。默认 MTU 23 → ATT 负载 20 字节，首片额外多带 1 字节 total 头。
// 协商 MTU 247 后凭据可一次性塞进单包，省去多次分片与多次连接事件（固件端
// CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU 已配 247）。
const WIFI_CRED_CHUNK_PAYLOAD = 15
const WIFI_CRED_MAX_LEN = 128

// 「下发凭据」按钮可用性的唯一判定源：手机侧草稿是否填全。
// 视图构建与输入回调共用，避免两处各写一份密码长度规则。
function canSubmitWifi(ssid, password) {
  return !!(ssid && password && password.length >= 8)
}

function stringToUtf8Bytes(text) {
  const encoded = encodeURIComponent(text || '')
  const bytes = []
  let cursor = 0
  while (cursor < encoded.length) {
    const char = encoded.charAt(cursor)
    if (char === '%' && cursor + 2 < encoded.length) {
      bytes.push(parseInt(encoded.substr(cursor + 1, 2), 16))
      cursor += 3
    } else {
      bytes.push(char.charCodeAt(0))
      cursor += 1
    }
  }
  return bytes
}

function encodeWifiCredentials(ssid, password) {
  const ssidBytes = stringToUtf8Bytes(ssid || '')
  const passBytes = stringToUtf8Bytes(password || '')
  const total = ssidBytes.length + 1 + passBytes.length
  if (total <= 0 || total > WIFI_CRED_MAX_LEN) {
    return null
  }
  const buffer = new Uint8Array(total + 1)
  buffer[0] = total
  let offset = 1
  ssidBytes.forEach(item => {
    buffer[offset] = item
    offset += 1
  })
  buffer[offset] = 0
  offset += 1
  passBytes.forEach(item => {
    buffer[offset] = item
    offset += 1
  })
  return buffer
}

function chunkWifiCredentials(buffer) {
  const result = []
  const view = buffer instanceof Uint8Array ? buffer : new Uint8Array(buffer)
  const total = view.byteLength
  let cursor = 0
  while (cursor < total) {
    // 首片多带 1 字节 total 头，仍控制在单包 ATT 负载内（默认 MTU 23）
    const budget = cursor === 0 ? WIFI_CRED_CHUNK_PAYLOAD + 1 : WIFI_CRED_CHUNK_PAYLOAD
    const end = Math.min(cursor + budget, total)
    // 必须转 ArrayBuffer：wx.writeBLECharacteristicValue 在新版基础库严格校验
    // value 类型，传 Uint8Array 视图会判 parameter error（iOS 真机必踩）。
    // 用 .slice() 复制出独立的 ArrayBuffer，避免下游拿到整个底层 buffer。
    result.push(view.subarray(cursor, end).slice().buffer)
    cursor = end
  }
  return result
}

module.exports = {
  WIFI_CRED_CHUNK_PAYLOAD,
  WIFI_CRED_MAX_LEN,
  canSubmitWifi,
  stringToUtf8Bytes,
  encodeWifiCredentials,
  chunkWifiCredentials
}
