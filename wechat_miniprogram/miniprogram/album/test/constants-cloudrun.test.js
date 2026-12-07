/**
 * constants-cloudrun.test.js — 正式版接口基址改成「空串 = 走 callContainer」
 *
 * 现有 api-base*.test.js 继续锁死 dev 探测逻辑；这里只加云托管引入的新契约，
 * 并确认 dev 的 detectEnv / 覆盖键 / 候选表读取没有回归。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')
const { spawnSync } = require('node:child_process')

const constantsPath = require.resolve('../utils/constants')

test('1. prod：API_BASE.prod 为空、resolveApiBase/getApiBase 都返回空串且不探测', () => {
  const script = `
    console.log = () => {}; console.warn = () => {}
    let requests = 0
    let storageReads = 0
    global.wx = {
      getAccountInfoSync: () => ({ miniProgram: { envVersion: 'release' } }),
      getStorageSync: () => { storageReads += 1; return 'http://10.0.0.1:8000' },
      request: () => { requests += 1 }
    }
    const c = require(${JSON.stringify(constantsPath)})
    Promise.all([c.resolveApiBase(), c.getApiBase()]).then((r) => {
      process.stdout.write(JSON.stringify({
        prod: c.API_BASE.prod, resolved: r[0], legacy: r[1], requests, storageReads,
        env: c.CLOUD_ENV, service: c.CLOUD_SERVICE
      }))
    })
  `
  const r = spawnSync(process.execPath, ['-e', script], { encoding: 'utf8' })
  assert.equal(r.status, 0, r.stderr)
  const out = JSON.parse(r.stdout)
  assert.equal(out.prod, '', 'prod 不再是 https://api.example.com')
  assert.equal(out.resolved, '', '空串表示走 callContainer')
  assert.equal(out.legacy, '')
  assert.equal(out.requests, 0)
  assert.equal(out.storageReads, 0)
  assert.equal(typeof out.env, 'string')
  assert.equal(typeof out.service, 'string')
  assert.ok(out.service.length > 0, 'X-WX-SERVICE 服务名不能为空')
})

test('2. dev：detectEnv / 覆盖键 / 额外候选读取保持原样', () => {
  const script = `
    console.log = () => {}; console.warn = () => {}
    let storageReads = 0
    global.wx = {
      getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
      getStorageSync: (k) => {
        storageReads += 1
        if (k === 'api_base_override') return 'http://192.168.1.10:8000/'
        if (k === 'api_base_candidates') return ['http://10.0.0.2:8000', 'bad']
        return ''
      }
    }
    const c = require(${JSON.stringify(constantsPath)})
    process.stdout.write(JSON.stringify({
      env: c.detectEnv(),
      override: c.readOverride(),
      extra: c.readExtraCandidates(),
      list: c.buildCandidateList(c.readOverride(), c.readExtraCandidates(), c.DEV_LAN_CANDIDATES, c.API_BASE.dev),
      storageReads
    }))
  `
  const r = spawnSync(process.execPath, ['-e', script], { encoding: 'utf8' })
  assert.equal(r.status, 0, r.stderr)
  const out = JSON.parse(r.stdout)
  assert.equal(out.env, 'dev')
  assert.equal(out.override, 'http://192.168.1.10:8000')
  assert.deepEqual(out.extra, ['http://10.0.0.2:8000'])
  assert.ok(out.list.length >= 3)
  assert.ok(out.storageReads > 0)
})
