/**
 * provision.test.js — 扫码配网设备侧协议门禁。
 * 只验证编码、HTTP 判据与 Wi-Fi 调用顺序；不访问真机、不请求云端。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')
const {
  PROVISION_URL,
  encodeProvisionBody,
  postProvision,
  connectWifi,
  disconnectWifi
} = require('../utils/provision')

test('form 编码保留中文、+、&、% 等 SSID/密码字符', () => {
  const body = encodeProvisionBody('家 + 5G', 'a&b%c+', '012345')
  assert.equal(body, 'ssid=' + encodeURIComponent('家 + 5G') + '&psk=' + encodeURIComponent('a&b%c+') + '&claim_code=012345')
})

test('空 SSID 或非六位数字码在发请求前拒绝', () => {
  assert.throws(() => encodeProvisionBody('', '12345678', '012345'), { code: 'BAD_WIFI' })
  assert.throws(() => encodeProvisionBody('home', '12345678', '12345'), { code: 'BAD_CODE' })
  assert.throws(() => encodeProvisionBody('home', '12345678', 'abcdef'), { code: 'BAD_CODE' })
})

test('本地 /provision 只认 2xx，4xx/5xx 不伪装成功', async () => {
  const ok = await postProvision('body', (opts) => {
    assert.equal(opts.url, PROVISION_URL)
    assert.equal(opts.method, 'POST')
    assert.equal(opts.header['Content-Type'], 'application/x-www-form-urlencoded')
    opts.success({ statusCode: 200, data: '<h1>已提交</h1>' })
  })
  assert.match(ok, /已提交/)
  await assert.rejects(
    postProvision('body', (opts) => opts.success({ statusCode: 400, data: 'bad' })),
    { code: 'PROVISION_REJECTED', statusCode: 400 }
  )
  await assert.rejects(
    postProvision('body', (opts) => opts.fail(new Error('offline'))),
    { code: 'PROVISION_NETWORK' }
  )
})

test('连 Wi-Fi 前先 startWifi，再 connectWifi；断开失败不阻断', async () => {
  const oldWx = global.wx
  const calls = []
  global.wx = {
    startWifi: (opts) => { calls.push(['start']); opts.success({}) },
    connectWifi: (opts) => { calls.push(['connect', opts.SSID, opts.password]); opts.success({}) },
    disconnectWifi: (opts) => { calls.push(['disconnect']); opts.fail(new Error('already off')) }
  }
  try {
    await connectWifi('home', '12345678')
    await disconnectWifi()
    assert.deepEqual(calls, [
      ['start'],
      ['connect', 'home', '12345678'],
      ['disconnect']
    ])
  } finally {
    if (oldWx === undefined) delete global.wx
    else global.wx = oldWx
  }
})
