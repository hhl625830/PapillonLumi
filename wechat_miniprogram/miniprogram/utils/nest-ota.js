// papillon_nest 终端（Nest）固件 OTA —— 纯逻辑层。
//
// 分工：本模块只做「协议帧构造 / 版本比较 / 相位文案」，一行 wx API 都不碰，
// 也不 require 任何页面或 mixin —— 这样 node scripts/test-nest-ota.js 能直接跑，
// 「1.2.10 < 1.2.9」这类经典陷阱才有一层不依赖真机的兜底。UI / BLE 连接管理另开。
//
// 模型与蝴蝶（papillon_wing）**完全相同**：BLE 写一条指令 → 设备自己连 Wi-Fi 从 HTTPS
// 拉镜像（BLE 全程在线，不再为下载让出射频）→ 重启 → 手机按固定间隔重连、读到新版本号
// 才算成功。所以时序常量一律从 ble-protocol.js 转发（那边 page-ota.js 已在真机上验过），
// 本模块不写第二份数值 —— 两份口径分叉的典型症状就是「进度条永远卡住」。
//
// 【待办 · 版本数据源】本迭代只做「读设备版本 + 手动触发」：**不显示「有新版本」**，
// 因为小程序侧还没有 Nest 的 manifest 来源（cloudfunctions/getFirmwareUrl 只服务蝴蝶，
// 那份 manifest.json 以单调整数 version_code 判新，Nest 用的是 semver `version`，两套
// 口径不能混）。定下的路线是让小程序直接 `wx.request` 拉**设备拉的那同一个 URL** 的
// `<base>/papillon_nest.json`，取 `version` 与 0x16 读到的做 compareSemver —— 两端读同
// 一份文件，口径天然一致，也不用维护第二份 manifest。
// ⚠️ 前置条件不是纯前端：wx.request 的域名必须 HTTPS 且在小程序后台配进
//    「request 合法域名」（域名备案 + 后台加白）。别等写代码时才发现拉不到。
const {
  NEST_FW_INFO_SEPARATOR,
  NEST_PROV_FW_CMD,
  OTA_RECONNECT_INTERVAL_MS,
  OTA_RECONNECT_MAX_MS,
  OTA_RESCAN_AFTER_FAILS,
  OTA_RESOLVE_SCAN_MS,
  OTA_TIMEOUT_MS
} = require('./ble-protocol')

/* OTA 时序（转发自 ble-protocol.js，勿在此改数值）。
 * 与蝴蝶共用同一组语义：
 *   timeoutMs          整段升级最长等待，到点提示「超时待确认」而非判失败
 *   reconnectIntervalMs 链路断开后每 3s 尝试直连；重启造成的断开是**预期**，不是故障
 *   reconnectMaxMs      重连循环上限（略长于 timeoutMs，保证超时提示出现后仍在试）
 *   rescanAfterFails    直连连续失败 5 次 → 转扫描定位（设备重启可能换了 BLE 地址）
 *   resolveScanMs       一次扫描定位持续 20s */
const OTA_TIMING = {
  timeoutMs: OTA_TIMEOUT_MS,
  reconnectIntervalMs: OTA_RECONNECT_INTERVAL_MS,
  reconnectMaxMs: OTA_RECONNECT_MAX_MS,
  rescanAfterFails: OTA_RESCAN_AFTER_FAILS,
  resolveScanMs: OTA_RESOLVE_SCAN_MS
}

/* 升级总超时的起算点 --------------------------------------------- */

/* ⚠️ 失败路径下设备**不重启、BLE 保持连接**（下载 task 收掉、置 error 码，链路还在）。
 * 所以「等断开 → 重连 → 读版本」不能是唯一的失败判据 —— 链路根本没断时会永远停在
 * 88%。计时必须从 **0x04 写成功那一刻**起算（不是从断开起算），到 timeoutMs 就转
 * TIMEOUT 相位（不判失败，重连循环继续跑，因为此时真有可能还在下载）。
 * 这两个函数是给 UI 的唯一口径，页面里不要再手写 `now - start > 240000`。 */
function otaDeadlineAt(startedAtMs) {
  const start = Number(startedAtMs)
  if (!Number.isFinite(start) || start <= 0) {
    return 0
  }
  return start + OTA_TIMEOUT_MS
}

function isOtaTimedOut(startedAtMs, nowMs) {
  const deadline = otaDeadlineAt(startedAtMs)
  const now = nowMs === undefined ? Date.now() : Number(nowMs)
  if (!deadline || !Number.isFinite(now)) {
    return false
  }
  return now >= deadline
}

/* 固件信息串解析 ------------------------------------------------ */

/* 固件 9f7d0016 的读取结果：UTF-8 的 "version|build_date|sha256(16B)[|target]"。
 *   v1.0.0|Oct 17 2026 17:00:59|90e19c9a5f3b2c8190e19c9a5f3b2c81
 *   v1.0.0|Oct 17 2026 17:00:59|90e19c9a5f3b2c8190e19c9a5f3b2c81|1.1.0   <- 升级进行中
 * 第四段 target 是**可选的**（空闲时为空串），见下方 parseFirmwareInfo。
 *
 * ⚠️ 口径陷阱：固件 append_info 取 app_elf_sha256 的**前 16 字节**，按 %02x 展开
 * 是 **32 个十六进制字符**（方案文档里的 "sha256(16)"、任务描述里的示例 16 位都是
 * 按字节数或截断写法说的）。早期按 16 字符校验会让真机读取**永远返回 null**，
 * 症状是「读不到版本、没有升级入口」却查不出原因。所以这里 16 / 32 位都收。
 *
 * sha 仅作身份 / 存活校验（确认重连后拿到的是重启前还是重启后的镜像）。它**不是**
 * 完整摘要，不能拿去和 manifest 的 sha256（64 hex）比较 —— 长度就差一截，比了必然不等。
 *
 * 畸形输入（非字符串 / 空串 / 少分隔符 / sha 非 hex）返回 null，绝不抛异常：
 * 读不到固件信息是可接受的降级（不提供升级入口），抛异常会把整条 BLE 连接打掉。 */
const FIRMWARE_SHA_HEX_LENS = [16, 32]
const FIRMWARE_SHA_RE = /^[0-9a-fA-F]+$/

function parseFirmwareInfo(raw) {
  if (typeof raw !== 'string') {
    return null
  }
  const text = raw.trim()
  if (!text) {
    return null
  }
  const parts = text.split(NEST_FW_INFO_SEPARATOR)
  /* 三段是基线：version / build_date / sha。
   *
   * 第四段是固件后来追加的 **target** —— 正在下载的镜像版本
   * （nest_ota.c:736 nest_ota_target_version()，同时喂给屏幕标签和这个特征），
   * 没有升级在进行时它是空串，所以线上会看到 "v1.0.0|Oct 17 2026 17:00:59|<sha>|"
   * 这种末尾空串的形态。
   *
   * 前三个字段的位置从未变过，所以接受 3 或 4 段是安全的。少于 3 段或多于 4 段
   * 才说明真漂移了 —— 那种情况仍返回 null：宁可当作读不到（降级为不提供升级
   * 入口），也不要拿错位字段去判新。 */
  if (parts.length < 3 || parts.length > 4) {
    return null
  }
  const version = parts[0].trim()
  const buildDate = parts[1].trim()
  const sha = parts[2].trim().toLowerCase()
  if (!version || !isFirmwareSha(sha)) {
    return null
  }
  const info = { version, buildDate, sha }
  if (parts.length === 4) {
    info.target = parts[3].trim()
  }
  return info
}

function isFirmwareSha(sha) {
  if (typeof sha !== 'string' || !FIRMWARE_SHA_RE.test(sha)) {
    return false
  }
  return FIRMWARE_SHA_HEX_LENS.indexOf(sha.length) >= 0
}

/* 版本比较 ------------------------------------------------------ */

/* 逐段转数字再比，不能比字符串 —— '1.2.10' < '1.2.9' 是按字符序比的经典结果，
 * 而实际 10 > 9。容忍：
 *   · 前导 'v' / 'V'（固件 desc->version 可能来自 git describe）
 *   · 段数不同（1.0 == 1.0.0，缺的段按 0 补齐）
 *   · 段尾后缀（1.0.0-dirty 取数字前缀 0；预发布后缀按正式版比，不做语义化排序）
 * 返回 -1 / 0 / 1。任一侧无法解析按相等（0）处理 —— 判不出来就不提供升级建议，
 * 这比拿垃圾版本号误触发一次 OTA 安全得多。 */
function parseSemverParts(value) {
  if (typeof value !== 'string') {
    return null
  }
  const text = value.trim().replace(/^[vV]/, '')
  if (!text) {
    return null
  }
  const segments = text.split('.')
  const parts = []
  for (let i = 0; i < segments.length; i++) {
    const m = /^\d+/.exec(segments[i].trim())
    if (!m) {
      return null
    }
    parts.push(Number(m[0]))
  }
  return parts
}

function compareSemver(a, b) {
  const left = parseSemverParts(a)
  const right = parseSemverParts(b)
  if (!left || !right) {
    return 0
  }
  const len = Math.max(left.length, right.length)
  for (let i = 0; i < len; i++) {
    const lv = i < left.length ? left[i] : 0
    const rv = i < right.length ? right[i] : 0
    if (lv !== rv) {
      return lv > rv ? 1 : -1
    }
  }
  return 0
}

// latest 是否比 current 新。current 读不到（null / 空）时返回 false：
// 没有基线就没有「新」可言，升级入口由 UI 另行提示（读版本失败 ≠ 有新版）。
function isNewerVersion(latest, current) {
  if (typeof latest !== 'string' || typeof current !== 'string') {
    return false
  }
  return compareSemver(latest, current) > 0
}

/* 升级触发帧 ---------------------------------------------------- */

/* 产品路径唯一一帧：ctrl 特征写单字节 0x04 = START_WIFI_PULL。
 * 设备收到后自己去连 Wi-Fi 拉镜像，小程序的活到这一步就结束了 —— 不发镜像数据。
 * 注意 0x15 是 **WRITE（带应答）**：写成功即「设备已受理」，这是唯一可靠的受理信号，
 * 所以相位直接用这个回调做迁移，不要等断链（下载期链路是通的，等不到）。
 *
 * 帧长只能是 1 或 2 字节（第 2 字节是保留的 mode 位，固件当前忽略）；**超过 2 字节
 * 固件直接回 INVALID_ATTR_VALUE_LEN**。所以别想着顺手把 manifest URL、尺寸或签名
 * 塞进这一帧 —— 那些都在设备侧编译期配置或 HTTPS 清单里。 */
function buildStartWifiPullCommand() {
  return new Uint8Array([NEST_PROV_FW_CMD.START_WIFI_PULL]).buffer
}

/* 相位文案 ------------------------------------------------------ */

/* 相位只由**事件**驱动，不看 0x15 状态包里的 state 字节（0x04 路径上它恒 IDLE）。
 *
 * | 事件                          | 相位                         |
 * |-------------------------------|------------------------------|
 * | 0x04 写请求在途               | triggering（55，一瞬）       |
 * | 0x04 写成功 = 设备已受理      | downloading（88）            |
 * | 0x04 写失败（多半不在配网窗口）| failed（读一次 0x15，用 describeWriteFailure 归因）|
 * | status 包 err != 0            | failed（按 describeOtaCtrlError）|
 * | 链路断（设备重启）→ 重连中    | reconnecting（88）           |
 * | 直连连续失败 5 次             | rescan（88）                 |
 * | 到 OTA_TIMEOUT_MS             | timeout（90，不判失败）      |
 * | 重连后读到版本号变化          | success（100）               |
 *
 * ⚠️ 当前构建**下载期不停 BLE、不断链**（M3b 把 mbedTLS 缓冲迁到 PSRAM 后，M3-1 那条
 * 「内存不够只能拆 BLE」的理由已不存在）。所以：
 *   · 不会出现「设备主动断链去下载」这个场景 —— 不要为它设相位或文案；
 *   · 唯一会断链的时刻是设备 `esp_restart()`，那是**成功路径的尾巴**，不是「开始下载」
 *     的信号。按「断链 = 下载开始」写的状态机，在两种世界里含义正好相反，会卡死。
 * 进度节点与蝴蝶 page-ota.js 对齐：88 = 下载与刷写（含重连 / 扫描定位期间），
 * 90 = 超时待确认，100 = 读到新版本号。 */
const OTA_PHASE = {
  IDLE: 'idle',
  TRIGGERING: 'triggering',
  DOWNLOADING: 'downloading',
  RECONNECTING: 'reconnecting',
  RESCAN: 'rescan',
  TIMEOUT: 'timeout',
  SUCCESS: 'success',
  FAILED: 'failed'
}

const OTA_PHASE_TEXT = {
  [OTA_PHASE.IDLE]: { progress: 0, title: '未开始', detail: '' },
  [OTA_PHASE.TRIGGERING]: {
    progress: 55,
    title: '正在发送升级指令',
    detail: '等待设备受理（0x15 写应答）'
  },
  [OTA_PHASE.DOWNLOADING]: {
    progress: 88,
    title: '正在下载固件',
    detail: '设备已受理，正在下载与刷写；订阅了 notify 时进度按 received/total 更新'
  },
  [OTA_PHASE.RECONNECTING]: {
    progress: 88,
    title: '正在重连设备',
    detail: '设备已重启或暂时离线，正在自动重连；连上后核对新版本号'
  },
  [OTA_PHASE.RESCAN]: {
    progress: 88,
    title: '正在定位设备',
    detail: '原设备标识连不上（重启后可能换了地址），正在扫描找回'
  },
  [OTA_PHASE.TIMEOUT]: {
    progress: 90,
    title: '升级超时待确认',
    detail: '设备仍未上报新版本号，重连仍在自动进行，也可手动扫描连接后核对版本'
  },
  [OTA_PHASE.SUCCESS]: { progress: 100, title: '升级完成', detail: '设备已重启并上报新版本号' },
  [OTA_PHASE.FAILED]: { progress: 0, title: '升级失败', detail: '' }
}

// 相位 → 文案。未知相位返回占位文案而不是 undefined，避免 UI 里拼出 "undefined"。
function describeOtaPhase(phase) {
  const found = OTA_PHASE_TEXT[phase]
  if (!found) {
    return { progress: 0, title: '未知状态', detail: '' }
  }
  return { progress: found.progress, title: found.title, detail: found.detail }
}

/* 0x15 状态包最后一字节 error 的错误码 ------------------------- */

/* 0..8 是 BLE 直传路径的分片/校验错误（小程序不实现该路径，只登记编号占位以避免
 * 误解）；9..12 是 Wi-Fi 拉取路径的，**只有这些能在产品路径上被看到**。
 * 注意：这是 0x15 FIRMWARE_CTRL 的错误字节，与 0x12 配网状态包第 4 字节的凭据
 * 拒绝原因（TOO_LONG / MALFORMED）是两回事，不要混用。
 *
 * retryable 是固件侧的语义结论，UI 直接照用、不要"失败就重试"：
 *   9  = 编译期没配 manifest URL → 这台固件的固有能力缺失，重试一万次也一样
 *   10 = 未关联 Wi-Fi → 可重试，但用户得先去配网，光点重试没用
 *   11 = 下载 / 摘要 / 验签 / 落盘失败 → 重试通常同样失败（尤其验签），先查网络与版本
 *   12 = 内部 RAM 不足 → 可重试，但用户得先重启设备腾出连续内存
 *
 * ⚠️ 10 与 12 **刻意不合并**：两条的用户动作不同 ——「去配网」和「重启设备」是两件
 * 不同的事。合起来只能写成「请检查网络或稍后重试」这种取交集的空话，等于两条建议
 * 都给不了，用户点十次也不会好。所以这里宁可多一个码，也不写模糊文案。
 *
 * 13 = 本次写被拒且设备确认「不在配网窗口」。它只出现在**写失败后读 0x15**的场景，
 * 作用是让「窗口」这个结论从「非 9 就猜窗口」变成有证据。文案与 0 相同（动作都是
 * 重新进配网），所以不做第二个 kind。
 *
 * 双通道：未配 URL 时固件**同时**回 ATT 0x0e 与 notify error=9。0x0e 是通用错误、
 * 信息量为零，只用来判断「写操作被拒了」；**具体原因一律以 error 字节为准**。
 *
 * ⚠️ 0x04 路径上这个 11 字节包：**state 字节是死的**（Wi-Fi 下载不驱动 nest_ota 的
 * 状态机，state 恒 IDLE=0），但 received / total 是**真实值**（HTTP_EVENT_ON_DATA
 * 节流更新：≥256 KB 或百分比 ≥2% 才动一次，2.84 MB ≈ 11 包）。所以：
 *   · **不要用 state 字节驱动相位迁移** —— 「state 变 RECEIVING 就离开 downloading」
 *     这类判断在 0x04 路径上永远不会触发；相位由事件驱动（见 OTA_PHASE 上方的表）。
 *   · 要显示进度就用 otaProgressPercent()：只认 received/total，不碰 state、不做时间
 *     估算；total 为 0 时返回 null，UI 显示不确定态而不是 0%。
 *   · err == 0 的包**不是「还没开始」的心跳，而是带着真进度（received/total）的进行中
 *     上报** —— 一次 2.84 MB 下载会来 12–50 包，每包都要读进度，别因为 err 是 0 就丢掉；
 *   · **判失败只认 err != 0**；其余交给 isOtaTimedOut() + 重连后读版本号。
 *
 * 📌 「能不能收到这包」取决于构建，别把结论写死：
 *   当前构建（M3b 把 mbedTLS 缓冲迁到 PSRAM 后）**下载期不停 BLE、不断链**，
 *   所以 err 与进度都推得出来；若将来真按 M3-1 实现「下载前停 BLE」，失败时这包就
 *   推不出去。**两种世界里「超时兜底都是主路径」**，区别只是 notify 能提前多久告知。 */
const OTA_CTRL_ERROR = {
  NONE: 0,
  NO_CAPABILITY: 9,
  UNAVAILABLE: 10,
  FAILED: 11,
  RAM_INSUFFICIENT: 12,
  WRITE_REJECTED: 13
}

const OTA_CTRL_ERROR_TEXT = {
  [OTA_CTRL_ERROR.NO_CAPABILITY]: {
    retryable: false,
    text: '当前固件不支持在线升级'
  },
  [OTA_CTRL_ERROR.UNAVAILABLE]: {
    retryable: true,
    text: '设备未关联 Wi-Fi，请先完成配网后重试'
  },
  [OTA_CTRL_ERROR.RAM_INSUFFICIENT]: {
    retryable: true,
    text: '设备内存不足，请重启设备后重试'
  },
  [OTA_CTRL_ERROR.FAILED]: {
    retryable: false,
    text: '下载或校验失败，请确认网络与固件版本后重试'
  },
  // 13：本次写被拒（不在配网窗口）。文案与"非 9 一律按配网"的默认分支是同一句，
  // 只是现在有证据。放在这张表里是为了让 err=13 若经 notify / READ 流到
  // describeOtaCtrlError() 时不会掉进"未知错误"。
  [OTA_CTRL_ERROR.WRITE_REJECTED]: {
    retryable: true,
    text: '设备不在配网状态，请先让设备进入配网'
  }
}

// error 字节 → { retryable, text }。未知码按不可重试处理：宁可让用户找售后，
// 也不要把一个「每次都会失败」的升级按钮变成无限重试。
function describeOtaCtrlError(code) {
  if (code === OTA_CTRL_ERROR.NONE) {
    return { retryable: false, text: '' }
  }
  const found = OTA_CTRL_ERROR_TEXT[code]
  if (!found) {
    return { retryable: false, text: '升级失败（未知错误）' }
  }
  return { retryable: found.retryable, text: found.text }
}

/* 0x04 写失败时的归因 ------------------------------------------ */

/* 0x15 是 **WRITE（带应答，特征没有 WRITE_NO_RSP）**：写成功 = 设备已在 ATT 层受理，
 * 写失败 = 被拒。但「被拒」有**三种**成因，而微信的 fail 回调不带 ATT 状态码
 * （只有 errCode / errMsg，通常 10008），所以不能只看写失败本身：
 *   · 不在配网窗口            → ATT 0x08 INSUFFICIENT_AUTHOR（最常见，重新配网可解）
 *   · 这版固件没编 manifest URL → ATT 0x0e UNLIKELY（重新配网一万次也不会好）
 *   · 帧长 > 2 或未知 opcode    → ATT 0x0d INVALID_ATTR_VALUE_LEN（协议/版本不匹配）
 * 后两种若也提示「请重新配网」，用户会在一条**永远不可能成功**的路径上反复试。
 *
 * 解法：写失败后**读一次 0x15**（它同时是 READ 特征，返回 11 字节，第 11 字节是 err；
 * 读是幂等的，不改设备状态、不消耗 pending 标志），按下面的规则归因：
 *   err == 9  → 这版固件不支持在线升级（别引导去配网）
 *   err == 13 → 本次确实是被「不在配网窗口」拒的（有证据）
 *   其余任何值 → 同样按「命令未被受理，多半不在配网窗口」处理（含残留的 11/12）
 *   读失败     → GATT 层不可用，按「设备已不在了」处理
 *
 * ⚠️ 为什么不按 err 的 11/12/10 回放具体失败原因：**err 是跨次残留的**。固件只在
 * 「受理成功」时清零，失败时保留。所以「上一轮失败留下 11 → 用户点重试 → 设备已离开
 * 配网窗口 → 写被拒 → 读回 11」这条链上，11 属于**上一次**，不是本次被拒的原因；照它
 * 显示「下载或校验失败」会让用户反复重试下载，而真正要做的只是让设备回到配网状态。
 * 写被拒发生在受理之前，任何非 9 的 err 都不能解释本次拒绝。
 *
 * 📌 13 已定稿：窗口外写被拒时固件在 `handle_ota_ctrl` 的 `!mode` 分支置 13（该处是
 * 唯一拒写点，0x01~0x04 全部经过），所以「写失败 → 读 0x15」里读到 13 就是**本次**
 * 被拒的确证。注意：**即使有了 13，err == 0 仍归到「不在配网」** —— 13 是否存在没有
 * 运行时能力位可查（0x16 只有 version/build/sha，拿版本号阈值当特性开关是把用户可见的
 * 数字当协议开关），而 0 的两种解释（窗口 / 帧格式）用户动作完全相同（重新进配网）。
 * 把 0 断言成「版本不匹配」会把「动作错」报成「版本错」，反而引导用户去升级或换设备。 */
const OTA_WRITE_FAILED_TEXT = OTA_CTRL_ERROR_TEXT[OTA_CTRL_ERROR.WRITE_REJECTED].text

// 写失败归因结果。kind 供 UI 决定是否显示「重试」按钮，text 是给用户的那句话。
const OTA_WRITE_FAILURE = {
  NO_CAPABILITY: 'no_capability',
  NOT_IN_PROVISIONING: 'not_in_provisioning',
  UNREACHABLE: 'unreachable'
}

/* errCode：写失败后从 0x15 读回的 err 字节；读本身失败传 null / undefined。 */
function describeWriteFailure(errCode) {
  if (errCode === null || errCode === undefined || errCode === '') {
    return {
      kind: OTA_WRITE_FAILURE.UNREACHABLE,
      retryable: true,
      text: '设备已断开，请重新连接后再试'
    }
  }
  if (Number(errCode) === OTA_CTRL_ERROR.NO_CAPABILITY) {
    return {
      kind: OTA_WRITE_FAILURE.NO_CAPABILITY,
      retryable: false,
      text: OTA_CTRL_ERROR_TEXT[OTA_CTRL_ERROR.NO_CAPABILITY].text
    }
  }
  // 13 与"其余值"的动作相同，分开写只是让 intent 显式：读到 13 时"不在配网"是有证据的
  // 结论；读到其它值（含残留 11/12、0）时是按"写被拒发生在受理之前"做的合理推断。
  return {
    kind: OTA_WRITE_FAILURE.NOT_IN_PROVISIONING,
    retryable: true,
    text: OTA_WRITE_FAILED_TEXT
  }
}

/* 0x15 status 包的进度 ----------------------------------------- */

/* 包结构（11 字节）：[state][pct][received u32 LE][total u32 LE][err]
 * 算百分比只认 received / total：
 *   · 失败时 received **不清零**（固件保留实际下载量，便于显示「下到 62% 断了」）；
 *   · received > total 时按 100 截断：manifest 的 size 与 HTTP Content-Length 不一致
 *     时会出现，显示 120% 比显示 100% 更像小程序坏了。注意截断到 100% **不等于成功**
 *     （固件会交叉核对并以 err=11 结束），成功判据永远是重连后读到的版本号；
 *   · 向下取整：round(99.9) 会在还在下载时显示 100%，那是把显示精度当状态。
 *
 * ⚠️ total == 0 有**两种**来源，别合并成一个「不确定态」：
 *   · received == 0 && total == 0 → **刚受理**（触发时固件把计数清成 0/0，下一包才带
 *     真值）。这时显示「准备中」，不要显示「大小未知」——否则用户点下升级先看到一瞬
 *     「大小未知」，2% 时又突然变成有百分比，白跳一次；
 *   · received > 0 && total == 0 → **manifest 没写 size**，整段下载都没有总大小，
 *     只能显示已下载字节数。
 * 用 describeOtaProgress() 拿三态；只要数字时用 otaProgressPercent()（两种 0 都返回 null）。
 *
 * ⚠️ **先判 err，再渲染进度**：`just_accepted` 只表示「命令被受理」，不代表「下载已开始」
 * —— 内存预检发生在受理**之后**，预检不过会直接置 err=12 且不创建下载任务。所以存在
 * 「0/0 包 → 下一包 0/0 且 err=12」这种序列。把 just_accepted 当成"已开始下载"去播
 * 准备动画，会闪一下「准备中」再变失败。正确顺序：readOtaError() 非 0 → 按失败处理，
 * 不渲染进度。 */
const OTA_STATUS_MIN_BYTES = 10
const OTA_STATUS_RECEIVED_OFFSET = 2
const OTA_STATUS_TOTAL_OFFSET = 6
const OTA_STATUS_ERROR_OFFSET = 10

const OTA_PROGRESS = {
  JUST_ACCEPTED: 'just_accepted',
  UNKNOWN_SIZE: 'unknown_size',
  PERCENT: 'percent'
}

function otaProgressPercent(statusBytes) {
  const view = readOtaCounters(statusBytes)
  if (!view || !view.total) {
    return null
  }
  return percentOf(view.received, view.total)
}

/* 三态进度：{ kind, percent, received, total }；无法解析返回 null。
 *   kind = JUST_ACCEPTED → percent 为 null，UI 显示「准备中」
 *   kind = UNKNOWN_SIZE  → percent 为 null，UI 显示已下载字节数
 *   kind = PERCENT       → percent 0..100 */
function describeOtaProgress(statusBytes) {
  const view = readOtaCounters(statusBytes)
  if (!view) {
    return null
  }
  if (view.total > 0) {
    return {
      kind: OTA_PROGRESS.PERCENT,
      percent: percentOf(view.received, view.total),
      received: view.received,
      total: view.total
    }
  }
  return {
    kind: view.received > 0 ? OTA_PROGRESS.UNKNOWN_SIZE : OTA_PROGRESS.JUST_ACCEPTED,
    percent: null,
    received: view.received,
    total: 0
  }
}

function readOtaCounters(statusBytes) {
  const view = toDataView(statusBytes)
  if (!view || view.byteLength < OTA_STATUS_MIN_BYTES) {
    return null
  }
  return {
    received: view.getUint32(OTA_STATUS_RECEIVED_OFFSET, true),
    total: view.getUint32(OTA_STATUS_TOTAL_OFFSET, true)
  }
}

function percentOf(received, total) {
  const percent = Math.floor((received * 100) / total)
  return Math.max(0, Math.min(100, percent))
}

/* 0x15 状态包的 err 字节（第 11 字节）。包不完整或类型不对返回 null。
 * UI 的判定顺序：先 readOtaError()，非 0 走 describeOtaCtrlError()，否则再渲染进度。 */
function readOtaError(statusBytes) {
  const view = toDataView(statusBytes)
  if (!view || view.byteLength < OTA_STATUS_ERROR_OFFSET + 1) {
    return null
  }
  return view.getUint8(OTA_STATUS_ERROR_OFFSET)
}

// 接受 wx.readBLECharacteristicValue 的 ArrayBuffer，也接受 Uint8Array（测试与 Node 方便）。
function toDataView(bytes) {
  if (!bytes) {
    return null
  }
  if (bytes instanceof ArrayBuffer) {
    return new DataView(bytes)
  }
  if (bytes.buffer instanceof ArrayBuffer) {
    const offset = bytes.byteOffset || 0
    return new DataView(bytes.buffer, offset, bytes.byteLength)
  }
  return null
}

module.exports = {
  OTA_CTRL_ERROR,
  OTA_CTRL_ERROR_TEXT,
  OTA_PHASE,
  OTA_PHASE_TEXT,
  OTA_PROGRESS,
  OTA_STATUS_ERROR_OFFSET,
  OTA_STATUS_RECEIVED_OFFSET,
  OTA_STATUS_TOTAL_OFFSET,
  OTA_TIMING,
  OTA_WRITE_FAILED_TEXT,
  OTA_WRITE_FAILURE,
  buildStartWifiPullCommand,
  compareSemver,
  describeOtaCtrlError,
  describeOtaPhase,
  describeOtaProgress,
  describeWriteFailure,
  isFirmwareSha,
  isNewerVersion,
  isOtaTimedOut,
  otaDeadlineAt,
  otaProgressPercent,
  parseFirmwareInfo,
  parseSemverParts,
  readOtaError
}
