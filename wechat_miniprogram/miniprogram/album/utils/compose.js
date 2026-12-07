/**
 * compose.js — A01 手机侧主体保护构图（确定性几何 / 像素启发式，零依赖）。
 *
 * 默认 immerse（沉浸）：前景仍 1:1 contain（绝不裁切），背景用同一张图的
 * cover 放大 + 虚化 + 压暗铺满画布，消除留边死区。横图若已铺满则退化为单遍
 * contain，不多画一层。
 * contain 仍是「失败与降级」的落点：只有用户显式选 fill 时才尝试主体感知，
 * 显著区估计失败、置信不足、裁剪框越界一律回退 contain。fill / manual 当前
 * 无 UI 入口（用户只上传照片），分支保留供将来启用。
 *
 * ⚠️ G07：SUBJECT_MIN_CONF / 权重当前是未标定初值，只保证功能可用与失败安全；
 * 真实照片评测后必须写回 compose.config.js 并补来源 / 日期，未标定不得宣称验收。
 */
const config = require('./compose.config')

const PAD_COLOR = config.PAD_COLOR || '#FFFFFF'
const IMMERSE_VEIL = typeof config.IMMERSE_VEIL === 'string' && config.IMMERSE_VEIL ? config.IMMERSE_VEIL : 'rgba(0,0,0,0.62)'
const IMMERSE_DOWNSCALE = Number.isFinite(config.IMMERSE_DOWNSCALE) && config.IMMERSE_DOWNSCALE >= 2
  ? config.IMMERSE_DOWNSCALE
  : 14
/** 背景虚化强度：既是降采样因子，也是 filter 回退路径的模糊半径 */
const IMMERSE_BLUR_PX = IMMERSE_DOWNSCALE
const MIN_CONF = config.SUBJECT_MIN_CONF == null ? 0.25 : config.SUBJECT_MIN_CONF
/**
 * 标定骨架里三个权重都是 null（未标定）。null 绝不能覆盖下面的默认维度，
 * 否则 edge/contrast/center 被置 0，显著区分数恒为 0、永远回退 contain，
 * 评测集核验会失真。只合并有限数值，未标定的维度继续用默认值。
 */
const CALIBRATED_WEIGHTS = Object.fromEntries(
  Object.entries(config.SUBJECT_WEIGHTS || {}).filter(([, v]) => typeof v === 'number' && Number.isFinite(v))
)
const WEIGHTS = {
  edge: 0.5,
  contrast: 0.3,
  center: 0.2,
  ...CALIBRATED_WEIGHTS
}

function clamp(v, lo, hi) {
  return Math.max(lo, Math.min(hi, v))
}

function finite(v, fallback) {
  return Number.isFinite(v) ? v : fallback
}

/**
 * 纯几何规划：src 图像 → dst 画布。
 * mode: immerse（默认，前景 contain + 虚化背景）| contain（纯留边）| fill | manual
 * subject: {x,y,w,h}，源图像素坐标；manualCrop: {x,y,w,h}，归一化 0..1。
 */
function planComposition(srcW, srcH, dstW, dstH, options) {
  srcW = finite(srcW, 0); srcH = finite(srcH, 0)
  dstW = finite(dstW, 0); dstH = finite(dstH, 0)
  if (srcW <= 0 || srcH <= 0 || dstW <= 0 || dstH <= 0) {
    throw Object.assign(new Error('invalid composition size'), { code: 'EXIF_INVALID' })
  }
  const opts = options || {}
  const mode = opts.mode === 'immerse' || opts.mode === 'fill' || opts.mode === 'manual'
    ? opts.mode
    : 'contain'
  /* 留边色按目标背景由调用方指定：L1 上相框黑底、L2 进小程序浅色网格。
   * 同一个几何计划在两处消费，色值必须随调用面走，不能烧死在一个常量里。 */
  const padColor = typeof opts.padColor === 'string' && opts.padColor ? opts.padColor : PAD_COLOR

  if (mode === 'immerse') {
    /* 前景几何与 contain 完全一致 —— 沉浸层只补背景，永不改变主体取景。 */
    const fg = containRect(srcW, srcH, dstW, dstH, padColor)
    const blurPx = Number.isFinite(opts.blurPx) ? Math.max(0, opts.blurPx) : IMMERSE_BLUR_PX
    const veil = typeof opts.veil === 'string' && opts.veil ? opts.veil : IMMERSE_VEIL
    const covered = Math.abs(fg.dw - dstW) < 0.5 && Math.abs(fg.dh - dstH) < 0.5
    fg.mode = 'immerse'
    fg.veil = veil
    fg.blurPx = blurPx
    // 前景已铺满：背景像素会被完全覆盖，不必多画一遍（也避免无谓的转码耗时）
    fg.bg = covered ? null : bgRect(srcW, srcH, dstW, dstH, blurPx)
    return fg
  }

  if (mode === 'manual' && opts.manualCrop) {
    const c = opts.manualCrop
    const x = clamp(finite(c.x, 0), 0, 1)
    const y = clamp(finite(c.y, 0), 0, 1)
    const w = clamp(finite(c.w, 1), 0.001, 1 - x)
    const h = clamp(finite(c.h, 1), 0.001, 1 - y)
    return coverRect(srcW, srcH, dstW, dstH, x * srcW, y * srcH, w * srcW, h * srcH, 'manual', padColor)
  }

  if (mode === 'fill') {
    const s = opts.subject
    if (s && s.w > 0 && s.h > 0 && s.x >= 0 && s.y >= 0 && s.x + s.w <= srcW + 0.01 && s.y + s.h <= srcH + 0.01) {
      // 以显著区为中心 cover；显著区比例比目标窄时扩大裁剪宽度，反之扩大高度。
      const ar = dstW / dstH
      let cw = s.w
      let ch = s.h
      if (cw / ch < ar) cw = ch * ar
      else ch = cw / ar
      cw = Math.min(srcW, cw)
      ch = Math.min(srcH, ch)
      let cx = s.x + s.w / 2
      let cy = s.y + s.h / 2
      let sx = clamp(cx - cw / 2, 0, srcW - cw)
      let sy = clamp(cy - ch / 2, 0, srcH - ch)
      // 扩大后若比例被边界破坏，重新用 coverRect 以目标比例规整。
      return coverRect(srcW, srcH, dstW, dstH, sx, sy, cw, ch, 'fill-subject', padColor)
    }
    return containRect(srcW, srcH, dstW, dstH, padColor)
  }

  return containRect(srcW, srcH, dstW, dstH, padColor)
}

/**
 * 沉浸背景的源区域与绘制框（纯函数，可单测）。
 *
 * 背景按 **画布外扩 blurPx*2** 的目标比例取 cover 源区域，并画到画布外一圈：
 * blur 需要采样邻域像素，若背景正好等于画布大小，边缘处会采到「图像外」的
 * 透明像素，四边出现一圈发暗的脏边。外扩后画布可见区的每个像素都由图像内部
 * 的像素模糊而来，边缘干净。
 */
function bgRect(srcW, srcH, dstW, dstH, blurPx) {
  const pad = Math.max(0, finite(blurPx, 0)) * 2
  const w = dstW + pad * 2
  const h = dstH + pad * 2
  const ar = w / h
  let sw = srcW
  let sh = srcW / ar
  if (sh > srcH) {
    sh = srcH
    sw = srcH * ar
  }
  return {
    sx: (srcW - sw) / 2,
    sy: (srcH - sh) / 2,
    sw,
    sh,
    /* pad 为 0 时不能写成 -pad：会得到 -0，下游坐标比较与快照都会读出怪值 */
    dx: pad > 0 ? -pad : 0,
    dy: pad > 0 ? -pad : 0,
    dw: w,
    dh: h
  }
}

/**
 * 确定性模糊用的降采样尺寸（纯函数，可单测）。
 *
 * 把背景先画到 w×h 的小画布、再放大回目标尺寸，双线性插值天然产生模糊。
 * 这条路径不依赖 `ctx.filter`（真机 iOS 微信上该赋值无效且不静默失败），
 * 因此是所有机型唯一可靠的虚化手段。
 *
 * blurPx <= 0 视为「不虚化」，直接返回目标尺寸，调用方退化为单遍绘制。
 */
function blurSampleSize(dstW, dstH, blurPx) {
  const px = finite(blurPx, 0)
  if (px <= 0) return { w: Math.max(2, Math.round(dstW)), h: Math.max(2, Math.round(dstH)) }
  const f = Math.max(2, px)
  return {
    w: Math.max(2, Math.round(dstW / f)),
    h: Math.max(2, Math.round(dstH / f))
  }
}

function containRect(srcW, srcH, dstW, dstH, padColor) {
  const scale = Math.min(dstW / srcW, dstH / srcH)
  const dw = srcW * scale
  const dh = srcH * scale
  return {
    sx: 0, sy: 0, sw: srcW, sh: srcH,
    dx: (dstW - dw) / 2, dy: (dstH - dh) / 2, dw, dh,
    mode: 'contain', usedSubject: false, padColor
  }
}

function coverRect(srcW, srcH, dstW, dstH, sx, sy, sw, sh, mode, padColor) {
  const ar = dstW / dstH
  if (sw / sh < ar) sw = sh * ar
  else sh = sw / ar
  sw = Math.min(sw, srcW)
  sh = Math.min(sh, srcH)
  sx = clamp(sx, 0, Math.max(0, srcW - sw))
  sy = clamp(sy, 0, Math.max(0, srcH - sh))
  return {
    sx, sy, sw, sh,
    dx: 0, dy: 0, dw: dstW, dh: dstH,
    mode, usedSubject: mode === 'fill-subject', padColor
  }
}

/**
 * 从灰度图估计显著区（纯函数，可在 Node 测试）。
 * 思路：边缘能量 + 局部对比度 + 中心先验，取高分像素质心/边界；质量不足返回 null。
 */
function subjectFromGray(gray, width, height, options) {
  if (!gray || gray.length < width * height || width < 3 || height < 3) return null
  const minConf = options && Number.isFinite(options.minConf) ? options.minConf : MIN_CONF
  const n = width * height
  const scores = new Float64Array(n)
  let total = 0
  let maxScore = 0
  let edgeEnergy = 0
  for (let y = 0; y < height; y += 1) {
    for (let x = 0; x < width; x += 1) {
      const i = y * width + x
      const g = gray[i]
      const right = x + 1 < width ? gray[i + 1] : g
      const down = y + 1 < height ? gray[i + width] : g
      const edge = (Math.abs(g - right) + Math.abs(g - down)) / 2
      edgeEnergy += edge
      const dx = (x - (width - 1) / 2) / Math.max(1, width / 2)
      const dy = (y - (height - 1) / 2) / Math.max(1, height / 2)
      const center = Math.max(0, 1 - Math.sqrt(dx * dx + dy * dy) / Math.SQRT2)
      const score = edge * WEIGHTS.edge + center * 255 * WEIGHTS.center
      scores[i] = score
      total += score
      if (score > maxScore) maxScore = score
    }
  }
  // 纯色/低对比图没有边缘能量：中心先验不能独自撑起「显著区」，否则会把
  // 一张纯色图误判为有主体（旧代码靠 center 被误置 0 才恰好没暴露）。
  if (edgeEnergy <= 0 || total <= 0 || maxScore <= 0) return null

  // 高分像素的质心与边界；contrast 用高分像素均值体现，避免额外遍历。
  const threshold = maxScore * 0.55
  let count = 0
  let sumX = 0
  let sumY = 0
  let minX = width
  let minY = height
  let maxX = 0
  let maxY = 0
  let sumG = 0
  for (let y = 0; y < height; y += 1) {
    for (let x = 0; x < width; x += 1) {
      const i = y * width + x
      if (scores[i] < threshold) continue
      count += 1
      sumX += x; sumY += y; sumG += gray[i]
      minX = Math.min(minX, x); maxX = Math.max(maxX, x)
      minY = Math.min(minY, y); maxY = Math.max(maxY, y)
    }
  }
  if (!count) return null
  const confidence = clamp(count / n + Math.min(1, sumG / (count * 255)) * WEIGHTS.contrast, 0, 1)
  if (confidence < minConf) return null
  const padX = Math.max(1, Math.round(width * 0.08))
  const padY = Math.max(1, Math.round(height * 0.08))
  return {
    x: clamp(minX - padX, 0, width - 1),
    y: clamp(minY - padY, 0, height - 1),
    w: clamp(maxX - minX + 1 + padX * 2, 1, width),
    h: clamp(maxY - minY + 1 + padY * 2, 1, height),
    confidence
  }
}

/** canvas 版：缩到 32×32 灰度后估计；坐标还原到原图。失败一律 null。 */
function estimateSubjectCanvas(canvas, img) {
  try {
    const w = 32
    const h = 32
    canvas.width = w
    canvas.height = h
    const ctx = canvas.getContext('2d')
    ctx.drawImage(img, 0, 0, w, h)
    const data = ctx.getImageData(0, 0, w, h).data
    const gray = new Uint8ClampedArray(w * h)
    for (let i = 0; i < w * h; i += 1) {
      gray[i] = (data[i * 4] * 299 + data[i * 4 + 1] * 587 + data[i * 4 + 2] * 114) / 1000
    }
    const s = subjectFromGray(gray, w, h)
    if (!s) return null
    const iw = img.width || img.naturalWidth
    const ih = img.height || img.naturalHeight
    return {
      x: (s.x / w) * iw,
      y: (s.y / h) * ih,
      w: (s.w / w) * iw,
      h: (s.h / h) * ih,
      confidence: s.confidence
    }
  } catch (e) {
    return null
  }
}

module.exports = {
  PAD_COLOR,
  MIN_CONF,
  IMMERSE_BLUR_PX,
  IMMERSE_VEIL,
  IMMERSE_DOWNSCALE,
  planComposition,
  bgRect,
  blurSampleSize,
  subjectFromGray,
  estimateSubjectCanvas
}
