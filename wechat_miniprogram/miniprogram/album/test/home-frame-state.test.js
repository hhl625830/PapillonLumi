/**
 * home-frame-state.test.js — 相框条九态 S0–S8 的回归锁
 *
 * 被测对象：`pages/home/home.js` 的 `resolveFrame(input)`（唯一判定入口）。
 * 设计真源：docs/design/V1.4-小程序相册UI与交互重构.md
 *   §3.1.1 九态表（逐字文案 + 「两处硬规定」）
 *   §7.5  4 态 → 相框条文案的渲染映射（pending/shown/offline/timeout）
 *   §8    AC-13（缩略图永远等于 now_showing，不许乐观替换）、AC-30（失败≠未绑定）
 *
 * 为什么值得单测这一支：整个相框条只有 `frame` 一个数据源，wxml 只读 `frame.*`。
 * 判定顺序塌一格，界面就会**用一句正确的话描述错误的事实**（最典型：把「接口失败」
 * 说成「还没有连接相框」，用户于是去配网 —— H-R2 / AC-30）。这类退化没有异常、
 * 没有日志，只能靠这组用例守住。
 *
 * 断言风格（沿用 `display-state.test.js` / `media-wiring.test.js`）：
 *   · 文案一律 `assert.match` 匹配关键词 —— 整串相等会让每次改标点都红；
 *     只有设计文档定死的逐字标题（S4「没找到之前那台相框」）才用 `assert.equal`；
 *   · `thumb` 只断言「空 / 非空 / 是否包含原始 key」，**不断言完整 URL**：
 *     它会被 `media-url.js` 换成当前探测到的基址，基址在测试环境是可变的。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

/* ---------------------------------------------------------------- 桩
 * home.js 在 require 时就会执行 `Page({...})`，并把 utils/* 一并初始化：
 *   constants.js 顶层读 wx.getAccountInfoSync（派生 ENV）；
 *   format.js / media-url.js 纯逻辑，无 wx 依赖。
 * 所以桩不需要"完整的小程序环境"，只要能撑过模块初始化，且**不能提供**
 * 会改变被测逻辑的返回值（getStorageSync 返回 '' ⇒ 本机无「相框记忆」）。
 */
global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  getStorageSync: () => '',
  setStorageSync: () => {},
  removeStorageSync: () => {},
  request: (opts) => opts.fail(new Error('offline')),
  getSystemInfoSync: () => ({ platform: 'devtools', SDKVersion: '3.0.0' }),
  canIUse: () => true,
  showToast: () => {},
  showLoading: () => {},
  hideLoading: () => {},
  navigateTo: () => {}
}

/** 默认没有 app（页面靠 `getApp()` 读 globalData；null 时走兜底分支，不抛错） */
global.getApp = () => null

let homePage = null
global.Page = (obj) => {
  homePage = obj
}
require('../pages/home/home')

/** 页面实例：只需要 data + setData（本文件不调 setData，但保留以防被测路径用到） */
function makeInstance(patch) {
  const inst = Object.create(homePage)
  inst.data = Object.assign({}, homePage.data, patch || {})
  inst.setData = function (p) {
    Object.keys(p).forEach((k) => {
      this.data[k] = p[k]
    })
  }
  return inst
}

/** 判定入口的薄包装：显式给 displayState 默认 null ⇒ 不读 globalData（用例互相隔离） */
function frameOf(input) {
  const inst = makeInstance()
  const i = Object.assign({ displayState: null }, input || {})
  return inst.resolveFrame(i)
}

const THUMB_KEY = 'h/ab/L2.jpg'
const THUMB = 'http://127.0.0.1:8000/dev/storage?op=get&key=' + THUMB_KEY + '&exp=1765000000&sig=sig1'

/** 一台在线、已经在显示某张照片的设备 */
function onlineDevice(extra) {
  return Object.assign(
    {
      device_id: 'dev-1',
      name: '客厅相框',
      online: true,
      now_showing: { asset_id: 'asset-1', thumb_url: THUMB, since: new Date(Date.now() - 5 * 60000).toISOString() }
    },
    extra || {}
  )
}

/** ds = §7 状态机写进 globalData 的结论（pending|shown|timeout|offline） */
function dsOf(state, assetId) {
  return { assetId: assetId || 'asset-1', state: state, at: Date.now() }
}

/* ================================================================ S8 接口失败 */

test('S8：接口失败只说「连不上服务」，绝不触发未绑定文案（H-R2 / AC-30）', () => {
  const f = frameOf({ error: true })

  assert.equal(f.state, 'S8')
  assert.match(f.line1, /连不上服务/)
  assert.match(f.line2, /下拉|重试/)
  assert.equal(f.thumb, '', 'S8 必须是占位灰，不得沿用上一次的缩略图')
  assert.equal(f.pill, '')
  /* 反向断言：这两句是 S4 的专属文案，出现在 S8 就是把用户引向配网 */
  assert.doesNotMatch(f.line1, /连接相框|没找到/)
})

test('优先级：error 与 loading 同时为真 → S8（不是 S0）', () => {
  const f = frameOf({ error: true, loading: true })

  assert.equal(f.state, 'S8', '接口失败比「数据还没到」更确定，S8 必须排在前')
  assert.notEqual(f.state, 'S0')
  assert.match(f.line1, /连不上服务/)
})

test('优先级：error 与 unbound 同时为真 → S8（失败≠未绑定，S8 排在 S4 之前）', () => {
  const f = frameOf({ error: true, unbound: true, unboundLost: true, lastKnownName: '客厅相框' })

  assert.equal(f.state, 'S8')
  assert.notEqual(f.state, 'S4')
  assert.doesNotMatch(f.line1, /还没有连接相框|没找到之前那台相框/)
})

/* ================================================================ S0 数据未到 */

test('S0：数据未到 → 骨架 + 「相框正在显示」，不出胶囊', () => {
  const f = frameOf({ loading: true })

  assert.equal(f.state, 'S0')
  assert.match(f.line1, /相框|正在显示/)
  assert.equal(f.line2, '', 'S0 不该编造第二行（时间/原因都还没有）')
  assert.equal(f.pill, '')
  assert.equal(f.thumb, '', 'S0 由 wxml 渲染 skeleton，thumb 必须为空')
})

/* ================================================================ S4 未绑定（两个变体） */

test('S4 变体 none：从未连过 → 「还没有连接相框」+ 配网指引', () => {
  const f = frameOf({ unbound: true })

  assert.equal(f.state, 'S4')
  assert.equal(f.variant, 'none')
  assert.equal(f.line1, '还没有连接相框')
  assert.match(f.line2, /连接相框|提示/)
  assert.equal(f.pill, '')
  assert.equal(f.thumb, '')
})

test('S4 变体 lost：本机有记忆 → 逐字「没找到之前那台相框」，且带出那台的**名字**', () => {
  const f = frameOf({ unbound: true, unboundLost: true, lastKnownName: '客厅相框' })

  assert.equal(f.state, 'S4')
  assert.equal(f.variant, 'lost')
  /* 这一句是设计文档 §3.1.1 硬规定 2 定死的，允许整串相等 */
  assert.equal(f.line1, '没找到之前那台相框')
  assert.match(f.line2, /之前连过/)
  assert.match(f.line2, /客厅相框/, '记得名字就必须说出来，否则用户不知道是哪一台')
  assert.equal(f.thumb, '')
})

test('S4 变体 lost 但没有名字：仍给两个动作，不回退成「还没有连接相框」', () => {
  const f = frameOf({ unbound: true, unboundLost: true, lastKnownName: '' })

  assert.equal(f.state, 'S4')
  assert.equal(f.variant, 'lost')
  assert.equal(f.line1, '没找到之前那台相框')
  assert.match(f.line2, /重新确认|新相框/)
  assert.doesNotMatch(f.line1, /还没有连接相框/, '有记忆就不能说「你还没绑」，那是在误导')
})

test('优先级：unbound 与 device 同时存在 → S4（不是 S1/S3）', () => {
  const f = frameOf({ unbound: true, device: onlineDevice() })

  assert.equal(f.state, 'S4', 'devices[] 为空才是未绑定的唯一判据（H-R1），设备对象不能翻案')
  assert.notEqual(f.state, 'S1')
  assert.notEqual(f.state, 'S3')
  assert.equal(f.variant, 'none')
})

/* ================================================================ S3 离线（两条来源） */

test('S3 来源一：device.online === false → 离线是常态，不是错误（H-R5）', () => {
  const f = frameOf({ device: { online: false, now_showing: { asset_id: 'asset-1', thumb_url: THUMB } } })

  assert.equal(f.state, 'S3')
  assert.equal(f.pill, 'offline')
  assert.match(f.line1, /离线/)
  assert.match(f.line2, /联网后|送达/)
  /* 有 now_showing 就照常显示那张（§7.6 边界 2：照片留在相框上） */
  assert.notEqual(f.thumb, '', '离线不是「没有图」，相框上还是那张')
  assert.ok(f.thumb.indexOf(THUMB_KEY) >= 0)
  /* 反向断言：离线态不得把用户引向配网 */
  assert.doesNotMatch(f.line1 + f.line2, /配网|重新连接|密码|配对码/)
})

test('S3 来源二：device 在线但 §7 状态机判为 offline → 同一套 S3 文案', () => {
  const f = frameOf({ device: onlineDevice(), displayState: dsOf('offline') })

  assert.equal(f.state, 'S3')
  assert.equal(f.pill, 'offline')
  assert.match(f.line1, /离线/)
})

test('优先级：device.online === false 且 displayState 为 shown → S3（离线优先于已上屏）', () => {
  const f = frameOf({ device: onlineDevice({ online: false }), displayState: dsOf('shown') })

  assert.equal(f.state, 'S3', '§7.5：offline 是终态。「没换图」在设备离线时是必然，不是故障')
  assert.notEqual(f.state, 'S6')
  assert.match(f.line1, /离线/)
})

/* ================================================================ S5 / S6 / S7 渲染映射 */

test('S5：pending → 「已发送」状态，缩略图**不得**乐观替换（M3 / AC-13）', () => {
  const f = frameOf({ device: onlineDevice(), displayState: dsOf('pending') })

  assert.equal(f.state, 'S5')
  assert.equal(f.line1, '已发送')
  assert.equal(f.line2, '相框联网后会显示')
  assert.equal(f.pill, 'online', 'S5 保留原在线态')
  assert.ok(f.thumb.indexOf(THUMB_KEY) >= 0, 'M3：缩略图永远等于 now_showing，点了按钮也不换')
})

test('S6：shown → 已在相框上', () => {
  const f = frameOf({ device: onlineDevice(), displayState: dsOf('shown') })

  assert.equal(f.state, 'S6')
  assert.equal(f.line1, '已在相框上')
  assert.equal(f.pill, 'online')
  assert.ok(f.thumb.indexOf(THUMB_KEY) >= 0)
})

test('S7：timeout → 「相框还没换图」并引导到照片预览重试', () => {
  const f = frameOf({ device: onlineDevice(), displayState: dsOf('timeout') })

  assert.equal(f.state, 'S7')
  assert.match(f.line1, /还没换图/)
  assert.match(f.line2, /照片预览中重试/)
  assert.equal(f.pill, 'online')
  assert.ok(f.thumb.indexOf(THUMB_KEY) >= 0)
})

/* ======================== V1.7 P0-2：契约新三态的渲染映射 ======================== */

test('accepted → S5「已受理，正在发送」，与 S6「已显示」一眼可分', () => {
  const ds = Object.assign(dsOf('accepted'), {
    text: '已受理，正在发送', tone: 'progress', retryable: false
  })
  const f = frameOf({ device: onlineDevice(), displayState: ds })

  assert.equal(f.state, 'S5')
  assert.match(f.line1, /已受理/)
  assert.doesNotMatch(f.line1, /已显示/)
  assert.equal(f.pill, 'online')
})

test('not_shown + failed → S7 用 verdict 文案且带警示色', () => {
  const ds = Object.assign(dsOf('not_shown'), {
    text: '相框存储已满，无法显示。请清理后重试',
    tone: 'warning', retryable: true, countsAsFailure: true
  })
  const f = frameOf({ device: onlineDevice(), displayState: ds })

  assert.equal(f.state, 'S7')
  assert.equal(f.line1, ds.text)
  assert.match(f.line2, /照片预览中重试/)
  assert.equal(f.variant, 'warning')
})

test('not_shown + ignored → S7 中性提示，不用警示色也不计入失败', () => {
  const ds = Object.assign(dsOf('not_shown'), {
    text: '相框未切换（可能正在浏览，也可能已被更新的操作取代）',
    tone: 'neutral', retryable: true, countsAsFailure: false
  })
  const f = frameOf({ device: onlineDevice(), displayState: ds })

  assert.equal(f.state, 'S7')
  assert.equal(f.line1, ds.text)
  assert.equal(f.variant, '', '中性态不许用警示色')
})

test('browsing → S7 中性提示（固件暂不可达，但契约保留位的映射必须先对齐）', () => {
  const ds = Object.assign(dsOf('browsing'), {
    text: '相框正在浏览，未切换', tone: 'neutral', retryable: true, countsAsFailure: false
  })
  const f = frameOf({ device: onlineDevice(), displayState: ds })

  assert.equal(f.state, 'S7')
  assert.equal(f.line1, '相框正在浏览，未切换')
  assert.equal(f.variant, '')
  assert.notEqual(f.variant, 'warning')
})

/* ================================================================ S1 / S2 在线 */

test('S1：在线且有 now_showing → 相对时间来自 since', () => {
  const f = frameOf({ device: onlineDevice() })

  assert.equal(f.state, 'S1')
  assert.match(f.line1, /正在显示/)
  assert.match(f.line2, /分钟前|小时前|刚刚|月.*日/)
  assert.equal(f.pill, 'online')
  assert.ok(f.thumb.indexOf(THUMB_KEY) >= 0)
})

test('S1：since 缺失时回退到 acked_at / at，不许因为一个字段没来就空着', () => {
  const ackedAt = new Date(Date.now() - 3 * 3600 * 1000).toISOString()
  const byAcked = frameOf({
    device: { online: true, now_showing: { asset_id: 'a1', thumb_url: THUMB, acked_at: ackedAt } }
  })
  assert.equal(byAcked.state, 'S1')
  assert.match(byAcked.line2, /小时前|分钟前|月.*日/)

  const at = new Date(Date.now() - 2 * 60000).toISOString()
  const byAt = frameOf({
    device: { online: true, now_showing: { asset_id: 'a1', thumb_url: THUMB, at: at } }
  })
  assert.equal(byAt.state, 'S1')
  assert.match(byAt.line2, /分钟前|小时前|刚刚/)
})

test('S1：三个时间字段全缺时 line2 必须是空串 —— 不许编造时间', () => {
  const f = frameOf({ device: { online: true, now_showing: { asset_id: 'a1', thumb_url: THUMB } } })

  assert.equal(f.state, 'S1')
  assert.equal(f.line2, '', '没有时间事实就不说时间，宁可少一行')
})

test('S2：在线但从未显示过 → 占位灰 + 「相框还没显示过照片」', () => {
  const f = frameOf({ device: { online: true } })

  assert.equal(f.state, 'S2')
  assert.match(f.line1, /还没显示过/)
  assert.match(f.line2, /预览照片并设为相框当前照片/)
  assert.equal(f.pill, 'online')
  assert.equal(f.thumb, '', 'S2 是占位灰，wxml 会渲染「还没有照片」')
})

/*
 * 回归锁：now_showing 存在但 thumb_url 为空 ≠ 从未显示过。
 *
 * 后端 `household.service.ts` 里 `thumb_url: key ? presignGet(key) : ''` ——
 * L2 转码未完成或已被清理时它就是空串，而 asset_id / since 都在。
 * 曾经用「有没有缩略图 URL」代替「相框显示过没有」，于是对着一个确实有照片的
 * 相框说「还没显示过照片」，还诱导用户再推一张。这是典型的
 * 「用一句正确的话描述了一个错误的事实」。
 */
test('S1：now_showing 有 asset_id 但 thumb_url 为空 → 仍是 S1，绝不说「还没显示过」', () => {
  const f = frameOf({
    device: {
      online: true,
      now_showing: { asset_id: 'asset-no-thumb', thumb_url: '', since: '2026-12-07T08:00:00Z' }
    }
  })

  assert.equal(f.state, 'S1', '有 asset_id 就是「显示过」，缩略图缺失是另一件事')
  assert.doesNotMatch(f.line1, /还没显示过/)
  assert.match(f.line1, /相框正在显示/)
  assert.equal(f.thumb, '', '拿不到缩略图就落占位灰，由 wxml 的 .ph 兜底')
})

test('S1：只有 asset_id、连 since 也没有 → line2 留空，不编造时间', () => {
  const f = frameOf({
    device: { online: true, now_showing: { asset_id: 'asset-x', thumb_url: '' } }
  })

  assert.equal(f.state, 'S1')
  assert.equal(f.line2, '')
})

/* ================================================================ 隔离性 */

test('显式传 displayState: null 时不读 globalData（用例之间不串状态）', () => {
  const prevApp = global.getApp
  global.getApp = () => ({ globalData: { displayState: dsOf('pending') } })
  try {
    const f = frameOf({ device: onlineDevice(), displayState: null })
    assert.equal(f.state, 'S1', 'globalData 里的 pending 不得盖过显式传入的 null')
  } finally {
    global.getApp = prevApp
  }
})
