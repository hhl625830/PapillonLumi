/**
 * request-backend-unreachable.test.js — 网络层对新错误码的处理（QA 独立回归）
 *
 * 要证的四件事：
 *   1. resolveApiBase() reject 时，request() 必须原样抛出 BACKEND_UNREACHABLE，
 *      不能被 401 分支误判（它的 statusCode 是 0，不是 401）；
 *   2. BACKEND_UNREACHABLE 时不得调用 auth.refreshNow()，也不得发出业务请求；
 *   3. 真 401 的重试链路仍然有效，且只刷新、只重试一次；
 *   4. 真请求 fail（探测通、业务不通）时：code=NETWORK、带 baseUrl，并作废缓存地址，
 *      下一次调用会重新探测 —— 这是"后端重启后能自己恢复"的关键。
 *
 * auth 用 require.cache 注入桩，避免真的走 wx.login。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

const authPath = require.resolve('../utils/auth')
const authStub = {
  refreshCalls: 0,
  getToken: () => 'stub-token',
  getSession: () => ({ token: 'stub-token' }),
  /* 多家庭 epoch：夹具固定为同一代，避免切户门禁误伤下面这些网络用例 */
  getEpoch: () => 0,
  householdChangedError: () => Object.assign(new Error('家庭已切换'), { code: 'HOUSEHOLD_SWITCHED' }),
  ensureSession: () => Promise.resolve({ token: 'stub-token' }),
  saveSession: () => {},
  clearSession: () => {},
  login: () => Promise.resolve({ token: 'stub-token' }),
  refreshNow: () => {
    authStub.refreshCalls += 1
    return Promise.resolve({ token: 'stub-token-2' })
  }
}
require.cache[authPath] = {
  id: authPath,
  filename: authPath,
  loaded: true,
  exports: authStub,
  children: [],
  paths: []
}

/* ---- wx 桩 ---- */
let requestUrls = []
let requestImpl = (opts) => opts.fail(new Error('offline'))

global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  getStorageSync: () => '',
  request: (opts) => {
    requestUrls.push({ url: opts.url, method: opts.method })
    requestImpl(opts)
  }
}

const { API_BASE, DEV_LAN_CANDIDATES, resetResolvedBase } = require('../utils/constants')
const { get } = require('../utils/request')

const REAL = DEV_LAN_CANDIDATES[0]
/** 后端 /healthz 真实返回体（curl 实测），桩必须带上，否则「校验响应体」的实现判不健康 */
const HEALTHY_BODY = { ok: true, db: 'pglite' }

function quiet(fn) {
  const { log, warn } = console
  console.log = () => {}
  console.warn = () => {}
  return Promise.resolve()
    .then(fn)
    .finally(() => {
      console.log = log
      console.warn = warn
    })
}

function reset() {
  requestUrls = []
  requestImpl = (opts) => opts.fail(new Error('offline'))
  authStub.refreshCalls = 0
  resetResolvedBase()
}

/**
 * 探测命中 REAL，业务请求交给 apiHandler。
 * 注意：所有以 /healthz 结尾的 URL 都是探测，必须在这里消化掉 ——
 * 否则 127 回环候选的探测会被误当成一次业务请求，402 用例就测不到 401 重试。
 */
function backendWith(apiHandler) {
  return (opts) => {
    if (/\/healthz$/.test(opts.url)) {
      if (opts.url === REAL + '/healthz') opts.success({ statusCode: 200, data: HEALTHY_BODY })
      else opts.fail(new Error('offline'))
      return
    }
    apiHandler(opts)
  }
}

test('1. 后端未起：request() 抛 BACKEND_UNREACHABLE，不刷新令牌、不发业务请求', async () => {
  reset()

  await quiet(async () => {
    let caught = null
    try {
      await get('/v1/households/me')
    } catch (e) {
      caught = e
    }
    assert.ok(caught, '必须 reject')
    assert.equal(caught.code, 'BACKEND_UNREACHABLE')
    assert.equal(caught.statusCode, 0)
    assert.ok(Array.isArray(caught.tried) && caught.tried.length > 0)
    assert.equal(authStub.refreshCalls, 0, 'statusCode=0 不是 401，绝不该触发换票')
    /* 所有请求都只到 /healthz，业务路径一次都没发出去 */
    assert.ok(
      requestUrls.every((r) => /\/healthz$/.test(r.url)),
      '不该把业务请求发到任何地址：' + requestUrls.map((r) => r.url).join(',')
    )
  })
})

test('2. 真 401：刷新一次并重试一次，第二次成功', async () => {
  reset()
  let apiCalls = 0
  requestImpl = backendWith((opts) => {
    apiCalls += 1
    if (apiCalls === 1) opts.success({ statusCode: 401, data: { code: 'AUTH', message: 'expired' } })
    else opts.success({ statusCode: 200, data: { ok: true } })
  })

  await quiet(async () => {
    const res = await get('/v1/households/me')
    assert.deepEqual(res, { ok: true })
    assert.equal(authStub.refreshCalls, 1)
    assert.equal(apiCalls, 2)
  })
})

test('3. 重试仍 401：只刷新一次，不无限重试', async () => {
  reset()
  let apiCalls = 0
  requestImpl = backendWith((opts) => {
    apiCalls += 1
    opts.success({ statusCode: 401, data: { code: 'AUTH', message: 'expired' } })
  })

  await quiet(async () => {
    await assert.rejects(get('/v1/households/me'), (err) => {
      assert.equal(err.statusCode, 401)
      return true
    })
    assert.equal(authStub.refreshCalls, 1, '_retried 标志必须阻止第二次换票')
    assert.equal(apiCalls, 2)
  })
})

test('4. 探测通但业务请求断网：code=NETWORK、带 baseUrl，并作废缓存地址供下次重探', async () => {
  reset()
  requestImpl = backendWith((opts) => opts.fail(new Error('connection reset')))

  await quiet(async () => {
    let caught = null
    try {
      await get('/v1/households/me')
    } catch (e) {
      caught = e
    }
    assert.ok(caught)
    assert.equal(caught.code, 'NETWORK')
    assert.equal(caught.statusCode, 0)
    assert.equal(caught.baseUrl, REAL, '必须把真实使用的地址带出去')
    assert.equal(authStub.refreshCalls, 0, 'NETWORK 不该触发换票')

    /* 缓存被作废：下一次请求必须重新走一遍 /healthz */
    const healthBefore = requestUrls.filter((r) => /\/healthz$/.test(r.url)).length
    requestImpl = backendWith((opts) => opts.success({ statusCode: 200, data: { ok: 1 } }))
    await get('/v1/households/me')
    const healthAfter = requestUrls.filter((r) => /\/healthz$/.test(r.url)).length
    assert.ok(healthAfter > healthBefore, '失败后必须重新探测，否则永远钉在死地址上')
  })
})

test('5. 业务 500 不会被当成 BACKEND_UNREACHABLE，也不会触发换票', async () => {
  reset()
  requestImpl = backendWith((opts) =>
    opts.success({ statusCode: 500, data: { code: 'SERVER', message: 'db down' } })
  )

  await quiet(async () => {
    await assert.rejects(get('/v1/households/me'), (err) => {
      assert.equal(err.statusCode, 500)
      assert.equal(err.code, 'SERVER')
      return true
    })
    assert.equal(authStub.refreshCalls, 0)
  })
})

test('6. 后端起着但 /healthz 5xx：不得说成「没找到后端」，也不得把请求发到陌生地址', async () => {
  /* 不变量（实现怎么选都成立）：
   *   · 5xx 说明这台机器有人在听，问题不是「后端没启动」；
   *   · 错误码必须与「全都没人应答」区分（不能是 BACKEND_UNREACHABLE，更不能是 NETWORK）；
   *   · 无论采用还是拒绝，都不能把业务请求发到非健康地址上。 */
  reset()
  requestImpl = (opts) => {
    if (/\/healthz$/.test(opts.url)) {
      if (opts.url === REAL + '/healthz') opts.success({ statusCode: 503, data: { ok: false } })
      else opts.fail(new Error('offline'))
      return
    }
    opts.success({ statusCode: 200, data: { ok: true } })
  }

  await quiet(async () => {
    let caught = null
    let res = null
    try {
      res = await get('/v1/households/me')
    } catch (e) {
      caught = e
    }
    if (caught) {
      assert.match(String(caught.code), /^BACKEND_/, '实际错误码：' + caught.code)
      assert.notEqual(caught.code, 'BACKEND_UNREACHABLE', '5xx 不是「没找到后端」')
      assert.notEqual(caught.code, 'NETWORK', '5xx 不是网络中断')
    } else {
      assert.deepEqual(res, { ok: true })
    }
  })
})

test('7. x. 回环兜底也会被探到（模拟器场景）：127 的 /healthz 通就用 127', async () => {
  reset()
  requestImpl = (opts) => {
    if (opts.url === API_BASE.dev + '/healthz') opts.success({ statusCode: 200, data: HEALTHY_BODY })
    else if (opts.url.indexOf(API_BASE.dev + '/v1/') === 0) {
      opts.success({ statusCode: 200, data: { ok: true } })
      return
    } else opts.fail(new Error('offline'))
  }

  await quiet(async () => {
    const res = await get('/v1/households/me')
    assert.deepEqual(res, { ok: true })
    assert.ok(
      requestUrls.some((r) => r.url === API_BASE.dev + '/v1/households/me'),
      '业务请求应落在回环地址上：' + requestUrls.map((r) => r.url).join(',')
    )
  })
})
