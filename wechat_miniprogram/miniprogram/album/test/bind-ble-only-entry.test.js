/**
 * bind-ble-only-entry.test.js — 连接入口收敛为「蓝牙一键」唯一入口
 *
 * 产品决定（2026-12-05）：相册连接方式收敛为「蓝牙一键」唯一入口。
 * 扫码配网（startQrScan / submitWifiScan）函数仍保留在 bind.js（避免误删引发其它
 * 引用报错），但 wxml 里不得再出现 startQrScan 的 bindtap，也不得再出现
 * 「扫码连接（推荐）」文案——用户只看到「用蓝牙连接」一个按钮。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')
const fs = require('node:fs')
const path = require('node:path')

const WXML = fs.readFileSync(
  path.join(__dirname, '..', 'pages', 'bind', 'bind.wxml'),
  'utf8'
)

test('entry 保留「用蓝牙连接」入口（bindtap=startBle）', () => {
  assert.match(WXML, /bindtap="startBle"/)
})

test('wxml 不得再有扫码入口（无 bindtap=startQrScan）', () => {
  assert.doesNotMatch(WXML, /bindtap="startQrScan"/)
})

test('wxml 不得再出现「扫码连接（推荐）」文案', () => {
  assert.doesNotMatch(WXML, /扫码连接（推荐）/)
})

test('版本戳升到 v6，确认真机跑的是修复后的新包', () => {
  assert.match(WXML, /配网组件 v6/)
})
