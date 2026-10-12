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

console.log(`\n结果: ${pass} 通过 / ${fail} 失败 ${fail === 0 ? 'OK' : 'FAIL'}`)
process.exit(fail === 0 ? 0 : 1)
