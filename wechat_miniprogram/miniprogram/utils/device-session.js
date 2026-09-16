// 本文件由 tools/split-index.js 从 pages/index/index.js 自动拆出，请勿手改内容。
// 需要调整请先改 index.js 后重跑脚本，或直接编辑本文件并从 index.js 摘掉对应片段。

const {
  canSubmitWifi
} = require('./wifi-cred')
const {
  CONTROL_SCOPES,
  DEVICE_NAME,
  OTA_FALLBACK_LATEST_VERSION
} = require('./ble-protocol')
const {
  HUMIDITY_WARNING_PERCENT,
  TEMPERATURE_WARNING_C,
  alertStageText,
  environmentStateText,
  humidityStateText,
  humidityStateTone,
  temperatureStateText,
  temperatureStateTone
} = require('./environment')
const {
  pad
} = require('./numeric')

// ============================================================================
// 02 BUTTERFLY · 蝶身光感（运行时按状态给辉光的颜色 / 强度）
// ----------------------------------------------------------------------------
// 沿革（重要，别再走回头路）：
//   2026-09-12 定稿过「标本内部透光」方案 —— butterfly-specimen.png（黑墨外轮廓 +
//     暖白雾化内壳，36KB，与 prism 共用 800×729 裁切框）+ butterfly-prism.png
//     （多色玻璃光斑，四翼区各 3 大 + 6 中 + 10 小，145KB）。两份贴图的蝶体几何都由
//     papillon.svg「多源泛洪取外部」反推（该 SVG 无填充区域，1592 条子路径只有 71 条
//     闭合，不能靠 polygon 填充）。
//   2026-09-15：02 由「静态标本图版」改为「银蝶飞入 → 落定显形为彩蝶 → 飞离」的循环场景
//     （见 index.wxml 的 .butterfly-scene），上面两张贴图**退出 02**。
// 为什么光不能沿用 prism：光斑是沿**标本翅膀形状**烘焙的，而 02 现在落定的是一只
//   照片级 3/4 视角的彩蝶（butterfly-color.png），几何与视角都不同，叠上去必然错位；
//   银蝶剪影（butterfly-silver.png）更是另一套轮廓。所以光改为**形状无关的径向辉光**。
// 光的语义原样保住（这是「蝶 + 光」的产品内核，不能因为换素材而丢）：
//   · 色相按 mode 走 —— 原来是四档贴图都指向同一张多色图，色相其实分不开；
//     改成径向渐变后**色相终于能按 mode 分**了。四个颜色写在 WXSS 的 .glow-* 里，
//     本文件只负责把 variant 拼成类名（'glow-' + variant）。
//   · 强度 = lightBase = brightness/255（外层 .butterfly-aura 的 opacity）。
//   · 温湿度告警强制朱砂（variant 直接给 vermilion），且不受亮度影响。
// 零素材、零包体：辉光是 CSS radial-gradient，不再需要任何图片文件。
// ⚠️ 命名注意：不要叫 butterfly-glow —— WXSS 里已有 @keyframes butterfly-glow
//    （封面小蝴蝶标记的发光动画，跟这里是两个东西），同名会让后人困惑。
// TODO(待清): butterfly-line.png(237KB) / butterfly-light-{core,amber,moss,vermilion}.png
//   (~348KB) / butterfly-ink.png(11KB) 早已无引用；本次又新增 butterfly-specimen.png(36KB)
//   与 butterfly-prism.png(145KB) 两份无引用素材（原图备份在 backup_assets_20260915/）。
//   真机验证飞行场景 OK 后一并清理，可回收约 780KB。
// ============================================================================
const BUTTERFLY_LIGHT_BY_MODE = {
  0: '',            // 全灭：不亮
  1: 'core',        // 全亮
  2: 'amber',       // 逐颗扫描
  3: 'amber',       // 彩虹
  4: 'amber',       // 演示
  5: 'core',        // 九星呼吸
  16: 'amber',      // 日出
  17: 'amber',      // 日落
  20: 'moss',       // 海洋水母
  21: 'moss',       // 极光漫游
  22: 'vermilion'   // 流星回响
}

const BUTTERFLY_LIGHT_ALERT = 'vermilion'

const BUTTERFLY_LIGHT_DEFAULT = 'amber'
// 2026-09-15 删：BUTTERFLY_NAME('Papillon') 只喂 butterflyStage.specimenName，
// 而它渲染出来的那一行与 02 的 section-latin「Papilio luminis · 暖光」几乎同名、
// 且紧挨着，读成重复。该行已从 index.wxml 移除，常量与 specimenName 字段一并去掉。

// 该 mode 对应哪一档光感；0（全灭）返回空串 = 不亮
function butterflyLightVariant(mode, alertsActive) {
  if (alertsActive) {
    return BUTTERFLY_LIGHT_ALERT
  }
  const numeric = Number(mode)
  if (Object.prototype.hasOwnProperty.call(BUTTERFLY_LIGHT_BY_MODE, numeric)) {
    return BUTTERFLY_LIGHT_BY_MODE[numeric]
  }
  // 行星 6–14 以及任何未知 mode 都落到暖光
  return BUTTERFLY_LIGHT_DEFAULT
}

// 该档光感对应的辉光类名。颜色值本身写在 WXSS 的 .glow-* 里（那里 rpx 才会被编译），
// 这里只负责拼类名 —— 所以别在这边再维护一份 RGB，两边迟早会漂。
// variant 为空串（mode 0 = 全灭）时返回空类名：没有类就没有 background-image，一点光都不给。
function butterflyGlowClass(variant) {
  return variant ? 'glow-' + variant : ''
}

// 标本号：取设备标识末 6 位十六进制，格式化为 XXXX-XX。
// iOS 给的是系统 UUID、Android 给的是 MAC，两者都能取出稳定后缀；
// 取不到就返回空串，界面不显示标本号（不把整串 UUID 当标本号摊在首页）。
function butterflySpecimenNo(rawId) {
  const hex = String(rawId || '').replace(/[^0-9a-f]/gi, '')
  if (hex.length < 6) {
    return ''
  }
  const tail = hex.slice(-6).toUpperCase()
  return `${tail.slice(0, 4)}-${tail.slice(4)}`
}

function looksLikePapillonName(name) {
  return name === DEVICE_NAME || name.indexOf(`${DEVICE_NAME}-`) === 0 || name.indexOf(`${DEVICE_NAME}_`) === 0
}

function createDefaultOtaState() {
  return {
    capable: false,
    unsupported: false,
    busy: false,
    state: 'idle',
    // 章头两态：headLive=有可用更新（整行反白）；canExpand=可展开下拉。
    // 两者都由 outdated / busy 派生，见 buildOtaViewState。
    headLive: false,
    canExpand: false,
    // 凭据就绪 = NVS 已存（上次升级存过）或本次已下发到 BLE 缓冲。
    // 就绪时 update 只发 0x19，不需要再走配网。
    directUpgrade: false,
    canSubmit: false,
    // latestVersion 显示用字符串：默认填 fallback，每次 buildOtaViewState 会按云端
    // 缓存覆盖。云端不可达且缓存空时一直保持 fallback 不变。
    latestVersion: OTA_FALLBACK_LATEST_VERSION,
    // 强制升级提示：true 时即便 version_code 一致也视为 outdated
    forceUpdate: false,
    // 更新说明：云端 manifest.release_notes，UI 可选显示
    releaseNotes: '',
    deviceVersion: '未知',
    outdated: false,
    progressPercent: 0,
    progressTitle: '准备升级',
    progressFillClass: '',
    detail: '升级时会临时连接 Wi-Fi'
  }
}

// Wi-Fi 配置（08 章独立折叠区）视图状态。
// 2026-09-13 从 ota 状态里拆出来：配网是 OTA 的上游能力，不是 OTA 的一部分。
// 草稿（ssid/password）来自 this._wifiInput，设备侧事实来自 session.flags。
function createDefaultWifiState() {
  return {
    ssid: '',
    password: '',
    passwordVisible: false,
    statusText: '未配置',
    statusTone: 'idle',
    canSubmit: false,
    // 凭据就绪：设备已存 NVS 或本次已下发（update 可直接点）
    credReady: false,
    busy: false,
    errorText: ''
  }
}

function formatUptime(seconds) {
  const total = Math.max(0, Math.floor(Number(seconds) || 0))
  const days = Math.floor(total / 86400)
  const hours = Math.floor((total % 86400) / 3600)
  const minutes = Math.floor((total % 3600) / 60)
  const secs = total % 60
  if (days > 0) {
    return `${days} 天 ${hours} 小时`
  }
  if (hours > 0) {
    return `${hours} 小时 ${pad(minutes)} 分`
  }
  if (minutes > 0) {
    return `${minutes} 分 ${pad(secs)} 秒`
  }
  return `${secs} 秒`
}

// 把状态包里的 Wi-Fi 配置位翻译成一句话，给用户在 OTA 面板直接看到结果。
function buildWifiStatusText(credReceived, connected, credSaved, error) {
  if (error && !credReceived) {
    return '凭据无效，请检查 SSID / 密码'
  }
  if (error) {
    return 'Wi-Fi 连接失败，请检查密码或信号'
  }
  if (connected) {
    return credSaved ? '本次升级已联网，凭据已保存' : '本次升级已联网'
  }
  if (credSaved) {
    return '凭据已保存'
  }
  if (credReceived) {
    return '已收到 Wi-Fi 凭据'
  }
  return '未配置'
}

function buildWifiStatusTone(credReceived, connected, credSaved, error) {
  // 失败优先，但「已收到凭据」为真时说明配网其实成了（固件那几位是 OR 累加，
  // 先报 err、后收到合法凭据时会同时为真）—— 与 buildWifiStatusText 判据对齐。
  if (error && !credReceived) {
    return 'err'
  }
  // ⚠️ 「配网成功」= credReceived 就够，**不是** credSaved。
  //    固件里 CRED_SAVED 位只在 OTA 任务内置位（papillon-wing/main/app_main.c:801，
  //    papillon_wifi_save_credentials() 之后），**配网流程本身不写 NVS** —— 只要用户
  //    不发起升级，credSaved 恒为 0。曾把它当成成功的前置，导致这盏灯永远停在琥珀档
  //    （2026-09-15 真机反馈：「Wi-Fi 状态一直是琥珀色」）。
  //    口径与 09 的 credReady = wifiCredSaved || wifiCredReceived 对齐（那里用的就是 ||）。
  //    「已收到」与「已保存」的差别交给右边 chip 的文字说，灯不重复承担。
  // ⚠️ 这个 tone 同时驱动 08 配网状态行的设备侧 chip **和**左边那颗配网指示灯
  //    （.wifi-pilot），两者必须始终同色：绿 = 成功 / 灰 = 未配 / 朱砂 = 失败。
  if (credReceived || credSaved || connected) {
    return 'ok'
  }
  return 'idle'
}

function compareSemver(a, b) {
  const pa = String(a || '0.0.0').split('.').map(item => Number(item) || 0)
  const pb = String(b || '0.0.0').split('.').map(item => Number(item) || 0)
  for (let i = 0; i < 3; i += 1) {
    const diff = (pa[i] || 0) - (pb[i] || 0)
    if (diff !== 0) {
      return diff
    }
  }
  return 0
}

// 2026-09-13：原 buildOtaBadge / classifyFirmwareVersion 已删。
// 章头右侧的「可升级 / 已是最新」胶囊被「整行反白 + +/−」取代 ——
// 状态不再用文字徽章复述，而由 headLive 的明暗直接承载，版本对照进下拉看。

function buildOtaViewState(session, latestFirmware) {
  const capable = !!(session && session.otaCapable)
  const unsupported = !!(session && session.otaUnsupported)
  const deviceVersion = session && session.status ? session.status.deviceVersion : '未知'
  const flags = (session && session.flags) || createDefaultFlags()
  const state = (session && session.otaState) || 'idle'
  const busy = !!(session && session.otaBusy)

  // 优先用云端 version_code 判新（单调整数），规避 semver 字符串陷阱。
  // 只有在云端拿不到 code 且 fallback 还没读到设备 semver 时,才退回字符串比较。
  //
  // fwCode 的两种「0」必须区分开：
  //   null  = 还没读到 FW_VERSION 特征 → 无从判新，什么都不说
  //   0     = 读到了，但固件没带发布号（裸 idf.py 构建 / firmware_version_code 丢失）
  // 把它们混为一谈会让后者静默落到下面的 else 分支、outdated 保持 false，
  // 于是这台设备永远看不到升级提示——比显示错版本号更有害。
  const fwVersionRead = !!(session && Number.isFinite(session.fwVersionCode))
  const fwCode = Number.isFinite(session && session.fwVersionCode) ? session.fwVersionCode : 0
  const latest = latestFirmware || {}
  const latestCode = Number(latest.version_code) || 0
  const latestVersionName = (typeof latest.version_name === 'string' && latest.version_name)
    || OTA_FALLBACK_LATEST_VERSION
  const forceUpdate = !!(latest && latest.force_update)
  const latestVersionDisplay = formatVersionDisplay(latestVersionName, latestCode)
  // 与 08 的 FIRMWARE 行共用 deviceFirmwareText（带 codenum），读不到才退回「待读取」
  const deviceFirmwareLabel = deviceFirmwareText(session)
  const deviceVersionDisplay = deviceFirmwareLabel || '待读取'
  let outdated = false
  if (fwCode > 0 && latestCode > 0) {
    // 有云端版本号:严格按整数比,force_update 时也视为可升级
    outdated = fwCode < latestCode || forceUpdate
  } else if (fwVersionRead && fwCode === 0 && latestCode > 0) {
    // 读到版本包但发布号为 0 = 固件没有发布号，不是「已是最新」
    outdated = true
  } else if (latestCode === 0 && isValidSemver(deviceVersion)) {
    // 离线降级:云端没拉到,fallback 到本地 semver 字符串比对
    outdated = compareSemver(deviceVersion, OTA_FALLBACK_LATEST_VERSION) < 0
  }
  // release_notes:有缓存就传,UI 决定要不要展示
  const releaseNotes = typeof latest.release_notes === 'string' ? latest.release_notes : ''

  // 凭据就绪：NVS 已存（上次升级存过）或本次已下发进 BLE 缓冲。
  // 固件在 OTA 任务里的取值顺序是 take_wifi_credentials()（本次缓冲）||
  // load_credentials(NVS) —— 两种情况都只需发 0x19，「连接 Wi-Fi 即可直接升级」。
  const directUpgrade = !!(flags.wifiCredSaved || flags.wifiCredReceived)
  // 升级进行中（busy）也要可展开，否则进度条会中途消失；
  // 升级成功后 outdated 归 false、busy 归零 → 下拉自动收起、章头退回灰字 = 「已是最新」。
  const canExpand = capable && (outdated || busy)
  const headLive = capable && outdated
  const canSubmit = capable && !busy && state !== 'success' && directUpgrade

  // OTA 章头常驻的版本号（2026-09-16）。
  // 起因：面板的显示条件是 otaExpanded && canExpand，而 canExpand 只在
  // (outdated || busy) 时为真 —— 于是"设备号 == 云端号"这个**最需要核对**
  // 的时刻，章头退成灰字、+/− 收起、一个号都看不到。信息不能只在
  // "要升级"的时候才给。
  //
  // 2026-09-16 二次（用户定）：右侧只留**设备当前的版本号**一个数字，
  // 连「当前版本」这个标签都去掉（左侧标题已给出语境），
  // 并且只在**有新版本**时才在后面补一个 → 云端号。已是最新时不显示云端号 ——
  // 两个同号并排只会让人以为哪里没同步。
  //
  // latestCode 为 0（云函数没拉到）时**不能**回退 OTA_FALLBACK_LATEST_VERSION
  // 的 '1.2.1' —— 那会让人以为云端真是 1.2.1。这种情况只给设备号，
  // 云端那一侧留白，宁可少说也不要错说。
  const headVersionText = deviceFirmwareLabel || ''
  const headLatestText = (latestCode > 0 && outdated) ? latestVersionDisplay : ''
  // 08 DEVICE RECORD 的 CLOUD 行与 09 共用同一个"真正拉到云端"的口径：
  // 云函数不可达时为空，由展示层决定显示 '--' 还是整行不渲染。
  const cloudVersionText = latestCode > 0 ? latestVersionDisplay : ''

  return {
    capable,
    unsupported,
    busy,
    state,
    headLive,
    canExpand,
    directUpgrade,
    canSubmit,
    latestVersion: latestVersionDisplay,
    forceUpdate,
    releaseNotes,
    deviceVersion,
    deviceVersionText: deviceVersionDisplay,
    headVersionText,
    headLatestText,
    cloudVersionText,
    // 版本未知（未读到 FW_VERSION 特征）时不能判定为"可升级"，避免误导
    outdated,
    progressPercent: (session && Number.isFinite(session.otaProgress)) ? session.otaProgress : 0,
    progressTitle: (session && session.otaProgressTitle) || '准备升级',
    progressFillClass: (session && session.otaProgressFillClass) || '',
    detail: (session && session.otaProgressDetail) || '升级时设备会临时连接 Wi-Fi'
  }
}

// canSubmitWifi / encodeWifiCredentials / stringToUtf8Bytes / chunkWifiCredentials
// 已下沉到 utils/wifi-cred.js（与 papillon_nest 配网页共用同一份实现）。

// Wi-Fi 配置（08 章独立折叠区）视图状态 = 设备侧事实（flags）+ 手机侧草稿（_wifiInput）。
// 状态文案 / 色调复用 buildWifiStatusText / buildWifiStatusTone，与诊断里的 WI-FI 行同源。
function buildWifiViewState(session, input) {
  const flags = (session && session.flags) || createDefaultFlags()
  const ssid = (input && input.ssid) || ''
  const password = (input && input.password) || ''
  return {
    ssid,
    password,
    passwordVisible: !!(input && input.passwordVisible),
    statusText: buildWifiStatusText(flags.wifiCredReceived, flags.wifiConnected, flags.wifiCredSaved, flags.wifiError),
    statusTone: buildWifiStatusTone(flags.wifiCredReceived, flags.wifiConnected, flags.wifiCredSaved, flags.wifiError),
    canSubmit: canSubmitWifi(ssid, password),
    credReady: !!(flags.wifiCredSaved || flags.wifiCredReceived),
    busy: !!(session && session.wifiBusy),
    errorText: (session && session.wifiErrorText) || '',
    // 手机侧下发进度 —— 与上面三项设备侧事实**并排**显示在配网状态行里
    deliverState: (session && session.wifiDeliverState) || 'idle',
    deliverText: (session && session.wifiDeliverText) || ''
  }
}

function createDefaultFlags() {
  return {
    sensorAvailable: false,
    sensorReadOk: false,
    bleConnected: false,
    notifyEnabled: false,
    filterReady: false,
    temperatureWarning: false,
    humidityWarning: false,
    temperatureAlertActive: false,
    humidityAlertActive: false,
    envAlertFastFlash: false,
    nightAsleep: false,
    wifiCredReceived: false,
    wifiConnected: false,
    wifiCredSaved: false,
    wifiError: false,
    // 派生状态：MAINTENANCE → 诊断 的「WI-FI」行使用，避免 WXML 写复杂三元
    wifiReady: false
  }
}

function createDefaultStatus() {
  return {
    version: 0,
    mode: 5,
    modeText: '等待状态',
    brightness: 255,
    ledA: 0xff,
    ledB: 0xff,
    ledAText: '-',
    ledBText: '-',
    temperature: null,
    humidity: null,
    temperatureText: '--.-°C',
    humidityText: '--%',
    temperatureStateText: '等待',
    humidityStateText: '等待',
    temperatureStateTone: 'waiting',
    humidityStateTone: 'waiting',
    temperatureReading: '--.-',
    humidityReading: '--',
    temperatureStateTier: '—',
    humidityStateTier: '—',
    temperatureGaugeStyle: 'width: 0%;',
    temperatureGaugeMarkerStyle: 'left: 0%;',
    humidityGaugeStyle: 'width: 0%;',
    humidityGaugeMarkerStyle: 'left: 0%;',
    environmentStateText: '等待温湿度',
    boardLightText: '等待状态',
    blueLed1Text: '等待',
    blueLed2Text: '等待',
    alertStageText: '原灯效',
    temperatureThresholdText: `>=${TEMPERATURE_WARNING_C}°C`,
    humidityThresholdText: `>=${HUMIDITY_WARNING_PERCENT}%`,
    flags: 0,
    filterReady: false,
    temperatureOffset: 0,
    humidityOffset: 0,
    deviceVersion: '未知',
    wifiStatusText: '未配置'
  }
}

function isValidSemver(text) {
  return /^\d+(\.\d+){1,2}$/.test(String(text || '').trim())
}

function formatVersionDisplay(versionName, versionCode) {
  const text = String(versionName || '').trim()
  const code = Number(versionCode)
  if (text && Number.isFinite(code) && code > 0) {
    return `${text}.${code}`
  }
  return text || '未知'
}

// 2026-09-15：08 的 FIRMWARE 行与 09 的「当前固件版本」共用这一个口径 —— 设备 semver 后面
// 拼上 codenum（**发布号**，来自 FW_VERSION 特征的 version_code），显示成 x.y.z.N。
// 注意显示的是发布号而不是 [7..8] 的 build 序号：发布号是「是否正式发布版」的依据，
// build 号只在对串口日志时才有用（09 的版本日志两个都打）。
// 两处各写一套格式化迟早会漂；判新始终走 fwVersionCode 整数比较，这里只管显示。
function deviceFirmwareText(session) {
  if (!session) {
    return ''
  }
  const version = session.status ? session.status.deviceVersion : ''
  // ⚠️ 全 0 的 semver 必须当成「没读到」。isValidSemver('0.0.0') 为**真**，
  //    而 parseFirmwareVersion 是无条件写 `${major}.${minor}.${patch}` 的 ——
  //    固件那三个字节没填时 deviceVersion 就是 '0.0.0'，配上一个真实的
  //    fwVersionCode=31，FIRMWARE 行会显示「0.0.0.31」：一个看着很真的假版本号，
  //    比显示 '--' 更有害（用户会拿它去比对云端版本判该不该升级）。
  if (isValidSemver(version) && !/^0(\.0)+$/.test(String(version).trim())) {
    return formatVersionDisplay(version, session.fwVersionCode)
  }
  // 状态包没带 semver（老固件）：退到设备信息特征里的 x.y.z。deviceInfoText 形如
  // "v1.3.0 · 机型 1 · ..."，抽出后去掉前导 v，与上面保持同一写法。
  const match = String(session.deviceInfoText || '').match(/v?\d+(\.\d+){1,3}/)
  return match ? formatVersionDisplay(match[0].replace(/^v/, ''), session.fwVersionCode) : ''
}

function formatDeviceVersion(version) {
  if (!Number.isFinite(version) || version <= 0) {
    return '未知'
  }
  const major = Math.floor(version / 10000)
  const minor = Math.floor((version % 10000) / 100)
  const patch = version % 100
  return `${major}.${minor}.${patch}`
}

function createDeviceSession(device = {}) {
    return {
      deviceId: device.deviceId || '',
      name: device.name || DEVICE_NAME,
      RSSI: device.RSSI || 0,
      connected: false,
      connecting: false,
      ready: false,
      serviceId: '',
      statusCharacteristicId: '',
      commandCharacteristicId: '',
      commandWriteType: 'write',
      commandSupportsWrite: false,
      commandSupportsNoResponse: false,
      commandPropertiesText: '--',
      wifiCredCharacteristicId: '',
      wifiCredWriteType: '',
      ackCharacteristicId: '',
      ackSupported: false,
      ackEnabled: false,
      deviceInfoCharacteristicId: '',
      fwVersionCharacteristicId: '',
      // null = 还没读到 FW_VERSION 特征（区别于「读到了但发布号为 0」——
      // 后者是裸 idf.py 构建，必须提示升级而不是静默显示「已是最新」）。
      fwVersionCode: null,
      fwBuild: 0,
      deviceInfoText: '',
      deviceUptimeSeconds: 0,
      otaCapable: false,
      otaUnsupported: false,
      temperature: null,
      humidity: null,
      otaState: 'idle',
      otaProgress: 0,
      otaProgressTitle: '',
      otaProgressDetail: '',
      otaProgressFillClass: '',
      otaBaselineVersion: 0,
      otaBaselineFwCode: 0,
      // OTA 期间 BLE 已断开（88% 阶段）。与 connected 分开记：
      // 88% 分支是提前 return 的，不会走 resetSessionConnection，
      // 若只靠 connected 判断，4s 的等待定时器会误报「设备仍在连接态」。
      otaDisconnected: false,
      // 08 · Wi-Fi 配置的会话态（与 ota* 分开：配网不是升级的一部分）
      wifiBusy: false,
      wifiErrorText: '',
      // 手机侧的「凭据下发」进度（2026-09-15，用户定）：与**设备侧事实**
      // （wifiCredReceived / wifiCredSaved → wifi.statusText）分开放。
      // 这两个字段原先不存在 —— 进度被塞进 lightSyncState/lightSyncText，
      // 而那条同步提示（.sync-pill）的 DOM 在 **06 色盘尾部**，
      // 于是「Wi-Fi 凭据已下发」显示在了色盘下面。现在回到 08 配网状态行。
      wifiDeliverState: 'idle',
      wifiDeliverText: '',
      status: createDefaultStatus(),
      flags: createDefaultFlags(),
      brightnessDraft: 255,
      selectedColor: { r: 255, g: 255, b: 255 },
      temperatureOffset: 0,
      humidityOffset: 0,
      temperatureOffsetText: '--',
      humidityOffsetText: '--',
      offsetSyncText: '等待设备状态',
      effectStartedAt: Date.now(),
      lastSeenAt: Date.now()
    }
  }

function resetSessionConnection(session) {
  session.connected = false
  session.connecting = false
  session.ready = false
  session.serviceId = ''
  session.statusCharacteristicId = ''
  session.commandCharacteristicId = ''
  session.commandWriteType = 'write'
  session.commandSupportsWrite = false
  session.commandSupportsNoResponse = false
  session.commandPropertiesText = '--'
  session.wifiCredCharacteristicId = ''
  session.wifiCredWriteType = ''
  session.ackCharacteristicId = ''
  session.ackSupported = false
  session.ackEnabled = false
  session.deviceInfoCharacteristicId = ''
  session.fwVersionCharacteristicId = ''
  session.fwVersionCode = null
  session.fwBuild = 0
  session.deviceInfoText = ''
  session.deviceUptimeSeconds = 0
  session.otaCapable = false
  session.otaUnsupported = false
  // 「凭据已下发」是**本次连接**的会话事实，换一只蝴蝶 / 重连不该继承
  // （否则 08 会挂着上一只蝶的下发记录）。
  session.wifiDeliverState = 'idle'
  session.wifiDeliverText = ''
}

function sessionStateText(session) {
  if (session.ready) {
    return session.flags.temperatureAlertActive || session.flags.humidityAlertActive ? '提醒中' : '已就绪'
  }
  if (session.connecting) {
    return '连接中'
  }
  if (session.connected) {
    return '发现服务'
  }
  return '可连接'
}

function deviceRowFromSession(session, activeDeviceId) {
  return {
    deviceId: session.deviceId,
    name: session.name || DEVICE_NAME,
    RSSI: session.RSSI || 0,
    connected: !!session.connected,
    connecting: !!session.connecting,
    ready: !!session.ready,
    connectDisabled: !!(session.connected || session.connecting || session.ready),
    active: session.deviceId === activeDeviceId,
    alertActive: !!(session.flags.temperatureAlertActive || session.flags.humidityAlertActive),
    stateText: sessionStateText(session),
    temperatureText: session.status.temperatureText,
    humidityText: session.status.humidityText
  }
}

// 06 的同步提示文案。只在「已连接」时才有意义 —— WXML 侧用 wx:if="{{ready}}"
// 整块不渲染，所以这里不再需要未连接的兜底文案（2026-09-14：未连接状态全站
// 只由 01 封面蝴蝶承载，银蝶=待连接 / 彩蝶=已连接，不再出第二处文字）。
function syncIdleText(scope, readyCount) {
  return scope === CONTROL_SCOPES.all && readyCount > 1 ? '可同步到全部' : '可同步到光翼'
}

module.exports = {
  BUTTERFLY_LIGHT_ALERT,
  BUTTERFLY_LIGHT_BY_MODE,
  BUTTERFLY_LIGHT_DEFAULT,
  buildOtaViewState,
  buildWifiStatusText,
  buildWifiStatusTone,
  buildWifiViewState,
  butterflyGlowClass,
  butterflyLightVariant,
  butterflySpecimenNo,
  compareSemver,
  createDefaultFlags,
  createDefaultOtaState,
  createDefaultStatus,
  createDefaultWifiState,
  createDeviceSession,
  deviceFirmwareText,
  deviceRowFromSession,
  formatDeviceVersion,
  formatUptime,
  formatVersionDisplay,
  isValidSemver,
  looksLikePapillonName,
  resetSessionConnection,
  sessionStateText,
  syncIdleText
}
