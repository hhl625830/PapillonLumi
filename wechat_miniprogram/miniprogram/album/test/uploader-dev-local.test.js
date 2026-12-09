/**
 * uploader-dev-local.test.js — 开发版上传必须打本机后端，不能被 container_path 带去云托管
 *
 * 2026-12-09 真机事故：票面同时下发 url 与 container_path，putLayer 只看后者，
 * 开发版也走 callContainer；结果是 ticket 全部 201、/dev/storage 一条 PUT 都没到，
 * 页面一直「上传中 0%」。开发版的正确通道是 url + wx.request。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

let cloudCalls = 0
let requestCalls = 0

global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  cloud: {
    callContainer: () => {
      cloudCalls += 1
    }
  },
  request: (opts) => {
    requestCalls += 1
    opts.success({ statusCode: 200, header: { ETag: '"local-etag"' }, data: {} })
  }
}

const { putLayer } = require('../utils/uploader')

test('开发版即使票面带 container_path，也必须走 wx.request 打本机后端', async () => {
  const etag = await putLayer(
    'http://192.168.1.10:8000/dev/storage?op=put&key=h%2Fhh%2Fa%2FL0.jpg&exp=1&sig=x',
    new ArrayBuffer(8),
    { 'Content-Type': 'image/jpeg' },
    'tk',
    { container_path: '/dev/storage?op=put&key=h%2Fhh%2Fa%2FL0.jpg&exp=1&sig=x' }
  )
  assert.equal(cloudCalls, 0, '开发版不许走云托管通道')
  assert.equal(requestCalls, 1, '必须有一条本机 PUT')
  assert.equal(etag, '"local-etag"')
})
