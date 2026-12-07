/**
 * settings-unbind.test.js — 解绑/转赠成功后必须清掉「本机相框记忆」
 *
 * 解绑是**用户主动删除**，不是"丢了一台相框"。如果不清 `last_known_frame`，
 * 回到首页时 `devices[]` 为空而本机还记得那台，相框条就会说
 * 「没找到之前那台相框 / 之前连过「客厅相框」，可以重新确认或换一台」——
 * 替用户记错了他自己刚做过的事，而且那颗「重新确认」按多少次都是同一句。
 *
 * 转赠同理：接收人在另一台手机上重新绑，本机不该再记得。
 *
 * 这条纪律放在 settings 侧锁：因为「什么时候该清」是解绑动作的属性，
 * 不是首页渲染的属性 —— 只在首页做 TTL 是治不了这个问题的。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

const store = require('../utils/store')

global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  getStorageSync: () => '',
  setStorageSync: () => {},
  removeStorageSync: () => {},
  request: (opts) => {
    /* constants.js 会在 require 时探一次后端基址；这里统一让它连不上，
       好让请求层走「离线」分支，而不是卡在健康检查上 */
    if (typeof opts.fail === 'function') opts.fail({ errMsg: 'request:fail' })
  },
  getSystemInfoSync: () => ({ platform: 'devtools', SDKVersion: '3.0.0' }),
  canIUse: () => true,
  showToast: () => {},
  showLoading: () => {},
  hideLoading: () => {},
  showModal: (o) => {
    if (typeof o.success === 'function') o.success({ confirm: true })
  },
  navigateTo: () => {},
  reLaunch: () => {}
}
global.getApp = () => null

/*
 * 必须先 patch request 再 require 页面：settings.js 用解构拿到 post，
 * 之后再改模块导出对象是改不到它的。
 */
const request = require('../utils/request')
let postImpl = () => Promise.resolve({})

request.post = function () {
  return postImpl.apply(null, arguments)
}

let page = null
global.Page = (obj) => {
  page = obj
}
require('../pages/settings/settings')

function makeInstance() {
  const inst = Object.create(page)
  inst.data = Object.assign({}, page.data, { deviceId: 'dev-1', deviceName: '客厅相框' })
  inst.setData = function (patch) {
    Object.assign(this.data, patch)
  }
  return inst
}

/** 拦住 reLaunch 的 600ms 定时器，否则测试进程要多活一会儿 */
async function runUnbind(inst, gift) {
  const p = inst.doUnbind(gift)
  if (p && typeof p.then === 'function') await p
  if (inst._relaunchTimer) {
    clearTimeout(inst._relaunchTimer)
    inst._relaunchTimer = null
  }
}

test('解除绑定成功后清掉本机相框记忆', async () => {
  postImpl = () => Promise.resolve({})
  let cleared = 0
  const orig = store.clearLastFrame
  store.clearLastFrame = () => { cleared += 1 }
  try {
    await runUnbind(makeInstance(), false)
    assert.equal(cleared, 1, '解绑成功必须清，否则首页会说「没找到之前那台相框」')
  } finally {
    store.clearLastFrame = orig
  }
})

test('转赠成功后同样清掉（接收人换手机重绑，本机不该还记得）', async () => {
  postImpl = () => Promise.resolve({})
  let cleared = 0
  const orig = store.clearLastFrame
  store.clearLastFrame = () => { cleared += 1 }
  try {
    await runUnbind(makeInstance(), true)
    assert.equal(cleared, 1)
  } finally {
    store.clearLastFrame = orig
  }
})

test('解绑失败时**不清**记忆 —— 设备其实还在，清掉会让首页说谎说成没连过', async () => {
  postImpl = () => Promise.reject(new Error('offline'))
  let cleared = 0
  const orig = store.clearLastFrame
  store.clearLastFrame = () => { cleared += 1 }
  try {
    await runUnbind(makeInstance(), false)
    assert.equal(cleared, 0)
  } finally {
    store.clearLastFrame = orig
  }
})
