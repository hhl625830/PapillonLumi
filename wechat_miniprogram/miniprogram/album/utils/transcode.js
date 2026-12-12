/**
 * transcode.js — 三层转码流水线（开发文档 §6.2）
 *
 * 流水线：
 *   读方向 → 方向归一（只归一一次）→ L0(长边 ≤1024，保比例)
 *   → 从 L0 生成 L1(800×480) / L2(320×192)，默认完整适配，显式模式才裁切
 *   → 重编码即剥离 GPS / 设备标识 / 拍摄参数
 *   → 对归一后 L0 算 content_sha256
 *
 * 为什么 L1/L2 从 L0 派生而不是从原图二次绘制：
 *   1. 方向只归一一次，避免两次独立变换产生细微差异
 *   2. L0 已经是干净的 JPEG，裁切路径不需要再处理旋转
 *
 * 剥离 METADATA 分两步（缺一不可）：
 *   1. canvas 重编码掉原图的 GPS / 设备标识 / 拍摄参数；
 *   2. exif.stripApp1() 在字节层删掉编码器自己写回的 APP1 段（iOS 必留，
 *      只含色彩空间/尺寸，无害但会让 exifFree 断言为 false）。
 * 第 2 步必须在算 content_sha256 之前完成，保证哈希与出端字节逐字节一致。
 *
 * 失败码严格限定在契约的 5 类内（开发文档 §6.2），不新造：
 *   HEIC_DECODE_FAIL / EXIF_INVALID / TOO_LARGE / UPLOAD_TIMEOUT / NETWORK
 */
const { LAYERS, LIMITS, JPEG_QUALITY_LADDER, EXIF_STAGE } = require('./constants')
const exif = require('./exif')
const { sha256Hex } = require('./sha256')
const { planComposition, estimateSubjectCanvas, blurSampleSize } = require('./compose')
const { PAD_COLOR_FRAME } = require('./compose.config')
const { dhashFromCanvas } = require('./dhash')

/** EXIF orientation → 旋转弧度 */
const RAD = {
  up: 0,
  'up-mirrored': 0,
  down: Math.PI,
  'down-mirrored': Math.PI,
  right: Math.PI / 2,
  'right-mirrored': Math.PI / 2,
  left: -Math.PI / 2,
  'left-mirrored': -Math.PI / 2
}

/** 需要水平镜像的 4 种（扫描件/前置摄像头偶见，真机覆盖度低） */
const MIRROR = {
  'up-mirrored': 1,
  'down-mirrored': 1,
  'left-mirrored': 1,
  'right-mirrored': 1
}

/** 旋转 90/270 的 4 种：需要交换宽高 */
const QUARTER = {
  right: 1,
  'right-mirrored': 1,
  left: 1,
  'left-mirrored': 1
}

/**
 * 构造带契约码的错误。
 *
 * EXIF_INVALID 的每个抛点都必须带一个稳定的 stage：
 *   - err.stage 由 upload.js 读出来换成列表可见的细分文案；
 *   - 这里统一打 error 级日志，保证真机 Console 也一定能看到失败在哪一步
 *     （上一轮只有 getImageInfo / 原图解码两处有日志，其余抛点是黑洞）。
 *
 * stage 是前端诊断字段，不改变 err.code 的服务端契约。
 */
function fail(code, detail, stage) {
  const err = new Error(detail || code)
  err.code = code
  if (detail) err.detail = detail
  if (stage) err.stage = stage
  // HEIC 分支同一抛点会换成 HEIC_DECODE_FAIL，也要留痕；有 stage 就打，保证零盲区
  if (stage) {
    console.error('[transcode] stage ' + stage + ' code ' + code, detail || '')
  }
  return err
}

function extOf(name) {
  const m = /\.([a-z0-9]+)$/i.exec(name || '')
  return m ? m[1].toLowerCase() : ''
}

function isHeicExt(ext) {
  return ext === 'heic' || ext === 'heif'
}

function getImageInfo(src) {
  return new Promise((resolve, reject) => {
    wx.getImageInfo({
      src,
      success: resolve,
      fail: (err) => reject(err)
    })
  })
}

/**
 * iOS 真机：canvas 2d 的 createImage() 无法直接加载 wx.chooseMedia 返回的临时文件
 * —— 同一个路径 `<image>` 组件能显示、getImageInfo 也常常能读，唯独 createImage
 * 会 onerror，于是转码抛 EXIF_INVALID「照片信息损坏」。缩略图正常就是铁证。
 *
 * 解法：把文件复制进用户目录（USER_DATA_PATH），得到 createImage/getImageInfo/
 * readFile 三者都稳定支持的本地路径。
 *
 * ⚠️ 上一轮只覆盖了 `http://tmp/`、`http://usr/`，这是**模拟器口径**。真机证据：
 * 本仓库 exif.js 记录 iOS canvas 导出路径是 `wxfile://tmp/`；chooseMedia 在 iOS
 * 同样返回 `wxfile://tmp_xxx` 形态。旧正则 `/^https?:\/\/(tmp|usr)\//` 对这些
 * 路径完全不匹配，localizePath 直接原样返回 —— 修了个寂寞，真机必然再炸。
 *
 * 因此这里改为「白名单跳过」而不是「黑名单匹配」：
 *   - 已经在用户目录里的路径（wxfile://usr/... 或 USER_DATA_PATH/...）原样返回；
 *   - 其余形态（wxfile://tmp_xxx、wxfile://tmp/...、http(s)://tmp|usr/...、
 *     file://...、Android 裸绝对路径）一律尝试复制进用户目录。
 * 复制失败（含同步抛）一律退回原路径并告警，绝不让「增强」阻断上传本身。
 */
function localizePath(filePath) {
  if (!filePath || typeof filePath !== 'string') return Promise.resolve(filePath)

  const userRoot = (wx.env && wx.env.USER_DATA_PATH) || 'wxfile://usr'
  if (filePath.indexOf(userRoot) === 0) return Promise.resolve(filePath)

  // 扩展名从最后一段路径取，兼容 wxfile://tmp_xxx.jpg 与 http://tmp/x.jpg
  const clean = filePath.split('?')[0]
  const baseName = clean.split('/').pop() || ''
  const extMatch = /\.([a-zA-Z0-9]+)$/.exec(baseName)
  const ext = extMatch ? extMatch[1].toLowerCase() : 'jpg'
  const dest = userRoot.replace(/\/+$/, '') + '/tc_' + Date.now() + '_' +
    Math.random().toString(36).slice(2, 8) + '.' + ext

  return new Promise((resolve) => {
    const fallback = (err) => {
      console.warn('[transcode] 临时文件本地化失败，退回原路径', filePath, (err && err.errMsg) || (err && err.message) || err)
      resolve(filePath)
    }
    try {
      wx.getFileSystemManager().copyFile({
        srcPath: filePath,
        destPath: dest,
        success: () => resolve(dest),
        fail: fallback
      })
    } catch (e) {
      fallback(e)
    }
  })
}

/**
 * 依次尝试多个候选路径加载图片，返回第一个成功的 image。
 * 本地化副本失败时还能退回 chooseMedia 原路径 / getImageInfo 给出的规范路径，
 * 不再把「某个路径打不开」直接等同于「照片损坏」。
 */
async function loadImageFirst(canvas, candidates) {
  let last = null
  for (let i = 0; i < candidates.length; i++) {
    const src = candidates[i]
    if (!src) continue
    try {
      return await loadImage(canvas, src)
    } catch (e) {
      last = e
    }
  }
  throw last || fail('DECODE_FAIL', 'decode failed')
}

function loadImage(canvas, src) {
  return new Promise((resolve, reject) => {
    const img = canvas.createImage()
    img.onload = () => resolve(img)
    img.onerror = () => reject(fail('DECODE_FAIL', 'decode failed'))
    img.src = src
  })
}

function toTempFile(canvas, w, h, quality) {
  return new Promise((resolve, reject) => {
    wx.canvasToTempFilePath({
      canvas,
      x: 0,
      y: 0,
      width: w,
      height: h,
      destWidth: w,
      destHeight: h,
      fileType: 'jpg',
      quality,
      success: (res) => resolve(res.tempFilePath),
      fail: (err) => reject(fail('EXPORT_FAIL', (err && err.errMsg) || 'export failed'))
    })
  })
}

/**
 * 第 1 档：把原图按方向归一后整幅绘到 w×h，导出 L0。
 * 透明 PNG 必须先铺白底 —— 否则 canvas 转 JPEG 时透明区会变成黑色。
 */
function drawOriented(canvas, img, w, h, orientation, rotate) {
  canvas.width = w
  canvas.height = h
  const ctx = canvas.getContext('2d')

  ctx.fillStyle = '#FFFFFF'
  ctx.fillRect(0, 0, w, h)

  const rad = rotate ? RAD[orientation] || 0 : 0
  const mirror = rotate && MIRROR[orientation]

  if (!rad && !mirror) {
    ctx.drawImage(img, 0, 0, w, h)
    return
  }

  ctx.save()
  ctx.translate(w / 2, h / 2)
  if (rad) ctx.rotate(rad)
  if (mirror) ctx.scale(-1, 1)
  ctx.drawImage(img, -w / 2, -h / 2, w, h)
  ctx.restore()
}

/**
 * A01 构图：L1 走 immerse（前景 contain + 虚化压暗背景，零裁切、无死区）；
 * L2 / 预览走 contain（浅色留边）。fill 模式保留主体启发式但无 UI 入口，
 * 估计失败/置信不足一律回退 contain。L1 / L2 尺寸冻结，设备端零二次缩放。
 */

/*
 * 背景虚化的确定性实现：先把背景画到 1/N 的小画布，再放大回目标尺寸，
 * 双线性插值天然产生模糊。
 *
 * 为什么不用 `ctx.filter = 'blur(Npx)'`：真机 iOS 微信上该赋值**无效且不报错**，
 * 背景只被压暗、条纹和脸的轮廓全部保留，观感变成「同一张照片复制了一份当背景」。
 * 降采样法在所有机型结果一致，不需要能力探测。
 */
let s_blur_canvas = null
let s_blur_ctx = null

function blurCtxFor(w, h) {
  if (s_blur_canvas && s_blur_ctx && s_blur_canvas.width === w && s_blur_canvas.height === h) {
    return s_blur_ctx
  }
  try {
    if (typeof wx === 'undefined' || typeof wx.createOffscreenCanvas !== 'function') return null
    const c = wx.createOffscreenCanvas({ type: '2d', width: w, height: h })
    if (!c || typeof c.getContext !== 'function') return null
    s_blur_canvas = c
    s_blur_ctx = c.getContext('2d')
    return s_blur_ctx || null
  } catch (e) {
    console.warn('[transcode] 离屏画布不可用，背景退回 filter/纯压暗', (e && e.errMsg) || e)
    return null
  }
}

/** 成功返回 true；返 false 时调用方走 filter 或纯压暗兜底。 */
function drawBlurredBackdrop(ctx, img, bg, dw, dh, blurPx) {
  const size = blurSampleSize(dw, dh, blurPx)
  if (size.w >= dw && size.h >= dh) return false // 不虚化，交给单遍绘制
  const octx = blurCtxFor(size.w, size.h)
  if (!octx) return false
  try {
    octx.clearRect(0, 0, size.w, size.h)
    octx.drawImage(img, bg.sx, bg.sy, bg.sw, bg.sh, 0, 0, size.w, size.h)
    ctx.drawImage(s_blur_canvas, 0, 0, size.w, size.h, bg.dx, bg.dy, bg.dw, bg.dh)

    /* 探针：部分版本对「把离屏 canvas 画到页面 canvas」是**静默无效果**（不抛错、
     * 也不落像素），此时整个背景会是透明的，叠上压暗遮罩就成了纯灰板 —— 比留边
     * 更难看且难以察觉。背景铺满整块画布，取画布顶部中间一个像素，alpha 为 0
     * 即判定失败，退回 filter/压暗路径。 */
    try {
      const probe = ctx.getImageData(Math.round(dw / 2), Math.round(dh * 0.02), 1, 1)
      if (!probe || !probe.data || probe.data[3] === 0) {
        console.warn('[transcode] 离屏背景未落像素，退回 filter 路径')
        return false
      }
    } catch (e) {
      // 取不到像素说明平台限制，无法验证但背景已画上，按成功处理
    }
    return true
  } catch (e) {
    console.warn('[transcode] 降采样背景绘制失败，退回 filter', (e && e.errMsg) || e)
    return false
  }
}

async function passCompose(canvas, srcPath, dw, dh, quality, options) {
  const img = await loadImage(canvas, srcPath)
  const iw = img.width
  const ih = img.height
  if (!iw || !ih) throw fail('EXIF_INVALID', 'empty image', EXIF_STAGE.LAYER_EMPTY)

  const opts = options || { mode: 'contain' }
  const subject = opts.mode === 'fill' ? estimateSubjectCanvas(canvas, img) : null
  const plan = planComposition(iw, ih, dw, dh, Object.assign({}, opts, { subject }))

  canvas.width = dw
  canvas.height = dh
  const ctx = canvas.getContext('2d')

  /*
   * 沉浸背景：同一张图 cover 放大 + 虚化 + 压暗，垫在前景下面。
   * 主体像素一个字都不改 —— 只补足画布四周的空白，让竖图/4:3 图在 800×480
   * 上不出现死区。plan.bg 为 null 表示前景已铺满整块画布，无需背景层。
   */
  if (plan.mode === 'immerse' && plan.bg) {
    const b = plan.bg
    if (!drawBlurredBackdrop(ctx, img, b, dw, dh, plan.blurPx)) {
      // 离屏画布不可用（极老基础库）：退回 filter；filter 也无效时只剩压暗，
      // 观感仍是同色氛围底，不阻断上传。
      ctx.save()
      if (plan.blurPx > 0) ctx.filter = 'blur(' + plan.blurPx + 'px)'
      ctx.drawImage(img, b.sx, b.sy, b.sw, b.sh, b.dx, b.dy, b.dw, b.dh)
      ctx.restore()
    }
    // 压暗必须画在模糊之外，否则遮罩自身也被模糊、边缘发虚
    ctx.fillStyle = plan.veil
    ctx.fillRect(0, 0, dw, dh)
  } else {
    ctx.fillStyle = plan.padColor
    ctx.fillRect(0, 0, dw, dh)
  }

  ctx.drawImage(img, plan.sx, plan.sy, plan.sw, plan.sh, plan.dx, plan.dy, plan.dw, plan.dh)

  return toTempFile(canvas, dw, dh, quality)
}

/**
 * 执行一次完整转码。
 *
 * @param {Object} file    { path, size, name }
 * @param {Object} canvas  canvas 2d 节点（由页面通过 selectorQuery 取得）
 * @param {Function} [onStage] 阶段回调，参数为 'meta' | 'L0' | 'L1' | 'L2' | 'hash'
 * @param {Object} [options] A01 构图：{ mode: 'contain'|'fill'|'manual', manualCrop:{x,y,w,h} }
 * @returns {Promise<Object>} 见文件末尾 return 结构
 */
async function transcode(file, canvas, onStage, options) {
  const stage = typeof onStage === 'function' ? onStage : () => {}
  if (!file || !file.path) throw fail('EXIF_INVALID', 'missing file path', EXIF_STAGE.NO_PATH)
  if (!canvas) throw fail('EXIF_INVALID', 'canvas not ready', EXIF_STAGE.NO_CANVAS)

  if (file.size > LIMITS.ORIGIN_MAX_BYTES) throw fail('TOO_LARGE')

  const ext = extOf(file.name)

  // iOS 真机 createImage 打不开相册临时文件（wxfile://tmp_ / http://tmp 都不稳），先复制到用户目录
  const srcPath = await localizePath(file.path)

  // ---- 1. 读图片信息（宽高 + EXIF 方向） ----
  stage('meta')
  let info
  try {
    info = await getImageInfo(srcPath)
  } catch (e) {
    const firstMsg = (e && e.errMsg) || (e && e.message) || e
    if (srcPath !== file.path) {
      // 本地化副本读失败不代表原图坏了：真机两种路径的兼容面不同，退回原路径再试一次
      try {
        info = await getImageInfo(file.path)
        console.warn('[transcode] 本地化副本 getImageInfo 失败，原路径可用', file.path, firstMsg)
      } catch (e2) {
        const secondMsg = (e2 && e2.errMsg) || (e2 && e2.message) || e2
        throw fail(
          isHeicExt(ext) ? 'HEIC_DECODE_FAIL' : 'EXIF_INVALID',
          'image info failed: ' + secondMsg + ' | localized: ' + firstMsg,
          EXIF_STAGE.INFO_FAIL
        )
      }
    } else {
      throw fail(
        isHeicExt(ext) ? 'HEIC_DECODE_FAIL' : 'EXIF_INVALID',
        'image info failed: ' + firstMsg,
        EXIF_STAGE.INFO_FAIL
      )
    }
  }

  const orientation = info.orientation || 'up'
  const srcW = info.width
  const srcH = info.height
  if (!srcW || !srcH) throw fail('EXIF_INVALID', 'zero size', EXIF_STAGE.ZERO_SIZE)

  // ---- 2. 读 EXIF（仅取 captured_at 与 GPS 痕迹，失败不阻断） ----
  const meta = await exif.readExif(srcPath)

  // ---- 3. 载入原图 ----
  let img
  // 本地化副本 → chooseMedia 原路径 → getImageInfo 返回的规范路径，逐个尝试。
  // 任一路径可解码就继续；全失败才算真正的解码失败（此时才给用户看诊断文案）。
  const imgCandidates = [srcPath, file.path, info.path].filter(
    (p, i, arr) => !!p && arr.indexOf(p) === i
  )
  try {
    img = await loadImageFirst(canvas, imgCandidates)
  } catch (e) {
    throw fail(
      isHeicExt(ext) ? 'HEIC_DECODE_FAIL' : 'EXIF_INVALID',
      'decode failed: ' + ((e && e.message) || e),
      EXIF_STAGE.DECODE_FAIL
    )
  }

  /*
   * 部分平台/基础库的 canvas 解码器**已经**按 EXIF 自动摆正图片。
   * 若再手工旋转一次就会转过量，照片躺倒。
   * 判定依据：90/270 旋转会让宽高互换，若 Image 的固有宽高与 getImageInfo
   * 的原始宽高正好互换，说明解码器已经摆正过。
   * 180 旋转无法用宽高判断，但「180 再转 180」等价于不转，重复应用无副作用。
   */
  const quarter = !!QUARTER[orientation]
  const autoOriented = quarter && srcW !== srcH &&
    img.width === srcH && img.height === srcW

  let dispW
  let dispH
  let rotate
  if (autoOriented) {
    dispW = img.width
    dispH = img.height
    rotate = false
  } else if (quarter) {
    dispW = srcH
    dispH = srcW
    rotate = true
  } else {
    dispW = srcW
    dispH = srcH
    rotate = true
  }

  // ---- 4. L0：长边 ≤1024 且不放大 ----
  const longSide = Math.max(dispW, dispH)
  const scale = Math.min(1, LAYERS.L0.maxLongSide / longSide)
  const l0w = Math.max(1, Math.round(dispW * scale))
  const l0h = Math.max(1, Math.round(dispH * scale))

  // ---- 5. 三档产出 + 体积校验 ----
  let result = null
  /*
   * A06 dHash 必须声明在循环外。曾经它是循环体内的 const，而 return 里按函数作用域
   * 直接引用 perceptualHash —— 块级作用域使这行必然抛 ReferenceError。转码本身全程
   * 成功，唯独拼返回值时炸掉；upload.js 又把无 code 的异常兜成 EXIF_INVALID，
   * 用户于是看到「照片信息损坏，无法读取」，而缩略图明明正常。
   * 每档质量会重绘 L0，因此取最后采纳那一档的哈希，与出端字节保持一致。
   */
  let perceptualHash = ''
  for (let qi = 0; qi < JPEG_QUALITY_LADDER.length; qi++) {
    const quality = JPEG_QUALITY_LADDER[qi]

    stage('L0')
    drawOriented(canvas, img, l0w, l0h, orientation, rotate)
    const l0Path = await toTempFile(canvas, l0w, l0h, quality)
    const l0Pre = await exif.statSize(l0Path)
    if (!l0Pre) throw fail('EXIF_INVALID', 'l0 empty', EXIF_STAGE.L0_EMPTY)

    // A06：对方向归一后的 L0 算 64bit dHash；随后 canvas 会被 passCompose 重绘。
    const l0Img = await loadImage(canvas, l0Path)
    perceptualHash = dhashFromCanvas(canvas, l0Img)

    stage('L1')
    /* L1 只在相框上屏 → immerse：前景 1:1 完整、背景同图虚化压暗铺满，
     * 竖图两侧不再是死区。留边色退为降级值（背景画不出来时与相框黑底一致）。
     * L2 进小程序浅色网格 → contain + 浅灰留边。 */
    const l1Path = await passCompose(
      canvas, l0Path, LAYERS.L1.width, LAYERS.L1.height, quality,
      Object.assign({}, options, { mode: 'immerse', padColor: PAD_COLOR_FRAME })
    )
    const l1Pre = await exif.statSize(l1Path)

    stage('L2')
    const l2Path = await passCompose(canvas, l0Path, LAYERS.L2.width, LAYERS.L2.height, quality, options)
    const l2Pre = await exif.statSize(l2Path)

    // 字节级剥离编码器写回的 APP1（iOS canvas 必留），三层都要剥。
    // 必须在 hash 前完成：content_sha256 必须对「出端字节」计算。
    stage('strip')
    await exif.stripApp1(l0Path)
    await exif.stripApp1(l1Path)
    await exif.stripApp1(l2Path)

    // 剥离只删字节，不会变大；stat 失败（返回 0）时保留剥离前大小，不误判空文件
    const l0Bytes = await exif.statSize(l0Path) || l0Pre
    const l1Bytes = await exif.statSize(l1Path) || l1Pre
    const l2Bytes = await exif.statSize(l2Path) || l2Pre

    const totalBytes = l0Bytes + l1Bytes + l2Bytes

    /*
     * 剥离后的字节直接随层返回，由页面持有到上传完成。
     * 不能只依赖 exif.js 的模块级路径缓存：一批 9 张 × 3 层 = 27 条，
     * 上传中选第二批就会触发淘汰，排队中的照片再按路径读会拿到**未剥离原文件**
     * —— EXIF/GPS 泄漏，且 PUT 字节与 ticket 的 sha256/bytes 不符。
     * buffer 不进 setData（MB 级数据过桥会卡），页面层会抽到普通实例字段。
     */
    const [l0BufOut, l1BufOut, l2BufOut] = await Promise.all([
      exif.readAll(l0Path),
      exif.readAll(l1Path),
      exif.readAll(l2Path)
    ])
    result = {
      layers: {
        L0: { path: l0Path, width: l0w, height: l0h, bytes: l0Bytes, buffer: l0BufOut },
        L1: { path: l1Path, width: LAYERS.L1.width, height: LAYERS.L1.height, bytes: l1Bytes, buffer: l1BufOut },
        L2: { path: l2Path, width: LAYERS.L2.width, height: LAYERS.L2.height, bytes: l2Bytes, buffer: l2BufOut }
      },
      quality,
      totalBytes
    }
    if (totalBytes <= LIMITS.DERIVED_MAX_BYTES) break
  }

  if (!result || result.totalBytes > LIMITS.DERIVED_MAX_BYTES) {
    throw fail('TOO_LARGE', 'derived layers exceed limit')
  }

  // ---- 6. 对归一后的 L0 计算 content_sha256，并校验产物干净 ----
  stage('hash')
  const l0Buf = await exif.readAll(result.layers.L0.path)
  const contentSha256 = sha256Hex(l0Buf)

  /*
   * 合规断言：经「canvas 重编码 + stripApp1 字节剥离」后，L0 不应再含任何 APP1/Exif。
   *
   * V1.8 T09：把这条断言从「一句日志」升级成三值结论 `stripVerdict`。
   * 判定规则**只写在这一处**（stripVerdictOf），upload 页不写第二套 —— 两处各写一份
   * 口径，迟早会漂成两种行为。
   *
   * 为什么只对 GPS fail-closed（见 exif.js 顶部注释与 V1.8 设计 §2.2.2）：
   *   · `hasGps` 残留说明**原图字节被误用**（canvas 重编码必然丢掉 GPS IFD），
   *     属于必须暴露的实现级 bug —— 宁可这张传不上去，也不能把坐标送出去；
   *   · `hasExif` 残留是平台编码器行为：iOS 的 canvas 必然写回一个只含色彩空间/
   *     尺寸的 APP1，实证无害且不可避免。一刀切拦它会让 iOS 全量照片传不上去，
   *     那才是真正违反「用户要能传照片」这条底线。
   *
   * `exifFree` 的语义保持不变（无 APP1 且无 GPS），既有断言继续有效。
   */
  const verify = exif.parse(l0Buf)
  const exifFree = !verify.hasExif && !verify.hasGps
  const stripVerdict = stripVerdictOf(verify.hasExif, verify.hasGps)
  if (stripVerdict === 'gps_residual') {
    console.error('[transcode] L0 仍含 GPS，剥离失效', {
      hasExif: verify.hasExif,
      hasGps: verify.hasGps
    })
  } else if (stripVerdict === 'metadata_residual') {
    console.warn('[transcode] L0 残留非 GPS 的 APP1（平台编码器行为，不阻断上传）', {
      hasExif: verify.hasExif
    })
  }

  // 原图本地化副本转码后即失效，及时释放用户目录配额（chooseMedia 的临时路径不能删）
  if (srcPath !== file.path) {
    try {
      wx.getFileSystemManager().unlink({ filePath: srcPath, fail: () => {} })
    } catch (e) {
      /* 忽略 */
    }
  }

  return {
    layers: result.layers,
    contentSha256,
    /** A02/A06：归一后产物 MIME 与 L0 的 64bit dHash，由 uploader 透传 tickets */
    mediaType: 'image/jpeg',
    perceptualHash,
    capturedAt: meta.capturedAt,
    /** V1.6：EXIF 经纬度；只在内存里交给一次逆地理，不写回文件、不进产物 */
    gps: meta.gps || null,
    /** 原图是否带 GPS：仅用于留痕，产物已剥离 */
    sourceHadGps: meta.hasGps,
    sourceHadExif: meta.hasExif,
    /** 产物是否确认不含元数据 */
    exifFree,
    /**
     * V1.8 T09：剥离复核结论，三值。
     *   'clean'              → 无 APP1、无 GPS，正常上传
     *   'metadata_residual'  → 有非 GPS 的 APP1（iOS 编码器行为），留痕后**照常上传**
     *   'gps_residual'       → 仍含 GPS IFD，**拒绝 PUT**，该张落 PRIVACY_STRIP_FAILED
     */
    stripVerdict,
    quality: result.quality,
    totalBytes: result.totalBytes,
    srcWidth: srcW,
    srcHeight: srcH,
    orientation,
    /** 平台是否已自动摆正（真机排查方向问题时的关键线索） */
    autoOriented
  }
}

/**
 * 剥离复核结论（纯函数，V1.8 T09 的唯一判定规则）。
 *
 * 输入是 `exif.parse()` 对**归一后 L0** 的复核结果，输出只有三种：
 *
 * | 校验结果                | 结论                | 处置                        |
 * |------------------------|---------------------|-----------------------------|
 * | `!hasExif && !hasGps`  | `clean`             | 正常上传                     |
 * | `hasExif && !hasGps`   | `metadata_residual` | 留痕后仍上传（iOS 编码器行为） |
 * | `hasGps`（含两者都有）  | `gps_residual`      | 拒绝 PUT，不可重试            |
 *
 * `hasGps` 优先：GPS 残留同时必然伴随 `hasExif`，两者都有时必须落到最严重的那一档，
 * 不能被 `hasExif` 分支吞掉。
 *
 * 抽成纯函数是为了能离线锁住这张三行判定表 —— 真机上一旦判定写反，症状是
 * 「iOS 全量照片传不上去」或「坐标被送出去」，两者都不该靠肉眼 review 保证。
 *
 * @param {boolean} hasExif 产物是否仍含 APP1/Exif 段
 * @param {boolean} hasGps 产物是否仍含 GPS IFD
 * @return {'clean'|'metadata_residual'|'gps_residual'} 复核结论
 */
function stripVerdictOf(hasExif, hasGps) {
  if (hasGps) return 'gps_residual'
  if (hasExif) return 'metadata_residual'
  return 'clean'
}

module.exports = {
  transcode,
  /** V1.8 T09：三值判定规则，供离线单测逐行锁定（见 test/exif-free-gate.test.js） */
  stripVerdictOf,
  /** 供离线单测直接锁定 iOS 各种临时路径前缀的本地化行为 */
  localizePath
}
