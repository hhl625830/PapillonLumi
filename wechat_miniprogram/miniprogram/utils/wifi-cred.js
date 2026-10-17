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

// ⚠️ 以下两个上限的口径是**字节**，不是字符。
// 固件 main/nest_wifi.h:13-14 的 NEST_WIFI_SSID_LEN 33 / NEST_WIFI_PASS_LEN 65 是
// **含结尾 NUL 的数组长度**，即可用内容 32 / 64 字节。中文一个字 3 字节，所以
// SSID 超过 10 个汉字、密码超过 21 个汉字设备就会拒。
//
// 而 wxml 的 maxlength 数的是字符，两侧口径不一致时症状最坏：手机侧前几片写入
// 成功、最后一片被设备判超长，界面上只看到「下发失败」，用户无从判断是长度问题
// （P2 审计 P0 #3）。所以字节校验必须与设备同口径，且拦在手机侧。
const WIFI_SSID_MAX_BYTES = 32
const WIFI_PASSWORD_MAX_BYTES = 64

// 「下发凭据」按钮可用性的唯一判定源：手机侧草稿是否填全。
// 视图构建与输入回调共用，避免两处各写一份密码长度规则。
function canSubmitWifi(ssid, password) {
  if (!ssid || !password || password.length < 8) {
    return false
  }
  // 长度按**字节**判，不按字符：字符数过关而字节超限时必须拦在手机侧，不能指望
  // 设备侧拒绝 —— 设备拒的是最后一片，界面表现是「下发失败」，看不出是长度问题。
  return stringToUtf8Bytes(ssid).length <= WIFI_SSID_MAX_BYTES &&
    stringToUtf8Bytes(password).length <= WIFI_PASSWORD_MAX_BYTES
}

// 把输入裁到 maxBytes 字节以内，按 UTF-8 字符边界裁（不会切出半个汉字），
// 返回 { text, truncated }。让它「打不进去」比让它「打进去再报错」好：
// 后者正是设备侧拒最后一片的成因。
function clampToUtf8Bytes(text, maxBytes) {
  const source = text || ''
  if (stringToUtf8Bytes(source).length <= maxBytes) {
    return { text: source, truncated: false }
  }
  let out = ''
  let used = 0
  // for...of 按码点迭代，emoji / 代理对不会被拆成两半
  for (const ch of source) {
    const size = stringToUtf8Bytes(ch).length
    if (used + size > maxBytes) {
      break
    }
    out += ch
    used += size
  }
  return { text: out, truncated: out !== source }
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
  WIFI_SSID_MAX_BYTES,
  WIFI_PASSWORD_MAX_BYTES,
  canSubmitWifi,
  clampToUtf8Bytes,
  stringToUtf8Bytes,
  encodeWifiCredentials,
  chunkWifiCredentials
}
