/**
 * cloud-call.test.js — callContainer 接缝（离线桩，不连云环境）
 *
 * 锁死：env / X-WX-SERVICE / timeout=15000 / path 逐字透传 / 返回形状对齐 wx.request
 * 以及「Cloud API isn't enabled」按 300ms×3 重试。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

let last = null
let attempts = 0
let failUntil = 0

global.wx = {
  cloud: {
    callContainer: (opts) => {
      last = opts
      attempts += 1
      if (attempts <= failUntil) {
        opts.fail({ errMsg: 'Cloud API isn\'t enabled' })
        return
      }
      opts.success({ statusCode: 200, header: { ETag: '"abc"' }, data: { ok: true } })
    }
  }
}

const {
  callContainer,
  CONTAINER_TIMEOUT_MS,
  CLOUD_ENV,
  CLOUD_SERVICE
} = require('../utils/cloud-call')

test('1. 注入 env / X-WX-SERVICE / timeout=15000，path 原样透传，返回形状对齐 wx.request', async () => {
  attempts = 0
  failUntil = 0
  const path = '/dev/storage?op=put&key=h%2Faa%2Fa%2Bb.jpg&exp=1800000000000&sig=deadbeef'
  const buf = new ArrayBuffer(4)
  const res = await callContainer({
    path,
    method: 'PUT',
    data: buf,
    header: { 'Content-Type': 'image/jpeg', Authorization: 'Bearer x' },
    responseType: 'arraybuffer'
  })

  assert.equal(last.config.env, CLOUD_ENV)
  assert.equal(last.header['X-WX-SERVICE'], CLOUD_SERVICE)
  assert.equal(last.header['Content-Type'], 'image/jpeg')
  assert.equal(last.header.Authorization, 'Bearer x')
  assert.equal(last.timeout, 15000)
  assert.equal(CONTAINER_TIMEOUT_MS, 15000)
  assert.equal(last.path, path, 'path 不能二次编码')
  assert.equal(last.method, 'PUT')
  assert.equal(last.data, buf)
  assert.equal(last.responseType, 'arraybuffer')
  assert.deepEqual(res, { statusCode: 200, header: { ETag: '"abc"' }, data: { ok: true } })
})

test('2. 调用方带了小写 x-wx-service 时只保留一个规范头', async () => {
  attempts = 0
  failUntil = 0
  await callContainer({ path: '/healthz', header: { 'x-wx-service': 'wrong' } })
  const keys = Object.keys(last.header).filter((k) => k.toLowerCase() === 'x-wx-service')
  assert.deepEqual(keys, ['X-WX-SERVICE'])
  assert.equal(last.header['X-WX-SERVICE'], CLOUD_SERVICE)
})

test('3. Cloud API isn\'t enabled 按 300ms×3 重试后成功', async () => {
  attempts = 0
  failUntil = 2
  const res = await callContainer({ path: '/healthz' })
  assert.equal(attempts, 3)
  assert.equal(res.statusCode, 200)
})

test('4. 没有 wx.cloud 时 reject 带 code，不抛同步异常', async () => {
  const saved = global.wx
  try {
    global.wx = {}
    await assert.rejects(callContainer({ path: '/healthz' }), (e) => e.code === 'CLOUD_UNAVAILABLE')
  } finally {
    global.wx = saved
  }
})
