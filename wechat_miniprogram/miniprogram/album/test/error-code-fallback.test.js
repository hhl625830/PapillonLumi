/**
 * error-code-fallback.test.js — 新错误码在其它页面的兜底文案（QA 独立回归）
 *
 * BACKEND_UNREACHABLE 是本次新增的错误码。首页已经认识它，但 command.js / upload 页
 * 是**后知后觉**的消费者：它们的文案表里没有这个码。要确认的是两类事故：
 *   1. 文案空白（用户看到一条没有任何字的红条）；
 *   2. 直接崩（undefined 属性访问）。
 *
 * 这里不复制粘贴它们的分支逻辑，而是把真实的 command.js 和 upload.js 装进 Node 跑：
 * command 直接调 describeError；upload 抓 Page() 注册对象后调 markFailed。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

/* ---- wx / Page / getApp 桩 ---- */
global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  getStorageSync: () => '',
  setStorageSync: () => {},
  removeStorageSync: () => {},
  request: (opts) => opts.fail(new Error('offline')),
  getSystemInfoSync: () => ({ platform: 'devtools', SDKVersion: '3.0.0' }),
  canIUse: () => true
}
global.getApp = () => null

let uploadPage = null
global.Page = (obj) => {
  uploadPage = obj
}

const command = require('../utils/command')
const { makeUnreachableError, UPLOAD_ERROR_TEXT, UPLOAD_ERROR_RETRYABLE } = require('../utils/constants')
require('../pages/upload/upload')

function quiet(fn) {
  const { log, warn, error } = console
  console.log = () => {}
  console.warn = () => {}
  console.error = () => {}
  try {
    return fn()
  } finally {
    console.log = log
    console.warn = warn
    console.error = error
  }
}

/* ============================================================
 * command.js
 * ============================================================ */

test('C1 L-6 已修：command 保留 BACKEND_UNREACHABLE 语义，不再说成「网络中断」', () => {
  const err = makeUnreachableError(['http://192.168.1.10:8000', 'http://127.0.0.1:8000'])
  const d = quiet(() => command.describeError(err))

  assert.equal(typeof d.toast, 'string')
  assert.ok(d.toast.length > 0, 'toast 不能空白')
  assert.equal(d.retryable, true, '后端没起是"启动后重试就好"，必须可重试')
  assert.equal(d.code, 'BACKEND_UNREACHABLE', '不能被 statusCode=0 兜成 NETWORK')
  assert.notEqual(d.toast, '网络中断，请重试', '这句正是本次修复要消除的误导')
  assert.match(d.toast, /后端/)
})

test('C1b 有响应但不是相册后端：文案方向与「没找到后端」不同，且不空白', () => {
  const err = Object.assign(new Error('后端有响应但健康检查未通过'), {
    code: 'BACKEND_UNHEALTHY',
    statusCode: 0,
    tried: ['http://192.168.1.10:8000'],
    reached: ['http://192.168.1.10:8000']
  })
  const d = quiet(() => command.describeError(err))

  assert.ok(d.toast.length > 0)
  assert.equal(d.retryable, true)
  assert.notEqual(d.toast, '网络中断，请重试')
  assert.match(d.code, /^BACKEND_/)
})

test('C2 command.describeError 对 null / {} / 无 code 的错误都给出非空文案', () => {
  const cases = [null, undefined, {}, { message: 'x' }, { statusCode: 0 }, { code: 'WHAT' }]
  cases.forEach((err) => {
    const d = quiet(() => command.describeError(err))
    assert.ok(d.toast && d.toast.length > 0, 'blank toast for ' + JSON.stringify(err))
    assert.equal(typeof d.retryable, 'boolean')
  })
})

test('C3 pushDisplay 在后端不可达时原样抛出 BACKEND_UNREACHABLE（不被吞成 UNKNOWN）', async () => {
  let caught = null
  await quiet(async () => {
    try {
      await command.pushDisplay({ assetId: 'a1' })
    } catch (e) {
      caught = e
    }
  })
  assert.ok(caught)
  assert.equal(caught.code, 'BACKEND_UNREACHABLE', '页面要靠 code 区分文案，不能被改写')
  assert.equal(command.describeError(caught).toast.length > 0, true)
})

/* ============================================================
 * upload 页
 * ============================================================ */

function uploadInstance() {
  const p = Object.assign({}, uploadPage, { data: Object.assign({}, uploadPage.data) })
  p.data.items = [{ id: 'i1', status: 'uploading' }]
  p.setData = function (patch, cb) {
    Object.assign(this.data, patch)
    if (typeof cb === 'function') cb()
  }
  return p
}

test('U1 upload.markFailed(BACKEND_UNREACHABLE) 兜底到 SERVER 文案，不空白不崩', () => {
  assert.ok(uploadPage, 'upload 页应已注册')

  const p = uploadInstance()
  quiet(() => p.markFailed('i1', makeUnreachableError(['http://192.168.1.10:8000'])))

  const item = p.data.items[0]
  assert.equal(item.status, 'failed')
  assert.equal(typeof item.errorText, 'string')
  assert.ok(item.errorText.length > 0, 'errorText 不能空白')
  assert.equal(item.errorText, UPLOAD_ERROR_TEXT.SERVER)
  assert.equal(item.retryable, true)
  /* upload 页的文案表只有上传契约 5 类 + SOURCE_LOST，BACKEND_* 仍走「未知码兜底 SERVER」
   * —— 不会空白也不会崩，但语义不如首页精确。见回归报告 L-7（不阻塞）。 */
  assert.equal(item.errorCode, 'SERVER', '未知码兜底为 SERVER，这是现成约定')
})

test('U2 upload.markFailed 对 null / 无 code 的错误也不崩', () => {
  const p = uploadInstance()
  quiet(() => p.markFailed('i1', null))
  assert.ok(p.data.items[0].errorText.length > 0)
})

test('U3 契约内错误码仍原样透传，没被兜底吃掉', () => {
  ;['HEIC_DECODE_FAIL', 'EXIF_INVALID', 'TOO_LARGE', 'UPLOAD_TIMEOUT', 'NETWORK', 'SOURCE_LOST'].forEach(
    (code) => {
      const p = uploadInstance()
      quiet(() => p.markFailed('i1', { code }))
      assert.equal(p.data.items[0].errorCode, code)
      assert.equal(p.data.items[0].errorText, UPLOAD_ERROR_TEXT[code])
    }
  )
})

test('U4 文案表里所有条目都非空，且可重试标记都是布尔', () => {
  Object.keys(UPLOAD_ERROR_TEXT).forEach((k) => {
    assert.ok(UPLOAD_ERROR_TEXT[k] && UPLOAD_ERROR_TEXT[k].length > 0, k + ' 文案为空')
    assert.equal(typeof UPLOAD_ERROR_RETRYABLE[k], 'boolean', k)
  })
})
