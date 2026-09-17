#!/usr/bin/env node
/**
 * 拆分后的校验：
 *  1. node --check 语法
 *  2. 用 mock 的 wx / Page 真实 require 一次 index.js，确认模块图能加载、没有循环依赖残留
 *  3. 静态扫描 Page 主体引用到的「旧模块级符号」，逐个确认已经出现在头部的 require 里
 */
const fs = require('fs')
const path = require('path')
const { execFileSync } = require('child_process')

const ROOT = path.resolve(__dirname, '..')
const UTILS = path.join(ROOT, 'miniprogram/utils')
const IDX = path.join(ROOT, 'miniprogram/pages/index/index.js')
const NODE = process.execPath
let failed = 0
const ok = m => console.log('  ✓ ' + m)
const bad = m => { console.log('  ✗ ' + m); failed += 1 }

// --- 1. 语法 -----------------------------------------------------------------
console.log('[1] 语法检查')
const files = fs.readdirSync(UTILS).filter(f => f.endsWith('.js')).map(f => path.join(UTILS, f)).concat([IDX])
files.forEach(f => {
  try {
    execFileSync(NODE, ['--check', f], { stdio: 'pipe' })
  } catch (e) {
    bad(path.basename(f) + ' 语法错误: ' + String(e.stderr || e.message).split('\n').slice(0, 3).join(' '))
    return
  }
  ok(path.relative(ROOT, f))
})

// --- 2. 真实加载 -------------------------------------------------------------
console.log('\n[2] 模块加载（mock wx / Page）')
const store = {}
global.wx = new Proxy({
  getStorageSync: k => store[k],
  setStorageSync: (k, v) => { store[k] = v },
  removeStorageSync: k => { delete store[k] },
  getSystemInfoSync: () => ({ SDKVersion: '3.0.0', platform: 'devtools' }),
  getSetting: o => o && o.success && o.success({ authSetting: {} }),
  onBLEConnectionStateChange: () => {},
  openBluetoothAdapter: o => o && o.fail && o.fail({ errMsg: 'mock' })
}, { get: (t, p) => (p in t ? t[p] : () => {}) })
let captured = null
global.Page = obj => { captured = obj }
global.getApp = () => ({ globalData: {} })
global.App = () => {}
global.Component = () => {}
try {
  delete require.cache[require.resolve(IDX)]
  require(IDX)
  ok('index.js 加载成功，Page 已注册')
} catch (e) {
  bad('index.js 加载失败: ' + e.message)
}
if (captured) {
  const methods = Object.keys(captured).filter(k => typeof captured[k] === 'function')
  ok(`Page 方法 ${methods.length} 个，data 字段 ${Object.keys(captured.data || {}).length} 个`)
} else {
  bad('Page 未注册')
}

// --- 3. 符号完整性 -----------------------------------------------------------
console.log('\n[3] Page 主体符号完整性')
const src = fs.readFileSync(IDX, 'utf8')
const lines = src.split('\n')
const pageLine = lines.findIndex(l => /^Page\((?:Object\.assign\()?{\s*$/.test(l)) + 1
if (!pageLine) {
  bad('找不到 Page(Object.assign({')
  process.exit(1)
}
const head = lines.slice(0, pageLine - 1).join('\n')
const body = lines.slice(pageLine - 1).join('\n')

function stripComments(text) {
  let out = ''
  let quote = null
  for (let i = 0; i < text.length; i += 1) {
    const c = text[i]
    const n = text[i + 1]
    if (quote) {
      out += c
      if (c === '\\') {
        out += n || ''
        i += 1
        continue
      }
      if (c === quote) quote = null
      continue
    }
    if (c === '"' || c === "'" || c === '`') {
      quote = c
      out += c
      continue
    }
    if (c === '/' && n === '/') {
      while (i < text.length && text[i] !== '\n') i += 1
      out += '\n'
      continue
    }
    if (c === '/' && n === '*') {
      i += 2
      while (i < text.length && !(text[i] === '*' && text[i + 1] === '/')) i += 1
      i += 1
      continue
    }
    out += c
  }
  return out
}

// 头部 require 进来的所有名字
const imported = new Set()
const re = /const\s*\{([^}]+)\}\s*=\s*require\(/g
let m
while ((m = re.exec(head))) m[1].split(',').forEach(n => imported.add(n.trim()))
// 头部自己声明的
const re2 = /^(?:const|function)\s+([A-Za-z_$][\w$]*)/gm
while ((m = re2.exec(head))) imported.add(m[1])

// 所有新模块导出的名字
const exported = new Set()
fs.readdirSync(UTILS).filter(f => f.endsWith('.js')).forEach(f => {
  const t = fs.readFileSync(path.join(UTILS, f), 'utf8')
  const em = /module\.exports\s*=\s*\{([^}]+)\}/.exec(t)
  if (em) em[1].split(',').forEach(n => exported.add(n.trim()))
})

// Page 主体里用到、且属于「被导出符号」的名字，必须已在头部引入
const used = new Set()
const ir = /\b[A-Za-z_$][\w$]*\b/g
const bodyWithoutComments = stripComments(body)
while ((m = ir.exec(bodyWithoutComments))) if (exported.has(m[0])) used.add(m[0])
const missing = Array.from(used).filter(n => !imported.has(n))
if (missing.length) bad('Page 主体用到但未引入: ' + missing.join(', '))
else ok(`Page 主体引用的 ${used.size} 个外部符号全部已引入`)

// 反向：头部引入了但 Page 主体根本没用的（可清理）
const unused = Array.from(imported).filter(n => exported.has(n) && !used.has(n))
console.log('\n统计：')
console.log('  新模块导出符号总数:', exported.size)
console.log('  Page 主体实际引用  :', used.size)
if (unused.length) console.log('  （已引入但 Page 未直接用，仍保留以兼容后续改动）:', unused.join(', '))

console.log('\n' + (failed ? `✗ ${failed} 项未通过` : '✓ 全部通过'))
process.exit(failed ? 1 : 0)
