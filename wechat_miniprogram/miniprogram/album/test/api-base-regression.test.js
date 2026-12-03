/**
 * api-base-regression.test.js — QA 独立回归（不依赖工程师的 api-base.test.js）
 *
 * 目的不是复跑工程师的用例，而是**挑战边界与安全约束**：
 *   · 候选表在空数组 / 重复 / 尾部斜杠 / 非 http / 误贴 /healthz 全路径时的行为
 *   · 探测判据在「端口被别的服务占着」「后端起着但健康检查不过」时会不会把请求发错地方
 *   · 正式版隔离不能只看注释：用子进程实测「不读存储、不发探测、固定 prod」
 *   · 失败不缓存 / 成功缓存 / 并发去重 / 后端后启动能自愈
 *   · 旧覆盖键不可达时是否会被旧配置钉死
 *
 * 【写作约定 — 重要】
 * 判据本身（纯状态码三分 vs 校验 /healthz 响应体）在团队内仍是一个未定决策，
 * 所以除少数明确标注的用例之外，这里断言的是**不变量**而不是某一种实现细节：
 *   · 「有响应但不是相册后端」必须与「没人应答」可区分（错误码不能都是 NETWORK）；
 *   · 业务请求绝不能发到被判为「不是相册后端」的地址上；
 *   · 错误对象必须带地址清单（tried 或 reached 至少一个）。
 * 这样实现怎么选，只要不变量成立，这些用例都成立。
 *
 * 桩一律使用**后端真实返回体**（实测 `{"ok":true,"db":"pglite",…}`），
 * 不用裸 `{statusCode:200}` —— 后者在「校验响应体」的实现下会被判不健康，
 * 用它当桩等于把测试绑在某一版实现上。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

/* ---- wx 最小桩 ---- */
let storage = {}
let requestUrls = []
let requestImpl = (opts) => opts.fail(new Error('offline'))

global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  getStorageSync: (k) => (k in storage ? storage[k] : ''),
  request: (opts) => {
    requestUrls.push(opts.url)
    requestImpl(opts)
  }
}

const {
  API_BASE,
  API_BASE_OVERRIDE_KEY,
  API_BASE_CANDIDATES_KEY,
  DEV_LAN_CANDIDATES,
  buildCandidateList,
  normalizeBase,
  pickResolvedBase,
  probeAll,
  resolveApiBase,
  resetResolvedBase,
  makeUnreachableError
} = require('../utils/constants')

/** 后端 /healthz 的真实返回体（curl 实测） */
const HEALTHY_BODY = { ok: true, db: 'pglite', storage: 'local' }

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
  storage = {}
  requestUrls = []
  requestImpl = (opts) => opts.fail(new Error('offline'))
  resetResolvedBase()
}

function businessUrls() {
  return requestUrls.filter((u) => !/\/healthz$/.test(u))
}

/** 只有 base 健康（2xx + 真实返回体），其余一律连不上 */
function onlyHealthy(base) {
  return (opts) => {
    if (opts.url === base + '/healthz') opts.success({ statusCode: 200, data: HEALTHY_BODY })
    else opts.fail(new Error('offline'))
  }
}

/** 所有候选都返回同一个状态码 */
function allStatus(code, data) {
  return (opts) => opts.success({ statusCode: code, data })
}

/** 错误对象必须满足的「后端类错误」公共契约 */
function isBackendError(err) {
  assert.equal(typeof err.code, 'string')
  assert.match(err.code, /^BACKEND_/, '后端类错误码必须以 BACKEND_ 开头，实际：' + err.code)
  assert.equal(err.statusCode, 0, '后端类错误没有 HTTP 状态码')
  assert.ok(Array.isArray(err.tried), '必须带 tried 地址清单')
  const listed = [].concat(err.tried || [], err.reached || [], err.alien || [])
  assert.ok(listed.length > 0, '错误里必须至少有一个地址，否则用户无从下手')
  assert.equal(typeof err.message, 'string')
  assert.ok(err.message.length > 0)
  return true
}

/* ============================================================
 * A. 候选表健壮性（纯函数，不碰网络）
 * ============================================================ */

test('A1 三个来源全空时只剩回环兜底，且不重复', () => {
  assert.deepEqual(buildCandidateList('', [], [], API_BASE.dev), [API_BASE.dev])
})

test('A2 重复 / 尾部斜杠 / 协议大小写 / 空白混在一起仍能去重保序', () => {
  const list = buildCandidateList(
    ' http://10.0.0.1:8000/// ',
    ['http://10.0.0.1:8000', '  http://10.0.0.2:8000/  ', 'HTTP://10.0.0.3:8000'],
    ['http://10.0.0.2:8000/', 'http://10.0.0.1:8000'],
    API_BASE.dev
  )
  assert.deepEqual(list, [
    'http://10.0.0.1:8000',
    'http://10.0.0.2:8000',
    'http://10.0.0.3:8000',
    API_BASE.dev
  ])
  /* 协议大小写归一到小写，所以 `HTTP://h` 与 `http://h` 会正确去重，
   * 不会因为大小写差异把同一个地址探两遍 */
  assert.deepEqual(buildCandidateList('', ['HTTP://10.0.0.4:8000', 'http://10.0.0.4:8000'], [], ''), [
    'http://10.0.0.4:8000'
  ])
})

test('A3 非 http(s) / 空值 / 非字符串 / 无 host 一律剔除', () => {
  assert.deepEqual(
    buildCandidateList('', ['ftp://a', 'ws://b', '//c', '', null, undefined, 42], [], ''),
    []
  )
  assert.equal(normalizeBase('http://'), '')
  assert.equal(normalizeBase('  '), '')
  assert.equal(normalizeBase(12345), '')
  /* L-5：host 为空的地址必然连不上，只会在 tried 里塞噪声 */
  assert.equal(normalizeBase('http://:8000'), '')
})

test('A6 L-3：误填的 /healthz 后缀被剥掉，但合法子路径（反代 /album）保留', () => {
  assert.equal(normalizeBase('http://10.0.0.9:8000/healthz'), 'http://10.0.0.9:8000')
  assert.equal(normalizeBase('http://10.0.0.9:8000/healthz/'), 'http://10.0.0.9:8000')
  assert.equal(normalizeBase('http://10.0.0.9:8000/HEALTHZ'), 'http://10.0.0.9:8000')
  /* 反向代理把服务挂在子路径下是合法部署，不能被「顺手抹平 path」弄坏 */
  assert.equal(normalizeBase('http://10.0.0.9:8000/album'), 'http://10.0.0.9:8000/album')
})

test('A4 空候选表：probeAll 立即返回空数组，全表失败错误不会因清单为空而崩', async () => {
  const rows = await probeAll([])
  assert.deepEqual(rows, [])
  assert.equal(pickResolvedBase(rows), '')

  const err = makeUnreachableError([])
  assert.equal(err.code, 'BACKEND_UNREACHABLE')
  assert.deepEqual(err.tried, [])
  assert.ok(err.message.length > 0)
})

test('A5 存储里追加的候选若是垃圾字符串，不会污染候选表', async () => {
  reset()
  storage[API_BASE_CANDIDATES_KEY] = 'not-a-url, ,ftp://x'
  requestImpl = onlyHealthy(DEV_LAN_CANDIDATES[0])

  await quiet(async () => {
    assert.equal(await resolveApiBase(), DEV_LAN_CANDIDATES[0])
  })
  assert.ok(requestUrls.every((u) => /^https?:\/\//.test(u)), requestUrls.join(','))
})

/* ============================================================
 * B. 探测判据挑战
 * ============================================================ */

test('B1 L-1：候选全回 404（端口被别的服务占着）→ 必须拒绝，且业务请求一条都不发过去', async () => {
  reset()
  const wrong = 'http://192.168.1.10:8000'
  requestImpl = allStatus(404, '<html>not found</html>')

  await quiet(async () => {
    await assert.rejects(resolveApiBase(), (err) => {
      isBackendError(err)
      assert.notEqual(err.code, 'NETWORK', '「有响应但不是后端」不能伪装成网络中断')
      assert.ok(requestUrls.indexOf(wrong + '/healthz') >= 0, '这条地址必须真的被探过')
      return true
    })
  })
  assert.deepEqual(businessUrls(), [], '业务请求绝不能打到陌生服务上：' + businessUrls().join(','))
})

test('B2 真后端（2xx+ok）与 4xx 错误服务同时在表里时，真后端胜出', async () => {
  reset()
  const wrong = 'http://10.0.0.1:8000'
  const real = DEV_LAN_CANDIDATES[0]
  storage[API_BASE_CANDIDATES_KEY] = [wrong] // 错误服务排在真后端前面
  requestImpl = (opts) => {
    if (opts.url === wrong + '/healthz') opts.success({ statusCode: 404 })
    else if (opts.url === real + '/healthz') opts.success({ statusCode: 200, data: HEALTHY_BODY })
    else opts.fail(new Error('offline'))
  }

  await quiet(async () => {
    assert.equal(await resolveApiBase(), real)
  })
})

test('B3 200 但返回 HTML 的假服务不得被当成相册后端', async () => {
  /* 这是 L-2 的判定点：要区分「200 的陌生服务」必须看响应体形状。
   * 当前实现用 body.ok 做了识别；本条锁定这个行为。若团队决定改回「只看状态码」，
   * 本条会变红 —— 那是产品决策变化，要连同回归报告的 R-1 一起更新，不是回归。 */
  reset()
  requestImpl = allStatus(200, '<html><body>hello from some other app</body></html>')

  await quiet(async () => {
    await assert.rejects(resolveApiBase(), (err) => {
      isBackendError(err)
      return true
    })
  })
  assert.deepEqual(businessUrls(), [])
})

test('B4 L-3：覆盖键误填完整 /healthz 路径 → 剥成 host:port，不再拼出双重路径', async () => {
  reset()
  storage[API_BASE_OVERRIDE_KEY] = 'http://10.0.0.9:8000/healthz'
  requestImpl = (opts) => {
    if (opts.url === 'http://10.0.0.9:8000/healthz') {
      opts.success({ statusCode: 200, data: HEALTHY_BODY })
      return
    }
    opts.fail(new Error('offline'))
  }

  await quiet(async () => {
    assert.equal(await resolveApiBase(), 'http://10.0.0.9:8000', '返回的 base 必须是 host:port')
  })
  assert.ok(
    requestUrls.every((u) => u.indexOf('/healthz/healthz') < 0),
    '探测 URL 不该出现双重路径：' + requestUrls.join(',')
  )
  assert.equal(requestUrls[0], 'http://10.0.0.9:8000/healthz')
})

test('B5 4xx（400/401/403/404）一律不当选，且错误可区分于「没人应答」', async () => {
  for (const code of [400, 401, 403, 404]) {
    reset()
    requestImpl = allStatus(code, { message: 'nope' })
    await quiet(async () => {
      await assert.rejects(resolveApiBase(), (err) => {
        isBackendError(err)
        assert.notEqual(err.code, 'NETWORK', 'HTTP ' + code + ' 不该说成网络中断')
        return true
      })
    })
    assert.deepEqual(businessUrls(), [], 'HTTP ' + code + ' 时不该发业务请求')
  }
})

test('B6 后端起着但 /healthz 5xx：不得说成「后端没启动」', async () => {
  /* 不变量：5xx 要么被采用（地址是对的），要么拒绝但**必须与「没人应答」区分开**。
   * 「让用户去启动后端」是错的方向 —— 后端起来了，坏的是它自己。 */
  reset()
  const real = DEV_LAN_CANDIDATES[0]
  requestImpl = (opts) => {
    if (opts.url === real + '/healthz') opts.success({ statusCode: 503, data: { ok: false } })
    else opts.fail(new Error('offline'))
  }

  await quiet(async () => {
    try {
      const base = await resolveApiBase()
      assert.equal(base, real, '若采用降级地址，必须是那台返回 5xx 的正确地址')
    } catch (err) {
      isBackendError(err)
      assert.notEqual(err.code, 'BACKEND_UNREACHABLE', '5xx 不是「没找到后端」')
    }
  })
})

test('B7 混合：一台无响应 + 一台 4xx → 拒绝且地址清单不丢', async () => {
  reset()
  requestImpl = (opts) => {
    if (opts.url.indexOf('192.168.1.10') >= 0) opts.success({ statusCode: 404 })
    else opts.fail(new Error('offline'))
  }

  await quiet(async () => {
    await assert.rejects(resolveApiBase(), (err) => {
      isBackendError(err)
      const listed = [].concat(err.tried || [], err.reached || [], err.alien || [])
      assert.ok(listed.indexOf('http://192.168.1.10:8000') >= 0, '有响应的那条必须在清单里')
      return true
    })
  })
})

test('B8 判据矩阵：5xx / 200 {ok:false} / 200 {} / 200 数组 / 200 null / 200 字符串 / 200 数字 一律不选', async () => {
  /* 主理人裁定的最终口径：healthy 必须是「2xx + 普通对象 + data.ok === true」。
   * 这里把「像但不是」的每一种都过一遍，确保没有一条能漏成可用地址。 */
  const notHealthy = [
    { statusCode: 500, data: { ok: false } },
    { statusCode: 503, data: { ok: true } }, // 5xx 即使带 ok 也不选
    { statusCode: 200, data: { ok: false } },
    { statusCode: 200, data: {} },
    { statusCode: 200, data: [] },
    { statusCode: 200, data: [1, 2] },
    { statusCode: 200, data: null },
    { statusCode: 200, data: '<html>hi</html>' },
    { statusCode: 200, data: 123 },
    { statusCode: 200, data: 'true' },
    { statusCode: 204, data: undefined }
  ]
  for (const resp of notHealthy) {
    reset()
    requestImpl = (opts) => opts.success(resp)
    await quiet(async () => {
      await assert.rejects(resolveApiBase(), (err) => {
        isBackendError(err)
        assert.equal(err.code, 'BACKEND_UNHEALTHY', JSON.stringify(resp) + ' 应归「有响应但不可用」')
        return true
      })
    })
    assert.deepEqual(businessUrls(), [], JSON.stringify(resp) + ' 不该产生业务请求')
  }
})

test('B9 5xx 与 404 都归 BACKEND_UNHEALTHY，但只有 4xx 进 alien', async () => {
  reset()
  const real = DEV_LAN_CANDIDATES[0]
  requestImpl = (opts) => {
    if (opts.url === real + '/healthz') opts.success({ statusCode: 404 })
    else opts.success({ statusCode: 503 })
  }
  await quiet(async () => {
    await assert.rejects(resolveApiBase(), (err) => {
      assert.equal(err.code, 'BACKEND_UNHEALTHY')
      assert.deepEqual(err.alien, [real], '只有回 404 的那条算「疑似被占用」')
      assert.equal(err.reached.length, 2, '两条都有响应')
      return true
    })
  })
})

test('B10 「全无响应」才是 BACKEND_UNREACHABLE（与 BACKEND_UNHEALTHY 必须分开）', async () => {
  reset()
  requestImpl = (opts) => opts.fail(new Error('offline'))
  await quiet(async () => {
    await assert.rejects(resolveApiBase(), (err) => {
      assert.equal(err.code, 'BACKEND_UNREACHABLE')
      assert.equal(err.alien, undefined, '没人应答时不该有 alien')
      return true
    })
  })
})

test('B11 硬门禁留痕：2xx + JSON 但缺 ok:true（老后端/网关多包一层）→ 客户端整体拒绝连接', async () => {
  /* 这是主理人拍板的方案代价，显式记下来：后端若改名、包一层 {data:{ok}}、
   * 或被网关改写成不含 ok 的形状，小程序会**全线 BACKEND_UNHEALTHY**，不是降级而是硬失败。
   * 本条不是反对该方案，是为了让「只改后端、没想到客户端会硬失败」这件事不可能悄悄发生。 */
  const shapes = [
    { status: 'ok' },
    { data: { ok: true } },
    { ok: 'true' },
    { healthy: true }
  ]
  for (const data of shapes) {
    reset()
    requestImpl = (opts) => opts.success({ statusCode: 200, data })
    await quiet(async () => {
      await assert.rejects(resolveApiBase(), { code: 'BACKEND_UNHEALTHY' })
    })
  }
})

/* ============================================================
 * C. 正式版隔离（子进程实测，不看注释）
 * ============================================================ */

test('C1 正式版：0 次存储读取、0 次探测请求、固定 prod', () => {
  const { spawnSync } = require('node:child_process')
  const constantsPath = require.resolve('../utils/constants')
  const script = `
    console.log = () => {}; console.warn = () => {}
    let storageReads = 0
    let probeCalls = 0
    global.wx = {
      getAccountInfoSync: () => ({ miniProgram: { envVersion: 'release' } }),
      getStorageSync: () => { storageReads += 1; return 'http://192.168.1.10:8000' },
      request: () => { probeCalls += 1 }
    }
    const c = require(${JSON.stringify(constantsPath)})
    Promise.all([c.resolveApiBase(), c.getApiBase()]).then((r) => {
      process.stdout.write(JSON.stringify({
        resolved: r[0], legacy: r[1], storageReads, probeCalls, env: c.ENV
      }))
    })
  `
  const r = spawnSync(process.execPath, ['-e', script], { encoding: 'utf8' })
  assert.equal(r.status, 0, r.stderr)
  const out = JSON.parse(r.stdout)
  assert.equal(out.env, 'prod')
  assert.equal(out.resolved, API_BASE.prod)
  assert.equal(out.legacy, API_BASE.prod, 'getApiBase 也不能吃遗留覆盖键')
  assert.equal(out.storageReads, 0, '正式版连读都不该读存储')
  assert.equal(out.probeCalls, 0, '正式版不该发起任何探测')
})

test('C2 取不到 envVersion（老基础库/异常）时按 dev 处理，并真的会去读存储', () => {
  const { spawnSync } = require('node:child_process')
  const constantsPath = require.resolve('../utils/constants')
  const script = `
    console.log = () => {}; console.warn = () => {}
    let storageReads = 0
    global.wx = {
      getAccountInfoSync: () => { throw new Error('no api') },
      getStorageSync: (k) => { storageReads += 1; return k === 'api_base_override' ? 'http://10.7.7.7:8000' : '' },
      request: (o) => o.success({ statusCode: 200, data: { ok: true, db: 'pglite' } })
    }
    const c = require(${JSON.stringify(constantsPath)})
    c.resolveApiBase().then((b) => process.stdout.write(JSON.stringify({ env: c.ENV, base: b, storageReads })))
  `
  const r = spawnSync(process.execPath, ['-e', script], { encoding: 'utf8' })
  assert.equal(r.status, 0, r.stderr)
  const out = JSON.parse(r.stdout)
  assert.equal(out.env, 'dev')
  assert.equal(out.base, 'http://10.7.7.7:8000')
  assert.ok(out.storageReads > 0)
})

test('C3 体验版（trial）走 dev 语义，所以仍接受覆盖键 —— 记录为已知敞口（报告 L-4）', () => {
  const { spawnSync } = require('node:child_process')
  const constantsPath = require.resolve('../utils/constants')
  const script = `
    console.log = () => {}; console.warn = () => {}
    global.wx = {
      getAccountInfoSync: () => ({ miniProgram: { envVersion: 'trial' } }),
      getStorageSync: (k) => (k === 'api_base_override' ? 'http://10.6.6.6:8000' : ''),
      request: (o) => o.success({ statusCode: 200, data: { ok: true, db: 'pglite' } })
    }
    const c = require(${JSON.stringify(constantsPath)})
    c.resolveApiBase().then((b) => process.stdout.write(JSON.stringify({ env: c.ENV, base: b })))
  `
  const r = spawnSync(process.execPath, ['-e', script], { encoding: 'utf8' })
  assert.equal(r.status, 0, r.stderr)
  const out = JSON.parse(r.stdout)
  assert.equal(out.env, 'dev', '体验版被归到 dev：这是设计选择，但意味着体验版也吃覆盖键')
  assert.equal(out.base, 'http://10.6.6.6:8000')
})

/* ============================================================
 * D. 缓存语义：失败不缓存 / 成功缓存 / 并发去重 / 后端后启动
 * ============================================================ */

test('D1 连续两次全失败必须探两轮（失败绝不缓存）', async () => {
  reset()
  const expected = buildCandidateList('', [], DEV_LAN_CANDIDATES, API_BASE.dev)

  await quiet(async () => {
    await assert.rejects(resolveApiBase(), (err) => isBackendError(err))
    assert.equal(requestUrls.length, expected.length)
    await assert.rejects(resolveApiBase(), (err) => isBackendError(err))
    assert.equal(requestUrls.length, expected.length * 2, '第二轮必须重新发起探测')
  })
})

test('D2 并发调用只探一轮（in-flight 去重），且两个调用拿到同一个地址', async () => {
  reset()
  const real = DEV_LAN_CANDIDATES[0]
  requestImpl = onlyHealthy(real)

  await quiet(async () => {
    const [a, b] = await Promise.all([resolveApiBase(), resolveApiBase()])
    assert.equal(a, real)
    assert.equal(b, real)
    assert.equal(
      requestUrls.length,
      buildCandidateList('', [], DEV_LAN_CANDIDATES, API_BASE.dev).length,
      '并发不应把候选表探两遍：' + requestUrls.join(',')
    )
  })
})

test('D3 失败后后端才启动：下一次解析能成功（负缓存不存在）', async () => {
  reset()
  const real = DEV_LAN_CANDIDATES[0]

  await quiet(async () => {
    await assert.rejects(resolveApiBase(), (err) => isBackendError(err))
    requestImpl = onlyHealthy(real) // 后端"启动"
    assert.equal(await resolveApiBase(), real)
  })
})

test('D4 命中后缓存；resetResolvedBase 之后重新探测', async () => {
  reset()
  const real = DEV_LAN_CANDIDATES[0]
  requestImpl = onlyHealthy(real)

  await quiet(async () => {
    assert.equal(await resolveApiBase(), real)
    const n = requestUrls.length
    assert.equal(await resolveApiBase(), real)
    assert.equal(requestUrls.length, n, '命中后不该重复探测')

    resetResolvedBase()
    assert.equal(await resolveApiBase(), real)
    assert.ok(requestUrls.length > n, 'reset 之后必须重新探测')
  })
})

/* ============================================================
 * E. 覆盖键自愈
 * ============================================================ */

test('E1 覆盖键可达 → 尊重用户选择', async () => {
  reset()
  storage[API_BASE_OVERRIDE_KEY] = 'http://10.9.9.9:8000'
  requestImpl = onlyHealthy('http://10.9.9.9:8000')

  await quiet(async () => {
    assert.equal(await resolveApiBase(), 'http://10.9.9.9:8000')
  })
})

test('E2 覆盖键过期（连不上）→ 自愈到源码候选，不被旧配置钉死', async () => {
  reset()
  storage[API_BASE_OVERRIDE_KEY] = 'http://10.9.9.9:8000'
  requestImpl = onlyHealthy(DEV_LAN_CANDIDATES[0])

  const { warn, log } = console
  const warns = []
  console.warn = (...a) => warns.push(a.join(' '))
  console.log = () => {}
  try {
    assert.equal(await resolveApiBase(), DEV_LAN_CANDIDATES[0])
  } finally {
    console.warn = warn
    console.log = log
  }
  assert.ok(warns.some((w) => /覆盖地址/.test(w)), '自愈时应有可检索的告警，实际：' + warns.join('|'))
})

test('E3 覆盖键过期且只有回环可用 → 退到回环（模拟器场景）', async () => {
  reset()
  storage[API_BASE_OVERRIDE_KEY] = 'http://10.9.9.9:8000'
  requestImpl = onlyHealthy(API_BASE.dev)

  await quiet(async () => {
    assert.equal(await resolveApiBase(), API_BASE.dev)
  })
})

test('E4 覆盖键过期且全表不通 → 拒绝，且清单里含覆盖键（用户能看见自己填的错地址）', async () => {
  reset()
  storage[API_BASE_OVERRIDE_KEY] = 'http://10.9.9.9:8000'

  await quiet(async () => {
    await assert.rejects(resolveApiBase(), (err) => {
      isBackendError(err)
      const listed = [].concat(err.tried || [], err.reached || [], err.alien || [])
      assert.ok(listed.indexOf('http://10.9.9.9:8000') >= 0, '覆盖键必须在清单里')
      assert.ok((err.tried || []).indexOf(API_BASE.dev) >= 0, 'tried 里必须能看见回环兜底')
      return true
    })
  })
})

/* ============================================================
 * F. 文档化缺口（todo：不阻塞交付，但必须在报告里留痕）
 * ============================================================ */

test('F1 L-8 已修：覆盖键被规整后不再打「不可达」的假告警', async () => {
  /* 覆盖键填的是 …/healthz，规整后命中的是 …:8000。若比较前不规整，
   * 就会在「地址可用」的情况下打出「不可达，改用」——把排查引向错方向。 */
  reset()
  storage[API_BASE_OVERRIDE_KEY] = 'http://10.0.0.9:8000/healthz'
  requestImpl = onlyHealthy('http://10.0.0.9:8000')

  const { warn, log } = console
  const warns = []
  console.warn = (...a) => warns.push(a.join(' '))
  console.log = () => {}
  let base = ''
  try {
    base = await resolveApiBase()
  } finally {
    console.warn = warn
    console.log = log
  }
  assert.equal(base, 'http://10.0.0.9:8000')
  assert.deepEqual(warns, [], '地址可用却说「不可达」，会把排查引到错方向')
})

test('F2 覆盖键不可达时仍要告警（修 F1 不能把真告警一起去掉）', async () => {
  reset()
  storage[API_BASE_OVERRIDE_KEY] = 'http://10.9.9.9:8000'
  requestImpl = onlyHealthy(DEV_LAN_CANDIDATES[0])

  const { warn, log } = console
  const warns = []
  console.warn = (...a) => warns.push(a.join(' '))
  console.log = () => {}
  let base = ''
  try {
    base = await resolveApiBase()
  } finally {
    console.warn = warn
    console.log = log
  }
  assert.equal(base, DEV_LAN_CANDIDATES[0])
  assert.ok(warns.some((w) => /覆盖地址/.test(w)), '真的换了地址就必须留下痕迹')
})
