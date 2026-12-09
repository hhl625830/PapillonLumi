/**
 * place-meta.test.js — V1.6 地点展示格式与无 GPS 短路
 *
 * 不测网络：reverse(null) 必须在发请求前返回 null；formatMeta 只拼日期/地名。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  getStorageSync: () => true,
  setStorageSync: () => {},
  request: () => {
    throw new Error('reverse(null) 不该发请求')
  }
}

const place = require('../utils/place')

test('formatMeta：日期 + 地名；缺一省一', () => {
  assert.equal(place.formatMeta('2024-05-01T12:00:00Z', '杭州市西湖区'), '2024年5月 · 杭州市西湖区')
  assert.equal(place.formatMeta('2024-05-01T12:00:00Z', ''), '2024年5月')
  assert.equal(place.formatMeta('', '杭州市'), '杭州市')
  assert.equal(place.formatMeta('', ''), '')
})

test('reverse(null)：无 GPS 直接返回 null，不发请求', async () => {
  assert.equal(await place.reverse(null), null)
})

test('reverse(非法坐标)：直接返回 null，不发请求', async () => {
  assert.equal(await place.reverse({ lat: 999, lng: 0 }), null)
})
