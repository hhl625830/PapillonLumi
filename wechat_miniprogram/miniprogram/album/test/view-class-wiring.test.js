/**
 * view-class-wiring.test.js — 「数据字段 → 视图 class」的接线回归（C-2 返工）
 *
 * 只验**接线存在**，不验像素：
 *   - home 的 `tone === 'warning'` 必须落到 `frame.variant='warning'`，
 *     且 `home.wxml` 有 `is-warning` class 绑定、`home.wxss` 有对应样式规则；
 *   - preview 的 `verdict.tone` 必须写进 `data.btnTone`，`preview.wxml` 有
 *     `pv-primary-warning` class 绑定、`preview.wxss` 有样式规则。
 *
 * 行为层的映射（`not_shown + failed → variant='warning'`）由
 * `home-frame-state.test.js` 覆盖，这里只锁视图层不被"忘了加 class"悄悄漏掉。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')
const fs = require('node:fs')
const path = require('node:path')

const ROOT = path.resolve(__dirname, '..')
const read = (rel) => fs.readFileSync(path.join(ROOT, rel), 'utf8')

test('home.wxml 有 is-warning class 绑定（variant===\'warning\' 时可见差异）', () => {
  const wxml = read('pages/home/home.wxml')
  assert.match(wxml, /frame-card\s*\{\{frame\.variant === 'warning' \? 'is-warning' : ''\}\}/, wxml)
})

test('home.wxss 有 .frame-card.is-warning 样式规则（用语义变量，不硬编码色值）', () => {
  const wxss = read('pages/home/home.wxss')
  assert.match(wxss, /\.frame-card\.is-warning\s*\{/, wxss)
  assert.match(wxss, /var\(--warning\)/, '警示样式必须走语义变量 --warning')
  assert.doesNotMatch(wxss, /\.frame-card\.is-warning\s*\{[^}]*#[0-9a-fA-F]{3,8}/, '不许在警示规则里硬编码色值')
})

test('home.js 把 tone===\'warning\' 映射成 frame.variant=\'warning\'', () => {
  const js = read('pages/home/home.js')
  assert.match(js, /ds\.tone === 'warning' \? 'warning' : ''/, js)
})

test('preview.js 把 verdict.tone 写入 data.btnTone（不参与判定，只驱动 class）', () => {
  const js = read('pages/preview/preview.js')
  assert.match(js, /btnTone:\s*\(verdict && verdict\.tone\) \|\| ''/, js)
  assert.match(js, /btnTone:\s*''/, 'data 里要有 btnTone 默认空串')
})

test('preview.wxml 有 pv-primary-warning class 绑定', () => {
  const wxml = read('pages/preview/preview.wxml')
  assert.match(wxml, /btnTone === 'warning' \? 'pv-primary-warning' : ''/, wxml)
})

test('preview.wxss 有 .pv-primary-warning 样式规则（语义变量）', () => {
  const wxss = read('pages/preview/preview.wxss')
  assert.match(wxss, /\.pv-primary-warning\s*\{/, wxss)
  assert.match(wxss, /var\(--warning\)/, '警示样式必须走语义变量 --warning')
})
