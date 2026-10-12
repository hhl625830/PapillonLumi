/**
 * 模块符号完整性扫描：找出"用了但既没在本文件定义、也没 require 进来"的标识符。
 *
 * 起因：2026-10-09 修的真凶。`MODE_TEXT_BY_COMMAND` 定义在 pages/index/index.js
 * 的 Page() **之后**，而实际使用者是 mixins/page-ble.js —— 两个文件是独立的模块
 * 作用域，page-ble.js 里直接写这个标识符就是裸的未定义变量，运行时抛
 * ReferenceError。它恰好出现在 wx.showToast() 里、writeCommandToTargets() **之前**，
 * 于是每次点九宫格都在发命令之前中断：UI 乐观更新照做，命令一个字节都没出手机，
 * 表现为"九宫格点了设备没反应"。
 *
 * 这类问题编译器抓不到（不是语法错）、现有 verify-split.js 也抓不到（它只校验
 * index.js 主体引用的符号，不进 mixin 内部），只能靠运行时报错才暴露。本脚本用
 * 静态扫描堵住这个洞。
 *
 * 运行：node scripts/verify-module-symbols.js
 */
const fs = require('fs')
const path = require('path')

const ROOT = path.join(__dirname, '..', 'miniprogram')

/* 剥离注释与字符串字面量，但**保留模板串里的 ${...}** —— 那里面的标识符是真实
 * 引用。本次 bug 的那处引用就写在模板串里，早期版本直接整串剥离会漏检。 */
function stripCommentsAndStrings(src) {
  let out = ''
  for (let i = 0; i < src.length; i++) {
    const c = src[i]
    if (c === '/' && src[i + 1] === '/') {
      const nl = src.indexOf('\n', i)
      i = nl < 0 ? src.length : nl
      continue
    }
    if (c === '/' && src[i + 1] === '*') {
      const e = src.indexOf('*/', i + 2)
      i = e < 0 ? src.length : e + 1
      continue
    }
    if (c === "'" || c === '"') {
      for (i++; i < src.length; i++) {
        if (src[i] === '\\') { i++; continue }
        if (src[i] === c) break
      }
      continue
    }
    if (c === '`') {
      i++
      let depth = 0
      while (i < src.length) {
        if (src[i] === '\\') { i += 2; continue }
        if (src[i] === '$' && src[i + 1] === '{') { depth++; i += 2; continue }
        if (src[i] === '}' && depth > 0) { depth--; i++; continue }
        if (depth === 0 && src[i] === '`') break
        if (depth > 0) out += src[i]
        i++
      }
      continue
    }
    out += c
  }
  return out
}

const BUILTINS = new Set([
  'NaN', 'Infinity', 'Math', 'JSON', 'Number', 'String', 'Boolean', 'Object', 'Array',
  'Date', 'Error', 'RegExp', 'Set', 'Map', 'Promise', 'Symbol', 'Function',
  'ArrayBuffer', 'Uint8Array', 'Uint16Array', 'Int16Array', 'Int32Array', 'Uint32Array',
  'DataView', 'Intl', 'undefined', 'null', 'true', 'false'
])

function collectFiles(dir, acc = []) {
  fs.readdirSync(dir, { withFileTypes: true }).forEach(entry => {
    const full = path.join(dir, entry.name)
    if (entry.isDirectory()) {
      if (entry.name !== 'node_modules' && entry.name !== '__tests__') collectFiles(full, acc)
    } else if (entry.name.endsWith('.js')) {
      acc.push(full)
    }
  })
  return acc
}

// 本文件里"有定义"的名字：声明 + require 解构/赋值
function definedNames(code) {
  const names = new Set()
  const decl = /(?:const|let|var)\s+([A-Za-z_$][\w$]*)\s*=/g
  let m
  while ((m = decl.exec(code))) names.add(m[1])
  const fn = /function\s+([A-Za-z_$][\w$]*)/g
  while ((m = fn.exec(code))) names.add(m[1])
  // const { A, B, C } = require('...')
  const destructure = /const\s*\{([^}]*)\}\s*=\s*require/g
  while ((m = destructure.exec(code))) {
    m[1].split(',').forEach(part => {
      const name = part.split(':').pop().trim()
      if (name) names.add(name)
    })
  }
  // const x = require('...')  /  const x = require('...').y
  const single = /const\s+([A-Za-z_$][\w$]*)\s*=\s*require/g
  while ((m = single.exec(code))) names.add(m[1])
  return names
}

const files = collectFiles(ROOT)
let unresolvedTotal = 0

files.forEach(file => {
  const raw = fs.readFileSync(file, 'utf8')
  const code = stripCommentsAndStrings(raw)
  const defined = definedNames(code)

  const used = new Set()
  // ⚠️ 必须排除紧跟在 `.` 后面的匹配：`item.RSSI` / `session.SSID` 是**属性名**，
  //    不是裸标识符引用，早期正则把它们全报成未解析符号（6 条误报）。
  //    同理排除后跟 `:` 的（`RSSI: device.RSSI || 0` 里的键名也是属性，不是引用）。
  const re = /(?<![.\w$])([A-Z][A-Z0-9_]{2,})\b(?!\s*:)/g
  let m
  while ((m = re.exec(code))) used.add(m[1])

  const unresolved = [...used].filter(name => !defined.has(name) && !BUILTINS.has(name))
  if (unresolved.length) {
    unresolvedTotal += unresolved.length
    console.log(`  FAIL ${path.relative(ROOT, file)}`)
    unresolved.forEach(name => console.log(`         ↳ ${name}`))
  }
})

if (unresolvedTotal === 0) {
  console.log(`\n✓ 全部 ${files.length} 个 JS 文件的模块符号都自洽（无跨文件未导入引用）`)
} else {
  console.log(`\n结果: ${unresolvedTotal} 个未解析符号 FAIL`)
}
process.exit(unresolvedTotal === 0 ? 0 : 1)
