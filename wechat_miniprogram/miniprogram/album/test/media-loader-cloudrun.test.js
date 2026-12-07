/**
 * media-loader-cloudrun.test.js — 正式版取图通道（子进程桩，测 prod 分支）
 *
 * prod 下 ENV 在模块加载时由 envVersion 决定，所以必须开子进程。
 * 锁死：剥离 origin 得到 path+query（不解码 %2F / +）、responseType=arraybuffer、
 * 写本地文件并返回路径；失败仍 resolve('')，绝不阻断渲染。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')
const { spawnSync } = require('node:child_process')

const mediaLoaderPath = require.resolve('../utils/media-loader')
const URL_OK =
  'https://demo.ap-shanghai.run.tcloudbase.com/dev/storage?op=get&key=h%2Fhh%2Fa%2Bb%2FL2.jpg&exp=1&sig=x'
const URL_FAIL =
  'https://demo.ap-shanghai.run.tcloudbase.com/dev/storage?op=get&key=h%2Fbad%2FL2.jpg&exp=1&sig=y'

const script = `
  const calls = []
  const writes = []
  global.wx = {
    getAccountInfoSync: () => ({ miniProgram: { envVersion: 'release' } }),
    env: { USER_DATA_PATH: '/data/usr' },
    getFileSystemManager: () => ({
      writeFile: (o) => { writes.push({ filePath: o.filePath, bytes: o.data.byteLength }); o.success() }
    }),
    downloadFile: () => { throw new Error('prod 不该用 wx.downloadFile') },
    cloud: {
      callContainer: (o) => {
        calls.push({ path: o.path, responseType: o.responseType, method: o.method })
        if (o.path.indexOf('%2Fbad%2F') >= 0) o.fail({ errMsg: 'offline' })
        else o.success({ statusCode: 200, header: {}, data: new ArrayBuffer(16) })
      }
    }
  }
  const m = require(${JSON.stringify(mediaLoaderPath)})
  Promise.all([
    m.downloadToLocal(${JSON.stringify(URL_OK)}),
    m.downloadToLocal(${JSON.stringify(URL_FAIL)}),
    Promise.resolve(m.toContainerPath(${JSON.stringify(URL_OK)}))
  ]).then((r) => {
    console.log = () => {}
    console.error = () => {}
    process.stdout.write(JSON.stringify({ paths: r, calls, writes }))
  })
`

test('1. prod 剥离 origin → callContainer arraybuffer → 写本地文件，失败 resolve 空串', () => {
  const r = spawnSync(process.execPath, ['-e', script], { encoding: 'utf8' })
  assert.equal(r.status, 0, r.stderr)
  const out = JSON.parse(r.stdout.slice(r.stdout.indexOf('{"paths"')))

  const expectedPath = '/dev/storage?op=get&key=h%2Fhh%2Fa%2Bb%2FL2.jpg&exp=1&sig=x'
  assert.equal(out.paths[2], expectedPath, '只剥 origin，query 逐字保留')
  assert.equal(out.calls.length, 2)
  assert.equal(out.calls[0].path, expectedPath)
  assert.equal(out.calls[0].responseType, 'arraybuffer')
  assert.equal(out.calls[0].method, 'GET')
  assert.ok(out.paths[0].indexOf('/data/usr/media_') === 0, '应返回本地文件路径：' + out.paths[0])
  assert.ok(out.paths[0].endsWith('.jpg'))
  assert.equal(out.writes.length, 1)
  assert.equal(out.writes[0].bytes, 16)
  assert.equal(out.paths[1], '', '失败必须 resolve("") 保留远程 URL 兜底')
})

test('2. toContainerPath 对非绝对地址返回空串（本地临时文件不被误当远程 URL）', () => {
  const { spawnSync: spawn } = require('node:child_process')
  const r = spawn(
    process.execPath,
    ['-e', `
      global.wx = { getAccountInfoSync: () => ({ miniProgram: { envVersion: 'release' } }) }
      const m = require(${JSON.stringify(mediaLoaderPath)})
      process.stdout.write(JSON.stringify([
        m.toContainerPath('http://tmp/wxfile.jpg'),
        m.toContainerPath('wxfile://usr/x.jpg'),
        m.toContainerPath('/dev/storage?op=get')
      ]))
    `],
    { encoding: 'utf8' }
  )
  assert.equal(r.status, 0, r.stderr)
  assert.deepEqual(JSON.parse(r.stdout), ['', '', '/dev/storage?op=get'])
})
