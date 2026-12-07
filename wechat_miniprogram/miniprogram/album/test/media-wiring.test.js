/**
 * media-wiring.test.js — 归一化是否真的接到了渲染点上（离线）
 *
 * resolveMediaUrl 本身正确不等于「页面用上了它」。四个渲染点
 * （gallery / home 网格 / home 封面 / chat 结果卡 / preview）只要漏一个，
 * 那个位置就会恒灰，而界面不会说任何话 —— 本次事故正是从「全灰、零日志」开始的。
 *
 * 所以这里**装上真实的页面模块**跑它们的赋值函数（不复制分支逻辑），锁三件事：
 *   · 赋值时就把 origin 换掉了（wxml 里不再需要函数调用）；
 *   · asset_id 等业务字段没被破坏（预览页靠它定位，错一格就点 A 看 B）；
 *   · `<image>` 失败一定留下含 asset_id 与 errMsg 的 console.error。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

/* ---- wx / Page / getApp 桩：页面模块在 require 时就会注册 Page ---- */
global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  getStorageSync: () => '',
  setStorageSync: () => {},
  removeStorageSync: () => {},
  request: (opts) => opts.fail(new Error('offline')),
  getSystemInfoSync: () => ({ platform: 'devtools', SDKVersion: '3.0.0' }),
  canIUse: () => true,
  showToast: () => {},
  navigateTo: () => {}
}
global.getApp = () => null

const pages = {}
global.Page = (obj) => {
  /* Page() 只在首次 require 时调用一次，取到的就是页面对象 */
  pages.pending = obj
}

/** require 缓存：同一模块第二次 require 不会再调 Page()，所以这里自己缓存 */
const loaded = {}
function loadPage(relPath) {
  if (loaded[relPath]) return loaded[relPath]
  require(relPath)
  loaded[relPath] = pages.pending
  pages.pending = null
  return loaded[relPath]
}

const { resolveApiBase, resetResolvedBase, DEV_LAN_CANDIDATES } = require('../utils/constants')

const LOOPBACK_THUMB = 'http://127.0.0.1:8000/dev/storage?op=get&key=h/ab/L2.jpg&exp=1765000000&sig=sig1'
const LOOPBACK_PREVIEW = 'http://127.0.0.1:8000/dev/storage?op=get&key=h/ab/L1.jpg&exp=1765000000&sig=sig2'
const BASE = DEV_LAN_CANDIDATES[0]

function makeInstance(page, data) {
  const inst = Object.create(page)
  inst.data = Object.assign({}, page.data, data || {})
  inst.setData = function (patch, cb) {
    Object.keys(patch).forEach((k) => {
      this.data[k] = patch[k]
    })
    if (typeof cb === 'function') cb()
  }
  return inst
}

/** 让探测命中第一条局域网候选（等价于真机上的正常情况） */
async function resolveBase() {
  resetResolvedBase()
  global.wx.request = (opts) => {
    if (opts.url === BASE + '/healthz') {
      opts.success({ statusCode: 200, data: { ok: true, db: 'pglite', storage: 'local' } })
    } else {
      opts.fail(new Error('offline'))
    }
  }
  const { log, warn } = console
  console.log = () => {}
  console.warn = () => {}
  try {
    return await resolveApiBase()
  } finally {
    console.log = log
    console.warn = warn
  }
}

/** 抓一次 console.error */
function captureError(fn) {
  const { error } = console
  const lines = []
  console.error = (...args) => lines.push(args.join(' '))
  try {
    fn()
  } finally {
    console.error = error
  }
  return lines.join('\n')
}

test('gallery.decorate：缩略图/预览图换到探测基址，业务字段原样', async () => {
  const page = loadPage('../pages/gallery/gallery')
  await resolveBase()

  const inst = makeInstance(page, { activeTemplate: '' })
  const out = inst.decorate([
    {
      asset_id: 'asset-1',
      thumb_url: LOOPBACK_THUMB,
      preview_url: LOOPBACK_PREVIEW,
      index_status: 'ready',
      upload_status: 'verified',
      capture_time: '2026-12-06T10:00:00Z'
    }
  ])

  assert.equal(out.length, 1)
  assert.equal(out[0].asset_id, 'asset-1', 'asset_id 必须保留，否则预览定位会错格')
  assert.equal(out[0].badgeKey, 'ready')
  assert.equal(out[0].thumb_url, BASE + '/dev/storage?op=get&key=h/ab/L2.jpg&exp=1765000000&sig=sig1')
  assert.equal(out[0].preview_url, BASE + '/dev/storage?op=get&key=h/ab/L1.jpg&exp=1765000000&sig=sig2')
  assert.equal(out[0].thumb_url.indexOf('127.0.0.1'), -1)
})

test('gallery.decorate：索引中（thumb_url 为空）不做任何改写，仍然走占位块', async () => {
  const page = loadPage('../pages/gallery/gallery')
  const inst = makeInstance(page, { activeTemplate: '' })
  const out = inst.decorate([{ asset_id: 'asset-2', thumb_url: '', index_status: 'indexing' }])
  assert.equal(out[0].thumb_url, '')
  assert.equal(out[0].preview_url, undefined, '本来没有的字段不得凭空出现空串')
})

test('gallery.onImgError：打出 asset_id 与 errMsg（唯一可观测出口）', () => {
  const page = loadPage('../pages/gallery/gallery')
  const inst = makeInstance(page, {})
  const text = captureError(() => {
    inst.onImgError({
      currentTarget: { dataset: { id: 'asset-9', src: BASE + '/dev/storage?op=get&key=h/ab/L2.jpg' } },
      detail: { errMsg: 'load image failed' }
    })
  })
  assert.match(text, /\[gallery\] 图片加载失败/)
  assert.match(text, /asset=asset-9/)
  assert.match(text, /err=load image failed/)
  /* src 一并打出来：真机 errMsg 里没有 URL，只有它才能和接口基址对上号 */
  assert.match(text, /src=http:\/\/192\.168\.1\.10:8000/)
})

test('gallery.onImgLoad：只记录一次，作为「图片链路已通」的正向信号', () => {
  const page = loadPage('../pages/gallery/gallery')
  const inst = makeInstance(page, {})
  const { log } = console
  const lines = []
  console.log = (...args) => lines.push(args.join(' '))
  try {
    inst.onImgLoad({})
    inst.onImgLoad({})
  } finally {
    console.log = log
  }
  assert.equal(lines.length, 1, '每页只打一行，不刷屏')
  assert.match(lines[0], /图片链路正常/)
})

test('home.applyData：封面与网格两处都归一化，任一处漏掉就是一个恒灰的位置', async () => {
  const page = loadPage('../pages/home/home')
  await resolveBase()

  const inst = makeInstance(page, {})
  inst.applyData(
    {
      devices: [
        {
          name: '相框',
          online: true,
          fw: '1.2.3',
          cache: { count: 2, bytes: 1024 },
          now_showing: { thumb_url: LOOPBACK_THUMB }
        }
      ]
    },
    {
      items: [
        { asset_id: 'a1', thumb_url: LOOPBACK_THUMB, preview_url: LOOPBACK_PREVIEW, index_status: 'ready' }
      ]
    }
  )

  assert.equal(inst.data.scene, 'ready')
  assert.equal(inst.data.coverUrl, BASE + '/dev/storage?op=get&key=h/ab/L2.jpg&exp=1765000000&sig=sig1')
  assert.equal(inst.data.photos[0].thumb_url, BASE + '/dev/storage?op=get&key=h/ab/L2.jpg&exp=1765000000&sig=sig1')
  assert.equal(inst.data.photos[0].asset_id, 'a1')
})

test('home.applyData：now_showing 为空时兜底的最近一张也是归一化后的地址', async () => {
  const page = loadPage('../pages/home/home')
  await resolveBase()

  const inst = makeInstance(page, {})
  inst.applyData(
    { devices: [{ name: '相框', online: false, cache: {} }] },
    { items: [{ asset_id: 'a1', thumb_url: LOOPBACK_THUMB, index_status: 'ready' }] }
  )

  assert.equal(inst.data.coverUrl, BASE + '/dev/storage?op=get&key=h/ab/L2.jpg&exp=1765000000&sig=sig1')
})

test('chat.normalizeReply：结果卡缩略图同样归一化，selected 仍指向第一张', async () => {
  const page = loadPage('../pages/chat/chat')
  await resolveBase()

  const inst = makeInstance(page, {})
  const reply = inst.normalizeReply({
    turn_id: 't1',
    result: {
      status: 'ok',
      items: [
        { asset_id: 'c1', thumb_url: LOOPBACK_THUMB, preview_url: LOOPBACK_PREVIEW },
        { asset_id: 'c2', thumb_url: 'wxfile://tmp.jpg' }
      ]
    }
  })

  assert.equal(reply.items.length, 2)
  assert.equal(reply.selected, 'c1')
  assert.equal(reply.items[0].thumb_url, BASE + '/dev/storage?op=get&key=h/ab/L2.jpg&exp=1765000000&sig=sig1')
  /* 本地临时文件路径不归它管，原样保留 */
  assert.equal(reply.items[1].thumb_url, 'wxfile://tmp.jpg')
})
