/**
 * compose.test.js — A01 构图 / A06 dHash 纯函数门禁。
 * 只 require 纯函数，不起小程序、不连真机。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')
const { planComposition, subjectFromGray, bgRect, blurSampleSize } = require('../utils/compose')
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

test('immerse：竖图前景与 contain 完全一致，背景 cover 铺满且向外扩出 blur 余量', () => {
  const contain = planComposition(3000, 4000, 800, 480)
  const p = planComposition(3000, 4000, 800, 480, { mode: 'immerse' })

  assert.equal(p.mode, 'immerse')
  // 前景几何逐项等于 contain —— 沉浸层只补背景，绝不改变主体取景
  for (const k of ['sx', 'sy', 'sw', 'sh', 'dx', 'dy', 'dw', 'dh']) {
    assert.equal(p[k], contain[k], '沉浸不得改变前景几何：' + k)
  }
  // 竖图 3:4 进 800×480 必然有留边，所以一定要画背景
  assert.ok(p.bg, '竖图必须产出背景层')
  assert.ok(p.veil)
  assert.ok(p.blurPx > 0)

  const b = p.bg
  const pad = p.blurPx * 2
  // 背景向画布外扩一圈，blur 才不会在边缘采到图像外的透明像素
  assert.ok(Math.abs(b.dx + pad) < 1e-6 && Math.abs(b.dy + pad) < 1e-6)
  assert.ok(Math.abs(b.dw - (800 + pad * 2)) < 1e-6)
  assert.ok(Math.abs(b.dh - (480 + pad * 2)) < 1e-6)
  // 源区域必须落在图像内，且保持目标比例（不允许拉伸变形）
  assert.ok(b.sx >= -1e-6 && b.sy >= -1e-6)
  assert.ok(b.sx + b.sw <= 3000 + 1e-6 && b.sy + b.sh <= 4000 + 1e-6)
  assert.ok(Math.abs(b.sw / b.sh - b.dw / b.dh) < 1e-6, '背景不能拉伸')
})

test('immerse：前景已铺满时不产出背景层（横图不重复叠图）', () => {
  // 5:3 正好等于 800×480，contain 即满屏
  const p = planComposition(1500, 900, 800, 480, { mode: 'immerse' })
  assert.equal(p.mode, 'immerse')
  assert.ok(Math.abs(p.dw - 800) < 1e-6 && Math.abs(p.dh - 480) < 1e-6)
  assert.equal(p.bg, null, '铺满时多画一层只会白费转码耗时')
})

test('bgRect：越界余量随 blur 变化，blur=0 时与画布等大', () => {
  const none = bgRect(1000, 1000, 800, 480, 0)
  assert.equal(none.dx, 0)
  assert.equal(none.dy, 0)
  assert.equal(none.dw, 800)
  assert.equal(none.dh, 480)

  const wide = bgRect(1000, 1000, 800, 480, 30)
  assert.equal(wide.dw, 800 + 120)
  assert.equal(wide.dh, 480 + 120)
  // 方形源图覆盖 16:9 更宽的目标：按宽度铺，高度被裁
  assert.ok(Math.abs(wide.sw - 1000) < 1e-6)
  assert.ok(wide.sh < 1000)
})

test('immerse 缺省参数：不传 blur/veil 时用 config 定稿值，非法值也回落到定稿值', () => {
  const p = planComposition(3000, 4000, 800, 480, { mode: 'immerse', blurPx: -5, veil: '' })
  assert.equal(p.blurPx, 0, '负 blur 夹到 0（等于不模糊，不报错）')
  assert.ok(typeof p.veil === 'string' && p.veil.length > 0)
  const d = planComposition(3000, 4000, 800, 480, { mode: 'immerse' })
  assert.equal(d.blurPx, 14, '定稿的降采样因子')
  assert.equal(d.veil, 'rgba(0,0,0,0.62)')
})

test('blurSampleSize：降采样尺寸决定虚化强度，不依赖 ctx.filter', () => {
  // 800×480 用 14 倍降采样 → 57×34，放大回来是确定性的双线性模糊
  const s = blurSampleSize(800, 480, 14)
  assert.equal(s.w, 57)
  assert.equal(s.h, 34)
  // 必须比目标小得多，否则等于没模糊
  assert.ok(s.w * 14 >= 800 - 14 && s.w < 800 / 4)

  // blurPx <= 0 表示不虚化：返回目标尺寸，调用方走单遍绘制
  assert.deepEqual(blurSampleSize(800, 480, 0), { w: 800, h: 480 })
  assert.deepEqual(blurSampleSize(800, 480, -3), { w: 800, h: 480 })

  // 极小目标也不能退化成 0/1 像素（drawImage 会抛 InvalidStateError）
  const tiny = blurSampleSize(4, 4, 14)
  assert.ok(tiny.w >= 2 && tiny.h >= 2)
})
