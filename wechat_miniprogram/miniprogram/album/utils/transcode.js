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
const { LAYERS, LIMITS, JPEG_QUALITY_LADDER } = require('./constants')
const exif = require('./exif')
const { sha256Hex } = require('./sha256')
const { planComposition, estimateSubjectCanvas } = require('./compose')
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

function fail(code, detail) {
  const err = new Error(detail || code)
  err.code = code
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
 * iOS 真机：canvas 2d 的 createImage() 无法加载 wx.chooseMedia 返回的
 * `http://tmp/` 临时文件 —— 同一个路径 `<image>` 组件能显示、getImageInfo 能读，
 * 唯独 createImage 会 onerror，转码于是只能抛 EXIF_INVALID，用户看到
 * 「照片信息损坏」但文件其实完好（缩略图正常就是证据）。
 *
 * 解法：先把临时文件复制进用户目录，得到 `wxfile://usr/` 本地路径，再交给
 * createImage / getImageInfo（两者都稳定支持本地用户文件）。复制失败退回原路径，
 * 让后续逻辑按原路径再试一次，绝不因为「增强」而阻断上传。
 */
function localizePath(filePath) {
  if (!filePath || !/^https?:\/\/(tmp|usr)\//.test(filePath)) {
    return Promise.resolve(filePath)
  }
  const extMatch = /\.([a-zA-Z0-9]+)$/.exec(filePath.split('?')[0])
  const ext = extMatch ? extMatch[1] : 'jpg'
  const dest = wx.env.USER_DATA_PATH + '/tc_' + Date.now() + '_' +
    Math.random().toString(36).slice(2, 8) + '.' + ext
  return new Promise((resolve) => {
    wx.getFileSystemManager().copyFile({
      srcPath: filePath,
      destPath: dest,
      success: () => resolve(dest),
      fail: (err) => {
        console.warn('[transcode] 临时文件本地化失败，退回原路径', filePath, (err && err.errMsg) || err)
        resolve(filePath)
      }
    })
  })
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
 * A01 构图：默认完整适配（contain，中性留边、零裁切）；仅 fill 模式启用主体启发式，
 * 估计失败/置信不足一律回退 contain。manual 模式使用归一化手动裁切框。
 * L1 / L2 尺寸冻结，设备端仍零二次缩放。
 */
/**
 * 为手动裁切生成方向归一的本地预览。坐标与随后 transcode 的 L0 完全一致，
 * 避免 EXIF 旋转后「屏幕上框这里、设备上裁那里」。预览不上传。
 */
async function createNormalizedPreview(canvas, srcPath, name) {
  if (!canvas) throw fail('EXIF_INVALID', 'canvas not ready')
  // 与 transcode 同一处坑：裁切预览同样要经 createImage，先本地化
  const localized = await localizePath(srcPath)
  let info
  try {
    info = await getImageInfo(localized)
  } catch (e) {
    throw fail(isHeicExt(extOf(name)) ? 'HEIC_DECODE_FAIL' : 'EXIF_INVALID', 'image info failed')
  }
  let img
  try {
    img = await loadImage(canvas, localized)
  } catch (e) {
    throw fail(isHeicExt(extOf(name)) ? 'HEIC_DECODE_FAIL' : 'EXIF_INVALID', 'decode failed')
  }
  const orientation = info.orientation || 'up'
  const srcW = info.width
  const srcH = info.height
  if (!srcW || !srcH || !img.width || !img.height) throw fail('EXIF_INVALID', 'empty image')
  const quarter = !!QUARTER[orientation]
  const autoOriented = quarter && srcW !== srcH && img.width === srcH && img.height === srcW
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
  const scale = Math.min(1, LAYERS.L0.maxLongSide / Math.max(dispW, dispH))
  const width = Math.max(1, Math.round(dispW * scale))
  const height = Math.max(1, Math.round(dispH * scale))
  drawOriented(canvas, img, width, height, orientation, rotate)
  const path = await toTempFile(canvas, width, height, JPEG_QUALITY_LADDER[0])
  return { path, width, height, orientation, autoOriented }
}

async function passCompose(canvas, srcPath, dw, dh, quality, options) {
  const img = await loadImage(canvas, srcPath)
  const iw = img.width
  const ih = img.height
  if (!iw || !ih) throw fail('EXIF_INVALID', 'empty image')

  const opts = options || { mode: 'contain' }
  const subject = opts.mode === 'fill' ? estimateSubjectCanvas(canvas, img) : null
  const plan = planComposition(iw, ih, dw, dh, Object.assign({}, opts, { subject }))

  canvas.width = dw
  canvas.height = dh
  const ctx = canvas.getContext('2d')
  ctx.fillStyle = plan.padColor
  ctx.fillRect(0, 0, dw, dh)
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
  if (!file || !file.path) throw fail('EXIF_INVALID', 'missing file path')
  if (!canvas) throw fail('EXIF_INVALID', 'canvas not ready')

  if (file.size > LIMITS.ORIGIN_MAX_BYTES) throw fail('TOO_LARGE')

  const ext = extOf(file.name)

  // iOS 真机 createImage 加载不了 http://tmp 临时文件，先复制到用户目录
  const srcPath = await localizePath(file.path)

  // ---- 1. 读图片信息（宽高 + EXIF 方向） ----
  stage('meta')
  let info
  try {
    info = await getImageInfo(srcPath)
  } catch (e) {
    // getImageInfo 失败通常是格式不支持或文件损坏；打出 errMsg 便于真机定位
    console.error('[transcode] getImageInfo 失败', file.path, (e && e.errMsg) || e)
    throw fail(isHeicExt(ext) ? 'HEIC_DECODE_FAIL' : 'EXIF_INVALID', 'image info failed')
  }

  const orientation = info.orientation || 'up'
  const srcW = info.width
  const srcH = info.height
  if (!srcW || !srcH) throw fail('EXIF_INVALID', 'zero size')

  // ---- 2. 读 EXIF（仅取 captured_at 与 GPS 痕迹，失败不阻断） ----
  const meta = await exif.readExif(srcPath)

  // ---- 3. 载入原图 ----
  let img
  try {
    img = await loadImage(canvas, srcPath)
  } catch (e) {
    console.error('[transcode] 原图解码失败', srcPath, (e && e.message) || e)
    throw fail(isHeicExt(ext) ? 'HEIC_DECODE_FAIL' : 'EXIF_INVALID', 'decode failed')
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
  for (let qi = 0; qi < JPEG_QUALITY_LADDER.length; qi++) {
    const quality = JPEG_QUALITY_LADDER[qi]

    stage('L0')
    drawOriented(canvas, img, l0w, l0h, orientation, rotate)
    const l0Path = await toTempFile(canvas, l0w, l0h, quality)
    const l0Pre = await exif.statSize(l0Path)
    if (!l0Pre) throw fail('EXIF_INVALID', 'l0 empty')

    // A06：对方向归一后的 L0 算 64bit dHash；随后 canvas 会被 passCompose 重绘。
    const l0Img = await loadImage(canvas, l0Path)
    const perceptualHash = dhashFromCanvas(canvas, l0Img)

    stage('L1')
    const l1Path = await passCompose(canvas, l0Path, LAYERS.L1.width, LAYERS.L1.height, quality, options)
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
   * 正常情况下恒为 true；一旦为 false 说明剥离失效（编码器行为变更或 stripApp1 失败），
   * 属于必须立刻上报的问题，因此这里打 error 级日志。
   * 不阻断上传 —— 元数据问题不该让用户传不了照片，但必须留痕可追。
   */
  const verify = exif.parse(l0Buf)
  const exifFree = !verify.hasExif && !verify.hasGps
  if (!exifFree) {
    console.error('[transcode] L0 仍含 EXIF/GPS，剥离失效', {
      hasExif: verify.hasExif,
      hasGps: verify.hasGps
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
    /** 原图是否带 GPS：仅用于留痕，产物已剥离 */
    sourceHadGps: meta.hasGps,
    sourceHadExif: meta.hasExif,
    /** 产物是否确认不含元数据 */
    exifFree,
    quality: result.quality,
    totalBytes: result.totalBytes,
    srcWidth: srcW,
    srcHeight: srcH,
    orientation,
    /** 平台是否已自动摆正（真机排查方向问题时的关键线索） */
    autoOriented
  }
}

module.exports = {
  transcode,
  createNormalizedPreview
}
