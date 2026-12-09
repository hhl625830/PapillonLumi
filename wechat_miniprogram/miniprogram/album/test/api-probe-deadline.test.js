/**
 * api-probe-deadline.test.js — 探测整轮必须有硬上限
 *
 * 真机上 wx.request 的 timeout 偶发不回调，probe() 既不 resolve 也不 reject，
 * 于是 s_probing 永久挂起；之后每张照片的 ticket 请求都排在它后面，
 * 界面表现就是「上传中 0%」一直不动。这里锁住兜底行为。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  getStorageSync: () => '',
  request: () => {}
}

const { probeAllWithDeadline } = require('../utils/constants')

test('probeFn 永不给结果：到点按全部没应答收口，不永久挂起', async () => {
  const t0 = Date.now()
  const res = await probeAllWithDeadline(['http://192.168.1.10:8000'], () => new Promise(() => {}), 40)
  assert.equal(res.length, 1)
  assert.equal(res[0].base, 'http://192.168.1.10:8000')
  assert.equal(res[0].healthy, false)
  assert.equal(res[0].reachable, false)
  assert.ok(Date.now() - t0 < 500, '硬上限生效，不能等 2.5s 以上')
})

test('正常结果原样透传，不被兜底覆盖', async () => {
  const res = await probeAllWithDeadline(
    ['http://a', 'http://b'],
    (base) => Promise.resolve({ base, code: 200, reachable: true, healthy: true }),
    1000
  )
  assert.deepEqual(res.map((r) => r.healthy), [true, true])
})

test('probeFn 抛错：整轮仍收口为没应答', async () => {
  const res = await probeAllWithDeadline(['http://a'], () => Promise.reject(new Error('boom')), 1000)
  assert.equal(res[0].healthy, false)
  assert.equal(res[0].reachable, false)
})
