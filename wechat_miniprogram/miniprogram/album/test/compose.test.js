/**
 * compose.test.js — A01 构图 / A06 dHash 纯函数门禁。
 * 只 require 纯函数，不起小程序、不连真机。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')
const { planComposition, subjectFromGray } = require('../utils/compose')
const { dhash64FromGray } = require('../utils/dhash')

test('contain：完整适配、零裁切、中性留边', () => {
  const p = planComposition(4000, 3000, 800, 480)
  assert.equal(p.mode, 'contain')
  assert.equal(p.usedSubject, false)
  assert.deepEqual([p.sx, p.sy, p.sw, p.sh], [0, 0, 4000, 3000])
  assert.ok(Math.abs(p.dw - 640) < 1e-6)
  assert.ok(Math.abs(p.dh - 480) < 1e-6)
  assert.ok(Math.abs(p.dx - 80) < 1e-6)
  assert.ok(Math.abs(p.dy) < 1e-6)
})

test('fill：有显著区时以主体为中心；无显著区必须回退 contain', () => {
  const withSubject = planComposition(1000, 1000, 800, 480, { mode: 'fill', subject: { x: 100, y: 100, w: 200, h: 200 } })
  assert.equal(withSubject.mode, 'fill-subject')
  assert.equal(withSubject.usedSubject, true)
  assert.equal(withSubject.dw, 800)
  assert.equal(withSubject.dh, 480)
  const fallback = planComposition(1000, 1000, 800, 480, { mode: 'fill' })
  assert.equal(fallback.mode, 'contain')
  assert.equal(fallback.usedSubject, false)
})

test('manual：手动裁切框优先，越界自动夹紧', () => {
  const p = planComposition(1000, 800, 800, 480, { mode: 'manual', manualCrop: { x: 0.1, y: 0.1, w: 0.5, h: 0.5 } })
  assert.equal(p.mode, 'manual')
  assert.equal(p.sx, 100)
  assert.equal(p.sy, 80)
  assert.ok(Math.abs(p.sw / p.sh - 800 / 480) < 1e-6, '手动框必须规整到目标比例，不能拉伸')
  const clamped = planComposition(1000, 800, 800, 480, { mode: 'manual', manualCrop: { x: 0.9, y: 0.9, w: 0.9, h: 0.9 } })
  assert.ok(clamped.sx >= 0 && clamped.sy >= 0)
  assert.ok(clamped.sx + clamped.sw <= 1000.01)
  assert.ok(clamped.sy + clamped.sh <= 800.01)
})

test('非法尺寸直接抛 EXIF_INVALID，不静默产空图', () => {
  assert.throws(() => planComposition(0, 100, 800, 480), { code: 'EXIF_INVALID' })
  assert.throws(() => planComposition(100, 100, 0, 480), { code: 'EXIF_INVALID' })
})

test('subjectFromGray：空/低对比返回 null，明显边缘返回区域', () => {
  assert.equal(subjectFromGray(null, 9, 8), null)
  const flat = new Uint8ClampedArray(32 * 32).fill(128)
  assert.equal(subjectFromGray(flat, 32, 32), null)
  const gray = new Uint8ClampedArray(32 * 32).fill(20)
  // 用高频棋盘块构造「明显边缘区域」：纯色亮块在完整默认权重下 confidence
  // 只有 ~0.21（低于门槛 0.25）会正确回退；高频纹理才是稳定可识别的显著区，
  // 也符合本用例「明显边缘」的原意。
  for (let y = 6; y < 26; y += 1) for (let x = 6; x < 26; x += 1) {
    gray[y * 32 + x] = (x + y) % 2 === 0 ? 240 : 20
  }
  const s = subjectFromGray(gray, 32, 32)
  assert.ok(s)
  assert.ok(s.x >= 0 && s.y >= 0 && s.w > 0 && s.h > 0)
  assert.ok(s.confidence >= 0 && s.confidence <= 1)
})

test('dhash64FromGray：全黑/全白/渐变确定，输出 16 位 hex', () => {
  const black = new Uint8ClampedArray(9 * 8).fill(0)
  const white = new Uint8ClampedArray(9 * 8).fill(255)
  assert.equal(dhash64FromGray(black, 9, 8), '0000000000000000')
  assert.equal(dhash64FromGray(white, 9, 8), '0000000000000000')
  const grad = new Uint8ClampedArray(9 * 8)
  for (let y = 0; y < 8; y += 1) for (let x = 0; x < 9; x += 1) grad[y * 9 + x] = (8 - x) * 28
  assert.equal(dhash64FromGray(grad, 9, 8), 'ffffffffffffffff')
  assert.match(dhash64FromGray(grad, 9, 8), /^[0-9a-f]{16}$/)
})

test('dhash64FromGray：非法输入抛错，不静默返回假哈希', () => {
  assert.throws(() => dhash64FromGray(null, 9, 8), { code: 'EXIF_INVALID' })
  assert.throws(() => dhash64FromGray(new Uint8ClampedArray(2), 9, 8), { code: 'EXIF_INVALID' })
})

test('留边色：按调用面取值，L1 相框黑底 / 默认小程序浅色底，且不动几何', () => {
  // 3:4 竖图进 800×480：等比缩到高 480、宽 360，两侧各 220px —— 真机白条正是这段。
  const app = planComposition(3000, 4000, 800, 480)
  assert.equal(app.mode, 'contain')
  assert.equal(app.padColor, '#F2F2F7', '缺省跟小程序 bg-grouped 浅色底')
  assert.ok(Math.abs(app.dw - 360) < 1e-6)
  assert.ok(Math.abs(app.dx - 220) < 1e-6)

  const frame = planComposition(3000, 4000, 800, 480, { padColor: '#000000' })
  assert.equal(frame.padColor, '#000000', 'L1 必须与相框 fr.bg 黑底一致')
  // 只换填充色，几何逐项不变（证明不裁切、不缩放）
  for (const k of ['sx', 'sy', 'sw', 'sh', 'dx', 'dy', 'dw', 'dh']) {
    assert.equal(frame[k], app[k], '留边色不得影响几何：' + k)
  }

  // 非法/空色值退回缺省，不把 undefined 交给 canvas（fillStyle 无效会画出黑块）
  assert.equal(planComposition(3000, 4000, 800, 480, { padColor: '' }).padColor, '#F2F2F7')
  assert.equal(planComposition(3000, 4000, 800, 480, { padColor: 123 }).padColor, '#F2F2F7')
})
