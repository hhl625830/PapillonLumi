/**
 * ios-read-path.test.js — iOS 真机读图链路 + EXIF_INVALID 细分诊断回归
 *
 * 两个问题各锁一组：
 *
 * 1. 上一轮 e44b88b 的 localizePath 用 `/^https?:\/\/(tmp|usr)\//` 判断，
 *    这是**模拟器口径**。真机 chooseMedia 返回 `wxfile://tmp_xxx`（本仓库
 *    exif.js 亦记录 iOS canvas 导出是 `wxfile://tmp/`），正则完全不匹配，
 *    本地化根本没发生，canvas.createImage 仍拿到打不开的路径 → EXIF_INVALID
 *    「照片信息损坏」。这里改为「已在用户目录才跳过，其余一律尝试复制」。
 *
 * 2. EXIF_INVALID 的多个抛点在界面上原本同一句话，真机失败后无法区分。
 *    现在每个抛点带稳定 err.stage，upload.js 翻成列表可见短文案，并且
 *    transcode 的 fail() 统一打 error 级日志。这里逐个锁定 stage 与文案。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

const USER_DATA = 'wxfile://usr'
const CANONICAL = 'file:///var/mobile/Media/DCIM/canonical.jpg'
/** 最小合法 JPEG：SOI + EOI */
const JPEG = Uint8Array.from([0xff, 0xd8, 0xff, 0xd9]).buffer

let uid = 0
let calls
let fsStore
let infoResult
let infoFail
let decodeFail
let decodeFailFor
let copyFail
let statFailFor
let emptyImage
let logs

function resetEnv() {
  uid += 1
  calls = { getImageInfo: [], copyFile: [], unlink: [], createImage: [] }
  fsStore = new Map()
  fsStore.set(CANONICAL, JPEG)
  infoResult = { width: 4032, height: 3024, orientation: 'up', type: 'jpeg', path: CANONICAL }
  infoFail = null
  decodeFail = false
  decodeFailFor = null
  copyFail = false
  statFailFor = null
  emptyImage = false
  logs = []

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
      // 真机 canvas 导出也是 wxfile://tmp/ 形态（exif.js 有实证）
      const p = 'wxfile://tmp/export_' + uid + '_' + fsStore.size + '.jpg'
      fsStore.set(p, JPEG)
      opts.success({ tempFilePath: p })
    },
    getFileSystemManager: () => ({
      copyFile(o) {
        calls.copyFile.push([o.srcPath, o.destPath])
        if (copyFail) return o.fail({ errMsg: 'copyFile:fail permission denied' })
        fsStore.set(o.destPath, fsStore.get(o.srcPath) || JPEG)
        if (o.success) o.success({})
      },
      unlink(o) {
        calls.unlink.push(o.filePath)
        if (o.success) o.success({})
      },
      stat(o) {
        if (statFailFor && statFailFor.test(o.path)) {
          return o.fail && o.fail({ errMsg: 'stat:fail no such file' })
        }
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

/** 静音 console，同时把 error / warn 留下来验证「打点覆盖」 */
async function capture(fn) {
  const orig = { log: console.log, info: console.info, warn: console.warn, error: console.error }
  logs = []
  console.log = () => {}
  console.info = () => {}
  console.warn = (...a) => logs.push('WARN ' + a.map(String).join(' '))
  console.error = (...a) => logs.push('ERROR ' + a.map(String).join(' '))
  try {
    return await fn()
  } finally {
    Object.assign(console, orig)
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
        width: emptyImage ? 0 : 100,
        height: emptyImage ? 0 : 80,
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
            const blocked = decodeFail || (decodeFailFor && decodeFailFor.test(v))
            if (blocked) {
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
  return require('../utils/transcode')
}

function fileOf(path) {
  return { path: path || 'wxfile://tmp_ABCDEF.jpg', size: 1024, name: 'IMG_0001.JPG' }
}

/* ============================================================
 * 第一部分：iOS 读图路径本地化
 * ============================================================ */

test('L1 wxfile://tmp_xxx（真机 chooseMedia 形态）被复制进用户目录', async () => {
  resetEnv()
  const { localizePath } = loadTranscode()
  const src = 'wxfile://tmp_ABCDEF.jpg'

  const out = await capture(() => localizePath(src))

  assert.equal(calls.copyFile.length, 1)
  assert.equal(calls.copyFile[0][0], src)
  assert.match(out, /^wxfile:\/\/usr\/tc_/, '目标必须是用户目录，createImage 才稳定支持: ' + out)
  assert.match(out, /\.jpg$/, '扩展名要从 tmp_xxx.jpg 里取出来')
})

test('L2 wxfile/http/https/file/裸绝对路径全部纳入本地化', async () => {
  resetEnv()
  const { localizePath } = loadTranscode()
  const sources = [
    'wxfile://tmp_12345.jpg',
    'wxfile://tmp/abc.jpg',
    'http://tmp/abc.jpg',
    'https://tmp/abc.jpg',
    'http://usr/abc.jpg',
    'https://usr/abc.jpg',
    'file:///var/mobile/Media/DCIM/IMG.JPG',
    '/var/mobile/Media/DCIM/IMG.JPG'
  ]

  for (const src of sources) {
    const out = await capture(() => localizePath(src))
    assert.notEqual(out, src, src + ' 不能被原样返回')
    assert.ok(out.indexOf(USER_DATA + '/') === 0, src + ' 应落在用户目录，实际 ' + out)
  }
  assert.equal(calls.copyFile.length, sources.length)
})

test('L3 已在用户目录的路径不重复复制，避免每次重试都吃配额', async () => {
  resetEnv()
  const { localizePath } = loadTranscode()
  const src = USER_DATA + '/already.jpg'

  const out = await capture(() => localizePath(src))

  assert.equal(out, src)
  assert.equal(calls.copyFile.length, 0)
})

test('L4 copyFile 失败退回原路径，本地化增强不阻断上传', async () => {
  resetEnv()
  copyFail = true
  const { localizePath } = loadTranscode()
  const src = 'wxfile://tmp_FAIL.jpg'

  const out = await capture(() => localizePath(src))

  assert.equal(out, src, '必须退回原路径让后续 API 再试一次')
  assert.ok(logs.some((l) => l.indexOf('退回原路径') >= 0), '退回要有告警留痕')
})

test('L5 完整转码：真机 wxfile 原图先本地化，createImage 收到用户目录副本', async () => {
  resetEnv()
  const { transcode } = loadTranscode()

  const res = await capture(() => transcode(fileOf(), makeCanvas()))

  assert.ok(res, '转码必须成功')
  assert.match(calls.copyFile[0][0], /^wxfile:\/\/tmp_/)
  assert.match(calls.createImage[0], /^wxfile:\/\/usr\/tc_/, '第一候选必须是本地化副本')
  assert.match(res.perceptualHash, /^[0-9a-f]{16}$/)
  assert.ok(res.layers.L0.bytes > 0)
})

test('L6 用户目录副本解码失败时退回原路径，仍能完成转码', async () => {
  resetEnv()
  decodeFailFor = /^wxfile:\/\/usr\/tc_/
  const { transcode } = loadTranscode()

  const res = await capture(() => transcode(fileOf(), makeCanvas()))

  assert.ok(res, '某个候选路径解码失败不能等价于照片损坏')
  assert.ok(calls.createImage.some((s) => s === 'wxfile://tmp_ABCDEF.jpg'), '必须回退到原路径')
})

test('L7 getImageInfo 在副本上失败时退回原路径重试', async () => {
  resetEnv()
  // 第一次（副本）失败，原路径成功
  let n = 0
  global.wx.getImageInfo = (opts) => {
    calls.getImageInfo.push(opts.src)
    n += 1
    if (n === 1) return opts.fail({ errMsg: 'getImageInfo:fail local copy' })
    return opts.success(Object.assign({}, infoResult))
  }
  const { transcode } = loadTranscode()

  const res = await capture(() => transcode(fileOf(), makeCanvas()))

  assert.ok(res)
  assert.equal(calls.getImageInfo.length, 2)
  assert.equal(calls.getImageInfo[1], 'wxfile://tmp_ABCDEF.jpg')
})

/* ============================================================
 * 第二部分：6 个 EXIF_INVALID 抛点的 stage 与 console 打点
 * ============================================================ */

test('S1 每个 EXIF_INVALID 抛点都带稳定 stage，且都有 error 级日志', async () => {
  const cases = [
    {
      stage: 'NO_PATH',
      setup: () => {},
      file: () => ({ path: '', size: 1024, name: 'x.jpg' }),
      canvas: true
    },
    {
      stage: 'NO_CANVAS',
      setup: () => {},
      file: () => fileOf(),
      canvas: false
    },
    {
      stage: 'INFO_FAIL',
      setup: () => { infoFail = { errMsg: 'getImageInfo:fail' } },
      file: () => fileOf(),
      canvas: true
    },
    {
      stage: 'ZERO_SIZE',
      setup: () => { infoResult.width = 0; infoResult.height = 0 },
      file: () => fileOf(),
      canvas: true
    },
    {
      stage: 'DECODE_FAIL',
      setup: () => { decodeFail = true },
      file: () => fileOf(),
      canvas: true
    },
    {
      stage: 'L0_EMPTY',
      setup: () => { statFailFor = /export_/ },
      file: () => fileOf(),
      canvas: true
    },
    // passCompose 里还有一个同样报 EXIF_INVALID 的空图保护，一并纳入诊断
    {
      stage: 'LAYER_EMPTY',
      setup: () => { emptyImage = true },
      file: () => fileOf(),
      canvas: true
    }
  ]

  const seen = new Set()
  for (const c of cases) {
    resetEnv()
    c.setup()
    const { transcode } = loadTranscode()
    let caught = null
    await capture(async () => {
      try {
        await transcode(c.file(), c.canvas ? makeCanvas() : null)
      } catch (e) {
        caught = e
      }
    })

    assert.ok(caught, c.stage + ' 必须抛错')
    assert.equal(caught.code, 'EXIF_INVALID', c.stage + ' 的契约码不能变')
    assert.equal(caught.stage, c.stage, c.stage + ' 的 stage 必须稳定')
    assert.ok(
      logs.some((l) => l.indexOf('[transcode] stage ' + c.stage) >= 0),
      c.stage + ' 必须有 console.error 打点'
    )
    seen.add(c.stage)
  }
  assert.equal(seen.size, cases.length, '每个抛点的 stage 必须互不相同')
})

/* ============================================================
 * 第三部分：upload.js 把 stage 翻成列表可见文案
 * ============================================================ */

resetEnv()
global.getApp = () => null
let uploadPage = null
global.Page = (obj) => {
  uploadPage = obj
}
require('../pages/upload/upload')

function pageWithStage(stage) {
  const p = Object.assign({}, uploadPage, {
    data: Object.assign({}, uploadPage.data, {
      items: [{ id: 'local_1', status: 'transcoding', path: 'wxfile://tmp_x.jpg', name: 'x.jpg', size: 1024 }]
    })
  })
  p.setData = function (patch, cb) {
    Object.assign(this.data, patch)
    if (typeof cb === 'function') cb()
  }
  p.getCanvasNode = () =>
    Promise.reject(Object.assign(new Error('stage ' + stage), { code: 'EXIF_INVALID', stage }))
  return p
}

test('U1 各 stage 映射出互不相同的列表可见文案，且服务端契约码仍是 EXIF_INVALID', async () => {
  const { EXIF_STAGE, EXIF_STAGE_TEXT, UPLOAD_ERROR_TEXT } = require('../utils/constants')
  const stages = Object.keys(EXIF_STAGE)
  const texts = new Set()

  for (const stage of stages) {
    resetEnv()
    const p = pageWithStage(stage)
    let done = null
    const finished = new Promise((resolve) => { done = resolve })
    p.patchItem = function (id, patch) {
      uploadPage.patchItem.call(this, id, patch)
      if (patch.status === 'failed') done()
    }

    await capture(() => {
      p.runTranscode()
      return finished
    })

    const item = p.data.items[0]
    assert.equal(item.status, 'failed')
    assert.equal(item.errorCode, 'EXIF_INVALID', '不能新增服务端错误码')
    assert.equal(item.errorStage, stage)
    assert.equal(item.errorText, EXIF_STAGE_TEXT[stage], stage + ' 的可见文案必须命中细分表')
    assert.notEqual(item.errorText, UPLOAD_ERROR_TEXT.EXIF_INVALID, '不能再显示无差别旧文案')
    assert.ok(
      logs.some((l) => l.indexOf('[upload] 转码失败') >= 0 && l.indexOf(stage) >= 0),
      stage + ' 在 upload 层也要有日志兜底'
    )
    texts.add(item.errorText)
  }
  assert.equal(texts.size, stages.length, '用户看列表就必须能分辨抛点')
})

test('U2 无 stage 的 EXIF_INVALID 仍退回主文案，不出现空白', async () => {
  resetEnv()
  const { UPLOAD_ERROR_TEXT } = require('../utils/constants')
  const p = pageWithStage('')
  let done = null
  const finished = new Promise((resolve) => { done = resolve })
  p.patchItem = function (id, patch) {
    uploadPage.patchItem.call(this, id, patch)
    if (patch.status === 'failed') done()
  }

  await capture(() => {
    p.runTranscode()
    return finished
  })

  assert.equal(p.data.items[0].errorText, UPLOAD_ERROR_TEXT.EXIF_INVALID)
})

test('U3 主链路仍正常：成功项不带失败文案，可继续上传', async () => {
  resetEnv()
  const { transcode } = loadTranscode()

  const res = await capture(() => transcode(fileOf(), makeCanvas()))

  assert.ok(res)
  assert.ok(res.layers.L0 && res.layers.L1 && res.layers.L2)
  assert.ok(res.contentSha256)
  assert.equal(res.exifFree, true)
  assert.equal(res.orientation, 'up')
})
