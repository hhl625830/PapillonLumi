/**
 * media-loader.test.js — 「先下载到本地，再显示」通道（离线，不连后端）
 *
 * 事故来源（2026-12-07 真机）：手机浏览器打开同一张 L2 签名 URL 能正常出图
 * （服务器/网络/URL 全部正常），但小程序「全部照片」全是灰块且 `<image>` 不报错。
 * 故障点在「微信 `<image>` 加载 http 网络图片」这一层，服务端无法修正 ——
 * 所以改成 `wx.downloadFile` 落到本地临时文件，`<image>` 只读文件。
 *
 * 这里锁定的约定：
 *   · `mapWithLimit`：任何时刻在跑的 worker ≤ limit，结果顺序与输入一一对应，
 *     worker 抛错也要推进队列（一个坏 URL 不能让整页图卡住）；
 *   · `downloadToLocal`：**永远 resolve**（失败给空串，绝不 reject）——
 *     reject 会让调用方 Promise.all 整体失败，等于一张坏图带走整页；
 *     200 **且**有 tempFilePath 才算成功（downloadFile 在 4xx 时也会走 success）；
 *   · `preload`：成功写 `<key>_local`（thumb_url → thumb_local），失败项原样返回，
 *     入参不被修改（返回新数组），字段名映射固定。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

const {
  DEFAULT_CONCURRENCY,
  localFieldName,
  mapWithLimit,
  downloadToLocal,
  preload
} = require('../utils/media-loader')

/** 造一个可控的 wx.downloadFile 桩；返回每轮调用记录 */
function stubDownloadFile(impl) {
  const calls = []
  global.wx = {
    downloadFile: (opts) => {
      calls.push(opts.url)
      impl(opts)
    }
  }
  return calls
}

/** 静音 console.error，返回它收到的文本（失败必须留痕，所以要能断言） */
function captureError(fn) {
  const { error } = console
  const lines = []
  console.error = (...args) => lines.push(args.join(' '))
  try {
    const r = fn()
    return { lines, result: r }
  } finally {
    console.error = error
  }
}

const URL_A = 'http://192.168.1.10:8000/dev/storage?op=get&key=h/aa/L2.jpg&exp=1&sig=a'
const URL_B = 'http://192.168.1.10:8000/dev/storage?op=get&key=h/bb/L2.jpg&exp=1&sig=b'

/* ------------------------------------------------------------ 字段名映射 */

test('localFieldName：thumb_url → thumb_local，preview_url → preview_local', () => {
  assert.equal(localFieldName('thumb_url'), 'thumb_local')
  assert.equal(localFieldName('preview_url'), 'preview_local')
  /* 没有 _url 后缀的字段退化成 key + '_local'（如 cover_url 其实也走 _url 分支） */
  assert.equal(localFieldName('cover_url'), 'cover_local')
  assert.equal(localFieldName('path'), 'path_local')
})

/* ------------------------------------------------------------ 并发队列 */

test('mapWithLimit：在跑的数量从不超过上限，且并发确实被用满', async () => {
  let inFlight = 0
  let peak = 0
  const items = Array.from({ length: 20 }, (_, i) => i)

  const out = await mapWithLimit(items, 6, async (v) => {
    inFlight += 1
    peak = Math.max(peak, inFlight)
    await new Promise((r) => setTimeout(r, 1))
    inFlight -= 1
    return v * 10
  })

  assert.equal(peak, 6, '峰值并发应等于上限 6（既不是 1，也不能超）')
  assert.deepEqual(out, items.map((v) => v * 10), '结果顺序必须与输入一致')
})

test('mapWithLimit：limit < 1 时按 1 处理（不允许零 worker 永不返回）', async () => {
  const out = await mapWithLimit([1, 2, 3], 0, async (v) => v)
  assert.deepEqual(out, [1, 2, 3])
})

test('mapWithLimit：某个 worker 抛错也推进队列，该项结果为空串', async () => {
  const out = await mapWithLimit([1, 2, 3], 2, async (v) => {
    if (v === 2) throw new Error('boom')
    return 'ok' + v
  })
  assert.deepEqual(out, ['ok1', '', 'ok3'])
})

test('mapWithLimit：空输入直接返回空数组', async () => {
  assert.deepEqual(await mapWithLimit([], 6, async () => 'x'), [])
})

/* ------------------------------------------------------------ downloadToLocal */

test('downloadToLocal：200 + tempFilePath → 返回本地路径', async () => {
  stubDownloadFile((opts) => opts.success({ statusCode: 200, tempFilePath: 'wxfile://tmp_a.jpg' }))
  const path = await downloadToLocal(URL_A)
  assert.equal(path, 'wxfile://tmp_a.jpg')
})

test('downloadToLocal：statusCode !== 200 视为失败，回退空串并留日志', async () => {
  stubDownloadFile((opts) => opts.success({ statusCode: 404, tempFilePath: 'wxfile://tmp_err.html' }))
  const { lines, result } = captureError(() => downloadToLocal(URL_A))
  const path = await result
  assert.equal(path, '', '4xx 时 downloadFile 也会走 success，绝不能把错误页当图片')
  const text = lines.join('\n')
  assert.match(text, /\[media\] downloadFile 失败/)
  assert.match(text, /404/)
})

test('downloadToLocal：200 但没有 tempFilePath 也算失败', async () => {
  stubDownloadFile((opts) => opts.success({ statusCode: 200 }))
  const { result } = captureError(() => downloadToLocal(URL_A))
  assert.equal(await result, '')
})

test('downloadToLocal：fail 回调 → 空串，不 reject、不抛错', async () => {
  stubDownloadFile((opts) => opts.fail({ errMsg: 'downloadFile:fail timeout' }))
  const { lines, result } = captureError(() => downloadToLocal(URL_A))
  assert.equal(await result, '')
  assert.match(lines.join('\n'), /timeout/, 'errMsg 要原样打进日志，否则排查时看不出是超时还是被拒')
})

test('downloadToLocal：空 / 非法入参不发请求也不报错', async () => {
  const calls = stubDownloadFile((opts) => opts.success({ statusCode: 200, tempFilePath: 'x' }))
  assert.equal(await downloadToLocal(''), '')
  assert.equal(await downloadToLocal(undefined), '')
  assert.deepEqual(calls, [], '空 URL 不该打一次必然失败的下载')
})

/* ------------------------------------------------------------ preload */

test('preload：成功写 thumb_local，失败项原样返回，入参不被修改', async () => {
  const items = [
    { asset_id: 'a1', thumb_url: URL_A },
    { asset_id: 'a2', thumb_url: URL_B },
    { asset_id: 'a3', thumb_url: '' }
  ]
  const snapshot = JSON.parse(JSON.stringify(items))

  const out = await preload(items, 'thumb_url', {
    downloader: async (url) => (url === URL_A ? 'wxfile://tmp_a.jpg' : '')
  })

  assert.deepEqual(
    items,
    snapshot,
    '入参不得被原地修改：原地改对象在部分基础库上不刷新视图，且会让调用方拿到半成品'
  )
  assert.equal(out.length, 3)
  assert.equal(out[0].thumb_local, 'wxfile://tmp_a.jpg')
  assert.equal(out[0].thumb_url, URL_A, '远程 URL 必须保留，它是下载失败时的兜底')
  assert.equal(out[1].thumb_local, undefined, '失败项不能有本地路径（否则 <image> 会指向空文件）')
  assert.equal(out[2].thumb_local, undefined, '本来没有 URL 的项不该被下载')
})

test('preload：downloader reject 时回退，不整批失败', async () => {
  const items = [{ asset_id: 'a1', thumb_url: URL_A }, { asset_id: 'a2', thumb_url: URL_B }]
  const out = await preload(items, 'thumb_url', {
    downloader: (url) => (url === URL_A ? Promise.reject(new Error('boom')) : Promise.resolve('wxfile://b.jpg'))
  })
  assert.equal(out[0].thumb_local, undefined)
  assert.equal(out[1].thumb_local, 'wxfile://b.jpg')
})

test('preload：默认并发不超过 6（30 张一页不能同时压满带宽）', async () => {
  let inFlight = 0
  let peak = 0
  const items = Array.from({ length: 30 }, (_, i) => ({ asset_id: 'a' + i, thumb_url: URL_A + i }))

  await preload(items, 'thumb_url', {
    downloader: async () => {
      inFlight += 1
      peak = Math.max(peak, inFlight)
      await new Promise((r) => setTimeout(r, 1))
      inFlight -= 1
      return 'wxfile://x'
    }
  })

  assert.equal(DEFAULT_CONCURRENCY, 6)
  assert.equal(peak, DEFAULT_CONCURRENCY, '峰值并发应恰好等于 6')
})

test('preload：空列表返回空数组，不调用 downloader', async () => {
  let called = 0
  const out = await preload([], 'thumb_url', {
    downloader: async () => {
      called += 1
      return 'x'
    }
  })
  assert.deepEqual(out, [])
  assert.equal(called, 0)
})

test('preload：preview_url 写入 preview_local（预览页用同一套机制）', async () => {
  const out = await preload(
    [{ asset_id: 'p1', preview_url: URL_A }],
    'preview_url',
    { downloader: async () => 'wxfile://tmp_l1.jpg' }
  )
  assert.equal(out[0].preview_local, 'wxfile://tmp_l1.jpg')
  assert.equal(out[0].preview_url, URL_A)
})
