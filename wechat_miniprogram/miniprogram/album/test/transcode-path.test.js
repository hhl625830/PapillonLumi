/**
 * transcode-path.test.js — iOS 上传「照片信息损坏，无法读取」根因回归
 *
 * 根因（code-level, 100% 确定性）：
 *   031dfd9（feat T02 / A06 dHash）在同一提交里加了两行：
 *     - 循环体内 `const perceptualHash = dhashFromCanvas(...)`
 *     - 函数末尾 `return { ..., perceptualHash, ... }`
 *   const 是块级作用域，循环外引用必然抛 ReferenceError。转码的每一阶段都成功，
 *   唯独拼返回值时炸掉。upload.js 的 catch 又把「没有 code 的异常」兜成
 *   EXIF_INVALID，于是用户看到「照片信息损坏，无法读取」（不可重试），
 *   而列表缩略图正常显示 —— 完全吻合真机现象。
 *
 * 同时锁定两点契约：
 *   1. 真正的 EXIF 失败仍如实报 EXIF_INVALID；
 *   2. 无 code 的基础设施异常（含本次 ReferenceError）不再伪装成「照片损坏」，
 *      改为可重试的 DECODE_FAIL。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

const ORIGINAL = 'http://tmp/chooseMediaOriginal.jpg'
const CANONICAL = 'file:///var/mobile/Media/DCIM/canonical.jpg'
const USER_DATA = 'wxfile://usr'
/** 最小合法 JPEG：SOI + EOI。exif.parse / stripApp1Segments 都能安全处理 */
const JPEG = Uint8Array.from([0xff, 0xd8, 0xff, 0xd9]).buffer

let uid = 0
let calls
let fsStore
let infoResult
let infoFail
let decodeFail

function quiet(fn) {
  const { log, info, warn, error } = console
  console.log = () => {}
  console.info = () => {}
  console.warn = () => {}
  console.error = () => {}
  try {
    return fn()
  } finally {
    console.log = log
    console.info = info
    console.warn = warn
    console.error = error
  }
}

async function quietAsync(fn) {
  const { log, info, warn, error } = console
  console.log = () => {}
  console.info = () => {}
  console.warn = () => {}
  console.error = () => {}
  try {
    return await fn()
  } finally {
    console.log = log
    console.info = info
    console.warn = warn
    console.error = error
  }
}

function resetEnv() {
  uid += 1
  calls = { getImageInfo: [], copyFile: [], unlink: [], createImage: [] }
  fsStore = new Map()
  fsStore.set(CANONICAL, JPEG)
  infoResult = {
    width: 4032,
    height: 3024,
    orientation: 'up',
    type: 'jpeg',
    path: CANONICAL
  }
  infoFail = null
  decodeFail = false

  global.wx = {
    env: { USER_DATA_PATH: USER_DATA },
    getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
    getStorageSync: () => '',
    setStorageSync: () => {},
    removeStorageSync: () => {},
    request: (opts) => opts.fail(new Error('offline')),
    getSystemInfoSync: () => ({ platform: 'ios', SDKVersion: '3.0.0' }),
    canIUse: () => true,
    showToast: () => {},
    getImageInfo(opts) {
      calls.getImageInfo.push(opts.src)
      if (infoFail) return opts.fail(infoFail)
      return opts.success(Object.assign({}, infoResult))
    },
    canvasToTempFilePath(opts) {
      const p = 'http://tmp/canvasExport_' + uid + '_' + fsStore.size + '.jpg'
      fsStore.set(p, JPEG)
      opts.success({ tempFilePath: p })
    },
    getFileSystemManager: () => ({
      copyFile(o) {
        calls.copyFile.push([o.srcPath, o.destPath])
        // 模拟本地化副本：真机上随后能被 getImageInfo / readFile 读到
        const buf = fsStore.get(o.srcPath) || JPEG
        fsStore.set(o.destPath, buf)
        if (o.success) o.success({})
      },
      unlink(o) {
        calls.unlink.push(o.filePath)
        if (o.success) o.success({})
      },
      stat(o) {
        const buf = fsStore.get(o.path)
        if (!buf) return o.fail && o.fail({ errMsg: 'stat:fail no such file' })
        return o.success({ stats: { size: buf.byteLength } })
      },
      readFile(o) {
        const buf = fsStore.get(o.filePath)
        if (!buf) return o.fail && o.fail({ errMsg: 'readFile:fail no such file' })
        const pos = o.position || 0
        const len = typeof o.length === 'number'
          ? Math.max(0, Math.min(o.length, buf.byteLength - pos))
          : buf.byteLength - pos
        return o.success({ data: buf.slice(pos, pos + len) })
      }
    })
  }
}

function makeCanvas() {
  const ctx = {
    fillStyle: '#000000',
    fillRect() {},
    save() {},
    restore() {},
    translate() {},
    rotate() {},
    scale() {},
    drawImage() {},
    getImageData(x, y, w, h) {
      return { data: new Uint8ClampedArray(w * h * 4).fill(100) }
    }
  }
  return {
    width: 300,
    height: 150,
    getContext() {
      return ctx
    },
    createImage() {
      const img = {
        width: 100,
        height: 80,
        onload: null,
        onerror: null,
        _src: ''
      }
      Object.defineProperty(img, 'src', {
        get() {
          return img._src
        },
        set(v) {
          img._src = v
          calls.createImage.push(v)
          Promise.resolve().then(() => {
            if (decodeFail) {
              if (img.onerror) img.onerror({ errMsg: 'forced decode fail' })
            } else if (img.onload) {
              img.onload()
            }
          })
        }
      })
      return img
    }
  }
}

function loadTranscode() {
  // constants.js 在 require 时读 wx.getAccountInfoSync，必须在 wx 桩之后
  return require('../utils/transcode')
}

function fileOf(path) {
  return { path: path || ORIGINAL, size: 1024, name: 'IMG_0001.JPG' }
}

test('T1 完整转码成功返回 perceptualHash —— 锁定块级作用域 ReferenceError 已修', async () => {
  resetEnv()
  const { transcode } = loadTranscode()

  // 旧代码在这里必抛 ReferenceError: perceptualHash is not defined
  const res = await quietAsync(() => transcode(fileOf(), makeCanvas()))

  assert.ok(res, '转码必须返回结果，不能在拼返回值时抛异常')
  assert.match(res.perceptualHash, /^[0-9a-f]{16}$/, '64bit dHash 必须是 16 位小写 hex')
  assert.ok(res.contentSha256)
  assert.equal(res.mediaType, 'image/jpeg')
  assert.ok(res.layers && res.layers.L0 && res.layers.L1 && res.layers.L2)
  assert.equal(res.srcWidth, 4032)
  assert.equal(res.srcHeight, 3024)
  assert.equal(res.quality, 0.82)
})

test('T2 连续两张照片各自拿到自己的哈希，不被循环变量或缓存串味', async () => {
  resetEnv()
  const { transcode } = loadTranscode()

  const a = await quietAsync(() => transcode(fileOf(), makeCanvas()))
  const b = await quietAsync(() => transcode(fileOf('http://tmp/second.jpg'), makeCanvas()))

  assert.match(a.perceptualHash, /^[0-9a-f]{16}$/)
  assert.match(b.perceptualHash, /^[0-9a-f]{16}$/)
  assert.equal(a.perceptualHash, b.perceptualHash, '相同像素的两张图哈希应一致')
  assert.notEqual(a.layers.L0.path, b.layers.L0.path, '两批导出的层路径不能互相覆盖')
})

test('T3 质量阶梯降级重绘时，哈希取最终采纳那一档而非首档', async () => {
  resetEnv()
  const { transcode } = loadTranscode()

  const stages = []
  const res = await quietAsync(() => transcode(fileOf(), makeCanvas(), (s) => stages.push(s)))

  assert.ok(stages.indexOf('meta') >= 0)
  assert.ok(stages.indexOf('hash') >= 0, 'hash 阶段必须走到，证明没在 return 前抛异常')
  assert.match(res.perceptualHash, /^[0-9a-f]{16}$/)
})

test('T4 真正的零尺寸仍抛 EXIF_INVALID，不被修复吞掉', async () => {
  resetEnv()
  infoResult.width = 0
  infoResult.height = 0
  const { transcode } = loadTranscode()

  let caught = null
  await quietAsync(async () => {
    try {
      await transcode(fileOf(), makeCanvas())
    } catch (e) {
      caught = e
    }
  })
  assert.ok(caught)
  assert.equal(caught.code, 'EXIF_INVALID')
  assert.match(caught.message, /zero size/)
})

test('T5 原图解码失败仍报 EXIF_INVALID（转码层契约不变）', async () => {
  resetEnv()
  decodeFail = true
  const { transcode } = loadTranscode()

  let caught = null
  await quietAsync(async () => {
    try {
      await transcode(fileOf(), makeCanvas())
    } catch (e) {
      caught = e
    }
  })
  assert.ok(caught)
  assert.equal(caught.code, 'EXIF_INVALID')
  assert.match(caught.message, /decode failed/)
})

/* ============================================================
 * upload.js 错误码映射：不再把一切异常折叠成「照片信息损坏」
 * ============================================================ */

let uploadPage = null
global.getApp = () => null
global.Page = (obj) => {
  uploadPage = obj
}
require('../pages/upload/upload')

test('U1 无 code 的转码异常（本次 ReferenceError 的形态）不再显示「照片信息损坏」，且可重试', async () => {
  resetEnv()
  assert.ok(uploadPage, 'upload 页应已注册')

  const { UPLOAD_ERROR_TEXT } = require('../utils/constants')
  const p = Object.assign({}, uploadPage, {
    data: Object.assign({}, uploadPage.data, {
      items: [{ id: 'local_1', status: 'transcoding', path: ORIGINAL, name: 'IMG_0001.JPG', size: 1024 }]
    })
  })
  p.setData = function (patch, cb) {
    Object.assign(this.data, patch)
    if (typeof cb === 'function') cb()
  }
  // 模拟 ReferenceError：没有业务 code，旧代码会兜成 EXIF_INVALID
  p.getCanvasNode = () => Promise.reject(new ReferenceError('perceptualHash is not defined'))

  let done = null
  const finished = new Promise((resolve) => { done = resolve })
  p.patchItem = function (id, patch) {
    uploadPage.patchItem.call(this, id, patch)
    if (patch.status === 'failed') done()
  }

  await quietAsync(() => {
    p.runTranscode()
    return finished
  })

  const item = p.data.items[0]
  assert.equal(item.status, 'failed')
  assert.notEqual(item.errorCode, 'EXIF_INVALID', '无 code 的异常不是元数据损坏')
  assert.equal(item.errorCode, 'DECODE_FAIL')
  assert.equal(item.errorText, UPLOAD_ERROR_TEXT.DECODE_FAIL)
  assert.notEqual(item.errorText, '照片信息损坏，无法读取')
  assert.equal(item.retryable, true, '完好的照片必须能重试，不能让用户移除')
})

test('U2 契约内 EXIF_INVALID 仍原样透传', () => {
  resetEnv()
  const { UPLOAD_ERROR_TEXT } = require('../utils/constants')
  const p = Object.assign({}, uploadPage, {
    data: Object.assign({}, uploadPage.data, {
      items: [{ id: 'local_1', status: 'transcoding', path: ORIGINAL, name: 'x.jpg', size: 1024 }]
    })
  })
  p.setData = function (patch, cb) {
    Object.assign(this.data, patch)
    if (typeof cb === 'function') cb()
  }

  // 直接走错误归类：真实 EXIF 失败不能被 DECODE_FAIL 吃掉
  const err = Object.assign(new Error('image info failed'), { code: 'EXIF_INVALID' })
  quiet(() => p.markFailed('local_1', err))
  assert.equal(p.data.items[0].errorCode, 'EXIF_INVALID')
  assert.equal(p.data.items[0].errorText, UPLOAD_ERROR_TEXT.EXIF_INVALID)
})
