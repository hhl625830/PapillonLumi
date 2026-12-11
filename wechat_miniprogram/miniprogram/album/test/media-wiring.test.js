/**
 * media-wiring.test.js — 归一化是否真的接到了渲染点上（离线）
 *
 * resolveMediaUrl 本身正确不等于「页面用上了它」。四个渲染点
 * （相册页网格 / 相册页相框条 / chat 结果卡 / preview）只要漏一个，
 * 那个位置就会恒灰，而界面不会说任何话 —— 本次事故正是从「全灰、零日志」开始的。
 *
 * 所以这里**装上真实的页面模块**跑它们的赋值函数（不复制分支逻辑），锁三件事：
 *   · 赋值时就把 origin 换掉了（wxml 里不再需要函数调用）；
 *   · asset_id 等业务字段没被破坏（预览页靠它定位，错一格就点 A 看 B）；
 *   · `<image>` 失败一定留下含 asset_id 与 errMsg 的 console.error。
 *
 * V1.4 阶段二：`pages/gallery/` 已并入 `pages/home/`，原先指向 gallery 的用例
 * 全部改为在 home 上跑**同名方法**（decorate / onImgError / onImgLoad / fillLocal），
 * 断言强度不降 —— 少掉的只是「这个模块叫什么文件名」。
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

test('home.decorate：缩略图/预览图换到探测基址，业务字段原样', async () => {
  const page = loadPage('../pages/home/home')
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
  /* V1.4 §5 D3：常态胶囊（可搜 / 索引中）已删除 —— 正常态必须是「不出标签」 */
  assert.equal(out[0].badgeKey, null, 'index ready 不得再产出胶囊（D3）')
  assert.equal(out[0].badgeText, null)
  assert.equal(out[0].thumb_url, BASE + '/dev/storage?op=get&key=h/ab/L2.jpg&exp=1765000000&sig=sig1')
  assert.equal(out[0].preview_url, BASE + '/dev/storage?op=get&key=h/ab/L1.jpg&exp=1765000000&sig=sig2')
  assert.equal(out[0].thumb_url.indexOf('127.0.0.1'), -1)
})

test('home.decorate：异常态只保留两个胶囊（上传失败 / 搜不到），文案是用户能判断的词', async () => {
  const page = loadPage('../pages/home/home')
  const inst = makeInstance(page, { activeTemplate: '' })
  const out = inst.decorate([
    { asset_id: 'f1', upload_status: 'failed' },
    { asset_id: 'f2', index_status: 'failed' },
    { asset_id: 'f3', index_status: 'indexing' }
  ])
  assert.equal(out[0].badgeKey, 'upload_failed')
  assert.equal(out[0].badgeText, '上传失败')
  assert.equal(out[1].badgeKey, 'index_failed')
  /* 原文案「识别失败」是工程词，V1.4 改成用户能判断的「搜不到」 */
  assert.equal(out[1].badgeText, '搜不到')
  assert.equal(out[2].badgeKey, null, '索引中不再出现在格子上（D3）')
})

test('home.decorate：索引中（thumb_url 为空）不做任何改写，仍然走占位块', async () => {
  const page = loadPage('../pages/home/home')
  const inst = makeInstance(page, { activeTemplate: '' })
  const out = inst.decorate([{ asset_id: 'asset-2', thumb_url: '', index_status: 'indexing' }])
  assert.equal(out[0].thumb_url, '')
  assert.equal(out[0].preview_url, undefined, '本来没有的字段不得凭空出现空串')
})

test('home.onImgError：打出 asset_id 与 errMsg（唯一可观测出口）', () => {
  const page = loadPage('../pages/home/home')
  const inst = makeInstance(page, {})
  const text = captureError(() => {
    inst.onImgError({
      currentTarget: { dataset: { id: 'asset-9', src: BASE + '/dev/storage?op=get&key=h/ab/L2.jpg' } },
      detail: { errMsg: 'load image failed' }
    })
  })
  assert.match(text, /\[home\] 图片加载失败/)
  assert.match(text, /asset=asset-9/)
  assert.match(text, /err=load image failed/)
  /* src 一并打出来：真机 errMsg 里没有 URL，只有它才能和接口基址对上号 */
  // 不断言具体 IP：开发机地址会变，测的是「src 原样打出来」这个可观测出口
  assert.ok(text.indexOf('src=' + BASE + '/dev/storage') >= 0)
})

test('home.onImgLoad：只记录一次，作为「图片链路已通」的正向信号', () => {
  const page = loadPage('../pages/home/home')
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

test('home.applyData：相框条缩略图与网格两处都归一化，任一处漏掉就是一个恒灰的位置', async () => {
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
  assert.equal(inst.data.frame.thumb, inst.data.coverUrl, '相框条用的必须是同一份归一化地址')
  assert.equal(inst.data.photos[0].thumb_url, BASE + '/dev/storage?op=get&key=h/ab/L2.jpg&exp=1765000000&sig=sig1')
  assert.equal(inst.data.photos[0].asset_id, 'a1')
})

test('home.applyData：now_showing 为空时相框条走占位灰，绝不拿「最近一张」冒充相框画面（M3 / S2）', async () => {
  const page = loadPage('../pages/home/home')
  await resolveBase()

  const inst = makeInstance(page, {})
  inst.applyData(
    { devices: [{ name: '相框', online: false, cache: {} }] },
    { items: [{ asset_id: 'a1', thumb_url: LOOPBACK_THUMB, index_status: 'ready' }] }
  )

  /* 旧实现会退到 photos[0].thumb_url —— 那是「最近上传的一张」，不是相框上现在的图。
   * V1.4 把它删掉：界面不许替相框说话（M3），没显示过就说没显示过（S2）。 */
  assert.equal(inst.data.coverUrl, '', '没有 now_showing 就不能有相框缩略图')
  assert.equal(inst.data.frame.thumb, '', '相框条同样必须为空（走占位灰）')
  /* 照片本身仍要进网格，且地址已归一化 */
  assert.equal(inst.data.photos[0].thumb_url, BASE + '/dev/storage?op=get&key=h/ab/L2.jpg&exp=1765000000&sig=sig1')
  /* 设备离线 → S3，不是 S4（未绑定），也不是 S2 */
  assert.equal(inst.data.frame.state, 'S3')
})

test('chat.normalizeReply：结果卡归一化且不默认选中照片', async () => {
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
  assert.equal(reply.selected, undefined)
  assert.equal(reply.items[0].thumb_url, BASE + '/dev/storage?op=get&key=h/ab/L2.jpg&exp=1765000000&sig=sig1')
  assert.equal(inst.decorate(reply).items[0].displayMeta, '拍摄时间未知')
  /* 本地临时文件路径不归它管，原样保留 */
  assert.equal(reply.items[1].thumb_url, 'wxfile://tmp.jpg')
})

test('chat.openPhoto：点击结果把原列表和正确下标传入预览页', () => {
  const page = loadPage('../pages/chat/chat')
  const app = { globalData: {} }
  const oldGetApp = global.getApp
  const oldNavigateTo = global.wx.navigateTo
  let destination = ''
  global.getApp = () => app
  global.wx.navigateTo = (options) => {
    destination = options.url
  }

  try {
    const items = [
      { asset_id: 'c1', thumb_url: 'https://example.test/1.jpg' },
      { asset_id: 'c2', thumb_url: 'https://example.test/2.jpg' }
    ]
    const inst = makeInstance(page, { query: '海边', reply: { items } })
    inst.openPhoto({ currentTarget: { dataset: { index: '1' } } })

    assert.equal(destination, '/album/pages/preview/preview')
    assert.equal(app.globalData.albumPreview.index, 1)
    assert.equal(app.globalData.albumPreview.list[1].asset_id, 'c2')
    assert.equal(inst.data.query, '海边', '返回搜索页时保留查询')
    assert.equal(inst.data.reply.items.length, 2, '返回搜索页时保留结果')
  } finally {
    global.getApp = oldGetApp
    global.wx.navigateTo = oldNavigateTo
  }
})

test('搜索/预览模板使用独立搜索错误、空结果与收藏文案，预览不含删除入口', () => {
  const chatWxml = require('node:fs').readFileSync(
    require('node:path').join(__dirname, '../pages/chat/chat.wxml'),
    'utf8'
  )
  const previewWxml = require('node:fs').readFileSync(
    require('node:path').join(__dirname, '../pages/preview/preview.wxml'),
    'utf8'
  )
  const previewWxss = require('node:fs').readFileSync(
    require('node:path').join(__dirname, '../pages/preview/preview.wxss'),
    'utf8'
  )
  const previewJs = require('node:fs').readFileSync(
    require('node:path').join(__dirname, '../pages/preview/preview.js'),
    'utf8'
  )

  assert.match(chatWxml, /没找到符合条件的照片/)
  assert.match(chatWxml, /暂时无法查找照片/)
  assert.match(chatWxml, /只检查了部分照片，结果可能不完整/)
  assert.match(previewWxml, /已收藏/)
  assert.match(previewWxml, /'收藏'/)
  assert.match(previewWxml, /pv-primary-\{\{btnKind\}\}/)
  assert.doesNotMatch(previewWxml, /pv-row[^>]*netBlocked/)
  assert.match(previewWxss, /\.pv-primary-sending\s*\{[^}]*opacity/s)
  assert.doesNotMatch(previewWxml, /onDelete|删除/)
  assert.doesNotMatch(previewJs, /onDelete|doDelete|assetDelete/)
})

/* ---------------------------------------------------------------- 本地化接线
 * 归一化解决「host 对不对」，本地化解决「`<image>` 根本吃不下 http 网络图」。
 * 这两层都必须真的接在渲染字段上，否则 wxml 读到的还是远程 URL。
 */

test('home（原 gallery）.fillLocal：按 asset_id 合并本地路径，失败的项保留远程兜底', async () => {
  const page = loadPage('../pages/home/home')
  await resolveBase()

  const inst = makeInstance(page, {
    photos: [
      { asset_id: 'g1', thumb_url: BASE + '/dev/storage?op=get&key=h/aa/L2.jpg&exp=1&sig=a' },
      { asset_id: 'g2', thumb_url: BASE + '/dev/storage?op=get&key=h/bb/L2.jpg&exp=1&sig=b' }
    ]
  })
  const origin = inst.data.photos.slice()

  /* 第一张下得下来，第二张 4xx（downloadFile 在 4xx 也会走 success） */
  global.wx.downloadFile = (opts) => {
    if (opts.url.indexOf('h/aa') >= 0) {
      opts.success({ statusCode: 200, tempFilePath: 'wxfile://tmp_g1.jpg' })
    } else {
      opts.success({ statusCode: 404, tempFilePath: 'wxfile://tmp_err.html' })
    }
  }
  const { error } = console
  const lines = []
  console.error = (...args) => lines.push(args.join(' '))
  try {
    await inst.fillLocal(origin)
  } finally {
    console.error = error
  }

  assert.equal(inst.data.photos[0].thumb_local, 'wxfile://tmp_g1.jpg', 'wxml 读的字段名必须是 thumb_local')
  assert.equal(
    inst.data.photos[0].thumb_url,
    BASE + '/dev/storage?op=get&key=h/aa/L2.jpg&exp=1&sig=a',
    '远程 URL 必须保留（下载失败的兜底，也是归一化结果）'
  )
  assert.equal(inst.data.photos[1].thumb_local, undefined, '下载失败的项不能有本地路径，否则 <image> 指向空文件')
  assert.match(lines.join('\n'), /\[media\] downloadFile 失败/, '下载失败必须留痕')
})

test('home.fillLocal：封面单独进 coverLocal，网格进 thumb_local', async () => {
  const page = loadPage('../pages/home/home')
  await resolveBase()

  global.wx.downloadFile = (opts) =>
    opts.success({
      statusCode: 200,
      tempFilePath: 'wxfile://local_' + (opts.url.indexOf('L1') >= 0 ? 'l1' : 'l2') + '.jpg'
    })

  const inst = makeInstance(page, {})
  inst.applyData(
    {
      devices: [
        {
          name: '相框',
          online: true,
          cache: {},
          now_showing: { thumb_url: LOOPBACK_THUMB }
        }
      ]
    },
    { items: [{ asset_id: 'a1', thumb_url: LOOPBACK_THUMB, index_status: 'ready' }] }
  )
  /* applyData 自己也会触发一次（不 await，为了不拖首屏），这里显式再等一次拿确定结果 */
  await inst.fillLocal(inst.data.photos, inst.data.coverUrl)

  assert.equal(inst.data.coverLocal, 'wxfile://local_l2.jpg')
  assert.equal(inst.data.photos[0].thumb_local, 'wxfile://local_l2.jpg')
  assert.equal(inst.data.coverUrl, BASE + '/dev/storage?op=get&key=h/ab/L2.jpg&exp=1765000000&sig=sig1')
})
