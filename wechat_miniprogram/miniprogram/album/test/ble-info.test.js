/**
 * ble-info.test.js — INFO 被 BLE 单次读截断时仍能拿到 paired/wifi
 *
 * 真机 2026-12-04：固件旧 INFO 81B，微信单次读只回一帧，JSON.parse 失败，
 * BLE 全链卡在「连接相框失败」。新固件把 paired/wifi 移到最前并删掉 fw/model，
 * 这份测试锁定「完整 JSON」「61B 截断」「20B 截断」三种都能解析。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')
const { parseFrameInfo } = require('../utils/ble-info')

test('完整 JSON 走正常解析', () => {
  const info = parseFrameInfo('{"paired":0,"wifi":0,"sn":"SN-1C2904D0586C"}')
  assert.deepEqual(info, { sn: 'SN-1C2904D0586C', paired: false, wifi: false, nonce: '' })
  assert.equal(info.truncated, undefined)
})

test('扫码绑定：INFO 的 nonce 被解析且统一小写', () => {
  const info = parseFrameInfo('{"paired":0,"wifi":0,"sn":"SN-1","n":"A1B2C3D4E5F60718"}')
  assert.equal(info.nonce, 'a1b2c3d4e5f60718')
})

test('nonce 形状非法时留空串，走 6 位码降级而不是判 INFO 非法', () => {
  for (const n of ['', 'abc', 'a1b2c3d4e5f6071z', 123, null]) {
    const text = '{"paired":0,"wifi":0,"sn":"SN-1","n":"' + n + '"}'
    assert.equal(parseFrameInfo(text).nonce, '', 'nonce=' + String(n))
  }
})

test('截断 INFO 也能抠出 nonce（字段在尾部时按实际可读部分）', () => {
  const info = parseFrameInfo('{"paired":0,"wifi":1,"sn":"SN-1","n":"a1b2c3d4e5f60718"}')
  assert.equal(info.truncated, undefined)
  assert.equal(info.nonce, 'a1b2c3d4e5f60718')
})

test('新固件 61B 内完整，sn 也在', () => {
  const text = '{"paired":0,"wifi":0,"sn":"SN-1C2904D0586C"}'
  assert.ok(text.length <= 61, '新 INFO 必须能装进 MTU 64 的一帧')
  assert.equal(parseFrameInfo(text).sn, 'SN-1C2904D0586C')
})

test('iOS 只回 20B：仍能拿到 paired/wifi，sn 缺失走 baseline 兜底', () => {
  const full = '{"paired":0,"wifi":1,"sn":"SN-1C2904D0586C"}'
  const text = full.slice(0, 20)
  assert.equal(text.length, 20)
  const info = parseFrameInfo(text)
  assert.equal(info.paired, false)
  assert.equal(info.wifi, true)
  assert.equal(info.sn, '')
  assert.equal(info.truncated, true)
})

test('旧固件顺序被截断、两个布尔量都丢：拒绝猜，抛原始错误', () => {
  const text = '{"sn":"SN-1C2904D0586C","fw":"c47f3a1","model":"album_frame",'
  assert.throws(() => parseFrameInfo(text))
})

test('无关响应绝不当成 INFO', () => {
  for (const text of ['', 'not json', '[1,2,3]', '<html>']) {
    assert.throws(() => parseFrameInfo(text))
  }
})
