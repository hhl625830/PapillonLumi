#!/usr/bin/env node
/**
 * 分析 pages/index/index.js 的顶层声明与依赖关系，为拆分做准备。
 *
 * 用法：node tools/analyze-index.js [--emit]
 *   --emit 时按 GROUP 配置写出 utils 下的模块文件，并打印 index.js 需要的 require 清单。
 */
const fs = require('fs')
const path = require('path')

const ROOT = path.resolve(__dirname, '..')
const SRC = path.join(ROOT, 'miniprogram/pages/index/index.js')
const lines = fs.readFileSync(SRC, 'utf8').split('\n')

// Page({ 的行号（1-based）之前的都是模块级声明
const pageLine = lines.findIndex(l => /^Page\(\{/.test(l)) + 1
if (!pageLine) throw new Error('找不到 Page({')

const DECL_RE = /^(?:const|let|var)\s+([A-Za-z_$][\w$]*)|^(?:const|let|var)\s*\{|^(?:async\s+)?function\s+([A-Za-z_$][\w$]*)/
const BUILTINS = new Set([
  'Object', 'Array', 'String', 'Number', 'Math', 'Date', 'JSON', 'Promise', 'RegExp',
  'Boolean', 'Error', 'Set', 'Map', 'wx', 'console', 'setTimeout', 'setInterval',
  'clearTimeout', 'clearInterval', 'requestAnimationFrame', 'parseInt', 'parseFloat',
  'isNaN', 'NaN', 'Infinity', 'undefined', 'null', 'true', 'false', 'module', 'require',
  'globalThis', 'encodeURIComponent', 'decodeURIComponent'
])

function isComment(l) { return /^\s*(\/\/|\/\*|\*)/.test(l) }

// 1) 收集顶层声明
const decls = []
for (let i = 0; i < pageLine - 1; i += 1) {
  const m = DECL_RE.exec(lines[i])
  if (!m) continue
  let name = m[1] || m[2]
  if (!name) {
    // const { a, b } = require(...) 形式：名字取解构内容
    const block = lines.slice(i, i + 12).join(' ')
    const dm = /\{\s*([^}]+)\}/.exec(block)
    name = dm ? dm[1].split(',').map(s => s.trim()).filter(Boolean).join('|') : 'DESTRUCTURE@' + (i + 1)
  }
  // 向上吞掉紧邻的注释块
  let start = i
  while (start - 1 >= 0 && isComment(lines[start - 1])) start -= 1
  decls.push({ name, start: start + 1, end: null, codeStart: i + 1 })
}
decls.forEach((d, idx) => {
  const next = decls[idx + 1]
  let end = (next ? next.start : pageLine) - 1
  while (end > d.codeStart && lines[end - 1].trim() === '') end -= 1
  d.end = end
})

const allNames = new Set()
decls.forEach(d => d.name.split('|').forEach(n => allNames.add(n)))

// 2) 计算每个声明引用了哪些其它顶层名
const IDENT_RE = /\b[A-Za-z_$][\w$]*\b/g
decls.forEach(d => {
  const body = lines.slice(d.codeStart - 1, d.end).join('\n')
  const refs = new Set()
  let m
  while ((m = IDENT_RE.exec(body))) {
    const id = m[0]
    if (allNames.has(id) && !BUILTINS.has(id)) refs.add(id)
  }
  d.name.split('|').forEach(n => refs.delete(n))
  d.refs = Array.from(refs)
})

// 3) Page 主体引用了哪些顶层名
const pageBody = lines.slice(pageLine - 1).join('\n')
const pageRefs = new Set()
let m
while ((m = IDENT_RE.exec(pageBody))) {
  const id = m[0]
  if (allNames.has(id) && !BUILTINS.has(id)) pageRefs.add(id)
}

if (process.argv.includes('--graph')) {
  decls.forEach(d => {
    console.log(`${String(d.start).padStart(4)}-${String(d.end).padEnd(4)} ${d.name.slice(0, 40).padEnd(42)} -> ${d.refs.join(', ')}`)
  })
  console.log('\n=== 顶层声明总数:', decls.length, '名称总数:', allNames.size, '===')
  console.log('=== Page 主体引用的顶层名 (', pageRefs.size, '):', Array.from(pageRefs).sort().join(' ') )
  return
}

// 4) 分组：先按引用做连通分量，粗看结构
const parent = new Map()
const find = x => { while (parent.get(x) !== x) { parent.set(x, parent.get(parent.get(x))); x = parent.get(x) } return x }
const union = (a, b) => { const ra = find(a), rb = find(b); if (ra !== rb) parent.set(ra, rb) }
allNames.forEach(n => parent.set(n, n))
decls.forEach(d => {
  const names = d.name.split('|')
  names.forEach(n => d.refs.forEach(r => union(n, r)))
})
const comps = new Map()
allNames.forEach(n => {
  const r = find(n)
  if (!comps.has(r)) comps.set(r, [])
  comps.get(r).push(n)
})
console.log('=== 连通分量（同一分量内的名字互相纠缠，必须同文件或显式导出）===')
Array.from(comps.values())
  .map(c => c.sort())
  .sort((a, b) => b.length - a.length)
  .forEach(c => console.log(`[${c.length}] ${c.join(', ')}`))
