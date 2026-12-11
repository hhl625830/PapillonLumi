const { after, test } = require('node:test')
const assert = require('node:assert/strict')
const fs = require('node:fs')
const path = require('node:path')

let modalOptions = null
const toastCalls = []
const enabledWrites = []
const storage = {}
let setEnabledImpl = (enabled) => {
  storage.place_index_enabled = !!enabled
  storage.place_index_clear_pending = false
  return Promise.resolve({ cleared: 0 })
}

global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  getStorageSync: (key) => (Object.prototype.hasOwnProperty.call(storage, key) ? storage[key] : ''),
  setStorageSync: (key, value) => {
    storage[key] = value
  },
  removeStorageSync: () => {},
  request: (opts) => {
    if (typeof opts.fail === 'function') opts.fail({ errMsg: 'request:fail' })
  },
  getSystemInfoSync: () => ({ platform: 'devtools', SDKVersion: '3.0.0' }),
  canIUse: () => true,
  showModal: (opts) => {
    modalOptions = opts
  },
  showToast: (opts) => toastCalls.push(opts),
  showLoading: () => {},
  hideLoading: () => {},
  navigateTo: () => {}
}
global.getApp = () => null

let page = null
global.Page = (obj) => {
  page = obj
}

const place = require('../utils/place')
const setEnabled = place.setEnabled
place.setEnabled = (enabled) => {
  enabledWrites.push(enabled)
  return setEnabledImpl(enabled)
}
require('../pages/settings/settings')

function makeInstance() {
  const inst = Object.create(page)
  inst.data = Object.assign({}, page.data, { placeIndexEnabled: true })
  inst.setData = function (patch) {
    Object.assign(this.data, patch)
  }
  return inst
}

function reset() {
  modalOptions = null
  toastCalls.length = 0
  enabledWrites.length = 0
  Object.keys(storage).forEach((key) => delete storage[key])
  setEnabledImpl = (enabled) => {
    storage.place_index_enabled = !!enabled
    storage.place_index_clear_pending = false
    return Promise.resolve({ cleared: 0 })
  }
}

test('关闭前先确认；取消后仍保持开启且不保存', () => {
  reset()
  const inst = makeInstance()

  inst.onPlaceToggle({ detail: { value: false } })
  assert.equal(inst.data.placeIndexEnabled, true)
  assert.equal(inst.data.placeState, 'enabled')
  assert.equal(typeof modalOptions.success, 'function')

  modalOptions.success({ confirm: false })
  assert.equal(inst.data.placeIndexEnabled, true)
  assert.deepEqual(enabledWrites, [])
})

test('确认关闭后进入清理状态并保存设置', async () => {
  reset()
  const inst = makeInstance()

  inst.onPlaceToggle({ detail: { value: false } })
  modalOptions.success({ confirm: true })
  await Promise.resolve()

  assert.equal(inst.data.placeIndexEnabled, false)
  assert.equal(inst.data.placeState, 'disabled')
  assert.deepEqual(enabledWrites, [false])
})

test('清理失败后维持关闭并提供可见错误与重试状态', async () => {
  reset()
  setEnabledImpl = () => Promise.reject(new Error('服务不可用'))
  const inst = makeInstance()

  await inst.closePlaceIndex()

  assert.equal(inst.data.placeIndexEnabled, false)
  assert.equal(inst.data.placeState, 'failed')
  assert.match(inst.data.placeError, /服务不可用/)
  assert.deepEqual(toastCalls.map((item) => item.title), ['地点清理未完成'])
})

test('确认弹窗失败时恢复开启状态并提示用户', () => {
  reset()
  const inst = makeInstance()
  const originalWarn = console.warn
  console.warn = () => {}

  try {
    inst.onPlaceToggle({ detail: { value: false } })
    modalOptions.fail({ errMsg: 'modal:fail' })

    assert.equal(inst.data.placeIndexEnabled, true)
    assert.deepEqual(toastCalls.map((item) => item.title), ['无法打开确认窗口'])
    assert.deepEqual(enabledWrites, [])
  } finally {
    console.warn = originalWarn
  }
})

test('设置页模板使用互斥分支显示开启和关闭文案', () => {
  const wxml = fs.readFileSync(path.join(__dirname, '../pages/settings/settings.wxml'), 'utf8')

  assert.match(wxml, /placeState === 'enabled'.*place-state-on">已开启/)
  assert.match(wxml, /placeState === 'disabled'.*place-state-off">已关闭/)
  assert.match(wxml, /placeState === 'clearing'.*正在清除地点/)
  assert.match(wxml, /placeState === 'failed'.*清除未完成/)
  assert.match(wxml, /bindtap="retryPlaceClear"/)
  assert.match(wxml, /wx:elif="\{\{placeState === 'storage_error'\}\}" class="place-error"/)
  assert.ok(wxml.indexOf("placeState === 'enabled'") > wxml.indexOf('</block>'), '地点行应独立于设备状态分支')
})

after(() => {
  place.setEnabled = setEnabled
})
