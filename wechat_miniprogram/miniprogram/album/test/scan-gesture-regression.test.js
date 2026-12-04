/**
 * scan-gesture-regression.test.js — 扫码入口必须在 tap 同步栈里调用 wx.scanCode（真机回归）
 *
 * 真机 2026-12-04 事故：startQrScan 用 ensureAuthorized().then(() => beginQrScan())，
 * requirePrivacyAuthorize 的 success 是异步回调，把 wx.scanCode 推到微任务；真机上
 * tap 手势已消费，原生扫码界面不弹、success/fail 都不回调，按钮永久停在
 * "正在打开扫码…"，设备侧零请求。BLE 入口同样写法却正常（蓝牙 API 不挑手势栈）。
 *
 * 这里不加载整页（桩太多、易碎），而是把 bind.js 当契约文本读，锁定两条不变量：
 *   1. startQrScan 的函数体里不得再出现 ensureAuthorized（任何把它推入异步的写法）；
 *   2. startQrScan 必须同步调用 beginQrScan（同一调用栈内）。
 * 这样无论注释怎么写，只要有人把扫码重新塞回 .then()，测试立刻变红。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')
const fs = require('node:fs')
const path = require('node:path')

const SRC = fs.readFileSync(
  path.join(__dirname, '..', 'pages', 'bind', 'bind.js'),
  'utf8'
)

/** 取一个顶层方法的函数体（从 `  <name>(`) 到下一个同级方法 `  },`/`  }`） */
function methodBody(name) {
  // 支持 `  name()` 与 `  async name()` 两种写法
  const plain = SRC.indexOf(`\n  ${name}(`)
  const asyncForm = SRC.indexOf(`\n  async ${name}(`)
  const start = plain === -1 ? asyncForm : (asyncForm === -1 ? plain : Math.min(plain, asyncForm))
  assert.notEqual(start, -1, `找不到方法 ${name}()`)
  const open = SRC.indexOf('{', start)
  assert.notEqual(open, -1, `${name}() 没有函数体`)
  let depth = 0
  for (let i = open; i < SRC.length; i += 1) {
    if (SRC[i] === '{') depth += 1
    else if (SRC[i] === '}') {
      depth -= 1
      if (depth === 0) return SRC.slice(open + 1, i)
    }
  }
  assert.fail(`${name}() 函数体未闭合`)
}

test('startQrScan 不得把扫码推入异步（无 ensureAuthorized / .then）', () => {
  const body = methodBody('startQrScan')
  assert.ok(!body.includes('ensureAuthorized'), '扫码入口不得调 ensureAuthorized（异步回调会丢 tap 手势）')
  assert.ok(!/\.then\s*\(/.test(body), '扫码入口不得出现 .then（微任务会丢 tap 手势）')
})

test('startQrScan 在 tap 同步栈里直接调用 beginQrScan', () => {
  const body = methodBody('startQrScan')
  assert.match(body, /this\.beginQrScan\(\)/, '必须同步调用 this.beginQrScan()')
})

test('beginQrScan 里 wx.scanCode 存在且带 success/fail 回调（零响应可观测）', () => {
  const body = methodBody('beginQrScan')
  assert.match(body, /wx\.scanCode\s*\(/, '必须调用 wx.scanCode')
  assert.match(body, /success\s*:/, '必须有 success 回调')
  assert.match(body, /fail\s*:/, '必须有 fail 回调（取消/失败要能解锁 qrBusy）')
})

test('beginQrScan 有超时哨兵，真机 wx.scanCode 静默挂起也能解锁并降级', () => {
  const body = methodBody('beginQrScan')
  assert.match(body, /setTimeout\s*\(/, '必须有 setTimeout 超时兜底')
  assert.match(body, /__timeout/, '必须有 __timeout 哨兵值')
  assert.match(body, /res\.result/, '必须解析扫码结果')
})

test('beginQrScan 的取消/失败/超时分支都重置 qrBusy（不会永久卡在"正在打开扫码"）', () => {
  const body = methodBody('beginQrScan')
  // qrBusy:true 只在入口设置一次；解锁必须覆盖超时、错误、无结果三条出口
  const unlocks = (body.match(/qrBusy:\s*false/g) || []).length
  assert.ok(unlocks >= 3, `qrBusy:false 解锁点应 >=3（超时/错误/取消/成功各一处），实际 ${unlocks}`)
  const noResult = body.indexOf('if (!res || !res.result)')
  assert.notEqual(noResult, -1, '必须有无结果（取消）分支')
  const cancelBlock = body.slice(noResult, noResult + 120)
  assert.match(cancelBlock, /qrBusy:\s*false/, '无结果（取消）分支内必须解锁 qrBusy')
})

test('beginQrScan 不限定单一码型（真机码型不匹配会无回调）', () => {
  const body = methodBody('beginQrScan')
  const scanCall = body.slice(body.indexOf('wx.scanCode'))
  const scanTypeLine = scanCall.slice(0, scanCall.indexOf('success:'))
  const types = (scanTypeLine.match(/'[^']+'/g) || [])
  assert.ok(types.length >= 2, `scanType 应含多个码型，实际 ${JSON.stringify(types)}`)
})
