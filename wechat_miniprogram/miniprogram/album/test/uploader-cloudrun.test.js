/**
 * uploader-cloudrun.test.js — 上传层的容器通道接缝（离线桩）
 *
 * 锁死：正式版（release）有 container_path 时走 callContainer、ArrayBuffer 原样传、
 * Content-Type 显式且正确、ETag 从 body 兜底、403 仍归 EXPIRED；没有 container_path 时
 * wx.request 原样回落。开发版必须忽略 container_path（见 uploader-dev-local.test.js）。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

let cloudCalls = []
let requestCalls = []
let cloudResult = { statusCode: 200, header: {}, data: { etag: '"body-etag"' } }
let requestResult = { statusCode: 200, header: { ETag: '"header-etag"' }, data: {} }

global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'release' } }),
  cloud: {
    callContainer: (opts) => {
      cloudCalls.push(opts)
      if (cloudResult instanceof Error) opts.fail(cloudResult)
      else opts.success(cloudResult)
    }
  },
  request: (opts) => {
    requestCalls.push(opts)
    if (requestResult instanceof Error) opts.fail(requestResult)
    else opts.success(requestResult)
  }
}

const { putLayer } = require('../utils/uploader')

const CONTAINER_PATH =
  '/dev/storage?op=put&key=h%2Fhh%2Fa%2Bb%2FL0.jpg&exp=1800000000000&sig=deadbeef'
const OLD_URL =
  'http://192.168.1.10:8000/dev/storage?op=put&key=h%2Fhh%2Fa%2Bb%2FL0.jpg&exp=1&sig=x'

function reset() {
  cloudCalls = []
  requestCalls = []
  cloudResult = { statusCode: 200, header: {}, data: { etag: '"body-etag"' } }
  requestResult = { statusCode: 200, header: { ETag: '"header-etag"' }, data: {} }
}

test('1. 有 container_path：走 callContainer，path 逐字不改，ArrayBuffer 与 Content-Type 正确', async () => {
  reset()
  const buf = new ArrayBuffer(16)
  const etag = await putLayer(OLD_URL, buf, { 'Content-Type': 'image/jpeg' }, 'tk', {
    container_path: CONTAINER_PATH,
    headers: { 'Content-Type': 'image/jpeg' }
  })

  assert.equal(cloudCalls.length, 1)
  assert.equal(requestCalls.length, 0, '容器通道不该再发 wx.request')
  assert.equal(cloudCalls[0].path, CONTAINER_PATH, '含 %2F 与 + 的 query 不能二次编码')
  assert.equal(cloudCalls[0].method, 'PUT')
  assert.equal(cloudCalls[0].data, buf)
  assert.equal(cloudCalls[0].header['Content-Type'], 'image/jpeg')
  assert.equal(cloudCalls[0].timeout, 15000)
  assert.equal(etag, '"body-etag"', 'res.header 无 ETag 时必须从 res.data.etag 兜底')
})

test('2. 响应头有 ETag 时优先用响应头', async () => {
  reset()
  cloudResult = { statusCode: 200, header: { etag: '"header-etag"' }, data: { etag: '"body-etag"' } }
  const etag = await putLayer(OLD_URL, new ArrayBuffer(4), {}, 'tk', { container_path: CONTAINER_PATH })
  assert.equal(etag, '"header-etag"')
  assert.equal(cloudCalls[0].header['Content-Type'], 'image/jpeg', '缺省 Content-Type 也要显式带上')
})

test('3. 容器通道 403 仍归 EXPIRED（换票，不做无意义重试）', async () => {
  reset()
  cloudResult = { statusCode: 403, header: {}, data: {} }
  await assert.rejects(
    putLayer(OLD_URL, new ArrayBuffer(4), {}, 'tk', { container_path: CONTAINER_PATH }),
    (e) => e.code === 'EXPIRED' && e.statusCode === 403
  )
})

test('4. 无 container_path：回落 wx.request，超时 120s 且从响应头取 ETag', async () => {
  reset()
  const buf = new ArrayBuffer(4)
  const etag = await putLayer(OLD_URL, buf, { 'Content-Type': 'image/jpeg' }, 'tk', { url: OLD_URL })
  assert.equal(requestCalls.length, 1)
  assert.equal(cloudCalls.length, 0)
  assert.equal(requestCalls[0].url, OLD_URL)
  assert.equal(requestCalls[0].data, buf)
  assert.equal(requestCalls[0].timeout, 120000)
  assert.equal(etag, '"header-etag"')
})

test('5. 容器超时是可重试错误（UPLOAD_TIMEOUT），不是换票错误', async () => {
  reset()
  cloudResult = new Error('callContainer timeout')
  await assert.rejects(
    putLayer(OLD_URL, new ArrayBuffer(4), {}, 'tk', { container_path: CONTAINER_PATH }),
    (e) => e.code === 'UPLOAD_TIMEOUT'
  )
})
