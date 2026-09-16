#!/usr/bin/env node
/**
 * 换皮前后对比度审计。
 *
 * 换皮最危险的后果不是"变丑"，是**文字和底变得太接近、读不出来**——
 * 而这在缩略图里看不出来。本脚本把每条 `color:` 声明解析成实际色值，
 * 与其所在规则的底色（无底色则按页面底 var(--color-paper) 计）算 WCAG 对比度，
 * 并与换皮前**逐条对比**，报出所有对比度下降的项。
 *
 * 用法：node tools/contrast-audit.js [beforePath] [afterPath]
 */
const fs = require('fs')
const path = require('path')

const ROOT = path.resolve(__dirname, '..')
const AFTER = process.argv[3] || path.join(ROOT, 'miniprogram/pages/index/index.wxss')
const BEFORE = process.argv[2] || '/tmp/index.wxss.before'
const APP = path.join(ROOT, 'miniprogram/app.wxss')

// ---- 令牌表 ---------------------------------------------------------------
const vars = {}
{
  const t = fs.readFileSync(APP, 'utf8')
  const re = /(--[\w-]+)\s*:\s*([^;]+);/g
  let m
  while ((m = re.exec(t))) vars[m[1]] = m[2].trim()
}
function resolveVar(v, depth = 0) {
  if (!v || typeof v !== 'string') return null
  if (depth > 6) return null
  const m = /^var\(\s*(--[\w-]+)\s*\)$/.exec(v.trim())
  if (!m) return v.trim()
  const next = vars[m[1]]
  return next ? resolveVar(next, depth + 1) : null
}

// ---- 颜色解析 -------------------------------------------------------------
function parseColor(str) {
  if (!str) return null
  const s = str.trim()
  let m = /^#([0-9a-fA-F]{3})$/.exec(s)
  if (m) return [1, 2, 3].map(i => parseInt(m[1][i] + m[1][i], 16))
  m = /^#([0-9a-fA-F]{6})$/.exec(s)
  if (m) return [0, 2, 4].map(i => parseInt(m[1].slice(i, i + 2), 16))
  m = /^rgba?\(\s*([\d.]+)[,\s]+([\d.]+)[,\s]+([\d.]+)(?:[,\s/]+([\d.]+))?/.exec(s)
  if (m) return [+m[1], +m[2], +m[3]]
  return null
}
const lum = c => {
  const f = v => { v /= 255; return v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4) }
  return 0.2126 * f(c[0]) + 0.7152 * f(c[1]) + 0.0722 * f(c[2])
}
function contrast(fg, bg) {
  const a = lum(fg), b = lum(bg)
  return ((Math.max(a, b) + 0.05) / (Math.min(a, b) + 0.05))
}

// ---- 解析规则（花括号深度，@media/@keyframes 安全）------------------------
function parseBlocks(text) {
  const out = []
  const stack = []
  let selStart = 0, i = 0
  while (i < text.length) {
    const ch = text[i]
    if (ch === '/' && text[i + 1] === '*') { const e = text.indexOf('*/', i + 2); i = e < 0 ? text.length : e + 2; continue }
    if (ch === '{') { stack.push({ sel: text.slice(selStart, i).trim().replace(/\s+/g, ' '), bs: i + 1 }); selStart = i + 1; i += 1; continue }
    if (ch === '}') {
      const top = stack.pop()
      if (top) {
        const body = text.slice(top.bs, i)
        if (!/[{}]/.test(body)) out.push({ sel: top.sel, path: stack.map(s => s.sel).concat(top.sel).join(' '), body })
      }
      selStart = i + 1; i += 1; continue
    }
    i += 1
  }
  return out
}

function collect(file) {
  const text = fs.readFileSync(file, 'utf8')
  const map = {}
  parseBlocks(text).forEach(b => {
    const decl = {}
    b.body.split(';').forEach(d => {
      const k = /^\s*([\w-]+)\s*:/.exec(d)
      if (k) decl[k[1]] = d.slice(k[0].length).trim()
    })
    const fgRaw = decl['color']
    if (!fgRaw) return
    const fg = parseColor(resolveVar(fgRaw))
    if (!fg) return
    let bgRaw = decl['background-color'] || decl['background']
    // 渐变底、半透明底都取不到"实色底" -> 视作无自设底（半透明的实底通常压在深色板块上）
    if (bgRaw && /gradient/.test(bgRaw)) bgRaw = null
    if (bgRaw && /rgba\([^)]*,\s*(0?\.\d+|0)\s*\)/.test(bgRaw)) bgRaw = null
    const ownBg = parseColor(resolveVar(bgRaw))
    const bg = ownBg || parseColor(resolveVar('var(--color-paper)'))
    if (!bg) return
    // 可信度判定：只有当「自设了底色」或「文字是深色」时，算出的对比度才有意义。
    // 浅色文字 + 无自设底 = 它其实落在父级深色板块上（本文件有大量这种：日出/日落卡、
    // OTA 实时头、蝴蝶舞台），按纸面底算会得到一堆 1.0x:1 的假警报。
    const verifiable = !!ownBg || lum(fg) < 0.45
    const fs_ = /([\d.]+)rpx/.exec(decl['font-size'] || '')
    const px = fs_ ? parseFloat(fs_[1]) / 2 : null // 750rpx = 375pt，1rpx = 0.5pt
    map[b.path + '|' + fgRaw] = { sel: b.sel, fg, bg, ratio: contrast(fg, bg), px, fgRaw, bgRaw, verifiable, disabled: /\[disabled\]/.test(b.path) }
  })
  return map
}

const before = collect(BEFORE)
const after = collect(AFTER)

const rows = Object.keys(after).map(k => {
  const a = after[k]
  const b = before[k]
  return { key: k, ...a, beforeRatio: b ? b.ratio : null }
})

const PAPER = parseColor(resolveVar('var(--color-paper)'))

const checked = rows.filter(r => r.verifiable && !r.disabled)
const unver = rows.filter(r => !r.verifiable)
const dis = rows.filter(r => r.disabled)

console.log('=== 换皮后：对比度低于阈值的文字（仅可信项）===')
console.log('（阈值：大字号 <3.0 / 小字号 <3.5 —— 项目已记 OCHRE 2.4:1 禁小字、MOSS 3.9:1 限大字）\n')
let low = 0
checked.filter(r => r.ratio < (r.px && r.px >= 40 ? 3.0 : 3.5))
  .sort((a, b) => a.ratio - b.ratio)
  .forEach(r => {
    low += 1
    const size = r.px ? r.px.toFixed(0) + 'pt' : '—'
    console.log(`  ${r.ratio.toFixed(2)}:1  ${size.padStart(5)}  ${r.sel.slice(0, 48)}`)
    console.log(`            ${r.fgRaw}  on  ${r.bgRaw || 'var(--color-paper)'}`)
  })
if (!low) console.log('  （无）')

console.log('\n=== 换皮导致的对比度下降（>0.3，仅可信项）===')
const drops = checked.filter(r => r.beforeRatio !== null && r.beforeRatio - r.ratio > 0.3)
  .sort((a, b) => (b.beforeRatio - b.ratio) - (a.beforeRatio - a.ratio))
if (!drops.length) console.log('  （无）')
drops.forEach(r => {
  console.log(`  ${r.beforeRatio.toFixed(2)} -> ${r.ratio.toFixed(2)}  (${(r.ratio - r.beforeRatio).toFixed(2)})  ${r.sel.slice(0, 44)}`)
})

console.log('\n=== 未能自动验证的项（浅色文字，底由父级深色板块决定）===')
console.log(`  共 ${unver.length} 条 —— 它们的对比度取决于父级板块，需要在渲染图里确认。`)
unver.slice(0, 6).forEach(r => console.log(`    · ${r.sel.slice(0, 52)}  ${r.fgRaw}`))

console.log('\n=== 禁用态（低对比是有意为之）===')
console.log(`  共 ${dis.length} 条：` + dis.slice(0, 8).map(r => r.sel.slice(0, 30)).join(' / '))

console.log('\n=== 统计 ===')
console.log('  文字规则总数:', rows.length, ` (可信 ${checked.length} / 未验证 ${unver.length} / 禁用态 ${dis.length})`)
console.log('  可信项中低于阈值:', low)
console.log('  对比度下降:', drops.length)
if (checked.length) {
  console.log('  可信项平均对比度: ' + (checked.reduce((a, r) => a + r.ratio, 0) / checked.length).toFixed(2) + ':1'
    + '   换皮前: ' + (checked.filter(r => r.beforeRatio !== null).reduce((a, r) => a + r.beforeRatio, 0) / checked.filter(r => r.beforeRatio !== null).length).toFixed(2) + ':1')
}
