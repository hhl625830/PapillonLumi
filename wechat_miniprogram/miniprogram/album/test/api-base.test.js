/**
 * api-base.test.js — 接口地址解析（离线，不连后端、不起开发者工具）
 *
 * 背景：2026-12-03 首页报「加载失败 / 网络中断」，实际是两件事叠在一起 ——
 *   1. 后端没启动；
 *   2. 源码里的局域网候选表（.29 / .17）早已过期，机器实际是 .10。
 * 两点合起来让全表探不通，而旧实现此时**回落 127.0.0.1 让请求自己失败**，
 * 于是「后端没起」和「IP 变了」在界面上是同一句话，只能靠猜。
 *
 * 这里锁定的约定：
 *   · 只有「2xx + 响应体 {ok:true}」才算找到相册后端，别人应答一律不算；
 *   · 没人应答 → BACKEND_UNREACHABLE；有人应答但不 healthy → BACKEND_UNHEALTHY
 *     （两者排查方向不同：前者去启动后端，后者去看后端日志/端口占用）；
 *   · 失败**绝不缓存**（否则下拉重试永远打在同一处）；
 *   · 命中后缓存，真请求失败时由 request.js 作废缓存重新探。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

/* ---- wx 最小桩：常量模块在 require 时就会读环境与存储 ---- */
let storage = {}
let requestImpl = (opts) => opts.fail(new Error('offline'))
let requestCalls = 0

global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  getStorageSync: (k) => (k in storage ? storage[k] : ''),
  request: (opts) => {
    requestCalls += 1
    requestImpl(opts)
  }
}

const {
  API_BASE,
  API_BASE_OVERRIDE_KEY,
  API_BASE_CANDIDATES_KEY,
  DEV_LAN_CANDIDATES,
  ENV,
  normalizeBase,
  buildCandidateList,
  pickResolvedBase,
  probeAll,
  resolveApiBase,
  resetResolvedBase
} = require('../utils/constants')

/** 后端 /healthz 的真实形状（实测抓包：{"ok":true,"db":"pglite","storage":"local",...}） */
const HEALTHY_BODY = { ok: true, db: 'pglite', storage: 'local' }

/** 测试期静音模块自己的诊断日志，别把 `node --test` 输出刷花 */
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
  requestCalls = 0
  resetResolvedBase()
}

/** 只让 target 这一条地址 healthy，其余一律离线 */
function onlyHealthy(target) {
  return (opts) => {
    if (opts.url === target + '/healthz') opts.success({ statusCode: 200, data: HEALTHY_BODY })
    else opts.fail(new Error('offline'))
  }
}

test('本机按开发环境解析（正式版才会固定 prod）', () => {
  assert.equal(ENV, 'dev')
})

test('候选表不为空，且本机回环永远排最后（兜底，不是首选）', () => {
  const list = buildCandidateList('', [], DEV_LAN_CANDIDATES, API_BASE.dev)
  assert.ok(list.length >= 1)
  assert.equal(list[list.length - 1], API_BASE.dev)
})

test('地址规整：去尾部斜杠、过滤非 http、容忍空白', () => {
  assert.equal(normalizeBase(' http://192.168.1.10:8000/ '), 'http://192.168.1.10:8000')
  assert.equal(normalizeBase('https://a.example.com//'), 'https://a.example.com')
  assert.equal(normalizeBase('192.168.1.10:8000'), '')
  assert.equal(normalizeBase(''), '')
  assert.equal(normalizeBase(null), '')
  assert.equal(normalizeBase(12345), '')
})

test('地址规整：剥掉误填的 /healthz 后缀，绝不能拼出 /healthz/healthz', () => {
  assert.equal(normalizeBase('http://10.0.0.9:8000/healthz'), 'http://10.0.0.9:8000')
  assert.equal(normalizeBase('http://10.0.0.9:8000/healthz/'), 'http://10.0.0.9:8000')
  assert.equal(normalizeBase('http://10.0.0.9:8000/Healthz'), 'http://10.0.0.9:8000')
  /* 其它 path 保留：反代把服务挂在子路径下是合法部署，抹平会连正常配置一起弄坏。
   * 保留也不会拼出双 healthz —— 它只会变成 /album/healthz。 */
  assert.equal(normalizeBase('http://10.0.0.9:8000/album'), 'http://10.0.0.9:8000/album')
})

test('地址规整：没有 host 的地址被剔除（不再往 tried 里塞噪声）', () => {
  assert.equal(normalizeBase('http://:8000'), '')
  assert.equal(normalizeBase('http://'), '')
  assert.deepEqual(buildCandidateList('http://:8000', ['ftp://a', 'ws://b', '', null], [], ''), [])
})

test('候选表顺序：覆盖 > 存储追加 > 源码候选 > 回环，且去重保序', () => {
  const list = buildCandidateList(
    'http://10.0.0.1:8000/',
    ['http://10.0.0.2:8000', 'http://10.0.0.1:8000'],
    ['http://192.168.1.10:8000', 'http://10.0.0.2:8000'],
    API_BASE.dev
  )
  assert.deepEqual(list, [
    'http://10.0.0.1:8000',
    'http://10.0.0.2:8000',
    'http://192.168.1.10:8000',
    API_BASE.dev
  ])
})

test('选址只认 healthy：非 healthy 一律不选；多 healthy 取候选顺序第一个', () => {
  assert.equal(
    pickResolvedBase([
      { base: 'http://a', reachable: true, healthy: false },
      { base: 'http://b', reachable: true, healthy: true }
    ]),
    'http://b'
  )
  /* 5xx：后端在但健康检查不过 → 也不选，交给 BACKEND_UNHEALTHY 说清楚 */
  assert.equal(pickResolvedBase([{ base: 'http://c', reachable: true, healthy: false }]), '')
  /* 4xx：有人占端口但不是相册后端 → 不选 */
  assert.equal(pickResolvedBase([{ base: 'http://e', reachable: true, healthy: false }]), '')
  assert.equal(pickResolvedBase([{ base: 'http://d', reachable: false, healthy: false }]), '')
  assert.equal(pickResolvedBase([]), '')
  assert.equal(
    pickResolvedBase([
      { base: 'http://x', reachable: true, healthy: true },
      { base: 'http://y', reachable: true, healthy: true }
    ]),
    'http://x'
  )
})

test('probeAll 支持注入探测函数，并发跑完整张表', async () => {
  const seen = []
  const rows = await probeAll(['http://a', 'http://b'], (base) => {
    seen.push(base)
    return Promise.resolve({ base, reachable: base === 'http://b', healthy: base === 'http://b' })
  })
  assert.deepEqual(seen, ['http://a', 'http://b'])
  assert.equal(pickResolvedBase(rows), 'http://b')
})

test('全表没人应答：抛 BACKEND_UNREACHABLE 并列出试过的地址，且不缓存失败', async () => {
  reset()
  requestImpl = (opts) => opts.fail(new Error('offline'))
  const expected = buildCandidateList('', [], DEV_LAN_CANDIDATES, API_BASE.dev)

  await quiet(async () => {
    await assert.rejects(resolveApiBase(), (err) => {
      assert.equal(err.code, 'BACKEND_UNREACHABLE')
      assert.equal(err.statusCode, 0)
      assert.deepEqual(err.tried, expected)
      assert.match(err.message, /后端未响应/)
      return true
    })
    assert.equal(requestCalls, expected.length)

    /* 关键：失败不缓存 —— 用户下拉重试时必须重新探，而不是打在同一个死地址上 */
    await assert.rejects(resolveApiBase(), { code: 'BACKEND_UNREACHABLE' })
    assert.equal(requestCalls, expected.length * 2)
  })
})

test('命中 healthy 后缓存，后续解析不再探测', async () => {
  reset()
  const target = DEV_LAN_CANDIDATES[0]
  requestImpl = onlyHealthy(target)

  await quiet(async () => {
    assert.equal(await resolveApiBase(), target)
    const after = requestCalls
    assert.equal(await resolveApiBase(), target)
    assert.equal(requestCalls, after)
  })
})

test('resetResolvedBase 后重新探测（后端换端口/IP 的场景）', async () => {
  reset()
  const target = DEV_LAN_CANDIDATES[0]
  requestImpl = onlyHealthy(target)

  await quiet(async () => {
    assert.equal(await resolveApiBase(), target)
    const after = requestCalls
    resetResolvedBase()
    assert.equal(await resolveApiBase(), target)
    assert.ok(requestCalls > after, '作废缓存后必须重新探一轮')
  })
})

test('覆盖键可达时优先用覆盖地址', async () => {
  reset()
  storage[API_BASE_OVERRIDE_KEY] = 'http://10.9.9.9:8000'
  requestImpl = onlyHealthy('http://10.9.9.9:8000')

  await quiet(async () => {
    assert.equal(await resolveApiBase(), 'http://10.9.9.9:8000')
  })
})

test('覆盖键过期时自愈到别的候选，而不是被旧配置钉死', async () => {
  reset()
  storage[API_BASE_OVERRIDE_KEY] = 'http://10.9.9.9:8000'
  const seed = DEV_LAN_CANDIDATES[0]
  requestImpl = onlyHealthy(seed)

  await quiet(async () => {
    assert.equal(await resolveApiBase(), seed)
  })
})

test('存储里追加的候选（api_base_candidates）也参与探测', async () => {
  reset()
  storage[API_BASE_CANDIDATES_KEY] = 'http://10.8.8.8:8000'
  requestImpl = onlyHealthy('http://10.8.8.8:8000')

  await quiet(async () => {
    assert.equal(await resolveApiBase(), 'http://10.8.8.8:8000')
  })
})

test('覆盖键带 /healthz 后缀：能被规整，且探测 URL 不含双重路径', async () => {
  reset()
  storage[API_BASE_OVERRIDE_KEY] = 'http://10.0.0.9:8000/healthz'
  const urls = []
  requestImpl = (opts) => {
    urls.push(opts.url)
    if (opts.url === 'http://10.0.0.9:8000/healthz') {
      opts.success({ statusCode: 200, data: HEALTHY_BODY })
    } else opts.fail(new Error('offline'))
  }

  await quiet(async () => {
    assert.equal(await resolveApiBase(), 'http://10.0.0.9:8000')
  })
  assert.ok(
    urls.every((u) => u.indexOf('/healthz/healthz') < 0),
    '拼出了双重路径：' + urls.join(',')
  )
})

test('覆盖键被规整后不再打「不可达」假告警（可用却报警会把排查引偏）', async () => {
  reset()
  storage[API_BASE_OVERRIDE_KEY] = 'http://10.0.0.9:8000/healthz'
  requestImpl = onlyHealthy('http://10.0.0.9:8000')

  const warns = []
  const { warn, log } = console
  console.warn = function () {
    warns.push(Array.prototype.join.call(arguments, ' '))
  }
  console.log = () => {}
  let base = ''
  try {
    base = await resolveApiBase()
  } finally {
    console.warn = warn
    console.log = log
  }
  assert.equal(base, 'http://10.0.0.9:8000')
  assert.deepEqual(warns, [], '地址可用却说「不可达」')
})

/* ============================================================
 * 服务身份：光「有响应」不算数，必须证明是相册后端
 * ============================================================ */

test('404 HTML 假服务（端口被占）绝不被选中', async () => {
  reset()
  requestImpl = (opts) => opts.success({ statusCode: 404, data: '<html>not found</html>' })

  await quiet(async () => {
    await assert.rejects(resolveApiBase(), (err) => {
      /* 有应答，所以不能说「没人应答」；但也不能说「找到了」 */
      assert.equal(err.code, 'BACKEND_UNHEALTHY')
      assert.equal(err.statusCode, 0)
      assert.match(err.message, /健康检查未通过/)
      assert.deepEqual(err.reached, buildCandidateList('', [], DEV_LAN_CANDIDATES, API_BASE.dev))
      /* 4xx 单独标出来：更像端口被别的应用占了，而不是后端自己坏了 */
      assert.deepEqual(err.alien, buildCandidateList('', [], DEV_LAN_CANDIDATES, API_BASE.dev))
      assert.match(err.message, /疑似被其它服务占用/)
      return true
    })
  })
})

test('5xx 不算 alien（那是后端自己坏了，不是端口被占）', async () => {
  reset()
  requestImpl = (opts) => opts.success({ statusCode: 500, data: { ok: false } })

  await quiet(async () => {
    await assert.rejects(resolveApiBase(), (err) => {
      assert.equal(err.code, 'BACKEND_UNHEALTHY')
      assert.deepEqual(err.alien, [], '5xx 不应被当成端口占用')
      assert.ok(err.reached.length > 0)
      return true
    })
  })
})

test('200 但返回 HTML 的假服务也绝不被选中（不只看状态码）', async () => {
  reset()
  requestImpl = (opts) => opts.success({ statusCode: 200, data: '<html>other app</html>' })

  await quiet(async () => {
    await assert.rejects(resolveApiBase(), { code: 'BACKEND_UNHEALTHY' })
  })
})

test('/healthz 2xx 但 body 缺 ok / ok:false / 非对象 → 不选中', async () => {
  const bodies = [{ ok: false }, {}, { status: 'up' }, { ok: 'true' }, [], null, 'ok', 42]

  for (const data of bodies) {
    reset()
    requestImpl = (opts) => opts.success({ statusCode: 200, data })
    await quiet(async () => {
      await assert.rejects(
        resolveApiBase(),
        { code: 'BACKEND_UNHEALTHY' },
        'body=' + JSON.stringify(data) + ' 不应被判为相册后端'
      )
    })
  }
})

test('/healthz 200 + {ok:true} 才 healthy（真后端的真实形状）', async () => {
  reset()
  requestImpl = (opts) => {
    if (opts.url === DEV_LAN_CANDIDATES[0] + '/healthz') {
      opts.success({ statusCode: 200, data: HEALTHY_BODY })
    } else opts.fail(new Error('offline'))
  }

  await quiet(async () => {
    assert.equal(await resolveApiBase(), DEV_LAN_CANDIDATES[0])
  })
})

test('假服务与真后端共存时，真后端胜出（假服务排在前面也不抢）', async () => {
  reset()
  const fake = 'http://10.0.0.9:8000'
  const real = DEV_LAN_CANDIDATES[0]
  storage[API_BASE_CANDIDATES_KEY] = [fake]
  requestImpl = (opts) => {
    if (opts.url === fake + '/healthz') opts.success({ statusCode: 404 })
    else if (opts.url === real + '/healthz') opts.success({ statusCode: 200, data: HEALTHY_BODY })
    else opts.fail(new Error('offline'))
  }

  await quiet(async () => {
    assert.equal(await resolveApiBase(), real)
  })
})

test('后端起着但健康检查 500：报 BACKEND_UNHEALTHY，不假装成「没找到后端」', async () => {
  reset()
  requestImpl = (opts) => opts.success({ statusCode: 500, data: { statusCode: 500 } })

  await quiet(async () => {
    await assert.rejects(resolveApiBase(), (err) => {
      assert.equal(err.code, 'BACKEND_UNHEALTHY')
      assert.notEqual(err.code, 'BACKEND_UNREACHABLE')
      return true
    })
    /* 失败不缓存：后端修好后下一次请求就能自愈 */
    await assert.rejects(resolveApiBase(), { code: 'BACKEND_UNHEALTHY' })
  })
})

/*
 * 安全约束回归：正式版**不得**接受本地地址覆盖。
 * 存储里一条遗留的 api_base_override 就能把线上流量引到任意主机，这个口子不能开。
 * 环境在模块加载时按 envVersion 派生，同一进程里改不了，所以开子进程跑。
 */
test('正式版永不接受本地地址覆盖，也不做局域网探测', () => {
  const { spawnSync } = require('node:child_process')
  const constantsPath = require.resolve('../utils/constants')
  const script = `
    global.wx = {
      getAccountInfoSync: () => ({ miniProgram: { envVersion: 'release' } }),
      getStorageSync: (k) => (k === 'api_base_override'
        ? 'http://192.168.1.10:8000'
        : 'http://10.1.1.1:8000'),
      request: () => { process.stdout.write('PROBED '); }
    }
    const c = require(${JSON.stringify(constantsPath)})
    c.resolveApiBase().then((b) => process.stdout.write('BASE=' + b))
  `
  const r = spawnSync(process.execPath, ['-e', script], { encoding: 'utf8' })
  assert.equal(r.status, 0, r.stderr)
  assert.ok(r.stdout.includes('BASE=' + API_BASE.prod), '正式版必须固定 prod，实际输出：' + r.stdout)
  assert.ok(!r.stdout.includes('PROBED'), '正式版不应发起局域网探测')
})

/* ============================================================
 * 新错误码不能被其它页面吞成「网络中断」
 * ============================================================ */

test('command.js：两个后端错误码保留原语义，不被 statusCode===0 吞成 NETWORK', () => {
  const command = require('../utils/command')
  const cases = [
    ['BACKEND_UNREACHABLE', '没找到后端服务，确认已启动'],
    ['BACKEND_UNHEALTHY', '后端服务异常，请稍后再试']
  ]
  for (const pair of cases) {
    const code = pair[0]
    /* quiet() 是异步封装，这里要同步返回值，直接临时静音 */
    const { log, warn } = console
    console.log = () => {}
    console.warn = () => {}
    let d
    try {
      d = command.describeError({ code, statusCode: 0, message: 'x' })
    } finally {
      console.log = log
      console.warn = warn
    }
    assert.equal(d.code, code, code + ' 被改成了其它码')
    assert.equal(d.toast, pair[1])
    assert.equal(d.retryable, true, code + ' 应可重试')
  }
})
