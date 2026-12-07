/**
 * settings-duplicates.test.js — 设置页「检查重复照片」的逐组确认流程
 *
 * V1.4 §3.5：gallery 页删除后，重复照片确认的唯一归口是设置 → 照片维护。
 * 这段逻辑从 gallery.js 原样迁入，但迁入时修了两处会让用户困惑的行为：
 *
 *   1. 旧代码点「取消」是 `if (!res.confirm) return` —— 跳过一组等于
 *      静默退出整个流程，后面还有 5 组也不会再问。现在必须继续下一组。
 *   2. 组内没有可删项（keep_advice 缺失/不在组内）时不再弹一个
 *      「删除其余 0 张」的空 modal，直接跳下一组。
 *
 * 另外锁住防重入：并发进两次会同时弹两个 modal，用户点完第一个
 * 第二个才出现，看起来像"删了还问一遍"。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

/* ---- wx 桩：页面模块 require 时就会跑 versionText() 并注册 Page ---- */
const modalCalls = []
const toastCalls = []
let modalAnswers = []

global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  getStorageSync: () => '',
  setStorageSync: () => {},
  removeStorageSync: () => {},
  request: (opts) => opts.fail(new Error('offline')),
  getSystemInfoSync: () => ({ platform: 'devtools', SDKVersion: '3.0.0' }),
  canIUse: () => true,
  showToast: (o) => toastCalls.push(o && o.title),
  showModal: (o) => {
    modalCalls.push({ title: o.title, content: o.content, confirmText: o.confirmText })
    const answer = modalAnswers.length ? modalAnswers.shift() : { confirm: true }
    /* 同步回调：本流程是「一次弹一个」，同步能最直接地暴露递归错乱 */
    if (typeof o.success === 'function') o.success(answer)
  },
  navigateTo: () => {},
  reLaunch: () => {}
}
global.getApp = () => null

const pages = {}
global.Page = (obj) => {
  pages.pending = obj
}

const settings = (() => {
  require('../pages/settings/settings')
  const p = pages.pending
  pages.pending = null
  return p
})()

/** 造一个最小实例：只给流程需要的东西，refresh/load 用桩顶掉 */
function makeInstance(overrides) {
  const inst = Object.create(settings)
  inst.data = Object.assign({}, settings.data)
  inst.setData = function (patch) {
    Object.assign(this.data, patch)
  }
  inst.load = () => {}
  inst._dupBusy = true
  Object.assign(inst, overrides || {})
  return inst
}

function reset() {
  modalCalls.length = 0
  toastCalls.length = 0
  modalAnswers = []
}

test('点「跳过这组」会继续问下一组，不再静默退出整个流程', () => {
  reset()
  const groups = [
    { asset_ids: ['a', 'b'], keep_advice: ['a', 'b'] },
    { asset_ids: ['c', 'd'], keep_advice: ['c', 'd'] }
  ]
  modalAnswers = [{ confirm: false }, { confirm: false }]
  const inst = makeInstance()
  inst.confirmDuplicateGroup(groups, 0)

  assert.equal(modalCalls.length, 2, '跳过第一组后必须仍然问第二组')
  assert.match(modalCalls[1].content, /2 张/)
  assert.equal(inst._dupBusy, false, '流程走完必须释放防重入锁')
})

test('组内没有可删项时直接跳下一组，不弹「删除其余 0 张」的空弹窗', () => {
  reset()
  const groups = [
    { asset_ids: ['a', 'b'], keep_advice: [] },
    { asset_ids: ['c', 'd'], keep_advice: ['c'] }
  ]
  const inst = makeInstance()
  inst.confirmDuplicateGroup(groups, 0)

  assert.equal(modalCalls.length, 1, '空计划不应产生弹窗')
  assert.match(modalCalls[0].content, /删除其余 1 张/)
})

test('删除请求全部失败时如实报「N 张失败」，不谎称已删除', async () => {
  reset()
  const groups = [{ asset_ids: ['a', 'b', 'c'], keep_advice: ['a'] }]
  const inst = makeInstance()
  inst.confirmDuplicateGroup(groups, 0)

  /* success 回调是 async 的（要逐个 await DELETE），让它跑完再断言 */
  await new Promise((r) => setTimeout(r, 20))

  /* wx.request 桩一律 fail，所以 2 张候选全部失败 */
  assert.ok(toastCalls.length >= 1, '必须有 toast 反馈')
  assert.match(toastCalls[toastCalls.length - 1], /2 张失败/)
})

test('重复点入口不会叠加流程（防重入锁生效）', async () => {
  reset()
  const inst = makeInstance({ _dupBusy: true })
  await inst.openDuplicates()
  assert.equal(modalCalls.length, 0, '锁被占用时不应发起任何弹窗')
})

test('入口在请求失败时给可读提示，不抛到页面外', async () => {
  reset()
  const inst = makeInstance({ _dupBusy: false })
  await inst.openDuplicates()
  assert.match(toastCalls[toastCalls.length - 1], /重复候选加载失败/)
  assert.equal(inst._dupBusy, false, '失败也要释放锁')
})
