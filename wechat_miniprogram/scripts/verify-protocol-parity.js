/**
 * 小程序 ↔ 电子蝴蝶固件（papillon_wing）BLE 协议对账。
 *
 * 为什么要有这个脚本：协议常量在仓库两侧各存一份（小程序 utils/ble-protocol.js，
 * 固件 papillon_ble.h/.c）。任何一侧改了命令码、载荷长度、状态包偏移或标志位，
 * 另一侧不会报错，只会表现成"点了没反应/读数不对"。这类漂移靠读代码很难发现，
 * 靠真机试要一轮烧录。这里把两侧常量**从源码里抽出来**逐项比对，秒级出结果。
 *
 * 纪律：只抽取，不复刻。断言用的期望值要么从对侧源码解析得来，要么是下面显式
 * 写出的语义映射表（EXPECTED_*），绝不在测试里手抄一份"应该是对的"常量。
 *
 * 运行：node scripts/verify-protocol-parity.js
 */
const fs = require('fs')
const path = require('path')

const MP = path.join(__dirname, '..', 'miniprogram')
const FW = path.join(__dirname, '..', '..', 'papillon_wing', 'main')

if (!fs.existsSync(FW)) {
  console.log(`跳过：未找到固件目录 ${FW}`)
  process.exit(0)
}

const proto = require(path.join(MP, 'utils/ble-protocol.js'))
const read = p => fs.readFileSync(p, 'utf8')
const fwH = read(path.join(FW, 'papillon_ble.h'))
const fwC = read(path.join(FW, 'papillon_ble.c'))
const fwEffectsH = read(path.join(FW, 'papillon_effects.h'))
const fwApp = read(path.join(FW, 'app_main.c'))
const mpBle = read(path.join(MP, 'mixins/page-ble.js'))

/* ---------------- 断言器 ---------------- */
let pass = 0
let fail = 0
function chk(label, got, want) {
  const ok = String(got) === String(want)
  ok ? pass++ : fail++
  console.log(`${ok ? '  OK  ' : '  FAIL'} ${String(label).padEnd(46)} got=${String(got).padEnd(22)} want=${want}`)
  return ok
}

/* ---------------- 固件侧抽取 ---------------- */

// enum PAPILLON_BLE_CMD_X = 0xNN
function fwEnum(src, prefix) {
  const out = {}
  const re = new RegExp(prefix + '(\\w+)\\s*=\\s*(0x[0-9a-fA-F]+|\\d+)', 'g')
  let m
  while ((m = re.exec(src))) {
    out[m[1]] = Number(m[2])
  }
  return out
}
const FW_CMD = fwEnum(fwH, 'PAPILLON_BLE_CMD_')
const FW_MODE = fwEnum(fwH, 'PAPILLON_BLE_MODE_')
const FW_ACK = fwEnum(fwH, 'PAPILLON_BLE_ACK_')

// 固件：命令 → 载荷长度。从 papillon_ble_parse_command 的 switch 里按 case 分段取
// 该 case 之后第一条长度约束（data_len != N / return data_len == N）。
function fwCmdLengths(src) {
  const body = src.slice(src.indexOf('bool papillon_ble_parse_command'))
  // ⚠️ 固件把长度相同的命令写成 fallthrough：
  //      case PAPILLON_BLE_CMD_SET_TEMPERATURE_OFFSET:
  //      case PAPILLON_BLE_CMD_SET_HUMIDITY_OFFSET:
  //          if (data_len != 3) { ... }
  //    按 case 切段后，第一个 case 的段里**没有**长度判断（它在下一个 case 之后），
  //    早期实现直接记成 null，于是偏移/色标/告警阈值三条被误报成"固件侧缺失"。
  //    这里识别 fallthrough（段内只有 `NAME:` 标签、没有语句）并向后继承长度。
  const entries = body.split(/case\s+PAPILLON_BLE_CMD_/).slice(1).map(part => {
    const m = part.match(/^(\w+)/)
    if (!m) return null
    const seg = part.slice(m[1].length).split(/\n\s*default:/)[0]
    const len = seg.match(/data_len\s*(!=|==)\s*(\d+)/)
    const fallthrough = seg.replace(/:/, '').trim() === ''
    return { name: m[1], len: len ? Number(len[2]) : null, fallthrough }
  }).filter(Boolean)

  for (let i = entries.length - 2; i >= 0; i--) {
    if (entries[i].len === null && entries[i].fallthrough) {
      entries[i].len = entries[i + 1].len
    }
  }

  const out = {}
  entries.forEach(e => {
    out[e.name] = { len: e.len }
  })
  return out
}
const FW_LEN = fwCmdLengths(fwC)

// 固件：STATUS_FLAG_X = BITn（定义在 app_main.c）
function fwFlags(src, prefix, bitAware) {
  const out = {}
  const re = new RegExp('#define\\s+' + prefix + '(\\w+)\\s+(BIT(\\d+)|0x[0-9a-fA-F]+|\\d+)', 'g')
  let m
  while ((m = re.exec(src))) {
    const raw = m[2]
    out[m[1]] = bitAware && m[3] !== undefined ? (1 << Number(m[3])) : Number(raw)
  }
  return out
}
const FW_STATUS_FLAGS = fwFlags(fwApp, 'STATUS_FLAG_', true)
const FW_ENV_FLAGS = fwFlags(fwEffectsH, 'PAPILLON_ENV_ALERT_FLAG_', false)
const FW_WIFI_FLAGS = fwFlags(fwH, 'PAPILLON_BLE_WIFI_STATUS_', false)

// 固件：状态包索引 → 字段。
// ⚠️ 不能要求 `= status->x` 紧邻：16 位字段写成
//    `s_status_packet[5] = (uint8_t)(status->temperature_c_x100 & 0xff);`
//    中间隔着强转与掩码，早期正则在这里静默抽不到（表现为"字段缺失"）。
const FW_LAYOUT = {}
{
  const re = /s_status_packet\[(\d+)\]\s*=\s*[^;]*?status->(\w+)/g
  let m
  while ((m = re.exec(fwC))) {
    FW_LAYOUT[Number(m[1])] = m[2]
  }
}

// 固件：UUID。BLE_UUID128_INIT(TAIL, a, b, 0x7d, 0x9f) —— 参数是内存序，
// UUID 字符串是内存序的逆序，故常量前缀 = 9f7d + b + a。
const FW_UUID = {}
{
  const re = /static\s+ble_uuid128_t\s+s_(\w+)_uuid\s*=\s*\n?\s*BLE_UUID128_INIT\(PAPILLON_BLE_UUID_TAIL,\s*(0x[0-9a-fA-F]+),\s*(0x[0-9a-fA-F]+)/g
  let m
  while ((m = re.exec(fwC))) {
    const a = Number(m[2])
    const b = Number(m[3])
    const hex = v => v.toString(16).padStart(2, '0')
    FW_UUID[m[1]] = `9f7d${hex(b)}${hex(a)}-3d5a-4f6b-9f8d-8b6f3a2c0001`
  }
}

/* ---------------- 小程序侧抽取 ---------------- */
const MP_LAYOUT = {}
{
  // const xxx = <表达式> view.getUint8(N) …
  // ⚠️ 表达式不能直接要求紧跟 `view.get`：带长度门禁的字段写成三元
  //    `const x = hasOffsets ? view.getInt16(10, true) : …`，
  //    早期正则只吃 `= view.get` 的直连形式，三元字段全被静默漏掉。
  //    用 [^;]*? 吃掉到分号前的任意表达式（三元内部不含分号）。
  // 再收紧一层：中间表达式不许跨行（[^;] 会吃换行，会把后一个 const 的
  // view.get 算到前一个变量头上，索引就被后面出现的解析覆盖了）。
  const re = /const\s+(\w+)\s*=\s*([^;\n]*?)view\.get(?:Uint8|Uint16|Int16)\(\s*(\d+)/g
  let m
  while ((m = re.exec(mpBle))) {
    MP_LAYOUT[Number(m[3])] = m[1]
  }
}

/* ---------------- 语义映射：两侧命名不同，靠这张表对上 ---------------- */

// 小程序命令名 → 固件枚举名
const CMD_NAME_MAP = {
  off: 'OFF',
  full: 'FULL_WHITE',
  scan: 'SCAN',
  rainbow: 'RAINBOW',
  requestStatus: 'REQUEST_STATUS',
  demo: 'DEMO',
  default: 'DEFAULT',
  planetMercury: 'PLANET_MERCURY',
  planetVenus: 'PLANET_VENUS',
  planetEarth: 'PLANET_EARTH',
  planetMars: 'PLANET_MARS',
  planetJupiter: 'PLANET_JUPITER',
  planetSaturn: 'PLANET_SATURN',
  planetUranus: 'PLANET_URANUS',
  planetNeptune: 'PLANET_NEPTUNE',
  planetPluto: 'PLANET_PLUTO',
  complementary: 'COMPLEMENTARY',
  sunrise: 'SUNRISE',
  sunset: 'SUNSET',
  music: 'MUSIC_MODE',
  wave: 'WAVE',
  jellyfish: 'JELLYFISH',
  aurora: 'AURORA',
  meteor: 'METEOR'
}

// 带参命令：小程序 PARAM_COMMANDS 的 name → 固件枚举名
const PARAM_NAME_MAP = {
  setColor: 'SET_COLOR',
  setBrightness: 'SET_BRIGHTNESS',
  setTemperatureOffset: 'SET_TEMPERATURE_OFFSET',
  setHumidityOffset: 'SET_HUMIDITY_OFFSET',
  setTemperatureColorStop: 'SET_TEMPERATURE_COLOR_STOP',
  setHumidityColorStop: 'SET_HUMIDITY_COLOR_STOP',
  setTemperatureWarnC: 'SET_TEMP_WARN_C',
  setHumidityWarnPercent: 'SET_HUM_WARN_PERCENT',
  setMusicEnergy: 'MUSIC_ENERGY'
}

// 状态包：索引 → [固件字段名, 小程序变量前缀]
const EXPECTED_STATUS_LAYOUT = {
  0: ['(版本常量)', 'version'],
  1: ['mode', 'mode'],
  2: ['brightness', 'brightness'],
  3: ['current_led_a', 'ledA'],
  4: ['current_led_b', 'ledB'],
  5: ['temperature_c_x100', 'temperature'],
  7: ['humidity_percent_x100', 'humidity'],
  9: ['flags', 'flags'],
  10: ['temperature_offset_x100', 'temperatureOffsetX100'],
  12: ['humidity_offset_x100', 'humidityOffsetX100'],
  14: ['env_alert_flags', 'envAlertFlags'],
  15: ['wifi_status', 'wifiStatusByte'],
  16: ['fw_major', 'statusFwMajor'],
  17: ['fw_minor', 'statusFwMinor'],
  18: ['fw_patch', 'statusFwPatch']
}

const FLAG_MAP = {
  sensorAvailable: 'SENSOR_AVAILABLE',
  sensorReadOk: 'SENSOR_READ_OK',
  bleConnected: 'BLE_CONNECTED',
  notifyEnabled: 'NOTIFY_ENABLED',
  filterReady: 'SENSOR_FILTER_READY',
  temperatureWarning: 'TEMPERATURE_WARNING',
  humidityWarning: 'HUMIDITY_WARNING',
  nightAsleep: 'NIGHT_ASLEEP'
}
const ENV_MAP = {
  temperatureActive: 'TEMPERATURE_ACTIVE',
  humidityActive: 'HUMIDITY_ACTIVE',
  fastFlash: 'FAST_FLASH'
}
const WIFI_MAP = {
  credReceived: 'CRED_RECEIVED',
  connected: 'CONNECTED',
  credSaved: 'CRED_SAVED',
  error: 'ERROR'
}
const UUID_MAP = {
  service: proto.SERVICE_UUID,
  status: proto.STATUS_UUID,
  command: proto.COMMAND_UUID,
  ack: proto.ACK_UUID,
  device_info: proto.DEVICE_INFO_UUID,
  wifi_cred: proto.WIFI_CRED_UUID,
  fw_version: proto.FW_VERSION_UUID
}

/* ---------------- 对账 ---------------- */
console.log('\n[1] 命令码（小程序 COMMANDS ↔ 固件 PAPILLON_BLE_CMD_*）')
Object.keys(CMD_NAME_MAP).forEach(mpName => {
  const fwName = CMD_NAME_MAP[mpName]
  const mpVal = proto.COMMANDS[mpName] && proto.COMMANDS[mpName][0]
  const fwVal = FW_CMD[fwName]
  chk(`cmd ${mpName} / ${fwName}`, mpVal !== undefined ? '0x' + mpVal.toString(16) : '缺失',
      fwVal !== undefined ? '0x' + fwVal.toString(16) : '缺失')
})
// 固件有、小程序无的命令（带参命令走 PARAM_COMMANDS，不在这里报缺失）
const fwOnly = Object.keys(FW_CMD).filter(k => {
  const mpSide = Object.values(CMD_NAME_MAP).includes(k) || Object.values(PARAM_NAME_MAP).includes(k)
  return !mpSide && k !== 'SET_SUN_TIMES'
})
if (fwOnly.length) {
  console.log(`  NOTE 固件独有命令（小程序未使用）：${fwOnly.join(', ')}`)
}

console.log('\n[2] 带参命令载荷长度（小程序 PARAM_COMMANDS ↔ 固件 data_len 校验）')
Object.keys(proto.PARAM_COMMANDS).forEach(cmdId => {
  const spec = proto.PARAM_COMMANDS[cmdId]
  const fwName = PARAM_NAME_MAP[spec.name]
  if (!fwName) {
    console.log(`  NOTE 小程序 ${spec.name} 在固件侧找不到对应枚举`)
    return
  }
  const fwLen = FW_LEN[fwName]
  chk(`len ${spec.name} / ${fwName}`, spec.len, fwLen ? fwLen.len : '缺失')
})

console.log('\n[3] 灯效 mode 号（小程序 MODE_TEXT ↔ 固件 papillon_ble_mode_t）')
const fwModeVals = Object.values(FW_MODE)
Object.keys(proto.MODE_TEXT).forEach(m => {
  chk(`mode ${m} (${proto.MODE_TEXT[m]})`, fwModeVals.includes(Number(m)), true)
})
const mpModes = Object.keys(proto.MODE_TEXT).map(Number)
const fwOnlyModes = fwModeVals.filter(v => !mpModes.includes(v))
chk('固件无小程序未定义的 mode', fwOnlyModes.length ? fwOnlyModes.join(',') : '无', '无')

console.log('\n[4] 状态包字段布局（索引 → 字段）')
Object.keys(EXPECTED_STATUS_LAYOUT).forEach(idx => {
  const [fwField, mpField] = EXPECTED_STATUS_LAYOUT[idx]
  const fwActual = FW_LAYOUT[idx]
  const mpActual = MP_LAYOUT[idx]
  if (fwField !== '(版本常量)') {
    chk(`[${idx}] 固件字段`, fwActual, fwField)
  }
  chk(`[${idx}] 小程序解析`, mpActual, mpField)
})
console.log(`  NOTE 固件写入的索引：${Object.keys(FW_LAYOUT).join(', ')}`)
console.log(`  NOTE 小程序解析的索引：${Object.keys(MP_LAYOUT).join(', ')}`)

console.log('\n[5] 状态 flags 位（小程序 STATUS_FLAGS ↔ 固件 STATUS_FLAG_*）')
Object.keys(FLAG_MAP).forEach(mpName => {
  const fwName = FLAG_MAP[mpName]
  chk(`flag ${mpName} / ${fwName}`, '0x' + proto.STATUS_FLAGS[mpName].toString(16),
      '0x' + (FW_STATUS_FLAGS[fwName] === undefined ? '缺失' : FW_STATUS_FLAGS[fwName].toString(16)))
})

console.log('\n[6] 环境告警位 / Wi-Fi 状态位 / ACK 码')
Object.keys(ENV_MAP).forEach(k => {
  chk(`env ${k}`, '0x' + proto.ENV_ALERT_FLAGS[k].toString(16), '0x' + FW_ENV_FLAGS[ENV_MAP[k]].toString(16))
})
Object.keys(WIFI_MAP).forEach(k => {
  chk(`wifi ${k}`, '0x' + proto.WIFI_STATUS[k].toString(16), '0x' + FW_WIFI_FLAGS[WIFI_MAP[k]].toString(16))
})
Object.keys(proto.ACK_STATUS_TEXT).forEach(code => {
  chk(`ack 0x${Number(code).toString(16)} ${proto.ACK_STATUS_TEXT[code]}`, FW_ACK[Object.keys(FW_ACK).find(k => FW_ACK[k] === Number(code))] !== undefined, true)
})

console.log('\n[7] GATT UUID（小程序常量 ↔ 固件 BLE_UUID128_INIT）')
Object.keys(UUID_MAP).forEach(k => {
  chk(`uuid ${k}`, UUID_MAP[k], FW_UUID[k] || '缺失')
})

/* ================================================================
 * [8]-[13] 终端（papillon_nest）配网服务对账
 *
 * 与上面 [1]-[7] 是**两条互不相干的链路**：蝴蝶走 9f7d0001 段，终端走 9f7d0010 段。
 * 并进同一个脚本的理由和上面完全一样 —— 协议常量两侧各存一份，任一侧改了 UUID、
 * 状态号、标志位或长度口径都不会报错，只会表现成「配网看着成功、终端永远连不上」
 * 或者状态文案全错，靠读代码很难发现、靠真机试要一轮烧录。
 *
 * 落地前这一段是空的（P2 审计 #7：全脚本 NEST 零命中），本次手工对账的结论没有
 * 回归网兜着 —— 这次补上。
 * ================================================================ */
const NEST_FW = path.join(__dirname, '..', '..', 'papillon_nest', 'main')
if (!fs.existsSync(NEST_FW)) {
  console.log(`\n跳过终端对账：未找到固件目录 ${NEST_FW}`)
} else {
  const fwProvC = read(path.join(NEST_FW, 'nest_wifi_prov.c'))
  const fwWifiH = read(path.join(NEST_FW, 'nest_wifi.h'))
  const mpNest = read(path.join(MP, 'pages/nest-provision/index.js'))
  const mpProtoSrc = read(path.join(MP, 'utils/ble-protocol.js'))
  const mpCredSrc = read(path.join(MP, 'utils/wifi-cred.js'))

  /* 固件 UUID：NEST_PROV_UUID_INIT(seq) 展开成 16 字节内存序，seq 占其中一位，
   * 而 UUID 字符串是内存序的**逆序**。所以必须把宏体整个读出来再逐位代入，
   * 不能只抄一个「应该是」的前缀 —— 那正是这类脚本最容易退化成的地方。 */
  const NEST_FW_UUID = {}
  {
    const macro = fwProvC.match(
      /#define\s+NEST_PROV_UUID_INIT\((\w+)\)\s*\\\s*BLE_UUID128_INIT\(([\s\S]*?)\)/
    )
    if (macro) {
      const seqName = macro[1]
      const tokens = macro[2].replace(/\\\s*/g, ' ').split(',').map(s => s.trim()).filter(Boolean)
      const re = /static\s+const\s+ble_uuid128_t\s+s_(\w+)_uuid\s*=\s*NEST_PROV_UUID_INIT\((0x[0-9a-fA-F]+|\d+)\)/g
      let m
      while ((m = re.exec(fwProvC))) {
        const bytes = tokens.map(t => (t === seqName ? Number(m[2]) : Number(t)))
        const hex = bytes.reverse().map(b => b.toString(16).padStart(2, '0')).join('')
        NEST_FW_UUID[m[1]] = `${hex.slice(0, 8)}-${hex.slice(8, 12)}-${hex.slice(12, 16)}-${hex.slice(16, 20)}-${hex.slice(20)}`
      }
    }
  }

  // 小程序常量历史上在两处各存一份（配网页 + ble-protocol.js，P2 #8），所以两边都读：
  // 只比对「取到的那一份」会让改一处漏一处的漂移各错一半、两边都对不上却看不出来。
  const grab = (src, name) => {
    const m = src.match(new RegExp('(?:const\\s+' + name + '\\s*=\\s*)(0x[0-9a-fA-F]+|\\d+|\'[^\']+\')'))
    return m ? m[1].replace(/'/g, '') : null
  }
  const fromEither = name => ({ page: grab(mpNest, name), proto: grab(mpProtoSrc, name) })

  console.log('\n[8] 终端 GATT UUID（小程序常量 ↔ 固件 NEST_PROV_UUID_INIT）')
  const NEST_UUID_NAMES = {
    service: 'NEST_PROV_SERVICE_UUID',
    cred: 'NEST_PROV_CRED_UUID',
    status: 'NEST_PROV_STATUS_UUID',
    ssid: 'NEST_PROV_SSID_UUID',
    // 固件信息（0x16）/ 固件控制（0x15）：OTA 控制面。这两条只有 ble-protocol.js
    // 里有常量（配网页本迭代不加 OTA），所以 fromEither 取到的是 proto 那一份。
    // 键名必须与固件侧 `s_<key>_uuid` 的后缀一致（脚本按它取 NEST_FW_UUID[key]）。
    info: 'NEST_PROV_FW_INFO_UUID',
    ctrl: 'NEST_PROV_FW_CTRL_UUID'
  }
  Object.keys(NEST_UUID_NAMES).forEach(k => {
    const got = fromEither(NEST_UUID_NAMES[k])
    const value = got.page !== null ? got.page : got.proto
    chk(`nest uuid ${k}`, value === null ? '缺失' : value, NEST_FW_UUID[k] || '缺失')
    if (got.page !== null && got.proto !== null && got.page !== got.proto) {
      fail++
      console.log(`  FAIL ${NEST_UUID_NAMES[k]} 在配网页与 ble-protocol.js 中取值不同：${got.page} vs ${got.proto}`)
    }
  })

  console.log('\n[9] 终端状态包布局（4 字节：state / flags / rssi / reject）')
  const NEST_FW_LAYOUT = {}
  {
    const start = fwProvC.indexOf('static void build_status_packet')
    const body = fwProvC.slice(start)
    const end = body.indexOf('\n}')
    const re = /out\[(\d+)\]\s*=\s*([^;]+);/g
    let m
    while ((m = re.exec(body.slice(0, end)))) {
      NEST_FW_LAYOUT[Number(m[1])] = m[2].trim()
    }
  }
  const NEST_MP_LAYOUT = {}
  {
    const start = mpNest.indexOf('function parseStatusPacket')
    const body = mpNest.slice(start)
    const end = body.indexOf('\n}')
    const seg = body.slice(0, end)
    let m
    const re1 = /(\w+):\s*view\[(\d+)\]/g
    while ((m = re1.exec(seg))) { NEST_MP_LAYOUT[Number(m[2])] = m[1] }
    const re2 = /const\s+(\w+)\s*=\s*view\[(\d+)\]/g
    while ((m = re2.exec(seg))) { NEST_MP_LAYOUT[Number(m[2])] = m[1] }
  }
  // [索引] → [固件写入值里应含有的关键字, 小程序侧的变量名]
  // 第 4 字节的 reject 一度是「固件写了、小程序不读」（P2 #12）：那时这里期望
  // '未解析'，靠一条 FAIL 把缺口顶在脸上；小程序补上解析后期望同步改成 'reject'。
  const EXPECTED_NEST_LAYOUT = {
    0: ['state', 'state'],
    1: ['flags', 'flags'],
    2: ['rssi', 'rssiRaw'],
    3: ['reject', 'reject']
  }
  Object.keys(EXPECTED_NEST_LAYOUT).forEach(idx => {
    const fwKey = EXPECTED_NEST_LAYOUT[idx][0]
    const mpKey = EXPECTED_NEST_LAYOUT[idx][1]
    const fwVal = NEST_FW_LAYOUT[idx]
    chk(`nest [${idx}] 固件写入含 ${fwKey}`, fwVal ? String(fwVal.toLowerCase().indexOf(fwKey) >= 0) : '缺失', 'true')
    chk(`nest [${idx}] 小程序解析`, NEST_MP_LAYOUT[idx] || '未解析', mpKey)
  })

  console.log('\n[10] 终端 Wi-Fi 状态号（小程序 STATE_* ↔ 固件 nest_wifi_state_t）')
  const NEST_FW_STATE = {}
  {
    // 枚举带隐式递增（只有首项写 = 0），必须顺序推导；只抓 "NAME = N" 会把
    // IDLE / CONNECTING / CONNECTED / FAILED 全当成缺失。
    const m = fwWifiH.match(/typedef enum \{([\s\S]*?)\}\s*nest_wifi_state_t;/)
    if (m) {
      let next = 0
      m[1].split(',').forEach(raw => {
        const t = raw.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/.*/g, '').trim()
        const kv = t.match(/^(NEST_WIFI_STATE_\w+)\s*(?:=\s*(\d+))?$/)
        if (!kv) return
        const val = kv[2] !== undefined ? Number(kv[2]) : next
        NEST_FW_STATE[kv[1].replace('NEST_WIFI_STATE_', '')] = val
        next = val + 1
      })
    }
  }
  Object.keys(NEST_FW_STATE).forEach(name => {
    const mp = mpNest.match(new RegExp('const\\s+STATE_' + name + '\\s*=\\s*(\\d+)'))
    chk(`nest state ${name}`, mp ? mp[1] : '缺失', String(NEST_FW_STATE[name]))
  })

  console.log('\n[11] 终端状态包 flags 位 / RSSI 哨兵 / 拒绝原因码')
  const numFrom = (src, re) => {
    const m = src.match(re)
    return m ? Number(m[1]) : undefined
  }
  ;['CRED_SAVED', 'BLOB_RECEIVED', 'STORE_FAILED'].forEach(name => {
    const fw = numFrom(fwProvC, new RegExp('#define\\s+NEST_PROV_FLAG_' + name + '\\s+(0x[0-9a-fA-F]+|\\d+)'))
    const mp = numFrom(mpNest, new RegExp('const\\s+FLAG_' + name + '\\s*=\\s*(0x[0-9a-fA-F]+|\\d+)'))
    chk(`nest flag ${name}`, mp === undefined ? '缺失' : '0x' + mp.toString(16),
        fw === undefined ? '缺失' : '0x' + fw.toString(16))
  })
  const fwRssi = numFrom(fwProvC, /#define\s+NEST_PROV_RSSI_UNKNOWN\s+(0x[0-9a-fA-F]+|\d+)/)
  const mpRssi = numFrom(mpNest, /const\s+RSSI_UNKNOWN\s*=\s*(0x[0-9a-fA-F]+|\d+)/)
  chk('nest rssi 哨兵', mpRssi === undefined ? '缺失' : '0x' + mpRssi.toString(16),
      fwRssi === undefined ? '缺失' : '0x' + fwRssi.toString(16))
  // 拒绝码：固件新增了「超长 / 格式错」两种，小程序没有常量可对，只做现状播报。
  ;['NONE', 'TOO_LONG', 'MALFORMED'].forEach(name => {
    const fw = fwProvC.match(new RegExp('#define\\s+NEST_PROV_REJECT_' + name + '\\s+(\\d+)'))
    console.log(`  NOTE 固件拒绝码 ${name} = ${fw ? fw[1] : '缺失'}`)
  })
  console.log(`  NOTE 小程序是否解析状态包第 4 字节（reject）：${/reject/.test(mpNest) ? '是' : '否 —— 用户只会看到「下发失败」，分不清是超长还是格式错'}`)

  console.log('\n[12] 凭据长度口径（字节，不是字符）')
  // 固件 NEST_WIFI_SSID_LEN / PASS_LEN 是**含结尾 NUL 的数组长度**，可用内容要减 1。
  // 小程序按字符限长、设备按字节校验，两侧口径一旦漂移，症状是前几片写入成功、
  // 最后一片被拒（P2 审计 P0 #3）。
  const fwSsid = fwWifiH.match(/#define\s+NEST_WIFI_SSID_LEN\s+(\d+)/)
  const fwPass = fwWifiH.match(/#define\s+NEST_WIFI_PASS_LEN\s+(\d+)/)
  chk('SSID 上限（字节）', grab(mpCredSrc, 'WIFI_SSID_MAX_BYTES') || '缺失',
      fwSsid ? String(Number(fwSsid[1]) - 1) : '缺失')
  chk('密码上限（字节）', grab(mpCredSrc, 'WIFI_PASSWORD_MAX_BYTES') || '缺失',
      fwPass ? String(Number(fwPass[1]) - 1) : '缺失')

  /* [13] 固件信息串格式 / OTA 控制命令。
   * 两侧的「段数」必须一致：小程序按 '|' split 后要求恰好三段，固件多写或少写一个
   * '|' 都会让 parseFirmwareInfo 返回 null —— 表现是「读不到版本、没有升级入口」，
   * 不报错、不崩，最难查。 */
  console.log('\n[13] 终端固件信息串 / OTA 控制命令（0x04 = START_WIFI_PULL）')
  const infoFmt = (fwProvC.match(/snprintf\(buf,\s*sizeof\(buf\),\s*"([^"]*)"/) || [])[1]
  const infoSeps = infoFmt ? (infoFmt.match(/\|/g) || []).length : undefined
  /* 固件会在末尾追加第 4 段 target（nest_ota_target_version()，见 nest_ota.c:736），
   * 没有升级在进行时它是空串。前三个字段位置不变，所以 2 个（3 段）或 3 个
   * （4 段）分隔符都合法 —— 直接断言 2 会把这个合法形态报成漂移。
   * 小程序 parseFirmwareInfo 相应接受 3 或 4 段。 */
  const wantSeps = infoSeps === 3 ? 3 : 2
  chk('固件信息串的 "|" 个数（3 段=2；含 target 的 4 段=3）',
      infoSeps === undefined ? '缺失' : infoSeps, wantSeps)
  const mpSeps = (String(proto.NEST_FW_INFO_SEPARATOR).match(/\|/g) || []).length
  chk('小程序分隔符常量含 "|"', mpSeps, 1)
  /* sha 的长度口径最容易错：固件取 app_elf_sha256 前 16 字节、按 %02x 展开 = 32 个
   * hex 字符，而口头/示例常写成 16 位。若小程序按 16 字符校验，真机永远解析失败
   * （读不到版本 → 没有升级入口，且不报错）。这里从固件循环边界推出来再喂给解析器。 */
  const mpNestOta = require(path.join(MP, 'utils/nest-ota.js'))
  const shaBytes = (fwProvC.match(/for \(int i = 0; i < (\d+); i\+\+\) \{\s*\n\s*snprintf\(&sha_hex/) || [])[1]
  const shaHexLen = shaBytes === undefined ? undefined : Number(shaBytes) * 2
  chk('固件 sha 的 hex 字符数（字节数 × 2）', shaHexLen === undefined ? '缺失' : shaHexLen, 32)
  chk('小程序解析器接受该长度', shaHexLen === undefined ? '缺失' : mpNestOta.isFirmwareSha('a'.repeat(shaHexLen)), true)
  /* 端到端：按固件**当前**的段数和 sha 长度拼一条真实形态的信息串喂给解析器。
   * 上面几条是逐字段比对，这条才是"拼起来真能解析" —— 段数漂移最早就是靠它
   * 才暴露的（固件加了 target 段而解析器仍严格要 3 段，读不到版本 → 没有升级
   * 入口，且不报错）。 */
  if (infoSeps !== undefined && shaHexLen !== undefined) {
    const segs = ['1.0.0', 'Oct 17 2026 17:00:59', 'a'.repeat(shaHexLen)]
    while (segs.length <= infoSeps) {
      segs.push('')
    }
    const parsed = mpNestOta.parseFirmwareInfo(segs.join('|'))
    chk(`小程序能解析固件的 ${infoSeps + 1} 段信息串`, parsed !== null, true)
  }

  /* 控制 opcode：固件 `handle_ota_ctrl` 按 data[0] 分派。两边一旦写岔（例如固件把
   * Wi-Fi 触发挂在 0x01 上、小程序发 0x04），写请求只会静默失败或走错分支 ——
   * 所以这里做硬断言，而不是播报。
   *
   * ⚠️ 锚点刻意放宽：把源码切成「每个 `data[0] == X) {` → 下一个分支开头」的段，
   * 取**段内**提到 START_WIFI_PULL 的那个分支。早期版本把整行字面串（含行内注释）
   * 当锚点，一旦这行被改写成多行、注释挪进块内、或 0x04 换成具名宏，gate 就会为纯
   * 排版原因变红 —— 那种断言最后必然被 `|| true` 掉（AGENTS §4 记过这个失败模式）。
   * 按段找而不是「后 N 字符内」：后者会先命中 0x03 分支再跨进 0x04 的注释，把
   * ABORT 的 3 误当成触发 opcode（实测踩过一次）。opcode 的数值仍逐值比对。 */
  let fwWifiPull = '缺失'
  const ctrlBranches = [...fwProvC.matchAll(/data\[0\]\s*==\s*(0x[0-9a-fA-F]+|[A-Z][A-Z0-9_]+)\s*\)\s*\{/g)]
  for (let i = 0; i < ctrlBranches.length; i++) {
    const start = ctrlBranches[i].index
    const end = i + 1 < ctrlBranches.length ? ctrlBranches[i + 1].index : start + 2000
    if (!/START_WIFI_PULL/.test(fwProvC.slice(start, end))) {
      continue
    }
    const token = ctrlBranches[i][1]
    if (/^0x/.test(token)) {
      fwWifiPull = Number(token)
    } else {
      // 允许把 0x04 换成具名宏：回查宏定义再取值（找不到就报「缺失」）。
      const def = `${fwProvC}\n${read(path.join(NEST_FW, 'nest_wifi_prov.h'))}`
        .match(new RegExp('#define\\s+' + token + '\\s+(0x[0-9a-fA-F]+|\\d+)'))
      fwWifiPull = def ? Number(def[1]) : '缺失'
    }
    break
  }
  chk('固件 START_WIFI_PULL 的 opcode', fwWifiPull, proto.NEST_PROV_FW_CMD.START_WIFI_PULL)

  /* 0x15 状态包 error 字节：9/10/11 是 Wi-Fi 拉取路径新增的三条，语义（能不能重试）
   * 直接决定 UI 是「重试」还是「找售后」，写岔了用户会陷在无限重试里。 */
  const fwOtaH = read(path.join(NEST_FW, 'nest_ota.h'))
  const FW_OTA_ERR = fwEnum(fwOtaH, 'NEST_OTA_ERRCODE_')
  const OTA_ERR_MAP = {
    NO_CAPABILITY: 'HTTP_DISABLED',
    UNAVAILABLE: 'HTTP_UNAVAILABLE',
    FAILED: 'HTTP_FAILED'
  }
  Object.keys(OTA_ERR_MAP).forEach(mpName => {
    const fwName = OTA_ERR_MAP[mpName]
    chk(`ctrl error ${mpName} / ${fwName}`,
        mpNestOta.OTA_CTRL_ERROR[mpName] === undefined ? '缺失' : mpNestOta.OTA_CTRL_ERROR[mpName],
        FW_OTA_ERR[fwName] === undefined ? '缺失' : FW_OTA_ERR[fwName])
  })
  /* 12（内部 RAM 不足）是后加的码，固件枚举可能还没落。按**值**查而不是按枚举名查：
   * 猜一个名字当断言目标，等于把"固件怎么命名"绑进小程序，正是上轮那种「为无关改动
   * 变红」的失败模式。固件没落就只播报，落地后自动变成硬断言。 */
  const fwErr12Name = Object.keys(FW_OTA_ERR).find(k => FW_OTA_ERR[k] === mpNestOta.OTA_CTRL_ERROR.RAM_INSUFFICIENT)
  if (fwErr12Name) {
    chk(`ctrl error RAM_INSUFFICIENT / ${fwErr12Name}`,
        mpNestOta.OTA_CTRL_ERROR.RAM_INSUFFICIENT, FW_OTA_ERR[fwErr12Name])
  } else {
    console.log(`  NOTE 固件枚举里还没有 ${mpNestOta.OTA_CTRL_ERROR.RAM_INSUFFICIENT}（RAM 不足），小程序已按该值映射`)
  }

  /* 13（本次写被窗口拒绝）同上：按值查。它与 0 的区别只在"有没有证据"，不影响文案，
   * 但一旦编号被谁改成 12/14，小程序就会把「不在配网」说成「内存不足」——差的是一句
   * 让用户去重启设备的错误指令，所以值要对齐。 */
  const fwErrRejectedName = Object.keys(FW_OTA_ERR).find(
    k => FW_OTA_ERR[k] === mpNestOta.OTA_CTRL_ERROR.WRITE_REJECTED
  )
  if (fwErrRejectedName) {
    chk(`ctrl error WRITE_REJECTED / ${fwErrRejectedName}`,
        mpNestOta.OTA_CTRL_ERROR.WRITE_REJECTED, FW_OTA_ERR[fwErrRejectedName])
  } else {
    console.log(`  NOTE 固件枚举里还没有 ${mpNestOta.OTA_CTRL_ERROR.WRITE_REJECTED}（写被窗口拒绝），小程序已按该值映射`)
  }

  /* 0x15 status 包的进度偏移：小程序按 [2..5]=received / [6..9]=total 解析，固件若换序
   * 就会静默显示错进度。锚点用「pkt[N] = ...received/total」里各自**最小**的索引，
   * 不要求具体字节表达式（右移写法、循环写、helper 都能容忍）。
   *
   * 锚点是 build_ota_status 而不是 append_ota_status：后者在 2026-10-25 被拆薄，
   * 字节填充全搬进了前者，于是按旧锚点抽不到任何 pkt[N]，这条校验被静默跳过
   * （只打一行 NOTE）——协议其实没漂移，但检查已经瞎了。抽不到必须 FAIL，
   * 不能只播报：静默跳过正是这类漂移能溜进发布版的原因。 */
  const otaStatusBody = (() => {
    const start = fwProvC.indexOf('static size_t build_ota_status')
    if (start < 0) return ''
    const body = fwProvC.slice(start)
    return body.slice(0, body.indexOf('\n}'))
  })()
  const indexOfFirst = (re) => {
    const m = otaStatusBody.match(re)
    return m ? Number(m[1]) : undefined
  }
  const fwReceivedOff = indexOfFirst(/pkt\[(\d+)\]\s*=\s*[^;]*?received/)
  const fwTotalOff = indexOfFirst(/pkt\[(\d+)\]\s*=\s*[^;]*?total/)
  if (fwReceivedOff === undefined || fwTotalOff === undefined) {
    chk('status 进度偏移可抽取（build_ota_status）', false, true)
  } else {
    chk('status received 起始偏移', fwReceivedOff, mpNestOta.OTA_STATUS_RECEIVED_OFFSET)
    chk('status total 起始偏移', fwTotalOff, mpNestOta.OTA_STATUS_TOTAL_OFFSET)
  }
}

/* ================================================================
 * [14] 相框 002x 段不与蝴蝶 000x / Nest 001x 重叠（album-ble）
 *
 * 三条产品线共用一个 UUID 家族（...-3d5a-4f6b-9f8d-8b6f3a2c0001），只有序号段区分。
 * 后人「顺手统一」把相框改成 0001 或 0010 时，硬件会连到错误的 GATT 服务，
 * 症状是扫描有设备、连接成功、读写全失败 —— 靠运行时很难一眼看出是段撞了。
 * ================================================================ */
console.log('\n[14] 相框 002x 段与蝴蝶 000x / Nest 001x 不重叠')
{
  const ALBUM_NAMES = [
    'ALBUM_SVC_UUID', 'ALBUM_INFO_UUID', 'ALBUM_CRED_UUID',
    'ALBUM_STATUS_UUID', 'ALBUM_PAIR_UUID'
  ]
  const LEGACY_NAMES = [
    'SERVICE_UUID', 'STATUS_UUID', 'COMMAND_UUID', 'ACK_UUID',
    'DEVICE_INFO_UUID', 'WIFI_CRED_UUID', 'FW_VERSION_UUID',
    'NEST_PROV_SERVICE_UUID', 'NEST_PROV_CRED_UUID', 'NEST_PROV_STATUS_UUID',
    'NEST_PROV_SSID_UUID', 'NEST_PROV_FW_INFO_UUID', 'NEST_PROV_FW_CTRL_UUID'
  ]
  const albumUuids = ALBUM_NAMES.map(name => proto[name]).filter(Boolean)
  const legacyUuids = LEGACY_NAMES.map(name => proto[name]).filter(Boolean)
  const overlap = albumUuids.filter(u => legacyUuids.indexOf(u) >= 0)

  chk('相册 5 个 UUID 全部已声明', albumUuids.length, 5)
  chk('002x 与 000x/001x 无重叠', overlap.length ? overlap.join(', ') : '无', '无')
  chk('ALBUM_SVC_UUID ≠ SERVICE_UUID', proto.ALBUM_SVC_UUID !== proto.SERVICE_UUID, true)
  chk('ALBUM_SVC_UUID ≠ NEST_PROV_SERVICE_UUID', proto.ALBUM_SVC_UUID !== proto.NEST_PROV_SERVICE_UUID, true)
  ALBUM_NAMES.forEach(name => {
    chk(`${name} 落在 002x 段`, /^9f7d002[0-4]-/.test(proto[name] || ''), true)
  })
  chk('蝴蝶 SERVICE_UUID 仍在 000x 段（旧段零改动）', /^9f7d000[1-7]-/.test(proto.SERVICE_UUID), true)
  chk('Nest 服务 UUID 仍在 001x 段（旧段零改动）', /^9f7d0010-/.test(proto.NEST_PROV_SERVICE_UUID), true)
  chk('BLE_TARGET_MTU 仍为蝴蝶/Nest 的 247（未被相框 64 覆盖）', proto.BLE_TARGET_MTU, 247)
  chk('相框使用独立 ALBUM_MTU=64', proto.ALBUM_MTU, 64)
}

console.log(`\n结果: ${pass} 通过 / ${fail} 失败 ${fail === 0 ? 'OK' : 'FAIL'}`)
process.exit(fail === 0 ? 0 : 1)
