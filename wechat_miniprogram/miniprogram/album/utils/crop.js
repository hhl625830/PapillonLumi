/**
 * crop.js — 手动裁切框的纯几何。
 *
 * 框坐标相对整张方向归一后的预览图（0..1）。目标展示比例固定 5:3，
 * 因此归一化宽高比会随原图宽高比变化；这里统一推导，UI 不另算一套。
 */
const TARGET_ASPECT = 5 / 3
const MIN_SIZE = 0.08

function finite(v, fallback) {
  return Number.isFinite(v) ? v : fallback
}

function clamp(v, lo, hi) {
  return Math.max(lo, Math.min(hi, v))
}

/** 归一化坐标里的 w/h：物理宽高比 = (w*imageW)/(h*imageH) = 5/3。 */
function normalizedAspect(imageAspect) {
  const ar = finite(imageAspect, TARGET_ASPECT)
  return TARGET_ASPECT / Math.max(0.0001, ar)
}

/** 初始框：尽量大的居中 5:3 区域，绝不越界。 */
function initialCrop(imageAspect) {
  const ratio = normalizedAspect(imageAspect)
  let w = 1
  let h = 1 / ratio
  if (h > 1) {
    h = 1
    w = ratio
  }
  return { x: (1 - w) / 2, y: (1 - h) / 2, w, h }
}

/** 规整任意输入；保持 5:3，贴边夹紧。 */
function normalizeCrop(crop, imageAspect) {
  const ratio = normalizedAspect(imageAspect)
  const c = crop || {}
  let w = clamp(finite(c.w, 1), 0.001, 1)
  let h = w / ratio
  if (h > 1) {
    h = 1
    w = ratio
  }
  if (w > 1) w = 1
  h = w / ratio
  const x = clamp(finite(c.x, (1 - w) / 2), 0, 1 - w)
  const y = clamp(finite(c.y, (1 - h) / 2), 0, 1 - h)
  return { x, y, w, h }
}

/** 拖动整框；dx/dy 为相对预览宽高的归一化位移。 */
function moveCrop(crop, dx, dy, imageAspect) {
  const c = normalizeCrop(crop, imageAspect)
  return {
    x: clamp(c.x + finite(dx, 0), 0, 1 - c.w),
    y: clamp(c.y + finite(dy, 0), 0, 1 - c.h),
    w: c.w,
    h: c.h
  }
}

/** 右下角缩放；dw/dh 为相对预览宽高的归一化增量，锚点固定左上角。 */
function resizeCrop(crop, dw, dh, imageAspect) {
  const c = normalizeCrop(crop, imageAspect)
  const ratio = normalizedAspect(imageAspect)
  const maxW = Math.min(1 - c.x, (1 - c.y) * ratio)
  const wantedW = Math.max(c.w + finite(dw, 0), (c.h + finite(dh, 0)) * ratio)
  const minW = Math.min(MIN_SIZE, maxW)
  const w = clamp(wantedW, minW, maxW)
  return { x: c.x, y: c.y, w, h: w / ratio }
}

module.exports = {
  TARGET_ASPECT,
  normalizedAspect,
  initialCrop,
  normalizeCrop,
  moveCrop,
  resizeCrop
}
