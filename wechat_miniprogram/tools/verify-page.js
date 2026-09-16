#!/usr/bin/env node
/**
 * 第二阶段校验：
 *  1. node --check 全部文件
 *  2. 分别加载「原始备份」与「拆分后」的 index.js，对比 Page 成员集合是否完全一致
 *  3. 逐个成员对比源码（去注释去空行后）是否逐行相同
 *  4. 所有 this.xxx() 调用是否都能在成员集合里找到
 */
const fs = require('fs')
const path = require('path')
const { execFileSync } = require('child_process')
const Module = require('module')

const ROOT = path.resolve(__dirname, '..')
const IDX = path.join(ROOT, 'miniprogram/pages/index/index.js')
const BAK = path.join(ROOT, 'backup_js_20260916/index.js.bak-20260916-1256')
const NODE = process.execPath
let failed = 0
const ok = m => console.log('  ✓ ' + m)
const bad = m => { console.log('  ✗ ' + m); failed += 1 }

console.log('[1] 语法检查')
const files = ['miniprogram/mixins/page-ble.js', 'miniprogram/mixins/page-ota.js',
  'miniprogram/mixins/page-wifi.js', 'miniprogram/mixins/page-sun.js',
  'miniprogram/mixins/page-light.js', 'miniprogram/pages/index/index.js']
files.forEach(f => {
  try { execFileSync(NODE, ['--check', path.join(ROOT, f)], { stdio: 'pipe' }); ok(f) }
  catch (e) { bad(f + ': ' + String(e.stderr || e.message).split('\n')[1]) }
})

console.log('\n[2] 加载并对比 Page 成员集合')
function load(file) {
  const store = {}
  global.wx = new Proxy({
    getStorageSync: k => store[k], setStorageSync: (k, v) => { store[k] = v },
    getSystemInfoSync: () => ({ SDKVersion: '3.0.0' }),
    getSetting: o => o && o.success && o.success({ authSetting: {} })
  }, { get: (t, p) => (p in t ? t[p] : () => {}) })
  let cap = null
  global.Page = o => { cap = o }
  global.getApp = () => ({ globalData: {} })
  const key = require.resolve(file)
  Object.keys(require.cache).forEach(k => { if (k.includes('/miniprogram/')) delete require.cache[k] })
  require(key)
  return cap
}
let oldPage, newPage
// 备份放在包外，相对 require 解析不了 -> 临时拷回 pages/index 下加载，用完即删
const TMP = path.join(ROOT, 'miniprogram/pages/index/__verify_original.js')
fs.copyFileSync(BAK, TMP)
try { oldPage = load(TMP) } catch (e) { bad('原始备份加载失败: ' + e.message) }
try { fs.unlinkSync(TMP) } catch (e) { /* ignore */ }
try { newPage = load(IDX) } catch (e) { bad('拆分后加载失败: ' + e.message) }
if (!oldPage || !newPage) { console.log('\n✗ 无法继续'); process.exit(1) }

const oldKeys = Object.keys(oldPage).sort()
const newKeys = Object.keys(newPage).sort()
ok(`原始 ${oldKeys.length} 个成员 / 拆分后 ${newKeys.length} 个`)
const gone = oldKeys.filter(k => !newKeys.includes(k))
const added = newKeys.filter(k => !oldKeys.includes(k))
if (gone.length) bad('丢失的成员: ' + gone.join(', '))
else ok('无成员丢失')
if (added.length) bad('多出的成员: ' + added.join(', '))
const typeDiff = oldKeys.filter(k => newKeys.includes(k) && typeof oldPage[k] !== typeof newPage[k])
if (typeDiff.length) bad('类型变化: ' + typeDiff.join(', '))
else ok('成员类型一致')

const od = Object.keys(oldPage.data || {}).sort()
const nd = Object.keys(newPage.data || {}).sort()
if (JSON.stringify(od) !== JSON.stringify(nd)) {
  const miss = od.filter(k => !nd.includes(k))
  bad('data 字段变化，缺失: ' + (miss.join(', ') || '（仅新增）'))
} else ok(`data 字段一致（${od.length} 个）`)

console.log('\n[3] 成员源码逐行比对')
const norm = t => t.split('\n').map(s => s.trim()).filter(s => s && !s.startsWith('//') && !s.startsWith('*') && !s.startsWith('/*'))
const srcOf = m => String(m)
let diffCount = 0
oldKeys.forEach(k => {
  const a = norm(srcOf(oldPage[k]))
  const b = norm(srcOf(newPage[k]))
  if (a.length !== b.length) { bad(`${k} 行数不同 ${a.length} vs ${b.length}`); diffCount += 1; return }
  for (let i = 0; i < a.length; i += 1) {
    if (a[i] !== b[i]) { bad(`${k} 第 ${i + 1} 行不同:\n     原: ${a[i]}\n     新: ${b[i]}`); diffCount += 1; return }
  }
})
if (!diffCount) ok(`${oldKeys.length} 个成员源码全部一致`)

console.log('\n[4] this.xxx() 调用可解析性')
const all = fs.readdirSync(path.join(ROOT, 'miniprogram/mixins')).map(f => fs.readFileSync(path.join(ROOT, 'miniprogram/mixins', f), 'utf8')).join('\n')
  + fs.readFileSync(IDX, 'utf8')
const called = new Set()
let m
const cre = /this\.([A-Za-z_$][\w$]*)\s*\(/g
while ((m = cre.exec(all))) called.add(m[1])
// Page 实例自带的框架方法，不算未定义
const PAGE_BUILTIN = new Set(['setData', 'selectComponent', 'selectAllComponents',
  'createSelectorQuery', 'createIntersectionObserver', 'createCanvasContext', 'animate',
  'getTabBar', 'getOpenerEventChannel', 'hasBehavior', 'triggerEvent', 'groupSetData'])
const unresolved = Array.from(called).filter(n => !oldKeys.includes(n) && !PAGE_BUILTIN.has(n))
if (unresolved.length) bad('this.xxx() 找不到定义: ' + unresolved.join(', '))
else ok(`${called.size} 个 this 调用全部有定义`)

console.log('\n[5] mixin 对 utils 的引用完整性')
const UTIL_DIR = path.join(ROOT, 'miniprogram/utils')
const utilExports = new Set()
fs.readdirSync(UTIL_DIR).filter(f => f.endsWith('.js')).forEach(f => {
  const t = fs.readFileSync(path.join(UTIL_DIR, f), 'utf8')
  const em = /module\.exports\s*=\s*\{([\s\S]*?)\}/.exec(t)
  if (em) em[1].split(',').forEach(n => utilExports.add(n.trim()))
})
const targets = files.filter(f => f.includes('mixins')).concat(['miniprogram/pages/index/index.js'])
let missRef = 0
targets.forEach(f => {
  const t = fs.readFileSync(path.join(ROOT, f), 'utf8')
  const imported = new Set()
  const re = /const\s*\{([^}]+)\}\s*=\s*require\(/g
  let mm
  while ((mm = re.exec(t))) mm[1].split(',').forEach(n => imported.add(n.trim()))
  const usedU = new Set()
  const ir = /\b[A-Za-z_$][\w$]*\b/g
  // 去掉 require 块与注释，否则注释里提到的名字会被误判为未引入
  const noReq = t
    .replace(/const\s*\{[^}]+\}\s*=\s*require\([^)]*\)/g, '')
    .replace(/\/\*[\s\S]*?\*\//g, '')
    .replace(/^\s*\/\/.*$/gm, '')
    .replace(/\/\/.*$/g, '')
  while ((mm = ir.exec(noReq))) if (utilExports.has(mm[0])) usedU.add(mm[0])
  const miss = Array.from(usedU).filter(n => !imported.has(n))
  if (miss.length) { bad(`${path.basename(f)} 用到但未引入: ${miss.join(', ')}`); missRef += 1 }
  else ok(`${path.basename(f)} 引用完整（${usedU.size} 个外部符号）`)
})

console.log('\n' + (failed ? `✗ ${failed} 项未通过` : '✓ 全部通过'))
process.exit(failed ? 1 : 0)
