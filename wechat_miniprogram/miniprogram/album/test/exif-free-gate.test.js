/**
 * exif-free-gate.test.js — V1.8 T09 · GPS 残留闸门
 *
 * 锁住两件事：
 *   1. `stripVerdict` 的三行判定表（clean / metadata_residual / gps_residual）；
 *   2. `gps_residual` 的照片**一次 uploadAsset 都不会被调用** —— 这是本任务的核心，
 *      所以断言的是调用计数，不是「界面上看起来失败了」。一条失败文案骗得过眼睛，
 *      骗不过计数器。
 *
 * 打桩方式沿用 place-ticket-barrier.test.js:8-26：只造一个 `global.wx`，不碰真网络、
 * 不碰真 storage、不碰真 canvas。transcode 与 uploader 用 require.cache 替换，
 * 页面拿到的就是打桩版本 —— 这样才能构造出「转码产物仍含 GPS」这种正常路径下
 * 不可能出现、却必须被拦住的输入。
 *
 * 跑法（**必须单文件**，Node 22 下 `node --test test/` 会 MODULE_NOT_FOUND）：
 *   node --test test/exif-free-gate.test.js
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

/* ---------------------------------------------------------------- wx 桩 */

const storage = {}

global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  getStorageSync: (key) => (Object.prototype.hasOwnProperty.call(storage, key) ? storage[key] : ''),
  setStorageSync: (key, value) => {
    storage[key] = value
  },
  removeStorageSync: (key) => {
    delete storage[key]
  },
  /* 真网络一律不发：任何走到 wx.request 的用例都应该在这里静默失败并被断言抓到 */
  request: () => {},
  showToast: () => {}
}
global.getApp = () => null

/* ------------------------------------------------- transcode / uploader 打桩 */

let transcodeResult = null
/* 逐张给不同结论时用这个队列；队列空了就退回 transcodeResult（见「同批其余照片」用例） */
const transcodeQueue = []
const transcodeCalls = []
const uploadCalls = []

const transcodePath = require.resolve('../utils/transcode')
const uploaderPath = require.resolve('../utils/uploader')

/*
 * 先加载**真** transcode 模块拿到纯函数 stripVerdictOf（判定表要按真代码锁），
 * 再把它的 exports 换成「transcode 可控、纯函数仍是真身」的混合体。
 */
const realTranscode = require(transcodePath)
require.cache[transcodePath].exports = {
  transcode: (file) => {
    transcodeCalls.push(file && file.path)
    const queued = transcodeQueue.length ? transcodeQueue.shift() : ''
    return Promise.resolve(queued ? transcodeFixture(queued) : transcodeResult)
  },
  stripVerdictOf: realTranscode.stripVerdictOf,
  localizePath: realTranscode.localizePath
}

/* uploader 整体替换：uploadAsset 只计数，不发任何请求 */
require.cache[uploaderPath] = {
  id: uploaderPath,
  filename: uploaderPath,
  loaded: true,
  children: [],
  paths: [],
  exports: {
    uploadAsset: (ctx) => {
      uploadCalls.push((ctx && ctx.item && ctx.item.id) || '')
      return Promise.resolve({
        assetId: 'asset_' + uploadCalls.length,
        indexStatus: 'ready',
        deduped: false
      })
    },
    runPool: (list, limit, fn) => Promise.all((list || []).map((item) => fn(item))),
    makeKeys: () => ({ L0: 'key_l0', L1: 'key_l1', L2: 'key_l2' }),
    abort: () => {},
    ticketBody: () => ({}),
    putLayer: () => Promise.resolve(),
    CONTAINER_PUT_TIMEOUT_MS: 1000
  }
}

/* ---------------------------------------------------------------- 页面加载 */

let page = null
global.Page = (definition) => {
  page = definition
}
require('../pages/upload/upload')

const { UPLOAD_ERROR_TEXT, UPLOAD_ERROR_RETRYABLE } = require('../utils/constants')

/* ---------------------------------------------------------------- 夹具 */

/** 等 Promise 链跑完（runTranscode 不返回 promise，只能让事件循环走几轮） */
function settle() {
  return new Promise((resolve) => setTimeout(resolve, 20))
}

function makeItem(id) {
  return {
    id: id,
    resumeKey: 'rk_' + id,
    name: 'photo.jpg',
    path: '/tmp/' + id + '.jpg',
    size: 2048,
    sizeText: '2.0KB',
    /* 选完图先入 transcoding —— runTranscode 只认这个态 */
    status: 'transcoding',
    errorCode: '',
    errorStage: '',
    errorText: '',
    retryable: true,
    progress: 0,
    layers: null,
    derivedText: '',
    contentSha256: '',
    capturedAt: '',
    placeName: '',
    placeCity: '',
    placeDistrict: '',
    placeSource: '',
    metaText: ''
  }
}

/** 造一份 transcode 产物；layers 里放真 ArrayBuffer，确保「buffer 不该被登记」也能被断言 */
function transcodeFixture(stripVerdict) {
  return {
    layers: {
      L0: { path: '/tmp/L0.jpg', width: 100, height: 80, bytes: 10, buffer: new ArrayBuffer(8) },
      L1: { path: '/tmp/L1.jpg', width: 80, height: 48, bytes: 10, buffer: new ArrayBuffer(8) },
      L2: { path: '/tmp/L2.jpg', width: 32, height: 19, bytes: 10, buffer: new ArrayBuffer(8) }
    },
    contentSha256: 'a'.repeat(64),
    mediaType: 'image/jpeg',
    perceptualHash: '0123456789abcdef',
    capturedAt: '',
    /* 逆地理输入：闸门用例里不该被用到，给 null 最省事也最能暴露「提前 return 没生效」 */
    gps: null,
    sourceHadGps: stripVerdict === 'gps_residual',
    sourceHadExif: stripVerdict !== 'clean',
    exifFree: stripVerdict === 'clean',
    stripVerdict: stripVerdict,
    quality: 0.82,
    totalBytes: 30,
    srcWidth: 100,
    srcHeight: 80,
    orientation: 1,
    autoOriented: false
  }
}

function makeInstance(items) {
  const instance = Object.create(page)
  instance.data = Object.assign({}, page.data, {
    items: items || [],
    /* 深拷一层：setData 的 'metaPrompt.xxx' 分支会就地改对象，共享引用会串用例 */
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
  instance._layerBuffers = {}
  instance._uploading = false
  instance._tcRunning = false
  /* canvas 节点由页面 onReady 取；这里直接给一个哑对象，转码已被打桩用不到它 */
  instance.getCanvasNode = () => Promise.resolve({})
  return instance
}

function resetCounters() {
  transcodeCalls.length = 0
  uploadCalls.length = 0
  transcodeQueue.length = 0
  Object.keys(storage).forEach((key) => delete storage[key])
}

/* ---------------------------------------------------------------- 用例 */

test('stripVerdict 三行判定表：hasGps 优先，绝不被 hasExif 分支吞掉', () => {
  const { stripVerdictOf } = realTranscode
  assert.equal(stripVerdictOf(false, false), 'clean')
  assert.equal(stripVerdictOf(true, false), 'metadata_residual')
  assert.equal(stripVerdictOf(false, true), 'gps_residual')
  /* 两者都有：必须落到最严重的那一档 */
  assert.equal(stripVerdictOf(true, true), 'gps_residual')
})

test('gps_residual：该张落 PRIVACY_STRIP_FAILED，且 uploadAsset 调用次数为 0', async () => {
  resetCounters()
  transcodeResult = transcodeFixture('gps_residual')

  const instance = makeInstance([makeItem('local_1')])
  instance.runTranscode()
  await settle()

  assert.equal(transcodeCalls.length, 1, '转码本身必须跑过（闸门在转码之后）')
  assert.equal(uploadCalls.length, 0, 'GPS 残留的照片一次 PUT 都不能发')

  const item = instance.data.items[0]
  assert.equal(item.status, 'failed')
  assert.equal(item.errorCode, 'PRIVACY_STRIP_FAILED')
  assert.equal(item.retryable, false)
  assert.equal(item.errorText, '这张照片的定位信息没能清除，已跳过')
  /* 没进 pending，所以连票都不会申请；产物字节也不该留在内存里 */
  assert.equal(item.layers, null)
  assert.equal(instance._layerBuffers['local_1'], undefined)

  /* 兜底：就算有别的路径调 startUpload，也挑不到它（它不在 pending 里） */
  instance.startUpload()
  await settle()
  assert.equal(uploadCalls.length, 0, 'startUpload 也不能把被拦下的照片传出去')

  /* 再兜一层：不可重试 ⇒ retryAll 不能把它放回队列绕过闸门 */
  instance.retryAll()
  await settle()
  assert.equal(uploadCalls.length, 0, 'retryAll 不得绕过 GPS 闸门')
  assert.equal(instance.data.items[0].status, 'failed')
})

test('metadata_residual：只留痕，正常进入上传（不误伤 iOS）', async () => {
  resetCounters()
  transcodeResult = transcodeFixture('metadata_residual')

  const instance = makeInstance([makeItem('local_2')])
  instance.runTranscode()
  await settle()

  const afterTranscode = instance.data.items[0]
  assert.equal(afterTranscode.status, 'pending', '非 GPS 的 APP1 残留必须照常进入待上传')
  assert.equal(afterTranscode.errorCode, '')
  assert.equal(uploadCalls.length, 0, '转码完成不等于已经上传，此时还没起上传')

  instance.startUpload()
  await settle()

  assert.ok(uploadCalls.length >= 1, 'metadata_residual 必须真的发起上传')
  assert.equal(instance.data.items[0].status, 'done')
  assert.equal(instance.data.items[0].assetId, 'asset_1')
})

test('clean：正常上传', async () => {
  resetCounters()
  transcodeResult = transcodeFixture('clean')

  const instance = makeInstance([makeItem('local_3')])
  instance.runTranscode()
  await settle()

  assert.equal(instance.data.items[0].status, 'pending')
  assert.equal(instance.data.items[0].exifFree, true)

  instance.startUpload()
  await settle()

  assert.ok(uploadCalls.length >= 1, 'clean 的产物必须正常上传')
  assert.deepEqual(uploadCalls, ['local_3'])
  assert.equal(instance.data.items[0].status, 'done')
})

test('一张被闸门拦下不影响同批其余照片继续上传', async () => {
  resetCounters()
  /*
   * 队列是串行的：runTranscode 处理完一张会自己调自己取下一张。
   * 闸门里那个 `return` 必须只是「这张到此为止」，不能把整条队列断掉 ——
   * 否则一张 GPS 残留的照片会让同批剩下的照片全部卡在「准备照片」。
   * 这里让第一张被拦、第二张干净，然后断言第二张真的传上去了。
   */
  transcodeQueue.push('gps_residual', 'clean')
  const instance = makeInstance([makeItem('local_bad'), makeItem('local_good')])

  instance.runTranscode()
  /* 两张串行，需要比单张多等一轮 */
  await settle()
  await settle()

  const [bad, good] = instance.data.items
  assert.equal(bad.status, 'failed')
  assert.equal(bad.errorCode, 'PRIVACY_STRIP_FAILED')
  assert.equal(good.status, 'pending', '被拦的那张不能把队列卡住')

  instance.startUpload()
  await settle()

  assert.deepEqual(uploadCalls, ['local_good'], '只允许干净的那张发出 PUT')
  assert.equal(instance.data.items[1].status, 'done')
})

test('错误码文案与可重试标记逐字锁定', () => {
  assert.equal(UPLOAD_ERROR_TEXT.PRIVACY_STRIP_FAILED, '这张照片的定位信息没能清除，已跳过')
  assert.equal(UPLOAD_ERROR_RETRYABLE.PRIVACY_STRIP_FAILED, false)
  /* 既有语义一个都不许被这次改动带跑 */
  assert.equal(UPLOAD_ERROR_TEXT.DECODE_FAIL, '照片处理失败，请重新选择')
  assert.equal(UPLOAD_ERROR_RETRYABLE.DECODE_FAIL, true)
})
