const { test } = require('node:test')
const assert = require('node:assert/strict')
const {
  TARGET_ASPECT,
  initialCrop,
  normalizeCrop,
  moveCrop,
  resizeCrop
} = require('../utils/crop')

function physicalAspect(crop, imageAspect) {
  return (crop.w * imageAspect) / crop.h
}

test('初始框始终是居中的 5:3，横图/竖图都不越界', () => {
  for (const imageAspect of [3, 5 / 3, 1, 0.6]) {
    const crop = initialCrop(imageAspect)
    assert.ok(Math.abs(physicalAspect(crop, imageAspect) - TARGET_ASPECT) < 1e-9)
    assert.ok(crop.x >= 0 && crop.y >= 0)
    assert.ok(crop.x + crop.w <= 1 + 1e-9 && crop.y + crop.h <= 1 + 1e-9)
    assert.ok(Math.abs(crop.x + crop.w / 2 - 0.5) < 1e-9)
    assert.ok(Math.abs(crop.y + crop.h / 2 - 0.5) < 1e-9)
  }
})

test('拖动夹在边界内且不改变框大小', () => {
  const imageAspect = 1.5
  const crop = initialCrop(imageAspect)
  const moved = moveCrop(crop, 99, -99, imageAspect)
  assert.equal(moved.x + moved.w, 1)
  assert.equal(moved.y, 0)
  assert.equal(moved.w, crop.w)
  assert.equal(moved.h, crop.h)
})

test('右下角缩放保持 5:3，并受左上锚点与图片边界约束', () => {
  const imageAspect = 1
  const crop = { x: 0.1, y: 0.1, w: 0.4, h: 0.24 }
  const resized = resizeCrop(crop, 0.2, 0.05, imageAspect)
  assert.ok(Math.abs(physicalAspect(resized, imageAspect) - TARGET_ASPECT) < 1e-9)
  assert.equal(resized.x, crop.x)
  assert.equal(resized.y, crop.y)
  assert.ok(resized.x + resized.w <= 1 + 1e-9)
  assert.ok(resized.y + resized.h <= 1 + 1e-9)

  const clamped = resizeCrop(crop, 99, 99, imageAspect)
  assert.ok(clamped.x + clamped.w <= 1 + 1e-9)
  assert.ok(clamped.y + clamped.h <= 1 + 1e-9)
})

test('非法/越界输入被规整，不产生零面积或负坐标', () => {
  const crop = normalizeCrop({ x: -1, y: 9, w: 0, h: -2 }, 0.75)
  assert.ok(crop.x >= 0 && crop.y >= 0)
  assert.ok(crop.w > 0 && crop.h > 0)
  assert.ok(crop.x + crop.w <= 1 + 1e-9 && crop.y + crop.h <= 1 + 1e-9)
  assert.ok(Math.abs(physicalAspect(crop, 0.75) - TARGET_ASPECT) < 1e-9)
})
