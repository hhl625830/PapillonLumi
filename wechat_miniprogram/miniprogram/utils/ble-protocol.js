// 首页 BLE 协议、UUID、命令表和时序常量。

const DEVICE_NAME = 'PAPILLON'

const SERVICE_UUID = '9f7d0001-3d5a-4f6b-9f8d-8b6f3a2c0001'

const STATUS_UUID = '9f7d0002-3d5a-4f6b-9f8d-8b6f3a2c0001'

const COMMAND_UUID = '9f7d0003-3d5a-4f6b-9f8d-8b6f3a2c0001'

// 命令应答通知：[cmd_id][ack_status][latency_ms u16 LE]
const ACK_UUID = '9f7d0004-3d5a-4f6b-9f8d-8b6f3a2c0001'

// 设备身份只读：[major][minor][patch][hw_model][boot_reason][uptime u32 LE][3 reserved]
const DEVICE_INFO_UUID = '9f7d0005-3d5a-4f6b-9f8d-8b6f3a2c0001'

const WIFI_CRED_UUID = '9f7d0006-3d5a-4f6b-9f8d-8b6f3a2c0001'

// 固件版本只读：[version_code u32 LE][major][minor][patch][build u16 LE][3 reserved]
// version_code 是**发布号**（只在固件 --release 时递增），build 是每次构建都涨的
// 构建序号。判新只比 version_code；build 仅供显示与定位具体产物。两者刻意不同源，
// 所以同一台设备可能出现 build 比 code 大的情况，这是正常的。
const FW_VERSION_UUID = '9f7d0007-3d5a-4f6b-9f8d-8b6f3a2c0001'

// ---------------------------------------------------------------------------
// papillon_nest 终端（Phase 4）· 与蝴蝶同一个 UUID 家族，但序号段不重叠。
// 终端仍然**没有** 20 字节蝴蝶状态包 / 温湿度 / LED，所以配网页与蝴蝶首页各自独立。
// 但终端**已经有固件 OTA**：控制面在本服务（写 ctrl 特征 0x04 = START_WIFI_PULL），
// 数据面由设备自己连 Wi-Fi 从 HTTPS 拉镜像 —— 与蝴蝶「BLE 发指令、设备自己下载、
// 重启后手机重连读版本号」是同一个模型。所以下面那组 OTA_* 时序常量直接复用到
// utils/nest-ota.js，不另造一套（两份口径分叉会表现成「进度条永远卡住」）。
const NEST_PROV_SERVICE_UUID = '9f7d0010-3d5a-4f6b-9f8d-8b6f3a2c0001'

// 凭据写入：[总长]SSID\0PASSWORD（分片）—— 字节格式与蝴蝶 WIFI_CRED_UUID 逐字节相同
const NEST_PROV_CRED_UUID = '9f7d0011-3d5a-4f6b-9f8d-8b6f3a2c0001'

// 配网状态（notify + read）：[state][flags][rssi][reserved]
const NEST_PROV_STATUS_UUID = '9f7d0012-3d5a-4f6b-9f8d-8b6f3a2c0001'

// 当前 SSID（read，UTF-8 变长）
const NEST_PROV_SSID_UUID = '9f7d0013-3d5a-4f6b-9f8d-8b6f3a2c0001'

// 固件信息（read，UTF-8 变长）："version|build_date|sha256(16B)"，
// 例：1.0.0|Oct 17 2026 17:00:59|90e19c9a5f3b2c8190e19c9a5f3b2c81。
// 注意末尾 sha 是 app_elf_sha256 的**前 16 字节**、按 %02x 展开 = 32 个 hex 字符
// （写成 16 位是截断示意，别按 16 字符校验）。它只作身份 / 存活校验，
// 不是完整摘要 —— 绝不能拿去和 manifest 里的 sha256(64 hex) 比较。
const NEST_PROV_FW_INFO_UUID = '9f7d0016-3d5a-4f6b-9f8d-8b6f3a2c0001'

// 固件控制（write + read + notify）：写入见 NEST_PROV_FW_CMD；读 / notify 是
// [state][progress%][received u32 LE][total u32 LE][error]，那是 **BLE 直传** 的
// 状态包。产品路径走 Wi-Fi 拉取，此时设备会停掉 BLE，收不到该 notify 属正常，
// 不能因此判升级失败。
const NEST_PROV_FW_CTRL_UUID = '9f7d0015-3d5a-4f6b-9f8d-8b6f3a2c0001'

// 固件数据（write / write-no-rsp）：BLE 直传分片，已降级为调试口，小程序**不实现**。
// （2.84 MiB 固件按 238 B/包要 12,530 包，配网窗口内跑不完，见 OTA 方案文档。）
// const NEST_PROV_FW_DATA_UUID = '9f7d0014-3d5a-4f6b-9f8d-8b6f3a2c0001'

// 固件控制命令字节。产品路径只有 START_WIFI_PULL：让设备自己连 Wi-Fi 下载。
//   0x01 START / 0x02 COMMIT / 0x03 ABORT 是 BLE 直传专用（START 要带 total_size +
//   签名），小程序不发，故此处不登记 —— 少一个"看起来能用"的名字，就少一次误用。
// 只在设备配网窗口内被接受；窗口外固件回 ATT INSUFFICIENT_AUTHOR(0x08)。
const NEST_PROV_FW_CMD = { START_WIFI_PULL: 0x04 }

// 固件信息字符串的分隔符（按它 split 成三段，见 utils/nest-ota.js）
const NEST_FW_INFO_SEPARATOR = '|'

// 设备按 phase3_3_ota.md 从 CONFIG_PAPILLON_OTA_URL 拉取固件；此处固件 URL 由
// 后台在写入 NVS/构建时注入，小程序侧仅负责触发 0x19。latestVersion 优先从
// 云函数 getFirmwareUrl 的 manifestOnly:true 模式拉（version_code + version_name），
// 仅在云端不可达且无缓存时才回退到下面的保底占位版本。
const OTA_CMD = [0x19]

// 保底值：仅在云函数不可用 + 缓存空时显示给用户，不参与判新。
// 真正版本判新走云端 version_code（单调递增整数），避免 semver 字符串陷阱（1.2.10 < 1.2.9）。
const OTA_FALLBACK_LATEST_VERSION = '1.2.1'

// 云端最新版本信息 24h 缓存时长。重连 BLE 时若缓存未过期，不重复查云端。
const LATEST_FIRMWARE_CACHE_MS = 24 * 3600 * 1000

// ---------------------------------------------------------------------------
// 相框（album_firmware）· 002x 段。BLE 是绑定期一次性通道，配对成功后固件延迟 2s
// 重启回收 NimBLE 内存，之后不再广播——不要把它当蝴蝶/Nest 的常驻控制通道用。
// 与蝴蝶 000x / Nest 001x 同族但序号段不重叠；改任一 UUID 前先看 scripts/verify-album-ble.js。
// ---------------------------------------------------------------------------
const ALBUM_SVC_UUID = '9f7d0020-3d5a-4f6b-9f8d-8b6f3a2c0001'
const ALBUM_INFO_UUID = '9f7d0021-3d5a-4f6b-9f8d-8b6f3a2c0001'
const ALBUM_CRED_UUID = '9f7d0022-3d5a-4f6b-9f8d-8b6f3a2c0001'
const ALBUM_STATUS_UUID = '9f7d0023-3d5a-4f6b-9f8d-8b6f3a2c0001'
const ALBUM_PAIR_UUID = '9f7d0024-3d5a-4f6b-9f8d-8b6f3a2c0001'
// 绑定凭据写入（扫码绑定新路）：[总长]device_id\0device_secret，分片协议与 CRED 相同。
// 与 PAIR(0024) 分开：混在一个特征里一旦拼错段，设备会拿 secret 当 SSID 写进 NVS。
const ALBUM_BIND_UUID = '9f7d0025-3d5a-4f6b-9f8d-8b6f3a2c0001'

// 与 INFO(0021) 分开：INFO 含 sn 后 45B，加 nonce 会到 67B 超过微信单帧，
// nonce 在尾部被切 → 误判老固件降级 6 位码。16B 独立短特征单帧必达。
const ALBUM_NONCE_UUID = '9f7d0026-3d5a-4f6b-9f8d-8b6f3a2c0001'

// 固件 ATT_PREFERRED_MTU=64（为省内部 RAM 硬压下来的），不是蝴蝶/Nest 的 247。
// 协商失败回退 ATT 默认 23 → 单片 20 B，传输层按当前 chunk 自适应。
const ALBUM_MTU = 64

/** 广播名前缀：固件用 prov_ap_ssid(net_sn()) 派生，与 SoftAP 热点同名 */
const ALBUM_NAME_PREFIX = '相册-'

/** STATUS 第一字节，逐值对齐 app_ble.h:app_ble_stage_t */
const ALBUM_STAGE = { IDLE: 0, CRED_OK: 1, NET_UP: 2, BOUND: 3 }

/** STATUS 第二字节，逐值对齐 app_ble.h:app_ble_code_t；PENDING 是进度码不是失败 */
const ALBUM_CODE = { OK: 0, BAD_CRED: 1, CLAIM_FAILED: 2, PENDING: 3 }

// Wi-Fi 凭据的字节格式 / 分片协议 / 密码长度规则，统一由 utils/wifi-cred.js 提供 ——
// 电子蝴蝶与 papillon_nest 终端共用同一份（格式分叉会表现成「配网看着成功但连不上」）。
// 单包内容字节数、上限等常量也随之下沉，本文件不再自带一份。

// BLE MTU 协商目标：247 是 ATT 协议上限；固件端 NimBLE 已把 CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU
// 调到 247，协商成功时 Wi-Fi 凭据可 1 片下发，配网耗时从 ~1s 压到一次连接事件，
// 射频开启时间显著缩短（同时降低 ESP32-C3 平均电流、减小与固件 OTA 期间的 RF 时分冲突）。
const BLE_TARGET_MTU = 247

// 触发 OTA 后等待设备断 BLE 去连 Wi-Fi 的时长
const OTA_REBOOT_WAIT_MS = 4000

// 整段升级流程的最长等待：真实 OTA 下载/刷写可能超过 90s，尤其在低网速或大固件时。
// 设为 4 分钟，避免小程序在设备后台稳定下载时误判失败。
const OTA_TIMEOUT_MS = 240000

// 88% 阶段的自动重连：设备在连 Wi-Fi / 下载时会把 BLE 让给 Wi-Fi（ESP32-C3 单射频
// 共存），连接断开是**预期**的，不是故障。升级完成后设备重启并重新广播，手机必须
// 自己把连接捡回来才能读到新版本号 —— 否则进度条会一直停在 88%（2026-09-16 实测）。
// 每 3s 试一次，最长 5 分钟（略长于 OTA_TIMEOUT_MS，保证超时提示出现后还在尝试）。
const OTA_RECONNECT_INTERVAL_MS = 3000

const OTA_RECONNECT_MAX_MS = 300000

// 直连失败这么多次后转「扫描定位」：5 次 × 3s = 15s，够排除"还没重启完"。
// 设备重启后若换了 BLE 地址（RPA），原 deviceId 指向的设备已不存在，
// 再直连多少次都不会成功 —— 那时只有重新扫描才能找到它。
const OTA_RESCAN_AFTER_FAILS = 5

// 一次扫描定位的持续时间
const OTA_RESOLVE_SCAN_MS = 20000

// 88% 卡住时展示的秒表刷新周期
const OTA_ELAPSED_TICK_MS = 1000

// 日出 / 日落
const SUNRISE_CMD = [0x1b]

const SUNSET_CMD = [0x1c]

// 日志
const LOG_MAX_LINES = 12

// 提醒类日志的冷却时间：设备读数在阈值附近抖动时「提醒中 ⇄ 已就绪」会频繁跳变，
// 一个冷却窗口内最多落一对提醒日志，避免 12 行日志被刷满。
// 注意：就绪日志不受此冷却约束（一次连接只会发生一次），否则会被提醒对吞掉。
// 5s 的含义：一对提醒落盘后 5s 内不再记新的提醒对，超过 5s 的真实「平息后再次超限」如实记下。
// 状态包约 2s 一次，5s ≈ 跨过 2~3 个上报周期，足以滤掉同一轮抖动。
// 权衡：若读数持续在阈值上反复横跳，最坏情况约 30s 写满 12 行日志。
const ALERT_LOG_COOLDOWN_MS = 5000

const COMMANDS = {
  off: [0x01],
  full: [0x02],
  scan: [0x03],
  rainbow: [0x04],
  requestStatus: [0x07],
  demo: [0x08],
  default: [0x09],
  planetMercury: [0x0e],
  planetVenus: [0x0f],
  planetEarth: [0x10],
  planetMars: [0x11],
  planetJupiter: [0x12],
  planetSaturn: [0x13],
  planetUranus: [0x14],
  planetNeptune: [0x15],
  planetPluto: [0x16],
  sunrise: [0x1b],
  sunset: [0x1c],
  complementary: [0x1a],
  music: [0x1d],
  wave: [0x1f],
  jellyfish: [0x20],
  aurora: [0x21],
  meteor: [0x22]
}

/* 需要携带参数的命令（固件 papillon_ble_parse_command 对长度有严格校验）。
 * 这里按固件约定集中登记，供带参写入处直接取 cmdId，避免各处散落魔法数字。 */
const PARAM_COMMANDS = {
  0x05: { name: 'setColor', len: 4, desc: '[0x05][r][g][b]' },
  0x06: { name: 'setBrightness', len: 2, desc: '[0x06][value]' },
  0x0a: { name: 'setTemperatureOffset', len: 3, desc: '[0x0a][int16 LE x100]' },
  0x0b: { name: 'setHumidityOffset', len: 3, desc: '[0x0b][int16 LE x100]' },
  0x0c: { name: 'setTemperatureColorStop', len: 7, desc: '[0x0c][index][int16 LE x100][r][g][b]' },
  0x0d: { name: 'setHumidityColorStop', len: 7, desc: '[0x0d][index][int16 LE x100][r][g][b]' },
  0x17: { name: 'setTemperatureWarnC', len: 2, desc: '[0x17][celsius]' },
  0x18: { name: 'setHumidityWarnPercent', len: 2, desc: '[0x18][percent]' },
  0x1e: { name: 'setMusicEnergy', len: 2, desc: '[0x1e][energy 0-255]' }
}

// 固件 papillon_ble_ack_status_t
// 0x06 (电量不足) 在 v1.2.1 固件尚未启用,这里先占位,固件侧后续发码即生效
// 之前 0x05 (设备未就绪) 被部分场景借用来表达"电量低",新码独立后用户文案更清晰
const ACK_STATUS_TEXT = {
  0x00: '执行成功',
  0x01: '长度错误',
  0x02: '取值越界',
  0x03: '无效命令',
  0x04: '被拒绝',
  0x05: '设备未就绪',
  0x06: '电量不足'
}

const MODE_TEXT = {
  0: '全灭',
  1: '全亮',
  2: '逐颗扫描',
  3: '彩虹',
  4: '演示',
  5: '九星呼吸',
  6: '水星',
  7: '金星',
  8: '地球',
  9: '火星',
  10: '木星',
  11: '土星',
  12: '天王星',
  13: '海王星',
  14: '冥王星',
  15: '互补色',
  16: '日出',
  17: '日落',
  18: '音乐',
  19: '波浪',
  20: '海洋水母',
  21: '极光漫游',
  22: '流星回响'
}

/* 灯效命令 → 中文名。小程序 Toast 与日志用它，是**用户可见**的那份名字，
 * 与 MODE_TEXT（状态包 mode → 名字）刻意分开：同一个灯效在「我点了什么」和
 * 「设备现在是什么」两处口径必须一致，所以两张表都由本文件统一提供。
 *
 * ⚠️ 2026-10-09：这张表原先定义在 pages/index/index.js 的 Page() **之后**，
 *    而真正用它的是 mixins/page-ble.js —— 两个文件各自是独立模块作用域，
 *    page-ble.js 里直接写 MODE_TEXT_BY_COMMAND 就是裸的未定义变量，运行时抛
 *    ReferenceError。而它恰好出现在 wx.showToast() 里、writeCommandToTargets()
 *    **之前**，于是每次点九宫格都在发命令之前中断：UI 乐观更新照做、Toast
 *    与写入全不执行、设备一个字节都收不到。常量必须住在这里，两边 require。 */
const MODE_TEXT_BY_COMMAND = {
  default: '星栖',
  off: '全灭',
  full: '白光全亮',
  scan: '逐颗扫描',
  rainbow: '彩虹',
  demo: '演示灯效',
  planetMercury: '水星',
  planetVenus: '金星',
  planetEarth: '地球',
  planetMars: '火星',
  planetJupiter: '木星',
  planetSaturn: '土星',
  planetUranus: '天王星',
  planetNeptune: '海王星',
  planetPluto: '冥王星',
  complementary: '互补色',
  music: '音乐律动',
  wave: '波浪',
  jellyfish: '海洋水母',
  aurora: '极光漫游',
  meteor: '流星回响',
  sunrise: '日出',
  sunset: '日落'
}

const MODE_BY_COMMAND = {
  default: 5,
  off: 0,
  full: 1,
  scan: 2,
  rainbow: 3,
  demo: 4,
  jellyfish: 20,
  aurora: 21,
  meteor: 22,
  planetMercury: 6,
  planetVenus: 7,
  planetEarth: 8,
  planetMars: 9,
  planetJupiter: 10,
  planetSaturn: 11,
  planetUranus: 12,
  planetNeptune: 13,
  planetPluto: 14
}

// 状态包第 0 字节（协议版本）从 4 起，固件才理解两件新事：
//   · flags BIT7 = 夜间休眠
//   · 0x23 的 00:00/00:00 = 时刻省略，只校时钟
// 老固件会把 00:00/00:00 当成"日出 = 日落 = 午夜"放行 —— 结果是每天
// 00:00~00:02 命中，半夜放一次日出。所以「时刻省略」帧必须按版本门禁，
// 版本未知时也绝不能发（保守优先：宁可这次不校时钟，也不能配个假时刻）。
const SUN_CLOCK_ONLY_STATUS_VERSION = 4

const STATUS_FLAGS = {
  sensorAvailable: 0x01,
  sensorReadOk: 0x02,
  bleConnected: 0x04,
  notifyEnabled: 0x08,
  filterReady: 0x10,
  temperatureWarning: 0x20,
  humidityWarning: 0x40,
  // 状态标志字节最后一位。固件 V45 昼夜作息：夜间静置满 1 小时后灭灯待机，
  // 期间 BLE 仍在线、手机随时可连，连上即苏醒。老固件该位恒 0，按未知位
  // 忽略即可，行为不变。
  nightAsleep: 0x80
}

const ENV_ALERT_FLAGS = {
  temperatureActive: 0x01,
  humidityActive: 0x02,
  fastFlash: 0x04
}

// 状态包第 15 字节的 Wi-Fi 配置反馈位（固件 papillon_ble.c 写入）。
// 让小程序无需看串口日志，也能知道"电子蝴蝶的网络是否配置成功"。
const WIFI_STATUS = {
  credReceived: 0x01,
  connected: 0x02,
  credSaved: 0x04,
  error: 0x08
}

const CONTROL_SCOPES = {
  active: 'active',
  all: 'all'
}

function normalizeUuid(uuid) {
  return (uuid || '').toLowerCase()
}

function bytesToBuffer(bytes) {
  return new Uint8Array(bytes).buffer
}

function bufferToHex(buffer) {
  return Array.prototype.map.call(new Uint8Array(buffer), item => {
    return item.toString(16).padStart(2, '0').toUpperCase()
  }).join(' ')
}

function describeProperties(properties) {
  const names = []
  if (properties.read) {
    names.push('read')
  }
  if (properties.write) {
    names.push('write')
  }
  if (properties.writeNoResponse) {
    names.push('writeNoResponse')
  }
  if (properties.notify) {
    names.push('notify')
  }
  if (properties.indicate) {
    names.push('indicate')
  }
  return names.length ? names.join(' / ') : '未知'
}

// 从原始广播包（advertisData）里解出服务 UUID。
// 部分机型只给 AD 原始字节、不给 advertisServiceUUIDs，全量扫描兜底时靠它认设备
// （与 pages/nest-provision 的 isNestDevice() 同一套解包逻辑）。
const AD_TYPE_UUID_16 = 0x02
const AD_TYPE_UUID_16_PARTIAL = 0x01
const AD_TYPE_UUID_32 = 0x04
const AD_TYPE_UUID_32_PARTIAL = 0x03
/* 蓝牙规范：0x06 = Incomplete List of 128-bit UUIDs，0x07 = Complete List。
 * 早期这两行写反了（与 pages/nest-provision/index.js 的定义相反），因为解析时两者
 * 都接受所以没暴露问题；固件 fields.uuids128_is_complete=1 实际发的是 0x07。 */
const AD_TYPE_UUID_128 = 0x07
const AD_TYPE_UUID_128_PARTIAL = 0x06

function bytesToHex(bytes) {
  let hex = ''
  for (let i = 0; i < bytes.length; i += 1) {
    const piece = (bytes[i] & 0xff).toString(16)
    hex += piece.length < 2 ? `0${piece}` : piece
  }
  return hex
}

function parseAdvertisedUuids(advertisData) {
  if (!advertisData) {
    return []
  }
  let bytes = null
  try {
    bytes = new Uint8Array(advertisData)
  } catch (err) {
    return []
  }
  const uuids = []
  let offset = 0
  while (offset + 2 <= bytes.length) {
    const len = bytes[offset]
    if (len === 0) {
      break
    }
    const type = bytes[offset + 1]
    const start = offset + 2
    const valueLen = len - 1
    if (valueLen < 0 || start + valueLen > bytes.length) {
      break
    }
    const value = bytes.slice(start, start + valueLen)
    if (
      type === AD_TYPE_UUID_16_PARTIAL || type === AD_TYPE_UUID_16 ||
      type === AD_TYPE_UUID_32_PARTIAL || type === AD_TYPE_UUID_32 ||
      type === AD_TYPE_UUID_128_PARTIAL || type === AD_TYPE_UUID_128
    ) {
      const hex = bytesToHex(Array.from(value).reverse())
      uuids.push(
        valueLen === 16
          ? `${hex.slice(0, 8)}-${hex.slice(8, 12)}-${hex.slice(12, 16)}-${hex.slice(16, 20)}-${hex.slice(20)}`
          : hex
      )
    }
    offset += len + 1
  }
  return uuids
}

module.exports = {
  ACK_STATUS_TEXT,
  ACK_UUID,
  ALBUM_CODE,
  ALBUM_BIND_UUID,
  ALBUM_CRED_UUID,
  ALBUM_INFO_UUID,
  ALBUM_MTU,
  ALBUM_NONCE_UUID,
  ALBUM_NAME_PREFIX,
  ALBUM_PAIR_UUID,
  ALBUM_SVC_UUID,
  ALBUM_STAGE,
  ALBUM_STATUS_UUID,
  ALERT_LOG_COOLDOWN_MS,
  BLE_TARGET_MTU,
  COMMANDS,
  COMMAND_UUID,
  CONTROL_SCOPES,
  DEVICE_INFO_UUID,
  DEVICE_NAME,
  ENV_ALERT_FLAGS,
  FW_VERSION_UUID,
  LATEST_FIRMWARE_CACHE_MS,
  LOG_MAX_LINES,
  MODE_BY_COMMAND,
  MODE_TEXT,
  MODE_TEXT_BY_COMMAND,
  NEST_FW_INFO_SEPARATOR,
  NEST_PROV_CRED_UUID,
  NEST_PROV_FW_CMD,
  NEST_PROV_FW_CTRL_UUID,
  NEST_PROV_FW_INFO_UUID,
  NEST_PROV_SERVICE_UUID,
  NEST_PROV_SSID_UUID,
  NEST_PROV_STATUS_UUID,
  OTA_CMD,
  OTA_ELAPSED_TICK_MS,
  OTA_FALLBACK_LATEST_VERSION,
  OTA_REBOOT_WAIT_MS,
  OTA_RECONNECT_INTERVAL_MS,
  OTA_RECONNECT_MAX_MS,
  OTA_RESCAN_AFTER_FAILS,
  OTA_RESOLVE_SCAN_MS,
  OTA_TIMEOUT_MS,
  PARAM_COMMANDS,
  SERVICE_UUID,
  STATUS_FLAGS,
  STATUS_UUID,
  SUNRISE_CMD,
  SUNSET_CMD,
  SUN_CLOCK_ONLY_STATUS_VERSION,
  WIFI_CRED_UUID,
  WIFI_STATUS,
  bufferToHex,
  bytesToBuffer,
  describeProperties,
  normalizeUuid,
  parseAdvertisedUuids
}
