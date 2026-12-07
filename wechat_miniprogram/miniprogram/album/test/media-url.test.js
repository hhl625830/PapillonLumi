/**
 * media-url.test.js — 媒体地址归一化（离线，不连后端、不起开发者工具）
 *
 * 事故来源（2026-12-07 真机）：照片上传成功、资产 verified、`layers` 三层 key 齐全、
 * 后端 `/dev/storage` 自签 URL 用 curl 取得到真实 JPEG —— 但小程序「全部照片」
 * 页每一格都是灰块。链路断在**设备端 `<image>` 拿到的地址**上：
 *
 *   后端把媒体地址写成 PUBLIC_BASE 绝对 URL（storage.ts publicBase()），
 *   小程序侧接口基址却是 resolveApiBase() 探测出来的，两份配置各自为政。
 *   不一致时接口全通（请求走探测地址）、图片全灰（image 走 PUBLIC_BASE 地址）。
 *   再加上 `<image>` 失败默认不吭声，界面上只剩一块灰 —— 没有任何可观测信息。
 *
 * 这里锁定的约定：
 *   · 绝对 URL → 只换 origin，path / query / 签名参数一字不改（签名对 key 签，与 host 无关）；
 *   · 相对路径、`wxfile://`、本地临时文件 → 原样返回，绝不改成绝对地址；
 *   · 拿不到基址 → 原样返回（不允许因为辅助函数没基址就把图拦掉）；
 *   · **幂等**：对结果再调一次不变（多个页面都会调，重复归一化不得叠加前缀）；
 *   · base 带反代子路径时补前缀，且只补一次；
 *   · 基址只能来自「已解析」的接口基址（同步读），正式版不重写。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

/* ---- wx 最小桩：constants 在 require 时就会读环境与存储 ---- */
let requestImpl = (opts) => opts.fail(new Error('offline'))

global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  getStorageSync: () => '',
  request: (opts) => requestImpl(opts)
}

const { rewriteOrigin, resolveMediaUrl } = require('../utils/media-url')
const { resolveApiBase, resetResolvedBase, getResolvedApiBase, DEV_LAN_CANDIDATES } = require('../utils/constants')

/** 后端 /v1/assets 实测返回的形状：绝对 URL + 签名参数 */
const ASSET_URL = 'http://192.168.1.10:8000/dev/storage?op=get&key=h/ab/cd/L2.jpg&exp=1765000000&sig=deadbeef'
/** 后端 PUBLIC_BASE 没配时的默认形状（storage.ts: `http://127.0.0.1:${PORT}`） */
const LOOPBACK_URL = 'http://127.0.0.1:8000/dev/storage?op=get&key=h/ab/cd/L2.jpg&exp=1765000000&sig=deadbeef'

/** 测试期静音模块里的诊断日志，别把 `node --test` 输出刷花 */
async function quiet(fn) {
  const { log, warn, error } = console
  console.log = () => {}
  console.warn = () => {}
  return Promise.resolve()
    .then(fn)
    .finally(() => {
      console.log = log
      console.warn = warn
      console.error = error
    })
}

test('绝对 URL：换 origin，path 与全部签名参数原样保留', () => {
  const out = rewriteOrigin(ASSET_URL, 'http://192.168.1.99:8000')
  assert.equal(out, 'http://192.168.1.99:8000/dev/storage?op=get&key=h/ab/cd/L2.jpg&exp=1765000000&sig=deadbeef')
  /* 签名参数逐项还在，顺序也没动 —— 顺序变了不影响校验，但变了说明拼串方式错了 */
  assert.match(out, /op=get&key=h\/ab\/cd\/L2\.jpg&exp=1765000000&sig=deadbeef$/)
})

test('PUBLIC_BASE 未配置（127.0.0.1）时换成探测到的基址 —— 这次事故的主场景', () => {
  const out = rewriteOrigin(LOOPBACK_URL, DEV_LAN_CANDIDATES[0])
  assert.equal(out.indexOf(DEV_LAN_CANDIDATES[0] + '/dev/storage') , 0)
  assert.equal(out.indexOf('127.0.0.1'), -1)
})

test('origin 已经一致：结果与原值完全相同（不做无意义改写）', () => {
  assert.equal(rewriteOrigin(ASSET_URL, 'http://192.168.1.10:8000'), ASSET_URL)
  assert.equal(rewriteOrigin(ASSET_URL, 'http://192.168.1.10:8000/'), ASSET_URL)
  /* 覆盖键最常见的填错形态：整条健康检查 URL */
  assert.equal(rewriteOrigin(ASSET_URL, 'http://192.168.1.10:8000/healthz'), ASSET_URL)
})

test('相对路径 / 本地文件 / 空值一律原样返回', () => {
  assert.equal(rewriteOrigin('/dev/storage?op=get&key=k', 'http://192.168.1.99:8000'), '/dev/storage?op=get&key=k')
  assert.equal(rewriteOrigin('wxfile://tmp_abc.jpg', 'http://192.168.1.99:8000'), 'wxfile://tmp_abc.jpg')
  assert.equal(rewriteOrigin('http://tmp/wx_1.jpg', 'http://192.168.1.99:8000'), 'http://tmp/wx_1.jpg')
  assert.equal(rewriteOrigin('', 'http://192.168.1.99:8000'), '')
  assert.equal(rewriteOrigin(undefined, 'http://192.168.1.99:8000'), undefined)
  assert.equal(rewriteOrigin(null, 'http://192.168.1.99:8000'), null)
})

test('拿不到基址时回退原值：宁可图裂在原来的地址，也不能把图拦掉', () => {
  assert.equal(rewriteOrigin(ASSET_URL, ''), ASSET_URL)
  assert.equal(rewriteOrigin(ASSET_URL, undefined), ASSET_URL)
  assert.equal(rewriteOrigin(ASSET_URL, '  '), ASSET_URL)
  /* 不是合法基址（没有 host / 没有协议）也当没拿到 */
  assert.equal(rewriteOrigin(ASSET_URL, 'http://'), ASSET_URL)
  assert.equal(rewriteOrigin(ASSET_URL, '192.168.1.10:8000'), ASSET_URL)
})

test('幂等：连续归一化两次结果不变 —— 多个页面都会调用，不得叠加前缀', () => {
  const once = rewriteOrigin(LOOPBACK_URL, DEV_LAN_CANDIDATES[0])
  assert.equal(rewriteOrigin(once, DEV_LAN_CANDIDATES[0]), once)
  assert.equal(rewriteOrigin(rewriteOrigin(once, DEV_LAN_CANDIDATES[0]), DEV_LAN_CANDIDATES[0]), once)
})

test('基址带反代子路径：补前缀，且只补一次（幂等）', () => {
  const base = 'http://192.168.1.99:8000/album'
  const out = rewriteOrigin(LOOPBACK_URL, base)
  assert.equal(out, 'http://192.168.1.99:8000/album/dev/storage?op=get&key=h/ab/cd/L2.jpg&exp=1765000000&sig=deadbeef')
  assert.equal(rewriteOrigin(out, base), out, '第二次不得变成 /album/album/…')
})

test('协议大小写归一、host 原样保留', () => {
  assert.equal(
    rewriteOrigin('HTTP://192.168.1.10:8000/x.jpg', 'http://192.168.1.99:8000'),
    'http://192.168.1.99:8000/x.jpg'
  )
  /* 大小写敏感的 host（某些内网别名）不能被改写掉 */
  assert.equal(
    rewriteOrigin('http://OLD:8000/x.jpg', 'http://NewHost:8000'),
    'http://NewHost:8000/x.jpg'
  )
})

test('未解析到基址时 resolveMediaUrl 原样返回（不触发探测、不抛错）', async () => {
  resetResolvedBase()
  assert.equal(getResolvedApiBase(), '')
  assert.equal(resolveMediaUrl(ASSET_URL), ASSET_URL)
})

test('探测成功后 resolveMediaUrl 自动用上该基址（页面赋值时同步可读）', async () => {
  resetResolvedBase()
  /* 只让候选表第一条健康，其余离线：模拟「后端就在 192.168.1.x，Mock 的 PUBLIC_BASE 是 127.0.0.1」 */
  requestImpl = (opts) => {
    if (opts.url === DEV_LAN_CANDIDATES[0] + '/healthz') {
      opts.success({ statusCode: 200, data: { ok: true, db: 'pglite', storage: 'local' } })
    } else {
      opts.fail(new Error('offline'))
    }
  }
  const base = await quiet(() => resolveApiBase())
  assert.equal(base, DEV_LAN_CANDIDATES[0])
  assert.equal(getResolvedApiBase(), base, '同步读取必须已经能看到命中地址')

  assert.equal(
    resolveMediaUrl(LOOPBACK_URL),
    DEV_LAN_CANDIDATES[0] + '/dev/storage?op=get&key=h/ab/cd/L2.jpg&exp=1765000000&sig=deadbeef'
  )
  /* 二次归一化仍然幂等 */
  assert.equal(resolveMediaUrl(resolveMediaUrl(LOOPBACK_URL)), resolveMediaUrl(LOOPBACK_URL))
})

test('显式注入 base 时不受全局解析状态影响（纯函数性）', async () => {
  /* 上一条用例已经把 s_resolved 定住了，这里必须仍按入参算 */
  assert.equal(resolveMediaUrl(ASSET_URL, ''), ASSET_URL)
  assert.equal(
    resolveMediaUrl(ASSET_URL, 'http://10.0.0.2:8000'),
    'http://10.0.0.2:8000/dev/storage?op=get&key=h/ab/cd/L2.jpg&exp=1765000000&sig=deadbeef'
  )
  resetResolvedBase()
})
