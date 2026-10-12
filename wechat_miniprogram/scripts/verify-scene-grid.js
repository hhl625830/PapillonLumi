/**
 * 九宫格（scene-grid-basic / 行星轨道）灯效命令的行为断言。
 *
 * 背景：2026-10-07 报「九宫格发送指令 无响应」。根因是灯效命令的写入入口漏了
 * allowFallback —— 一旦 session.commandWriteType 与设备实际可用的写属性不符，
 * 写一次失败就结束，设备收不到字节。page-light 的颜色/亮度/偏移全都带了这个开关，
 * 唯独九宫格没有。这个脚本把这条差异钉成断言，防止再退化。
 *
 * 运行：node scripts/verify-scene-grid.js
 * 依赖：wx-page-behavior-test 技能的 harness（本机 ~/.workbuddy/skills 下）。
 *       找不到 harness 时只提示、不算失败 —— 它不该阻塞没有装该技能的环境。
 */
const fs = require('fs')
const os = require('os')
const path = require('path')

const HARNESS = path.join(
  os.homedir(),
  '.workbuddy/skills/wx-page-behavior-test/scripts/harness.js'
)
if (!fs.existsSync(HARNESS)) {
  console.log(`跳过：未找到测试台 ${HARNESS}（需安装 wx-page-behavior-test 技能）`)
  process.exit(0)
}

const {
  loadPage,
  pickConst,
  pickMethod,
  pickFn,
  makeAsserter
} = require(HARNESS)

const ROOT = path.join(__dirname, '..', 'miniprogram')
const PROTOCOL = fs.readFileSync(path.join(ROOT, 'utils/ble-protocol.js'), 'utf8')
const PAGE_BLE = fs.readFileSync(path.join(ROOT, 'mixins/page-ble.js'), 'utf8')
const INDEX = fs.readFileSync(path.join(ROOT, 'pages/index/index.js'), 'utf8')
const COLOR = fs.readFileSync(path.join(ROOT, 'utils/color.js'), 'utf8')
const UICTL = fs.readFileSync(path.join(ROOT, 'utils/ui-control.js'), 'utf8')
const NUMERIC = fs.readFileSync(path.join(ROOT, 'utils/numeric.js'), 'utf8')

// 只抽取，不复刻：常量与方法体全部来自源码文本
const parts = []
parts.push('const COMMANDS = ' + pickConst(PROTOCOL, 'COMMANDS'))
parts.push('const MODE_BY_COMMAND = ' + pickConst(PROTOCOL, 'MODE_BY_COMMAND'))
parts.push('const MODE_TEXT = ' + pickConst(PROTOCOL, 'MODE_TEXT'))
parts.push('const CONTROL_SCOPES = ' + pickConst(PROTOCOL, 'CONTROL_SCOPES'))
// MODE_TEXT_BY_COMMAND 2026-10-09 从 index.js 下沉到 ble-protocol.js（page-ble.js
// 用它但读不到 index.js 的作用域），这里跟着改抽取源。
parts.push('const MODE_TEXT_BY_COMMAND = ' + pickConst(PROTOCOL, 'MODE_TEXT_BY_COMMAND'))
// 顶层 function 全量抽取：手工列依赖链会漏（cloneColor→clampNumber→componentToHex…）
function allFns(src) {
  return (src.match(/^function (\w+)\(/gm) || []).map(m => m.replace(/^function /, '').replace(/\($/, ''))
}
const EXTRA_FNS = [
  ...allFns(NUMERIC),
  ...allFns(COLOR),
  ...allFns(UICTL)
]
EXTRA_FNS.forEach(n => {
  const from = allFns(NUMERIC).includes(n) ? NUMERIC : (allFns(COLOR).includes(n) ? COLOR : UICTL)
  parts.push(pickFn(from, n))
})
// 顶层常量同理全量抽（colorWheelMarkerStyle 之类的样式函数依赖它们）
function allConsts(src) {
  return (src.match(/^const (\w+) = /gm) || []).map(m => m.replace(/^const /, '').replace(/ = ?$/, ''))
}
const EXTRA_CONSTS_OK = []
const EXTRA_CONSTS = [...allConsts(NUMERIC), ...allConsts(COLOR), ...allConsts(UICTL)]
EXTRA_CONSTS.forEach(n => {
  const from = allConsts(NUMERIC).includes(n) ? NUMERIC : (allConsts(COLOR).includes(n) ? COLOR : UICTL)
  try {
    parts.push('const ' + n + ' = ' + pickConst(from, n))
    EXTRA_CONSTS_OK.push(n)
  } catch (e) {
    // 值跨行且非对象的常量（如 require 解构）跳过
  }
})
parts.push(pickMethod(PAGE_BLE, 'sendSimpleCommand').replace(/,$/, ''))
parts.push(pickMethod(PAGE_BLE, 'writeCommandToTargets').replace(/,$/, ''))
const SANDBOX = path.join(os.tmpdir(), 'scene_grid_sandbox.js')
fs.writeFileSync(SANDBOX, parts.join('\n\n'))

const BASIC_COMMANDS = ['off', 'full', 'rainbow', 'demo', 'scan', 'default', 'jellyfish', 'aurora', 'meteor']

function boot(opts) {
  const state = { toasts: [], writes: [] }
  const loaded = loadPage(SANDBOX, {
    consts: ['COMMANDS', 'MODE_BY_COMMAND', 'MODE_TEXT', 'CONTROL_SCOPES', 'MODE_TEXT_BY_COMMAND'].concat(EXTRA_CONSTS_OK),
    fns: EXTRA_FNS,
    methods: ['sendSimpleCommand', 'writeCommandToTargets'],
    state,
    ctxExtra: {
      sessions: opts.sessions,
      controlTargetIds: () => opts.targetIds,
      updateTargetSessions: (ids, updater, cb) => {
        ids.forEach(id => {
          if (opts.sessions[id]) updater(opts.sessions[id])
        })
        if (cb) cb()
      },
      writeCommandToDevice: (deviceId, bytes, label, options = {}) => {
        state.writes.push({ deviceId, bytes: Array.from(bytes), label })
        if (options.onSuccess) options.onSuccess()
      },
      track: () => {},
      clearLightSyncTimer: () => {},
      clearLightSyncSoon: () => {},
      refreshSimulation: () => {}
    },
    wxMock: s => ({
      showToast: o => s.toasts.push(o.title)
    })
  })
  return loaded
}

const { chk, truthy, exit } = makeAsserter()

// A. 静态：九宫格 9 个命令在 COMMANDS / MODE_BY_COMMAND 里都有定义
const staticProbe = boot({ sessions: {}, targetIds: [] })
BASIC_COMMANDS.forEach(cmd => {
  truthy(`COMMANDS 含 ${cmd}`, staticProbe.consts.COMMANDS[cmd])
  truthy(`MODE_BY_COMMAND 含 ${cmd}`, typeof staticProbe.consts.MODE_BY_COMMAND[cmd] === 'number')
})

// B. 正常场景：session.ready = true，targetIds 命中
const normal = boot({
  sessions: { d1: { deviceId: 'd1', name: '蝴蝶', ready: true } },
  targetIds: ['d1']
})
BASIC_COMMANDS.forEach(cmd => {
  normal.state.writes.length = 0
  normal.ctx.sendSimpleCommand({ currentTarget: { dataset: { command: cmd } } })
  const w = normal.state.writes[0]
  chk(`${cmd} 走到写入层且字节正确`, w ? w.bytes.join(',') : 'no-write', normal.consts.COMMANDS[cmd].join(','))
})

// C. 写失败时是否带 allowFallback（换 writeType 重试的唯一开关）
const fb = boot({
  sessions: { d1: { deviceId: 'd1', name: '蝴蝶', ready: true } },
  targetIds: ['d1']
})
let seenOptions = null
const realWrite = fb.ctx.writeCommandToTargets
fb.ctx.writeCommandToTargets = (ids, bytes, label, options = {}) => {
  seenOptions = options
  return realWrite.call(fb.ctx, ids, bytes, label, options)
}
fb.ctx.sendSimpleCommand({ currentTarget: { dataset: { command: 'aurora' } } })
chk('灯效命令带 allowFallback', seenOptions && seenOptions.allowFallback, true)

// D. 视图 ready 与 session.ready 不同步（视图说可发，session 已掉线）
const drift = boot({
  sessions: { d1: { deviceId: 'd1', name: '蝴蝶', ready: false } },
  targetIds: ['d1']
})
drift.state.writes.length = 0
drift.ctx.sendSimpleCommand({ currentTarget: { dataset: { command: 'rainbow' } } })
chk('不同步时实际写入次数', drift.state.writes.length, 0)
const tail = drift.ctx._patches.filter(p => p.lightSyncText).pop()
chk('不同步时 UI 明确报失败', tail ? tail.lightSyncText : '(无)', '灯效同步失败')
chk('不同步时日志说明原因', /设备还未准备好/.test(drift.ctx._log.join('|')), true)

// E. targetIds 为空（未连接 / 未就绪）—— 曾经的「点了完全没反应」
const empty = boot({ sessions: {}, targetIds: [] })
empty.ctx.sendSimpleCommand({ currentTarget: { dataset: { command: 'off' } } })
chk('无目标时写入次数', empty.state.writes.length, 0)
chk('无目标时日志含原因', /未连接蝴蝶/.test(empty.ctx._log[0] || ''), true)
chk('无目标时弹 Toast（不再静默）', empty.state.toasts[0], '未连接蝴蝶，请先连接')

exit()
