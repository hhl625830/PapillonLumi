/**
 * settings-rename.test.js — 相框改名 + 多台管理
 *
 * 为什么需要这组用例：
 *   `devices.name` 唯一的写入点是 claim，而名字来自**设备**上报的 body；
 *   固件从来不传 name，所以每一台相框都叫默认值「相框」。一户只有一台时无所谓，
 *   一旦有两台，首页的多台选择器就是两行「相框（在线）」「相框（在线）」，
 *   用户根本没法指定自己要点哪一台 —— 切换功能等于白做。
 *
 *   改名因此不是锦上添花，是「多台相框」能成立的前提。这组用例锁住四件事：
 *     1. PUT 到 `/v1/devices/{id}`，body 是 **trim 后**的名字（不是原始输入）；
 *     2. 空 / 纯空白 / 超长 / 没改动，一律不发请求（写操作要克制）；
 *     3. 多台时解绑一台后留在本页刷新，不把用户甩回首页或绑定页；
 *     4. 设置页跟随用户在首页选中的那台，而不是永远 `devices[0]`。
 *
 * 注意：`wx.request` 合法 method 里**没有 PATCH**，所以改名接口是 PUT。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

/** 只记业务请求（探测基址的 /healthz 之类不记） */
const calls = []
const toastCalls = []
const relaunchCalls = []

/**
 * 每个用例自行替换：拿到 path 与 opts，返回 { statusCode, data }。
 *
 * 默认返回 `{ ok: true }` —— 探测基址的健康检查要求 body.ok === true，
 * 只回 200 不认（`pickResolvedBase` 只认 healthy，防止把端口被别的服务占着时
 * 打过去得到一串 404）。业务路径都由各用例显式覆盖。
 */
let respond = () => ({ statusCode: 200, data: { ok: true } })

let currentApp = null

function pathOf(url) {
  const i = String(url).indexOf('/v1/')
  return i === -1 ? String(url) : String(url).slice(i)
}

global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  getStorageSync: () => '',
  setStorageSync: () => {},
  removeStorageSync: () => {},
  getSystemInfoSync: () => ({ platform: 'devtools', SDKVersion: '3.0.0' }),
  canIUse: () => true,
  showToast: (o) => toastCalls.push(o && o.title),
  showLoading: () => {},
  hideLoading: () => {},
  showModal: () => {},
  navigateTo: () => {},
  reLaunch: (o) => relaunchCalls.push(o && o.url),
  request: (opts) => {
    const url = String(opts.url)
    /* 探测基址走的是 `<base>/healthz`，健康检查要求 body.ok === true。
     * 单独放行：每个业务用例不必关心探测，也不会被算进 calls。 */
    if (url.indexOf('/healthz') !== -1) {
      if (typeof opts.success === 'function') opts.success({ statusCode: 200, data: { ok: true } })
      return
    }
    const path = pathOf(url)
    calls.push({ method: opts.method || 'GET', path, data: opts.data })
    const reply = respond(path, opts) || { statusCode: 200, data: {} }
    /* request.js 在 success 回调里按 statusCode 判定成功/失败，4xx 也走 success */
    if (typeof opts.success === 'function') {
      opts.success({ statusCode: reply.statusCode, data: reply.data })
    }
  }
}

global.getApp = () => currentApp

let page = null
global.Page = (obj) => {
  page = obj
}
require('../pages/settings/settings')

function reset() {
  calls.length = 0
  toastCalls.length = 0
  relaunchCalls.length = 0
  currentApp = null
  respond = () => ({ statusCode: 200, data: { ok: true } })
}

function makeInstance(devices) {
  const inst = Object.create(page)
  inst.data = Object.assign({}, page.data, {
    devices: devices || [],
    deviceId: '',
    deviceName: ''
  })
  inst.setData = function (patch) {
    Object.assign(this.data, patch)
  }
  return inst
}

function dev(id, name, online) {
  return {
    device_id: id,
    name,
    online: !!online,
    onlineText: online ? '在线' : '离线',
    fw: '—',
    cacheText: '—'
  }
}

/** 等 600ms 的解绑收尾定时器跑完（它是 setTimeout，不 await 就只能等墙钟） */
function waitSettle() {
  return new Promise((resolve) => setTimeout(resolve, 700))
}

/* ------------------------------------------------------------ 改名 */

test('改名：PUT /v1/devices/{id}，body 是 trim 后的名字', async () => {
  reset()
  respond = (path, opts) => {
    if (path === '/v1/devices/dev-1' && opts.method === 'PUT') {
      return { statusCode: 200, data: { device_id: 'dev-1', name: '客厅' } }
    }
    if (path === '/v1/households/me') {
      return {
        statusCode: 200,
        data: { devices: [{ device_id: 'dev-1', name: '客厅', online: true, fw: 'v1.0.0', cache: {} }] }
      }
    }
    return { statusCode: 200, data: {} }
  }

  const inst = makeInstance([dev('dev-1', '相框', true)])
  await inst.doRename('dev-1', '  客厅  ')

  const putCall = calls.find((c) => c.method === 'PUT')
  assert.ok(putCall, '必须发出 PUT')
  assert.equal(putCall.path, '/v1/devices/dev-1')
  assert.equal(putCall.data.name, '客厅', '首尾空格必须被 trim 掉，不能原样写进库')
})

test('改名：成功后重拉一次，页面显示新名字', async () => {
  reset()
  respond = (path, opts) => {
    if (path === '/v1/devices/dev-1' && opts.method === 'PUT') {
      return { statusCode: 200, data: { device_id: 'dev-1', name: '爸妈家' } }
    }
    if (path === '/v1/households/me') {
      return {
        statusCode: 200,
        data: { devices: [{ device_id: 'dev-1', name: '爸妈家', online: false, fw: 'v1', cache: {} }] }
      }
    }
    return { statusCode: 200, data: {} }
  }

  const inst = makeInstance([dev('dev-1', '相框', false)])
  await inst.doRename('dev-1', '爸妈家')

  assert.equal(inst.data.deviceName, '爸妈家')
  assert.equal(inst.data.devices[0].name, '爸妈家')
  assert.match(toastCalls.join(' '), /已改名/)
})

test('改名：空名字 / 纯空白不发请求（存下去就是一个看不见的名字）', async () => {
  reset()
  const inst = makeInstance([dev('dev-1', '相框', true)])

  await inst.doRename('dev-1', '')
  await inst.doRename('dev-1', '   ')
  await inst.doRename('dev-1', null)

  assert.equal(calls.filter((c) => c.method === 'PUT').length, 0)
  assert.match(toastCalls.join(' '), /不能是空的/)
})

test('改名：超过 16 字不发请求（后端 NAME_MAX 同一个数）', async () => {
  reset()
  const inst = makeInstance([dev('dev-1', '相框', true)])

  await inst.doRename('dev-1', '一'.repeat(17))

  assert.equal(calls.filter((c) => c.method === 'PUT').length, 0)
  assert.match(toastCalls.join(' '), /最多 16 个字/)
})

test('改名：名字没变就不发请求（点开看一眼又保存，不该产生写操作）', async () => {
  reset()
  const inst = makeInstance([dev('dev-1', '客厅', true)])

  await inst.doRename('dev-1', ' 客厅 ')

  assert.equal(calls.filter((c) => c.method === 'PUT').length, 0)
})

test('改名：404 如实说「这台相框已经不在了」，不谎报成功', async () => {
  reset()
  respond = (path, opts) => {
    if (path === '/v1/devices/dev-1' && opts.method === 'PUT') {
      return { statusCode: 404, data: { code: 'DEVICE_NOT_FOUND', message: '设备不存在或已解绑' } }
    }
    if (path === '/v1/households/me') {
      return { statusCode: 200, data: { devices: [] } }
    }
    return { statusCode: 200, data: {} }
  }

  const inst = makeInstance([dev('dev-1', '相框', true)])
  await inst.doRename('dev-1', '客厅')

  assert.match(toastCalls.join(' '), /已经不在了/)
  assert.doesNotMatch(toastCalls.join(' '), /已改名/)
  assert.equal(inst.data.scene, 'unbound', '404 说明本地状态过期，要按云端对齐成未绑定')
})

/* ------------------------------------------------------------ 多台切换与管理 */

test('load：跟随用户在首页选中的那台，而不是永远 devices[0]', async () => {
  reset()
  currentApp = { globalData: { currentDeviceId: 'dev-2' } }
  respond = (path) => {
    if (path === '/v1/households/me') {
      return {
        statusCode: 200,
        data: {
          devices: [
            { device_id: 'dev-1', name: '客厅', online: true, fw: 'v1', cache: {} },
            { device_id: 'dev-2', name: '卧室', online: false, fw: 'v2', cache: { count: 3, bytes: 1024 } }
          ]
        }
      }
    }
    return { statusCode: 200, data: {} }
  }

  const inst = makeInstance([])
  await inst.load()

  assert.equal(inst.data.devices.length, 2, '两台都要列出来，不能只留第一台')
  assert.equal(inst.data.deviceId, 'dev-2', '默认操作对象应该是用户正在看的那台')
  assert.equal(inst.data.deviceName, '卧室')
  assert.equal(inst.data.online, false)
  assert.match(inst.data.cacheText, /3 张/)
})

test('load：currentDeviceId 指向已解绑的设备时，退回第一台而不是崩', async () => {
  reset()
  currentApp = { globalData: { currentDeviceId: 'dev-gone' } }
  respond = (path) => {
    if (path === '/v1/households/me') {
      return {
        statusCode: 200,
        data: { devices: [{ device_id: 'dev-1', name: '客厅', online: true, fw: 'v1', cache: {} }] }
      }
    }
    return { statusCode: 200, data: {} }
  }

  const inst = makeInstance([])
  await inst.load()

  assert.equal(inst.data.deviceId, 'dev-1')
})

test('解绑（多台）：解掉一台后留在本页刷新，不甩回首页', async () => {
  reset()
  respond = (path) => {
    if (path === '/v1/devices/dev-1/unbind') return { statusCode: 200, data: { unbound: true } }
    if (path === '/v1/households/me') {
      return {
        statusCode: 200,
        data: { devices: [{ device_id: 'dev-2', name: '卧室', online: true, fw: 'v2', cache: {} }] }
      }
    }
    return { statusCode: 200, data: {} }
  }

  const inst = makeInstance([dev('dev-1', '客厅', true), dev('dev-2', '卧室', true)])
  await inst.doUnbind(false, 'dev-1')
  await waitSettle()

  assert.equal(relaunchCalls.length, 0, '还有第二台，不该把用户甩走')
  assert.equal(inst.data.devices.length, 1, '刷新后只剩一台')
  assert.equal(inst.data.deviceId, 'dev-2')
})

test('解绑（最后一台）：仍然 reLaunch 首页，否则用户停在空页面上', async () => {
  reset()
  respond = (path) => {
    if (path === '/v1/devices/dev-1/unbind') return { statusCode: 200, data: { unbound: true } }
    return { statusCode: 200, data: { devices: [] } }
  }

  const inst = makeInstance([dev('dev-1', '客厅', true)])
  await inst.doUnbind(false, 'dev-1')
  await waitSettle()

  assert.equal(relaunchCalls.length, 1)
  assert.match(relaunchCalls[0], /pages\/home\/home/)
})

test('解绑（多台，转赠）：也不跳绑定页 —— 家里还有相框，不该逼用户重绑', async () => {
  reset()
  respond = (path) => {
    if (path === '/v1/devices/dev-1/unbind') return { statusCode: 200, data: { unbound: true } }
    if (path === '/v1/households/me') {
      return {
        statusCode: 200,
        data: { devices: [{ device_id: 'dev-2', name: '卧室', online: false, fw: 'v2', cache: {} }] }
      }
    }
    return { statusCode: 200, data: {} }
  }

  const inst = makeInstance([dev('dev-1', '客厅', true), dev('dev-2', '卧室', false)])
  await inst.doUnbind(true, 'dev-1')
  await waitSettle()

  assert.equal(relaunchCalls.length, 0)
})

test('解绑：点名解的是第二台时，请求打的是第二台的 id', async () => {
  reset()
  respond = (path) => {
    if (path === '/v1/devices/dev-2/unbind') return { statusCode: 200, data: { unbound: true } }
    if (path === '/v1/households/me') {
      return {
        statusCode: 200,
        data: { devices: [{ device_id: 'dev-1', name: '客厅', online: true, fw: 'v1', cache: {} }] }
      }
    }
    return { statusCode: 200, data: {} }
  }

  const inst = makeInstance([dev('dev-1', '客厅', true), dev('dev-2', '卧室', true)])
  await inst.doUnbind(false, 'dev-2')
  await waitSettle()

  const unbindCall = calls.find((c) => c.path.indexOf('/unbind') !== -1)
  assert.ok(unbindCall)
  assert.equal(unbindCall.path, '/v1/devices/dev-2/unbind', '不能解成第一台')
})
