#!/usr/bin/env node
/**
 * V2 设计令牌换皮：把 index.wxss 里的 v1 冷灰蓝字面值替换为 app.wxss 里已定义的令牌。
 *
 * 用法：
 *   node tools/migrate-tokens.js            # 只报告，不写文件
 *   node tools/migrate-tokens.js --apply    # 实际替换
 *
 * 四条安全设计：
 *   1. **映射表只列中性色与语义色**。灯效 / 行星 / 色盘的鲜艳内容色不在表里，
 *      因此天然不会被碰到（不需要"猜哪里是内容"）。
 *   2. `#ffffff` 逐选择器判断：色盘、亮度环标记、太阳圆点上的白是**内容高光**，
 *      「纯白在浅底≈隐形」是世界观第一条，必须保留。
 *   3. 按**花括号深度**解析（本文件有 @keyframes 与 @media 嵌套块，
 *      朴素正则会把它们写坏），替换时**跳过注释区**（注释里的色值是给人看的说明）。
 *   4. 从后往前替换，保证偏移不漂。
 */
const fs = require('fs')
const path = require('path')

const ROOT = path.resolve(__dirname, '..')
const WXSS = path.join(ROOT, 'miniprogram/pages/index/index.wxss')
const APPLY = process.argv.includes('--apply')

// ---------------------------------------------------------------------------
// 映射表：v1 字面值 -> V2 令牌（依据 V2_MIGRATION_PLAN.md §3）
// ---------------------------------------------------------------------------
const MAPPING = {
  // —— INK 阶梯（深色前景）——
  '#172033': 'var(--color-ink)',
  '#1d2740': 'var(--color-ink)',
  '#0f1626': 'var(--color-ink)',
  '#233756': 'var(--color-ink)',
  '#19263e': 'var(--color-ink)',
  '#2c3156': 'var(--color-ink)',
  '#24304f': 'var(--color-ink)',
  '#2d3557': 'var(--color-ink)',
  '#4a5468': 'var(--ink-64)',
  '#6b7686': 'var(--ink-64)',
  '#697386': 'var(--ink-64)',
  '#3d4a8a': 'var(--ink-64)',
  '#4a5680': 'var(--ink-64)',
  '#7b8493': 'var(--ink-48)',
  '#8a94a6': 'var(--ink-48)',
  '#8d99aa': 'var(--ink-48)',
  '#6a7689': 'var(--ink-48)',
  '#6b7280': 'var(--ink-48)',
  '#8b95a5': 'var(--ink-48)',
  '#a2acba': 'var(--ink-32)',
  '#b9c2cf': 'var(--ink-32)',
  '#c2cad6': 'var(--ink-32)',
  '#b3bcc9': 'var(--ink-32)',

  // —— 浅底与描边 ——
  '#f8fafc': 'var(--color-paper)',
  '#ffffff': 'var(--color-paper-raised)',
  '#f7f9fc': 'var(--color-paper-raised)',
  '#fbfcfe': 'var(--color-paper-raised)',
  '#fbfcff': 'var(--color-paper-raised)',
  '#f6f8fc': 'var(--color-paper-raised)',
  '#f5f7fb': 'var(--color-paper-raised)',
  '#f4f7fb': 'var(--color-paper-deep)',
  '#edf1f6': 'var(--ink-06)',
  '#eef2f7': 'var(--ink-06)',
  '#e9eef5': 'var(--ink-06)',
  '#e8edf4': 'var(--ink-06)',
  '#e4eaf2': 'var(--ink-06)',
  '#e6ecf3': 'var(--ink-06)',
  '#e5ebf2': 'var(--ink-10)',
  '#d5deea': 'var(--ink-18)',

  // —— 语义色 ——
  '#c0392b': 'var(--color-vermilion)',
  '#b43b4a': 'var(--color-vermilion)',
  '#993c1d': 'var(--color-vermilion)',
  '#fdeaec': 'var(--color-paper-deep)',
  '#fff3f5': 'var(--color-paper-deep)',
  '#faece7': 'var(--color-paper-deep)',
  '#1f9d57': 'var(--color-moss)',
  '#127464': 'var(--color-moss)',
  '#eafaf1': 'var(--color-paper-deep)',
  '#854f0b': 'var(--color-ochre)',
  '#faeeda': 'var(--color-paper-deep)',

  // —— 状态语言改写（青蓝 / 青绿 -> 无彩色 + moss / vermilion）——
  // 不是换色值，是执行世界观「无彩色状态灯」：状态改由圆点 + 大写标签表达。
  '#2369b4': 'var(--ink-64)',
  '#2563eb': 'var(--ink-64)',
  '#4c9aff': 'var(--ink-48)',
  '#eef6ff': 'var(--color-paper-deep)',
  '#f1f4ff': 'var(--color-paper-deep)',
  '#e9ecfb': 'var(--color-paper-deep)',
  '#eef1fb': 'var(--color-paper-deep)',
  '#2dcdb5': 'var(--color-moss)',
  '#e8fbf7': 'var(--color-paper-deep)',
  '#bceee5': 'var(--color-paper-deep)',
  '#8fded3': 'var(--color-moss)',
  '#dff8f3': 'var(--color-paper-deep)',
  '#f0fbf8': 'var(--color-paper-deep)',

  // —— 杂色回收：日出/日落按钮上的淡紫（UI 杂色，非内容色）——
  '#eeedfe': 'var(--color-paper-raised)',
  '#fbfaff': 'var(--color-paper-raised)',
  '#3c3489': 'var(--ink-64)'
}

// `#ffffff` 在这些选择器里是**内容高光**，不是面板底 —— 保留纯白
const WHITE_KEEP = /color-wheel|brightness-ring-marker|sun-dot|preview-led|led-dot|scene-dot|palette-swatch|swatch/

// ---------------------------------------------------------------------------
// 花括号深度解析
// ---------------------------------------------------------------------------
function parseBlocks(text) {
  const blocks = []
  const stack = []
  let selStart = 0
  let i = 0
  while (i < text.length) {
    const ch = text[i]
    if (ch === '/' && text[i + 1] === '*') { const e = text.indexOf('*/', i + 2); i = e < 0 ? text.length : e + 2; continue }
    if (ch === '"' || ch === "'") {
      const q = ch; i += 1
      while (i < text.length && text[i] !== q) { if (text[i] === '\\') i += 1; i += 1 }
      i += 1; continue
    }
    if (ch === '{') {
      stack.push({ selector: text.slice(selStart, i).trim().replace(/\s+/g, ' '), bodyStart: i + 1 })
      selStart = i + 1; i += 1; continue
    }
    if (ch === '}') {
      const top = stack.pop()
      if (top) {
        // 只收「叶子」块：体内不再含花括号（颜色都写在叶子里）
        const body = text.slice(top.bodyStart, i)
        if (!/[{}]/.test(body)) {
          blocks.push({
            selector: top.selector,
            path: stack.map(s => s.selector).concat(top.selector).join(' '),
            bodyStart: top.bodyStart,
            body
          })
        }
      }
      selStart = i + 1; i += 1; continue
    }
    i += 1
  }
  return blocks
}

// 在块体内替换，跳过注释区
function replaceInBody(body, mapper) {
  let out = ''
  let i = 0
  while (i < body.length) {
    if (body[i] === '/' && body[i + 1] === '*') {
      const e = body.indexOf('*/', i + 2)
      const end = e < 0 ? body.length : e + 2
      out += body.slice(i, end)   // 注释原样保留
      i = end
      continue
    }
    if (body[i] === '"' || body[i] === "'") {
      const q = body[i]; let j = i + 1
      while (j < body.length && body[j] !== q) { if (body[j] === '\\') j += 1; j += 1 }
      out += body.slice(i, j + 1); i = j + 1; continue
    }
    if (body[i] === '#') {
      const m = /^#[0-9a-fA-F]{3,8}\b/.exec(body.slice(i))
      if (m) { out += mapper(m[0]); i += m[0].length; continue }
    }
    out += body[i]; i += 1
  }
  return out
}

function canon(raw) {
  let hex = raw.toLowerCase()
  if (hex.length === 4) hex = '#' + hex[1] + hex[1] + hex[2] + hex[2] + hex[3] + hex[3]
  if (hex.length === 8) return hex.slice(0, 7) // #rrggbbaa 仅比对 #rrggbb
  return hex
}

// ---------------------------------------------------------------------------
const src = fs.readFileSync(WXSS, 'utf8')
const blocks = parseBlocks(src)

let applied = 0
const perToken = {}
const samples = []

let out = src
blocks.slice().reverse().forEach(b => {
  const keepWhite = WHITE_KEEP.test(b.path)
  const newBody = replaceInBody(b.body, raw => {
    const hex = canon(raw)
    const token = MAPPING[hex]
    if (!token) return raw
    if (hex === '#ffffff' && keepWhite) return raw
    applied += 1
    perToken[raw.toLowerCase()] = (perToken[raw.toLowerCase()] || 0) + 1
    if (samples.length < 400) samples.push(`${b.selector.slice(0, 46).padEnd(48)} ${raw} -> ${token}`)
    return token
  })
  if (newBody !== b.body) out = out.slice(0, b.bodyStart) + newBody + out.slice(b.bodyStart + b.body.length)
})

// 剩余色值统计（同样跳过注释）
const remain = {}
parseBlocks(out).forEach(b => {
  let i = 0
  while (i < b.body.length) {
    if (b.body[i] === '/' && b.body[i + 1] === '*') { const e = b.body.indexOf('*/', i + 2); i = e < 0 ? b.body.length : e + 2; continue }
    if (b.body[i] === '#') {
      const m = /^#[0-9a-fA-F]{3,8}\b/.exec(b.body.slice(i))
      if (m) { const c = canon(m[0]); remain[c] = (remain[c] || 0) + 1; i += m[0].length; continue }
    }
    i += 1
  }
})

console.log('=== 换皮结果 ===')
console.log('规则块总数:', blocks.length, '   替换处数:', applied)
console.log('\n按色值：')
Object.entries(perToken).sort((a, b) => b[1] - a[1]).forEach(([k, v]) => {
  console.log(`  ${k.padEnd(9)} ${String(v).padStart(3)} 处 -> ${MAPPING[canon(k)]}`)
})

console.log('\n=== 未替换色值（' + Object.keys(remain).length + ' 种）===')
Object.entries(remain).sort((a, b) => b[1] - a[1]).forEach(([k, v]) => {
  console.log(`  ${k.padEnd(9)} ${String(v).padStart(3)} 处`)
})

if (process.argv.includes('--verbose')) {
  console.log('\n=== 逐处明细 ===')
  samples.forEach(s => console.log('  ' + s))
}

if (APPLY) {
  // 括号平衡自检，防止写坏
  const d = (out.match(/\{/g) || []).length - (out.match(/\}/g) || []).length
  if (d !== 0) { console.error('\n✗ 花括号不平衡，拒绝写入'); process.exit(1) }
  fs.writeFileSync(WXSS, out)
  console.log('\n✓ 已写入', path.relative(ROOT, WXSS))
} else {
  console.log('\n（未写文件。加 --apply 生效）')
}
