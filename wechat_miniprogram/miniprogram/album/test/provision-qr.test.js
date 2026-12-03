/**
 * provision-qr.test.js — A08 二维码载荷门禁。
 * 载荷只能含 SN + 一次性 nonce + 热点名，绝不能夹带密码 / 令牌 / household_id / URL。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')
const { encode, decode, PREFIX, NONCE_BYTES } = require('../utils/provision-qr')

const GOOD = { sn: 'PAPILLON-586C', nonce: '0123456789abcdef', ap_ssid: '相册-586C' }

test('encode/decode 往返一致，nonce 统一小写', () => {
  const encoded = encode(GOOD)
  assert.equal(encoded, 'LAPB1|PAPILLON-586C|0123456789abcdef|相册-586C')
  assert.deepEqual(decode(encoded), GOOD)
  assert.equal(decode(encode({ ...GOOD, nonce: 'ABCDEF0123456789' })).nonce, 'abcdef0123456789')
})

test('常量与设备契约一致：LAPB1 / 8 字节 nonce', () => {
  assert.equal(PREFIX, 'LAPB1')
  assert.equal(NONCE_BYTES, 8)
})

test('非法前缀 / 段数 / nonce / SN / SSID 一律拒绝', () => {
  assert.throws(() => decode('LAPB2|a|0123456789abcdef|ap'), { code: 'INVALID_PROVISION_PAYLOAD' })
  assert.throws(() => decode('LAPB1|a|0123456789abcdef'), { code: 'INVALID_PROVISION_PAYLOAD' })
  assert.throws(() => encode({ ...GOOD, nonce: '123' }), { code: 'INVALID_PROVISION_PAYLOAD' })
  assert.throws(() => encode({ ...GOOD, sn: '' }), { code: 'INVALID_PROVISION_PAYLOAD' })
  assert.throws(() => encode({ ...GOOD, ap_ssid: '' }), { code: 'INVALID_PROVISION_PAYLOAD' })
  assert.throws(() => encode({ ...GOOD, ap_ssid: 'a|b' }), { code: 'INVALID_PROVISION_PAYLOAD' })
})

test('编码结果只含四段，不含密码 / 令牌 / household_id / URL 形态', () => {
  const encoded = encode(GOOD)
  const parts = encoded.split('|')
  assert.equal(parts.length, 4)
  assert.ok(!/password|psk|token|household|https?:/i.test(encoded))
})
