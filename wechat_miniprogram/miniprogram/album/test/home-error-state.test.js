/**
 * home-error-state.test.js — 首页错误态真的能落到 WXML（QA 独立回归）
 *
 * 工程师改了 home.js 的 catch 分支和 home.wxml 的正文绑定，这两处分开看都对，
 * 合起来却可能"数据设了但模板没接"。所以这里不读代码猜，而是**把真实 home.js
 * 装进 Node 跑一遍**，抓 Page() 注册的对象，驱动 load()，再断言 data 里的字段；
 * 同时对 WXML 做静态断言，确认 {{errDesc}} 真的被绑定。
 *
 * 覆盖：
 *   · 开发版三种错误（全表不通 / 探测通但断网 / 业务 5xx）→ errDesc + errHint 分工
 *   · 正式版（子进程，envVersion=release）→ 只有通用文案，errHint 恒空，请求不出 prod
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')
const fs = require('node:fs')
const path = require('node:path')

/* ---- wx / Page / getApp 桩 ---- */
let requestImpl = (opts) => opts.fail(new Error('offline'))
let requestUrls = []

global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  getStorageSync: () => '',
  request: (opts) => {
    requestUrls.push(opts.url)
    requestImpl(opts)
  },
  showToast: () => {},
  navigateTo: () => {},
  stopPullDownRefresh: () => {}
}
global.getApp = () => ({ globalData: {} })

let page = null
global.Page = (obj) => {
  page = obj
}

require('../pages/home/home')

/** 把 Page 对象变成可驱动的最小页面实例 */
function instance() {
  const p = Object.assign({}, page, { data: Object.assign({}, page.data) })
  p.setData = function (patch, cb) {
    Object.assign(this.data, patch)
    if (typeof cb === 'function') cb()
  }
  p._loading = false
  p._lastLoadAt = 0
  return p
}

function quiet(fn) {
  const { log, warn, error } = console
  console.log = () => {}
  console.warn = () => {}
  console.error = () => {}
  return Promise.resolve()
    .then(fn)
    .finally(() => {
      console.log = log
      console.warn = warn
      console.error = error
    })
}

/** 真实候选地址从常量表取：DHCP 换 IP 后测试不该假失败 */
const REAL = require('../utils/constants').DEV_LAN_CANDIDATES[0]
/** 后端 /healthz 真实返回体；桩必须用它，否则「校验响应体」的实现会判不健康 */
const HEALTHY_BODY = { ok: true, db: 'pglite' }

/* 解析结果在进程内缓存，用例之间必须清掉，否则后一个用例会命中前一个的地址 */
const { resetResolvedBase } = require('../utils/constants')

function fresh() {
  requestUrls = []
  resetResolvedBase()
  return instance()
}

test('H0 初始 data 就有非空 errDesc（模板不会先渲染成空白）', () => {
  assert.equal(typeof page.data.errDesc, 'string')
  assert.ok(page.data.errDesc.length > 0, 'errDesc 不能是空串')
  assert.equal(page.data.errHint, '')
})

test('H1 开发版 + 全地址探不通：正文给出"确认已启动"，灰字列出试过的地址', async () => {
  requestImpl = (opts) => opts.fail(new Error('offline'))
  const p = fresh()

  await quiet(() => p.load(true))

  assert.equal(p.data.scene, 'error')
  assert.equal(p.data.errDesc, '连不上后端服务，确认已启动')
  assert.match(p.data.errHint, /没找到后端/)
  assert.ok(p.data.errHint.indexOf(REAL) >= 0, '灰字必须含真实候选地址，实际：' + p.data.errHint)
  assert.ok(p.data.errHint.indexOf('127.0.0.1:8000') >= 0, '回环兜底也要列出来')
})

test('H2 开发版 + 探测通但业务断网：正文回落通用文案，灰字给出实际使用的地址', async () => {
  requestImpl = (opts) => {
    if (opts.url === REAL + '/healthz') opts.success({ statusCode: 200, data: HEALTHY_BODY })
    else if (/\/healthz$/.test(opts.url)) opts.fail(new Error('offline'))
    else opts.fail(new Error('econnreset'))
  }
  const p = fresh()

  await quiet(() => p.load(true))

  assert.equal(p.data.scene, 'error')
  assert.equal(p.data.errDesc, '网络或服务异常，下拉可重试', '这不是"没找到后端"，正文不该说去启动后端')
  assert.equal(p.data.errHint, '连不上 ' + REAL)
})

test('H3 开发版 + 业务 5xx：正文通用，灰字带状态码与业务码', async () => {
  requestImpl = (opts) => {
    if (opts.url === REAL + '/healthz') opts.success({ statusCode: 200, data: HEALTHY_BODY })
    else if (/\/healthz$/.test(opts.url)) opts.fail(new Error('offline'))
    else opts.success({ statusCode: 500, data: { code: 'SERVER', message: 'db down' } })
  }
  const p = fresh()

  await quiet(() => p.load(true))

  assert.equal(p.data.scene, 'error')
  assert.equal(p.data.errDesc, '网络或服务异常，下拉可重试')
  assert.match(p.data.errHint, /500/)
  assert.match(p.data.errHint, /SERVER/)
})

test('H6 开发版 + 有响应但不是相册后端：正文不能说「去启动后端」', async () => {
  /* 4xx 假服务占着端口时，让用户「启动后端」是错的方向 —— 后端可能正跑在别的端口。
   * 这里锁的是「文案方向必须与故障方向一致」这个业务要求，具体用哪个错误码由实现定。 */
  requestImpl = (opts) => opts.success({ statusCode: 404, data: '<html>nope</html>' })
  const p = fresh()

  await quiet(() => p.load(true))

  assert.equal(p.data.scene, 'error')
  assert.ok(p.data.errDesc.length > 0, '正文不能空白')
  assert.ok(
    p.data.errDesc.indexOf('确认已启动') < 0,
    '端口被别的服务占着时不能提示「确认已启动」，实际：' + p.data.errDesc
  )
  assert.ok(p.data.errHint.length > 0, '开发版必须给出诊断灰字')
  assert.ok(p.data.errHint.indexOf(REAL) >= 0, '灰字里要有那个地址，实际：' + p.data.errHint)
})

test('H7 后端回了 200 但不是 JSON（地址指向别的应用）：必须报错，不能显示「还没有连接相框」', async () => {
  /* 这是最毒的一种错：household 是 HTML 字符串 → devices=[] → 界面让用户「去连接」，
   * 用户按提示去配对永远配不上，而且再也回不到真正的原因（地址错了）。 */
  requestImpl = (opts) => {
    if (opts.url === REAL + '/healthz') opts.success({ statusCode: 200, data: HEALTHY_BODY })
    else if (/\/healthz$/.test(opts.url)) opts.fail(new Error('offline'))
    else opts.success({ statusCode: 200, data: '<html><body>other app</body></html>' })
  }
  const p = fresh()

  await quiet(() => p.load(true))

  assert.notEqual(p.data.scene, 'unbound', '地址错了不能被说成「还没有连接相框」')
  assert.equal(p.data.scene, 'error')
  assert.ok(p.data.errDesc.length > 0)
  assert.match(p.data.errHint, /无法识别|不是相册后端/, '要给出可执行的排查方向，实际：' + p.data.errHint)
})

test('H12 4xx 与 5xx 的健康检查失败必须是两条不同正文（排查动作不同）', async () => {
  /* 主理人口径：4xx → 端口被占/地址填错；5xx → 后端起来了但自己坏了。
   * 合成一句就会把用户送去错的方向（查端口 vs 看日志）。 */
  requestImpl = (opts) => opts.success({ statusCode: 503, data: { ok: false } })
  const p5xx = fresh()
  await quiet(() => p5xx.load(true))

  requestImpl = (opts) => opts.success({ statusCode: 404 })
  const p4xx = fresh()
  await quiet(() => p4xx.load(true))

  assert.equal(p5xx.data.scene, 'error')
  assert.equal(p4xx.data.scene, 'error')
  assert.notEqual(p4xx.data.errDesc, p5xx.data.errDesc, '两条正文不能一样')
  assert.match(p4xx.data.errDesc, /占用|填错/, '4xx 要说端口占用/地址填错，实际：' + p4xx.data.errDesc)
  assert.match(p5xx.data.errDesc, /健康检查|后端/, '5xx 要说健康检查没过，实际：' + p5xx.data.errDesc)
  assert.ok(p4xx.data.errDesc.indexOf('确认已启动') < 0)
  assert.ok(p5xx.data.errDesc.indexOf('确认已启动') < 0)
})

test('H8 applyData 黑盒：字符串 household → error，不得进 unbound/ready', () => {
  ;['<!doctype html>', 'plain text', 123, null, []].forEach((bad) => {
    const p = instance()
    p.applyData(bad, { items: [] })
    assert.equal(p.data.scene, 'error', JSON.stringify(bad) + ' 应进 error')
    assert.ok(p.data.errDesc.length > 0)
  })
})

test('H9 applyData 黑盒：assets 不合法、household 合法 → 也是 error（不半渲染）', () => {
  const p = instance()
  p.applyData({ devices: [{ device_id: 'd1' }] }, '<html>oops</html>')
  assert.equal(p.data.scene, 'error')
})

test('H10 applyData 黑盒：{devices:[]} 仍合法 → unbound（空家庭不是错误）', () => {
  const p = instance()
  p.applyData({ devices: [] }, { items: [] })
  assert.equal(p.data.scene, 'unbound')
})

test('H11 applyData 黑盒：合法设备 → ready，且摘要写进 globalData', () => {
  const p = instance()
  const household = {
    devices: [
      {
        device_id: 'd1',
        name: '客厅相框',
        online: true,
        fw: '1.2.3',
        cache: { count: 3, bytes: 2048 },
        now_showing: { thumb_url: 'http://x/t.jpg' }
      }
    ]
  }
  p.applyData(household, { items: [] })
  assert.equal(p.data.scene, 'ready')
  assert.equal(p.data.deviceName, '客厅相框')
  assert.equal(p.data.coverUrl, 'http://x/t.jpg')
  assert.equal(p.data.cacheCount, '3 张')
})

test('已有照片刷新失败时保留网格，显示明确重试入口；相框状态条不触发下发', async () => {
  requestImpl = (opts) => opts.fail(new Error('offline'))
  const p = fresh()
  const cachedPhotos = [{ asset_id: 'cached-1', thumb_url: 'wxfile://cached.jpg' }]
  p.data.scene = 'ready'
  p.data.photos = cachedPhotos

  await quiet(() => p.load(false))

  assert.equal(p.data.scene, 'ready')
  assert.equal(p.data.photos, cachedPhotos)
  assert.equal(p.data.staleError, true)
  let showSkeleton
  p.load = (value) => {
    showSkeleton = value
  }
  p.retry()
  assert.equal(showSkeleton, false, '已有照片时重试不应清空网格显示骨架')

  const wxml = fs.readFileSync(path.join(__dirname, '../pages/home/home.wxml'), 'utf8')
  const js = fs.readFileSync(path.join(__dirname, '../pages/home/home.js'), 'utf8')
  assert.match(wxml, /连接中断，已显示的照片仍可查看/)
  assert.match(wxml, /class="foot-retry" bindtap="retry">重试/)
  assert.doesNotMatch(wxml, /frame-card" bindtap=/)
  assert.match(wxml, /bindtap="goSettings"/)
  assert.doesNotMatch(js, /onFrameTap|retrySend/)
})

test('H4 WXML 真的绑定了 errDesc，且错误块里不再有硬编码正文', () => {
  const wxml = fs.readFileSync(path.join(__dirname, '../pages/home/home.wxml'), 'utf8')
  assert.ok(wxml.indexOf('{{errDesc}}') >= 0, 'home.wxml 必须绑定 {{errDesc}}')
  assert.ok(wxml.indexOf('{{errHint}}') >= 0)

  const errBlock = wxml.slice(wxml.indexOf("scene === 'error'"), wxml.indexOf('正常', wxml.indexOf("scene === 'error'")))
  assert.ok(errBlock.indexOf('网络或服务异常，下拉可重试') < 0, '错误块不该再写死正文')
})

test('H5 正式版：只有通用文案，errHint 恒空，且全部走 callContainer（不拼域名）', () => {
  const { spawnSync } = require('node:child_process')
  const homePath = require.resolve('../pages/home/home')
  const script = `
    const urls = []
    const calls = []
    global.wx = {
      getAccountInfoSync: () => ({ miniProgram: { envVersion: 'release' } }),
      /* 正式版若误读存储，这条覆盖键就会生效 —— 用它当探针 */
      getStorageSync: () => 'http://10.9.9.9:8000',
      request: (o) => { urls.push(o.url); o.fail(new Error('offline')) },
      cloud: {
        init: () => {},
        callContainer: (o) => {
          calls.push({ path: o.path, service: o.header && o.header['X-WX-SERVICE'], env: o.config && o.config.env })
          o.fail({ errMsg: 'offline' })
        }
      },
      showToast: () => {}, navigateTo: () => {}, stopPullDownRefresh: () => {}
    }
    global.getApp = () => ({ globalData: {} })
    let page = null
    global.Page = (o) => { page = o }
    require(${JSON.stringify(homePath)})
    page.setData = function (patch, cb) { Object.assign(this.data, patch); if (cb) cb() }
    page._loading = false
    page.load(true).then(() => {
      process.stdout.write(JSON.stringify({
        scene: page.data.scene, errDesc: page.data.errDesc, errHint: page.data.errHint, urls, calls
      }))
    })
  `
  const r = spawnSync(process.execPath, ['-e', script], { encoding: 'utf8' })
  assert.equal(r.status, 0, r.stderr)
  const out = JSON.parse(r.stdout.slice(r.stdout.indexOf('{"scene"')))

  assert.equal(out.scene, 'error')
  assert.equal(out.errDesc, '网络或服务异常，下拉可重试', '正式版不给"启动后端"这类用户做不到的提示')
  assert.equal(out.errHint, '', '正式版绝不暴露内部地址/错误码')
  assert.equal(out.urls.length, 0, '正式版不该再用 wx.request 拼绝对地址')
  assert.ok(out.calls.length > 0, '正式版应走 wx.cloud.callContainer')
  assert.ok(
    out.calls.every((c) => c.path.indexOf('/') === 0 && !/^https?:/.test(c.path)),
    'callContainer 只传相对 path：' + JSON.stringify(out.calls)
  )
  assert.ok(out.calls.every((c) => c.service === 'album-backend'), 'X-WX-SERVICE 必须注入')
})
