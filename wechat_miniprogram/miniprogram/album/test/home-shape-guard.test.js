/**
 * home-shape-guard.test.js — 首页对「后端返回了不是相册后端的数据」的防御
 *
 * 场景来源：端口被别的应用占着时，catch-all 会对 `/v1/households/me` 也回 200 +
 * 一张 HTML 页面。旧实现把字符串当对象用，
 *   `(household && household.devices) || []` → []
 * 于是 `devices.length === 0` 成立，界面显示「还没有连接相框 / 去连接」。
 * 这是最坏的一种错：**把「地址错了」说成「你去配对设备」**——用户按提示去配对，
 * 配不上，而且再也回不到真正的原因。
 *
 * 这里直接装真实的 home.js 跑 applyData（不复制分支逻辑），锁死四件事：
 *   · HTML / 字符串 / 数组 / null → error，不是 unbound；
 *   · 不抛异常（抛出去会被 load 的 catch 误判成网络错误）；
 *   · 正式版 errHint 恒为空，开发版说明是「无法识别的数据」；
 *   · 合法空设备（{devices:[]}）仍然进 unbound —— 空是合法状态，不能误判成错误。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')
const path = require('node:path')
const { spawnSync } = require('node:child_process')

/* ---- wx / Page / getApp 桩：home.js 在 require 时就会注册 Page ---- */
global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  getStorageSync: () => '',
  setStorageSync: () => {},
  removeStorageSync: () => {},
  request: (opts) => opts.fail(new Error('offline')),
  getSystemInfoSync: () => ({ platform: 'devtools', SDKVersion: '3.0.0' }),
  canIUse: () => true
}
global.getApp = () => null

let homePage = null
global.Page = (obj) => {
  homePage = obj
}

const HOME_PATH = require.resolve('../pages/home/home')
require(HOME_PATH)

/** 造一个带 setData 的页面实例（只实现被测路径用到的部分） */
function makeInstance() {
  const inst = Object.create(homePage)
  inst.data = Object.assign({}, homePage.data)
  inst.setData = function (patch) {
    Object.keys(patch).forEach((k) => {
      this.data[k] = patch[k]
    })
  }
  return inst
}

test('applyData 拿到 HTML 字符串：进 error，不得进 unbound', () => {
  const inst = makeInstance()
  inst.applyData('<!doctype html><html>other app</html>', {})

  assert.equal(inst.data.scene, 'error')
  assert.notEqual(inst.data.scene, 'unbound')
  assert.match(inst.data.errHint, /无法识别的数据/)
})

test('applyData 的入参是 null / 数组 / 数字时同样进 error', () => {
  const cases = [null, undefined, [], [1, 2], 42, 'x']
  for (const bad of cases) {
    const inst = makeInstance()
    inst.applyData(bad, {})
    assert.equal(inst.data.scene, 'error', '入参 ' + JSON.stringify(bad) + ' 未进 error')
    assert.notEqual(inst.data.scene, 'unbound')
  }
})

test('assets 不是对象时也进 error（household 正常也不行）', () => {
  const inst = makeInstance()
  inst.applyData({ devices: [] }, '<html>error page</html>')
  assert.equal(inst.data.scene, 'error')
  assert.notEqual(inst.data.scene, 'unbound')
})

test('形状不合法时不抛异常（抛了会被 load 的 catch 误判成网络错误）', () => {
  const inst = makeInstance()
  assert.doesNotThrow(() => inst.applyData('<!doctype html>', {}))
})

test('合法的空设备仍进 unbound（空是合法状态，不能被误判成错误）', () => {
  const inst = makeInstance()
  inst.applyData({ devices: [] }, { items: [] })
  assert.equal(inst.data.scene, 'unbound')
})

test('合法设备数据仍进 ready（防御没有误伤正常路径）', () => {
  const inst = makeInstance()
  inst.applyData(
    { devices: [{ name: '客厅相框', online: true, cache: { count: 3, bytes: 1024 } }] },
    { items: [] }
  )
  assert.equal(inst.data.scene, 'ready')
  assert.equal(inst.data.deviceName, '客厅相框')
})

test('正式版：形状不合法时 errHint 恒为空（不向线上用户暴露诊断）', () => {
  const homeFile = HOME_PATH
  const script = `
    global.wx = {
      getAccountInfoSync: () => ({ miniProgram: { envVersion: 'release' } }),
      getStorageSync: () => '', setStorageSync: () => {}, removeStorageSync: () => {},
      request: () => {}, getSystemInfoSync: () => ({ platform: 'devtools' }), canIUse: () => true
    }
    global.getApp = () => null
    let page = null
    global.Page = (obj) => { page = obj }
    require(${JSON.stringify(homeFile)})
    const inst = Object.create(page)
    inst.data = Object.assign({}, page.data)
    inst.setData = function (p) { Object.keys(p).forEach((k) => { this.data[k] = p[k] }) }
    inst.applyData('<!doctype html>', {})
    process.stdout.write(JSON.stringify({ scene: inst.data.scene, hint: inst.data.errHint, env: require(${JSON.stringify(require.resolve('../utils/constants'))}).ENV }))
  `
  const r = spawnSync(process.execPath, ['-e', script], { encoding: 'utf8' })
  assert.equal(r.status, 0, r.stderr)
  const out = JSON.parse(r.stdout)
  assert.equal(out.env, 'prod', '子进程应处于正式版环境')
  assert.equal(out.scene, 'error')
  assert.equal(out.hint, '', '正式版不得输出诊断灰字')
})

/* 防止误删：确认被测文件确实是真实的 home.js */
test('被测模块确实是 pages/home/home.js', () => {
  assert.equal(path.basename(HOME_PATH), 'home.js')
  assert.ok(HOME_PATH.indexOf(path.join('pages', 'home')) >= 0)
})
