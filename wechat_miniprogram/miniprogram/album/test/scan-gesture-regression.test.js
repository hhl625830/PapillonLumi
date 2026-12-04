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
