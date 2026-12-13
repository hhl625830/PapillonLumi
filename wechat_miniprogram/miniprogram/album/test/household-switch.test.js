/**
 * household-switch.test.js — 多家庭身份切换的小程序侧闸门
 *
 * 四条断言都不是「界面看起来换了」，而是**凭据事实**：
 *   1. needs_selection 真的跳去选户页，且没有自动挑最早那户；
 *   2. 切换请求的 body 是 target_household_id，换票后旧 token 在存储里消失；
 *   3. 上传页常驻显示当前家；
 *   4. 切户后 epoch 门禁让在途请求作废、上传页不再调用 uploadAsset。
 *
 * 全程打桩 global.wx：不走真网络、不写真 storage、不发真导航。
 * 跑法：node --test test/household-switch.test.js（目录方式在 Node 22 会 MODULE_NOT_FOUND）
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

const storage = {}
const navigations = []
const toasts = []
let responder = null
let aborted = 0

global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  getStorageSync: (key) => (Object.prototype.hasOwnProperty.call(storage, key) ? storage[key] : ''),
  setStorageSync: (key, value) => {
    storage[key] = value
  },
  removeStorageSync: (key) => {
    delete storage[key]
  },
  login: ({ success }) => success({ code: 'code-test' }),
  navigateTo: (opts) => navigations.push(opts),
  switchTab: () => {},
  navigateBack: () => {},
  showToast: (opts) => toasts.push(opts),
  request: (opts) => {
    const task = { abort: () => { aborted += 1 } }
    if (responder) responder(opts, task)
    return task
  }
}
global.getApp = () => null

/* 地址探测不打真网络：只替换 resolveApiBase，其余常量全是真值 */
const constantsPath = require.resolve('../utils/constants')
const realConstants = require(constantsPath)
require.cache[constantsPath].exports = Object.assign({}, realConstants, {
  resolveApiBase: () => Promise.resolve('http://stub')
})

const auth = require('../utils/auth')
const request = require('../utils/request')
const household = require('../utils/household')
const { API } = require('../utils/constants')

/* uploader 打桩：abortAll / uploadAsset 只计数，不产生任何网络行为 */
const uploaderPath = require.resolve('../utils/uploader')
const realUploader = require(uploaderPath)
let abortAllCalls = 0
let uploadAssetCalls = 0
require.cache[uploaderPath].exports = Object.assign({}, realUploader, {
  abortAll: () => {
    abortAllCalls += 1
    return 0
  },
  uploadAsset: () => {
    uploadAssetCalls += 1
    return Promise.resolve({ assetId: 'asset-x', indexStatus: 'ready' })
  },
  runPool: (list, limit, worker) => Promise.all((list || []).map((it) => worker(it)))
})

let page = null
global.Page = (definition) => {
  page = definition
}
require('../pages/upload/upload')

function reset() {
  Object.keys(storage).forEach((key) => delete storage[key])
  navigations.length = 0
  toasts.length = 0
  responder = null
  aborted = 0
  abortAllCalls = 0
  uploadAssetCalls = 0
}

function session(overrides) {
  return Object.assign(
    {
      token: 'OLD_TOKEN',
      refreshToken: 'OLD_REFRESH',
      expires_at: Date.now() + 3600 * 1000,
      householdId: 'h1',
      householdName: '张家',
      needsSelection: false
    },
    overrides || {}
  )
}

function respondWith(opts, data) {
  opts.success({ statusCode: 200, data })
}

function makeInstance(items) {
  const instance = Object.create(page)
  instance.data = Object.assign({}, page.data, {
    items: items || [],
    metaPrompt: Object.assign({}, page.data.metaPrompt)
  })
  instance.setData = function (patch, callback) {
    Object.keys(patch).forEach((key) => {
      if (key.indexOf('.') < 0) {
        this.data[key] = patch[key]
        return
      }
      const parts = key.split('.')
      this.data[parts[0]][parts[1]] = patch[key]
    })
    if (callback) callback()
  }
  return instance
}

function makePendingItem(id) {
  return {
    id,
    resumeKey: 'rk_' + id,
    name: 'photo.jpg',
    status: 'pending',
    retryable: true,
    progress: 0,
    layers: { L0: { path: '/tmp/l0' } },
    errorCode: '',
    errorText: ''
  }
}

/* 让 wx.request 的调用真正发生（resolveApiBase 是一层 promise） */
const flush = () => new Promise((resolve) => setTimeout(resolve, 0))

test('needs_selection：登录响应强制跳家庭选择页，且不自动挑最早那户', async () => {
  reset()
  responder = (opts) => {
    if (/auth\/wechat\/login/.test(opts.url)) {
      respondWith(opts, {
        token: 'LOGIN_TOKEN',
        refresh_token: 'LOGIN_REFRESH',
        expires_in: 1800,
        needs_selection: true,
        households: [{ household_id: 'h_oldest', name: '最早那户' }]
      })
    }
  }

  const s = await auth.login()
  assert.equal(s.needsSelection, true)
  assert.deepEqual(
    navigations.map((n) => n.url),
    ['/album/pages/household/household']
  )
  /* 没有调用切换：needs_selection 只能由用户点选解开 */
  assert.equal(storage.session.token, 'LOGIN_TOKEN')
})

test('切换请求用 target_household_id，换票后旧 token 原子消失', async () => {
  reset()
  auth.saveSession(session())
  const epoch0 = auth.getEpoch()
  let sentBody = null

  responder = (opts) => {
    if (/\/households\/switch/.test(opts.url)) {
      sentBody = opts.data
      respondWith(opts, {
        token: 'NEW_TOKEN',
        refresh_token: 'NEW_REFRESH',
        expires_in: 1800,
        household_id: 'h2',
        household_name: '李家',
        needs_selection: false
      })
    }
  }

  const result = await household.switchTo('h2')

  assert.deepEqual(sentBody, { target_household_id: 'h2' })
  assert.equal(result.householdName, '李家')
  assert.equal(auth.getToken(), 'NEW_TOKEN')
  assert.equal(auth.getEpoch(), epoch0 + 1)
  assert.equal(storage.session.token, 'NEW_TOKEN')
  assert.equal(storage.session.householdId, 'h2')
  assert.equal(storage.session.needsSelection, false)
  assert.ok(!JSON.stringify(storage.session).includes('OLD_TOKEN'), '新旧 token 不得并存')
})

test('切换 body 出现 household_id 时由调用方拒绝，不发请求', async () => {
  reset()
  auth.saveSession(session())
  let called = false
  responder = () => { called = true }
  await assert.rejects(() => request.post(API.householdSwitch, { household_id: 'h9' }), /household_id/)
  assert.equal(called, false, '归属字段必须在发请求前被拦住')
})

test('上传页 onShow 常驻显示当前家', () => {
  reset()
  auth.saveSession(session({ householdName: '李家' }))
  global.getApp = () => ({ globalData: { activeHouseholdName: '李家' } })

  const instance = makeInstance([])
  instance._householdEpoch = auth.getEpoch()
  instance.onShow()

  assert.equal(instance.data.currentHouseholdText, '当前：李家')
})

test('切户后 epoch 让在途请求作废，不用新票重发旧户的写操作', async () => {
  reset()
  auth.saveSession(session())
  let inFlight = null
  responder = (opts) => {
    /* 故意不回调：模拟请求已发出、响应还在路上 */
    if (/\/v1\/assets/.test(opts.url)) inFlight = opts
  }

  const pending = request.get(API.assets)
  await flush()
  assert.ok(inFlight, '请求必须已经发出')

  /* 切户发生在响应回来之前 */
  auth.applySwitch({
    token: 'NEW_TOKEN',
    refresh_token: 'NEW_REFRESH',
    expires_in: 1800,
    household_id: 'h2',
    household_name: '李家'
  })
  inFlight.success({ statusCode: 200, data: { assets: [] } })

  await assert.rejects(pending, { code: 'HOUSEHOLD_SWITCHED' })
})

test('切换后上传页中止在途上传，且 uploadAsset 一次都不调用', async () => {
  reset()
  auth.saveSession(session())
  global.getApp = () => ({ globalData: {} })

  const instance = makeInstance([makePendingItem('p1')])
  instance._householdEpoch = auth.getEpoch()
  instance._layerBuffers = { p1: { L0: {} } }

  responder = (opts) => {
    if (/\/households\/switch/.test(opts.url)) {
      respondWith(opts, {
        token: 'NEW_TOKEN',
        refresh_token: 'NEW_REFRESH',
        expires_in: 1800,
        household_id: 'h3',
        household_name: '王家'
      })
    }
  }

  await household.switchTo('h3')
  instance.startUpload()

  assert.ok(abortAllCalls >= 1, '切户必须掐断在途 PUT')
  assert.equal(uploadAssetCalls, 0, '旧户的照片不能在新户重新发起上传')
  const item = instance.data.items[0]
  assert.equal(item.status, 'failed')
  assert.equal(item.errorCode, 'HOUSEHOLD_SWITCHED')
  assert.equal(item.retryable, false)
  assert.equal(item.layers, null)
  assert.equal(instance._layerBuffers.p1, undefined)
})

test('refresh 回包晚于切户：不把会话写回旧户', async () => {
  reset()
  auth.saveSession(
    session({ token: 'A1', refreshToken: 'RA', householdId: 'hA', householdName: '张家' })
  )
  let refreshOpts = null
  responder = (opts) => {
    if (/auth\/refresh/.test(opts.url)) refreshOpts = opts
  }

  /* refresh() 不是公开 API，走 refreshNow() 这条真实入口（内部就是 refresh） */
  const pending = auth.refreshNow()
  await flush()
  assert.ok(refreshOpts, '续期请求必须已经发出')

  /* 回包之前用户切到 B 家 */
  auth.applySwitch({
    token: 'B1',
    refresh_token: 'RB',
    expires_in: 1800,
    household_id: 'hB',
    household_name: '李家'
  })
  refreshOpts.success({
    statusCode: 200,
    data: { token: 'A2', refresh_token: 'RA2', expires_in: 1800, household_id: 'hA', household_name: '张家' }
  })

  const out = await pending
  assert.equal(auth.getToken(), 'B1', '旧户的续期回包不能覆盖新令牌')
  assert.equal(out.householdId, 'hB', 'refresh 返回的仍是切户后的会话')
  assert.equal(storage.session.token, 'B1')
  assert.equal(storage.session.householdName, '李家')
})

test('401 换票期间切户：不发出带旧票的第二次请求', async () => {
  reset()
  auth.saveSession(session({ token: 'A1', refreshToken: 'RA' }))
  const urls = []
  let refreshOpts = null
  responder = (opts) => {
    urls.push(opts.url)
    if (/auth\/refresh/.test(opts.url)) {
      refreshOpts = opts
      return
    }
    if (/\/v1\/assets/.test(opts.url)) {
      opts.success({ statusCode: 401, data: { code: 'AUTH' } })
    }
  }

  const pending = request.get(API.assets)
  await flush()
  assert.ok(refreshOpts, '401 必须触发一次换票')

  auth.applySwitch({
    token: 'B1',
    refresh_token: 'RB',
    expires_in: 1800,
    household_id: 'hB',
    household_name: '李家'
  })
  refreshOpts.success({
    statusCode: 200,
    data: { token: 'A2', refresh_token: 'RA2', expires_in: 1800, household_id: 'hA' }
  })

  await assert.rejects(pending, { code: 'HOUSEHOLD_SWITCHED' })
  assert.equal(
    urls.filter((u) => /\/v1\/assets/.test(u)).length,
    1,
    '业务请求只发过第一次，重试必须在发请求前被拦下'
  )
})

test('NEED_SELECTION 在上传页有专门文案且不可重试（不兜成 SERVER）', () => {
  reset()
  auth.saveSession(session())
  const instance = makeInstance([Object.assign(makePendingItem('p9'), { status: 'uploading' })])

  instance.markFailed('p9', { code: 'NEED_SELECTION' })

  const item = instance.data.items[0]
  assert.equal(item.status, 'failed')
  assert.equal(item.errorCode, 'NEED_SELECTION')
  assert.equal(item.errorText, '请先选择当前家庭')
  assert.equal(item.retryable, false)
})

test('未切户时上传照常发起（闸门不误伤正常流程）', async () => {
  reset()
  auth.saveSession(session())
  const instance = makeInstance([makePendingItem('p2')])
  instance._householdEpoch = auth.getEpoch()
  instance.startUpload()
  await flush()
  assert.equal(uploadAssetCalls, 1)
  assert.equal(instance.data.items[0].status, 'done')
})
