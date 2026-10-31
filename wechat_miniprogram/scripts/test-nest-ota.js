/**
 * papillon_nest 终端固件 OTA 纯逻辑单测（无框架，只用 assert）。
 *
 * 为什么单独一个脚本：这一层的两个 bug 都是「读代码看不出来、真机试也难定位」的类型 ——
 *   · 版本比较退化成字符串比较 → 1.2.10 判成比 1.2.9 旧，设备永远显示「已最新」
 *   · 触发帧字节写错 / 多一个字节 → 设备回 INVALID_ATTR_VALUE_LEN，用户只看到「升级失败」
 * 两者都能在 Node 里秒级验证，没理由留给真机。
 *
 * 纪律：期望值写死在这里的是**协议约定**（0x04、三段格式、逐段数值比较），不是实现细节；
 * 时序常量则从 ble-protocol.js 反查，防止 nest-ota.js 里悄悄复制出一份数值不同的副本。
 *
 * 运行：node scripts/test-nest-ota.js
 */
const assert = require('assert')
const fs = require('fs')
const path = require('path')

const MP = path.join(__dirname, '..', 'miniprogram')
const proto = require(path.join(MP, 'utils/ble-protocol.js'))
const ota = require(path.join(MP, 'utils/nest-ota.js'))

let pass = 0
let fail = 0
function t(label, fn) {
  try {
    fn()
    pass++
    console.log(`  OK   ${label}`)
  } catch (err) {
    fail++
    console.log(`  FAIL ${label}`)
    console.log(`       ${err && err.message ? err.message.split('\n').join('\n       ') : err}`)
  }
}

/* ---------------- 1. parseFirmwareInfo ---------------- */
console.log('\n[1] parseFirmwareInfo：固件信息串 "version|build_date|sha256(16)"')
t('正常串解析成三段', () => {
  const info = ota.parseFirmwareInfo('1.0.0|Oct 17 2026 17:00:59|90e19c9a5f3b2c81')
  assert.deepStrictEqual(info, {
    version: '1.0.0',
    buildDate: 'Oct 17 2026 17:00:59',
    sha: '90e19c9a5f3b2c81'
  })
})
t('真机格式（sha = 32 hex，即 sha256 前 16 字节）必须能解析', () => {
  // 固件 nest_wifi_prov.c append_info：前 16 字节 × %02x = 32 个 hex 字符。
  // 若解析器只认 16 字符，真机上会「永远读不到版本」——这条断言就是防那个回归。
  const info = ota.parseFirmwareInfo('1.0.0|Oct 17 2026 17:00:59|90e19c9a5f3b2c8190e19c9a5f3b2c81')
  assert.strictEqual(info.version, '1.0.0')
  assert.strictEqual(info.sha.length, 32)
})
t('首尾空白被裁掉', () => {
  const info = ota.parseFirmwareInfo('  1.0.0 | Oct 17 2026 17:00:59 | 90e19c9a5f3b2c81 \n')
  assert.strictEqual(info.version, '1.0.0')
  assert.strictEqual(info.buildDate, 'Oct 17 2026 17:00:59')
  assert.strictEqual(info.sha, '90e19c9a5f3b2c81')
})
t('大写 sha 归一成小写（只做身份比对，大小写同一份）', () => {
  assert.strictEqual(ota.parseFirmwareInfo('1.0.0|d|90E19C9A5F3B2C81').sha, '90e19c9a5f3b2c81')
})
t('缺分隔符（只有 version）返回 null', () => {
  assert.strictEqual(ota.parseFirmwareInfo('1.0.0'), null)
})
t('少一段（只有两段）返回 null', () => {
  assert.strictEqual(ota.parseFirmwareInfo('1.0.0|Oct 17 2026 17:00:59'), null)
})
/* 第四段不再是漂移：固件会追加 target（正在下载的镜像版本，
 * nest_ota.c:736 nest_ota_target_version()），空闲时它是空串。前三个字段位置
 * 从未变过，所以 4 段必须能解析 —— 曾经这里断言 4 段返回 null，而固件已经
 * 在发 4 段了，结果是真机上永远读不到版本（不报错、只是没有升级入口）。
 * 真正的漂移是 5 段以上或不足 3 段。 */
t('四段（含 target）正常解析，target 单独返回', () => {
  const info = ota.parseFirmwareInfo('1.0.0|d|90e19c9a5f3b2c81|1.1.0')
  assert.ok(info, '四段应当解析成功')
  assert.strictEqual(info.version, '1.0.0')
  assert.strictEqual(info.sha, '90e19c9a5f3b2c81')
  assert.strictEqual(info.target, '1.1.0')
})
t('四段但 target 为空串（空闲时的真实形态）也能解析', () => {
  const info = ota.parseFirmwareInfo('1.0.0|d|90e19c9a5f3b2c81|')
  assert.ok(info, '空闲形态应当解析成功')
  assert.strictEqual(info.target, '')
})
t('三段（老固件）不带 target 字段', () => {
  const info = ota.parseFirmwareInfo('1.0.0|d|90e19c9a5f3b2c81')
  assert.ok(info)
  assert.strictEqual(info.target, undefined)
})
t('多两段（五个字段）返回 null —— 真漂移了', () => {
  assert.strictEqual(ota.parseFirmwareInfo('1.0.0|d|90e19c9a5f3b2c81|a|b'), null)
})
t('空串返回 null', () => {
  assert.strictEqual(ota.parseFirmwareInfo(''), null)
})
t('纯空白串返回 null', () => {
  assert.strictEqual(ota.parseFirmwareInfo('   '), null)
})
t('null / undefined / 数字返回 null 且不抛', () => {
  assert.strictEqual(ota.parseFirmwareInfo(null), null)
  assert.strictEqual(ota.parseFirmwareInfo(undefined), null)
  assert.strictEqual(ota.parseFirmwareInfo(12345), null)
})
t('version 空返回 null', () => {
  assert.strictEqual(ota.parseFirmwareInfo('|Oct 17 2026 17:00:59|90e19c9a5f3b2c81'), null)
})
t('sha 长度不是 16 / 32 返回 null（截断/串行都算坏数据）', () => {
  assert.strictEqual(ota.parseFirmwareInfo('1.0.0|d|90e19c9a5f3b2c8'), null)
  assert.strictEqual(ota.parseFirmwareInfo('1.0.0|d|90e19c9a5f3b2c811'), null)
  assert.strictEqual(ota.parseFirmwareInfo(`1.0.0|d|${'a'.repeat(33)}`), null)
  assert.strictEqual(ota.parseFirmwareInfo(`1.0.0|d|${'a'.repeat(64)}`), null)
})
t('sha 含非 hex 字符返回 null', () => {
  assert.strictEqual(ota.parseFirmwareInfo('1.0.0|d|90e19c9a5f3b2c8z'), null)
})
t('sha 只有 16/32 hex，不是 64 hex 完整摘要 —— 不能拿去和 manifest 的 sha256 比', () => {
  const info = ota.parseFirmwareInfo('1.0.0|d|90e19c9a5f3b2c8190e19c9a5f3b2c81')
  assert.strictEqual(info.sha.length, 32)
  assert.notStrictEqual(info.sha.length, 64)
})

/* ---------------- 2. compareSemver ---------------- */
console.log('\n[2] compareSemver：逐段数值比较（不是字符串比较）')
t('1.2.10 > 1.2.9（字符串比较会判反的经典陷阱）', () => {
  assert.strictEqual(ota.compareSemver('1.2.10', '1.2.9'), 1)
  assert.ok('1.2.10' < '1.2.9', '前提校验：按字符串比确实是 "1.2.10" < "1.2.9"，说明这个用例真的在测数值比较')
})
t('1.0 == 1.0.0（段数不同按 0 补齐）', () => {
  assert.strictEqual(ota.compareSemver('1.0', '1.0.0'), 0)
})
t("'v2.0.1' > '2.0.0'（容忍 v 前缀）", () => {
  assert.strictEqual(ota.compareSemver('v2.0.1', '2.0.0'), 1)
  assert.strictEqual(ota.compareSemver('2.0.0', 'V2.0.1'), -1)
})
t('完全相等返回 0', () => {
  assert.strictEqual(ota.compareSemver('1.0.0', '1.0.0'), 0)
})
t('反向比较返回 -1', () => {
  assert.strictEqual(ota.compareSemver('1.0.0', '1.0.1'), -1)
})
t('高位优先：2.0.0 < 10.0.0', () => {
  assert.strictEqual(ota.compareSemver('2.0.0', '10.0.0'), -1)
})
t('build 后缀只取数字前缀：1.0.0-dirty == 1.0.0', () => {
  assert.strictEqual(ota.compareSemver('1.0.0-dirty', '1.0.0'), 0)
})
t('非法输入按相等处理（不抛、也不误触发升级）', () => {
  assert.strictEqual(ota.compareSemver('', '1.0.0'), 0)
  assert.strictEqual(ota.compareSemver(null, '1.0.0'), 0)
  assert.strictEqual(ota.compareSemver('abc', '1.0.0'), 0)
})

/* ---------------- 3. isNewerVersion ---------------- */
console.log('\n[3] isNewerVersion：latest 是否比 current 新')
t('真方向：manifest 1.0.1 > 设备 1.0.0', () => {
  assert.strictEqual(ota.isNewerVersion('1.0.1', '1.0.0'), true)
})
t('假方向：manifest 1.0.0 不新于设备 1.0.0', () => {
  assert.strictEqual(ota.isNewerVersion('1.0.0', '1.0.0'), false)
})
t('假方向：manifest 0.9.9 旧于设备 1.0.0', () => {
  assert.strictEqual(ota.isNewerVersion('0.9.9', '1.0.0'), false)
})
t('current 读不到时不报「有新版」', () => {
  assert.strictEqual(ota.isNewerVersion('1.0.1', null), false)
  assert.strictEqual(ota.isNewerVersion('1.0.1', ''), false)
})

/* ---------------- 4. buildStartWifiPullCommand ---------------- */
console.log('\n[4] buildStartWifiPullCommand：ctrl 特征写入帧')
t('数组长度 1、首字节 0x04', () => {
  const buf = ota.buildStartWifiPullCommand()
  assert.ok(buf instanceof ArrayBuffer, '应返回 ArrayBuffer（wx.writeBLECharacteristicValue 的 value 类型）')
  const bytes = Array.from(new Uint8Array(buf))
  assert.deepStrictEqual(bytes, [0x04])
})
t('返回的确实是 [0x04] 而不是别的字节（常量对账）', () => {
  assert.strictEqual(proto.NEST_PROV_FW_CMD.START_WIFI_PULL, 0x04)
  assert.deepStrictEqual(Array.from(new Uint8Array(ota.buildStartWifiPullCommand())), [0x04])
})

/* ---------------- 5. 时序常量与蝴蝶同源 ---------------- */
console.log('\n[5] 时序常量：必须转发自 ble-protocol.js，不能在本模块重写一份')
t('timeoutMs === OTA_TIMEOUT_MS', () => {
  assert.strictEqual(ota.OTA_TIMING.timeoutMs, proto.OTA_TIMEOUT_MS)
})
t('reconnectIntervalMs === OTA_RECONNECT_INTERVAL_MS', () => {
  assert.strictEqual(ota.OTA_TIMING.reconnectIntervalMs, proto.OTA_RECONNECT_INTERVAL_MS)
})
t('reconnectMaxMs === OTA_RECONNECT_MAX_MS', () => {
  assert.strictEqual(ota.OTA_TIMING.reconnectMaxMs, proto.OTA_RECONNECT_MAX_MS)
})
t('rescanAfterFails === OTA_RESCAN_AFTER_FAILS', () => {
  assert.strictEqual(ota.OTA_TIMING.rescanAfterFails, proto.OTA_RESCAN_AFTER_FAILS)
})
t('resolveScanMs === OTA_RESOLVE_SCAN_MS', () => {
  assert.strictEqual(ota.OTA_TIMING.resolveScanMs, proto.OTA_RESOLVE_SCAN_MS)
})
t('数值本身仍是蝴蝶已验证的那组（4 分钟 / 3s / 5 分钟 / 5 次 / 20s）', () => {
  assert.strictEqual(proto.OTA_TIMEOUT_MS, 240000)
  assert.strictEqual(proto.OTA_RECONNECT_INTERVAL_MS, 3000)
  assert.strictEqual(proto.OTA_RECONNECT_MAX_MS, 300000)
  assert.strictEqual(proto.OTA_RESCAN_AFTER_FAILS, 5)
  assert.strictEqual(proto.OTA_RESOLVE_SCAN_MS, 20000)
})
t('超时从「0x04 写成功」起算，与链路是否断开无关', () => {
  // 失败路径下设备不重启、BLE 不断开；只靠"等断开"会永远停在 88%。
  // 判据必须是 now - startedAt >= timeoutMs，而不是 now - disconnectedAt。
  const startedAt = 1700000000000
  assert.strictEqual(ota.otaDeadlineAt(startedAt), startedAt + proto.OTA_TIMEOUT_MS)
  assert.strictEqual(ota.isOtaTimedOut(startedAt, startedAt + proto.OTA_TIMEOUT_MS - 1), false)
  assert.strictEqual(ota.isOtaTimedOut(startedAt, startedAt + proto.OTA_TIMEOUT_MS), true)
})
t('超时判定的非法输入不抛、也不误判超时', () => {
  assert.strictEqual(ota.otaDeadlineAt(0), 0)
  assert.strictEqual(ota.otaDeadlineAt('abc'), 0)
  assert.strictEqual(ota.isOtaTimedOut(0, 1700000000000), false)
  assert.strictEqual(ota.isOtaTimedOut(1700000000000, NaN), false)
})

/* ---------------- 6. describeOtaPhase ---------------- */
console.log('\n[6] describeOtaPhase：相位 → 中文文案')
t('每个已定义相位都有非空中文标题', () => {
  Object.keys(ota.OTA_PHASE).forEach(key => {
    const view = ota.describeOtaPhase(ota.OTA_PHASE[key])
    assert.ok(view.title && view.title !== '未知状态', `${key} 缺文案`)
    assert.strictEqual(typeof view.progress, 'number')
  })
})
t('进度节点与蝴蝶 page-ota.js 对齐（55 / 88 / 90 / 100）', () => {
  // 55 = 写请求在途；88 = 设备已受理（ATT 写成功即下载，不等断链）；
  // 90 = 超时待确认；100 = 读到新版本号。65 已废弃：它是"等设备断 BLE"的旧语义。
  assert.strictEqual(ota.describeOtaPhase(ota.OTA_PHASE.TRIGGERING).progress, 55)
  assert.strictEqual(ota.describeOtaPhase(ota.OTA_PHASE.DOWNLOADING).progress, 88)
  assert.strictEqual(ota.describeOtaPhase(ota.OTA_PHASE.TIMEOUT).progress, 90)
  assert.strictEqual(ota.describeOtaPhase(ota.OTA_PHASE.SUCCESS).progress, 100)
})
t('相位全集固定为 8 个，不含「设备主动断链去下载」的死相位', () => {
  // 当前构建下载期不停 BLE、不断链，唯一断链时刻是设备重启（成功路径的尾巴）。
  // 所以不设「handoff / waiting-disconnect」这类相位；相位只由事件驱动。
  assert.deepStrictEqual(Object.keys(ota.OTA_PHASE).sort(), [
    'DOWNLOADING', 'FAILED', 'IDLE', 'RECONNECTING', 'RESCAN', 'SUCCESS', 'TIMEOUT', 'TRIGGERING'
  ])
})
t('phase 文案里不再出现「设备断蓝牙/让出射频」这类已作废的描述', () => {
  Object.keys(ota.OTA_PHASE).forEach(key => {
    const view = ota.describeOtaPhase(ota.OTA_PHASE[key])
    assert.strictEqual(view.detail.indexOf('让出蓝牙'), -1, `${key} 仍写着让出蓝牙：${view.detail}`)
    assert.strictEqual(view.detail.indexOf('已断蓝牙'), -1, `${key} 仍写着已断蓝牙：${view.detail}`)
  })
})
t('未知相位返回占位文案而不是 undefined', () => {
  const view = ota.describeOtaPhase('no-such-phase')
  assert.strictEqual(view.title, '未知状态')
  assert.strictEqual(view.progress, 0)
})
t('返回值是副本：改它不会污染内部文案表', () => {
  const view = ota.describeOtaPhase(ota.OTA_PHASE.SUCCESS)
  view.title = '被改过'
  assert.strictEqual(ota.describeOtaPhase(ota.OTA_PHASE.SUCCESS).title, '升级完成')
})

/* ---------------- 7. 0x15 状态包 error 字节 ---------------- */
console.log('\n[7] describeOtaCtrlError：0x15 状态包 error 字节（9 / 10 / 11 / 12）')
t('error 9 = 本固件无 Wi-Fi OTA 能力 → 不可重试，文案说"不支持"', () => {
  assert.strictEqual(ota.OTA_CTRL_ERROR.NO_CAPABILITY, 9)
  const view = ota.describeOtaCtrlError(9)
  assert.strictEqual(view.retryable, false)
  assert.ok(view.text.indexOf('不支持') >= 0, `文案缺动作关键词：${view.text}`)
})
t('error 10 = 未关联 Wi-Fi → 可重试，文案必须指向「配网」', () => {
  assert.strictEqual(ota.OTA_CTRL_ERROR.UNAVAILABLE, 10)
  const view = ota.describeOtaCtrlError(10)
  assert.strictEqual(view.retryable, true)
  // 10 与 12 拆开的唯一理由就是用户动作不同：10 的动作是"去配网"。
  // 若文案退化成"请稍后重试"这类空话，这条断言会红。
  assert.ok(view.text.indexOf('配网') >= 0, `文案缺动作关键词：${view.text}`)
  assert.strictEqual(view.text.indexOf('重启'), -1, `10 不该出现 12 的动作：${view.text}`)
})
t('error 12 = 内部 RAM 不足 → 可重试，文案必须指向「重启」', () => {
  assert.strictEqual(ota.OTA_CTRL_ERROR.RAM_INSUFFICIENT, 12)
  const view = ota.describeOtaCtrlError(12)
  assert.strictEqual(view.retryable, true)
  assert.ok(view.text.indexOf('重启') >= 0, `文案缺动作关键词：${view.text}`)
  assert.strictEqual(view.text.indexOf('配网'), -1, `12 不该出现 10 的动作：${view.text}`)
})
t('error 11 = 下载/校验失败 → 不无脑重试', () => {
  assert.strictEqual(ota.OTA_CTRL_ERROR.FAILED, 11)
  assert.strictEqual(ota.describeOtaCtrlError(11).retryable, false)
})
t('0x04 写失败的文案：直接指向「进入配网」，不含用户看不懂的 ATT 码', () => {
  assert.strictEqual(ota.OTA_WRITE_FAILED_TEXT, '设备不在配网状态，请先让设备进入配网')
  assert.strictEqual(ota.OTA_WRITE_FAILED_TEXT.indexOf('0x08'), -1)
  assert.strictEqual(ota.OTA_WRITE_FAILED_TEXT.indexOf('INSUFFICIENT'), -1)
})
t('写失败归因：读回 err=9 →「不支持」，不给配网引导', () => {
  const view = ota.describeWriteFailure(9)
  assert.strictEqual(view.kind, ota.OTA_WRITE_FAILURE.NO_CAPABILITY)
  assert.strictEqual(view.retryable, false)
  assert.ok(view.text.indexOf('不支持') >= 0)
  // 关键：这种情况下让用户去配网，他会在一条永远不可能成功的路径上来回试。
  assert.strictEqual(view.text.indexOf('配网'), -1, `err=9 不该引导配网：${view.text}`)
})
t('写失败归因：读回 err=0 → 不在配网状态，可重试', () => {
  const view = ota.describeWriteFailure(0)
  assert.strictEqual(view.kind, ota.OTA_WRITE_FAILURE.NOT_IN_PROVISIONING)
  assert.strictEqual(view.retryable, true)
  assert.strictEqual(view.text, ota.OTA_WRITE_FAILED_TEXT)
})
t('写失败归因：读本身失败（null）→ 按「设备已断开」处理', () => {
  const view = ota.describeWriteFailure(null)
  assert.strictEqual(view.kind, ota.OTA_WRITE_FAILURE.UNREACHABLE)
  assert.strictEqual(view.retryable, true)
  assert.ok(view.text.indexOf('断开') >= 0)
})
t('写失败归因：err=13（固件确证本次被窗口拒绝）→ 不在配网，文案与 0 同一句', () => {
  assert.strictEqual(ota.OTA_CTRL_ERROR.WRITE_REJECTED, 13)
  const view = ota.describeWriteFailure(13)
  assert.strictEqual(view.kind, ota.OTA_WRITE_FAILURE.NOT_IN_PROVISIONING)
  assert.strictEqual(view.retryable, true)
  assert.strictEqual(view.text, ota.OTA_WRITE_FAILED_TEXT)
  // 13 不能把上次失败的详情带出来
  assert.strictEqual(view.text.indexOf('下载或校验失败'), -1)
  // 但 13 若经 READ/notify 流到 describeOtaCtrlError，也不能掉进"未知错误"
  const ctrl = ota.describeOtaCtrlError(13)
  assert.strictEqual(ctrl.retryable, true)
  assert.ok(ctrl.text.indexOf('配网') >= 0, `err=13 的文案丢了动作：${ctrl.text}`)
})
t('写失败归因：残留的 11 / 12 不回放具体失败原因（那是上一次的，不是本次被拒的原因）', () => {
  // 链路：上次失败留下 11 → 用户重试 → 设备已离开配网窗口 → 写被拒 → 读回 11。
  // 若照 11 显示「下载或校验失败」，用户会反复重试下载，而真正要做的只是回到配网状态。
  ;[11, 12, 10, 0].forEach(code => {
    const view = ota.describeWriteFailure(code)
    assert.strictEqual(view.kind, ota.OTA_WRITE_FAILURE.NOT_IN_PROVISIONING, `err=${code} 归因错了`)
    assert.strictEqual(view.text, ota.OTA_WRITE_FAILED_TEXT, `err=${code} 回放了残留文案`)
    assert.strictEqual(view.retryable, true)
  })
})
t('error 0 = 无错误，文案为空', () => {
  const view = ota.describeOtaCtrlError(0)
  assert.strictEqual(view.retryable, false)
  assert.strictEqual(view.text, '')
})
t('未知 error 码按不可重试处理（不变成无限重试按钮）', () => {
  const view = ota.describeOtaCtrlError(7)
  assert.strictEqual(view.retryable, false)
  assert.ok(view.text.indexOf('未知') >= 0)
})

/* ---------------- 8. 0x15 status 包进度 ---------------- */
console.log('\n[8] otaProgressPercent / describeOtaProgress：只认 received / total（state 不参与）')

// [state][pct][received u32 LE][total u32 LE][err]
function statusPacket(received, total, state, err) {
  const buf = new ArrayBuffer(11)
  const view = new DataView(buf)
  view.setUint8(0, state === undefined ? 0 : state)
  view.setUint8(1, 0)
  view.setUint32(2, received, true)
  view.setUint32(6, total, true)
  view.setUint8(10, err === undefined ? 0 : err)
  return buf
}

t('正常值：1.49 MB / 2.98 MB → 50%', () => {
  const received = 1490000
  const total = 2980000
  assert.strictEqual(ota.otaProgressPercent(statusPacket(received, total)), 50)
})
t('received = 0 → 0%（不是 null，也不是 NaN）', () => {
  assert.strictEqual(ota.otaProgressPercent(statusPacket(0, 2980000)), 0)
})
t('total = 0（清单没拿到）→ null，绝不除零', () => {
  const got = ota.otaProgressPercent(statusPacket(1024, 0))
  assert.strictEqual(got, null)
  assert.notStrictEqual(got, 0)
})
t('received > total（Content-Length 与实际不符）→ 截断到 100', () => {
  assert.strictEqual(ota.otaProgressPercent(statusPacket(4000000, 2980000)), 100)
})
t('向下取整：99.9% 不显示成 100%', () => {
  assert.strictEqual(ota.otaProgressPercent(statusPacket(999, 1000)), 99)
  assert.strictEqual(ota.otaProgressPercent(statusPacket(1000, 1000)), 100)
})
t('state 字节不参与计算：state=RECEIVING 与 state=IDLE 结果一致', () => {
  const a = ota.otaProgressPercent(statusPacket(745000, 2980000, 0))
  const b = ota.otaProgressPercent(statusPacket(745000, 2980000, 3))
  assert.strictEqual(a, 25)
  assert.strictEqual(b, 25)
})
t('接受 Uint8Array（不只是 ArrayBuffer）', () => {
  const bytes = new Uint8Array(statusPacket(1000, 4000))
  assert.strictEqual(ota.otaProgressPercent(bytes), 25)
})
t('total = 0 且 received = 0（刚受理）→ JUST_ACCEPTED，不是「大小未知」', () => {
  // 触发时固件把计数清成 0/0，下一包才带真值。若把这一包显示成「大小未知」，
  // 用户会先看到一瞬「大小未知」，2% 时又跳成有百分比 —— 这一跳白跳。
  const view = ota.describeOtaProgress(statusPacket(0, 0))
  assert.strictEqual(view.kind, ota.OTA_PROGRESS.JUST_ACCEPTED)
  assert.strictEqual(view.percent, null)
  assert.strictEqual(view.received, 0)
})
t('total = 0 且 received > 0（manifest 没写 size）→ UNKNOWN_SIZE', () => {
  const view = ota.describeOtaProgress(statusPacket(1024 * 512, 0))
  assert.strictEqual(view.kind, ota.OTA_PROGRESS.UNKNOWN_SIZE)
  assert.strictEqual(view.percent, null)
  assert.strictEqual(view.received, 1024 * 512)
})
t('total > 0 → PERCENT，带 received/total 供 UI 显示字节数', () => {
  const view = ota.describeOtaProgress(statusPacket(745000, 2980000))
  assert.strictEqual(view.kind, ota.OTA_PROGRESS.PERCENT)
  assert.strictEqual(view.percent, 25)
  assert.strictEqual(view.received, 745000)
  assert.strictEqual(view.total, 2980000)
})
t('describeOtaProgress 对非法输入返回 null', () => {
  assert.strictEqual(ota.describeOtaProgress(new ArrayBuffer(9)), null)
  assert.strictEqual(ota.describeOtaProgress(null), null)
})
t('readOtaError：取第 11 字节（err），短包与非法输入返回 null', () => {
  assert.strictEqual(ota.OTA_STATUS_ERROR_OFFSET, 10)
  assert.strictEqual(ota.readOtaError(statusPacket(0, 0, 0, 12)), 12)
  assert.strictEqual(ota.readOtaError(statusPacket(0, 0, 0, 0)), 0)
  assert.strictEqual(ota.readOtaError(new ArrayBuffer(10)), null)
  assert.strictEqual(ota.readOtaError(null), null)
})
t('判定顺序：just_accepted + err=12 应先按失败处理（预检在受理之后）', () => {
  // 内存预检失败时固件不创建下载任务，先来一包 0/0，下一包 0/0 且 err=12。
  // 若 UI 先渲染「准备中」，会闪一下再变失败；正确顺序是先看 err。
  const bytes = statusPacket(0, 0, 0, 12)
  assert.strictEqual(ota.describeOtaProgress(bytes).kind, ota.OTA_PROGRESS.JUST_ACCEPTED)
  assert.strictEqual(ota.readOtaError(bytes), 12)
  assert.strictEqual(ota.describeOtaCtrlError(ota.readOtaError(bytes)).retryable, true)
})
t('短包 / null / 非法类型 → null，不抛异常', () => {
  assert.strictEqual(ota.otaProgressPercent(new ArrayBuffer(9)), null)
  assert.strictEqual(ota.otaProgressPercent(null), null)
  assert.strictEqual(ota.otaProgressPercent(undefined), null)
  assert.strictEqual(ota.otaProgressPercent('not a buffer'), null)
})

/* ---------------- 9. 边界：本模块必须可脱离小程序运行 ---------------- */
console.log('\n[9] 模块边界：不 require wx / 页面代码（否则这个脚本根本 require 不进来）')
t('nest-ota.js 里不出现 wx API 调用', () => {
  // 注释里会提到 wx.xxx（讲清楚为什么不能拿 ATT 状态码），所以先剥注释再匹配。
  const src = fs.readFileSync(path.join(MP, 'utils/nest-ota.js'), 'utf8')
  const code = src.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '')
  assert.ok(!/\bwx\s*\./.test(code), '出现了 wx.xxx —— 纯逻辑层不该依赖小程序运行时')
})
t('nest-ota.js 只 require ./ble-protocol', () => {
  const src = fs.readFileSync(path.join(MP, 'utils/nest-ota.js'), 'utf8')
  const required = [...src.matchAll(/require\(['"]([^'"]+)['"]\)/g)].map(m => m[1])
  assert.deepStrictEqual(required, ['./ble-protocol'])
})

console.log(`\n结果: ${pass} 通过 / ${fail} 失败 ${fail === 0 ? 'OK' : 'FAIL'}`)
process.exit(fail === 0 ? 0 : 1)
