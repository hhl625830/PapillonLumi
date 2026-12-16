/**
 * display-state-contract.test.js — 上屏五态与后端契约的逐行回归 + 跨仓库防漂移
 *
 * 为什么必须存在：小程序与后端是**两个仓库**。后端的 `display-result-e2e.mjs`
 * 与这里的 `deriveDisplayState()` 各自实现同一张 9 行判定表；只要有一边改了而
 * 另一边没跟上，用户看到的就是"后端说失败、小程序说正在发送"。契约文档挡不住
 * 这种漂移，只有"两端读同一份机器可读 JSON + 校验 sha256"能挡。
 *
 * 纪律：**取不到权威文件就 FAIL，绝不 skip**。skip 会让"另一个仓库把表改了"
 * 这件事在 CI 上完全隐身 —— 那正是这套机制要防的情况。
 *
 * 运行：node --test test/display-state-contract.test.js
 * 覆盖权威文件：DISPLAY_STATE_FIXTURE=/path/to/display-state-table.json node --test ...
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')
const fs = require('node:fs')
const path = require('node:path')
const { createHash } = require('node:crypto')

const { deriveDisplayState, COPY_KEYS, STATES, TABLE_VERSION } = require('../utils/display-state')
// 运行时表：小程序不能直接 require('.json')，所以同一份契约另有 .js 导出副本
const RUNTIME_TABLE = require('../utils/display-state-table.js')

const LOCAL = path.resolve(__dirname, '../utils/display-state-table.json')
const DEFAULT_AUTHORITATIVE = path.resolve(
  __dirname,
  '../../../../../album_firmware/backend/test/fixtures/display-state-table.json'
)
const AUTHORITATIVE = process.env.DISPLAY_STATE_FIXTURE
  ? path.resolve(process.env.DISPLAY_STATE_FIXTURE)
  : DEFAULT_AUTHORITATIVE

const table = JSON.parse(fs.readFileSync(LOCAL, 'utf8'))

test('运行时 JS 表与 JSON 契约副本逐字段一致（禁止手写 JS 副本漂移）', () => {
  assert.deepEqual(RUNTIME_TABLE, table)
})

function sha256(file) {
  return createHash('sha256').update(fs.readFileSync(file)).digest('hex')
}

test('契约版本是 display-state-table.v1（版本号变了必须先对齐两个仓库）', () => {
  assert.equal(table.version, 'display-state-table.v1')
  assert.equal(TABLE_VERSION, table.version, 'display-state.js 读到的版本必须与测试读到的同一份')
})

test('判定表恰好 9 行，且四态齐全（browsing 是固件 P1 的保留位，也要在表里）', () => {
  assert.equal(table.rows.length, 9)
  const seen = new Set(table.rows.map((r) => r.expect.state))
  for (const s of ['not_sent', 'accepted', 'shown', 'browsing', 'not_shown']) {
    assert.ok(seen.has(s), '缺少状态 ' + s)
  }
  assert.deepEqual(STATES, ['not_sent', 'accepted', 'shown', 'browsing', 'not_shown'])
})

test('权威 fixture 可取且与本仓库副本逐字节一致（取不到 FAIL，不 skip）', () => {
  assert.ok(
    fs.existsSync(AUTHORITATIVE),
    '找不到权威 fixture：' + AUTHORITATIVE + ' —— 设置 DISPLAY_STATE_FIXTURE 指向它；此处不允许 skip'
  )
  assert.equal(
    sha256(AUTHORITATIVE),
    sha256(LOCAL),
    '两端判定表已漂移：请同步 backend/test/fixtures/display-state-table.json 与 utils/display-state-table.json'
  )
})

/* 9 行逐条喂给纯函数，每条都是独立 test，CI 里能直接看出是哪行失配 */
for (const row of table.rows) {
  test(`第 ${row.row} 行：${row.when}`, () => {
    const last = row.given.last_command
    const self = last && last.asset_id && last.created_at
      ? { asset_id: last.asset_id, created_at: last.created_at }
      : null
    const got = deriveDisplayState({
      now_showing: row.given.now_showing || null,
      last_command: last,
      self,
      now: table.canonical_input ? table.canonical_input.now : new Date().toISOString()
    })

    assert.equal(got.state, row.expect.state, 'state 不符')
    assert.equal(got.copyKey, row.expect.copy_key, 'copyKey 不符')
    assert.equal(got.retryable, row.expect.retryable, 'retryable 不符')
    assert.equal(got.countsAsFailure, row.expect.counts_as_failure, 'countsAsFailure 不符')
    if (row.expect.tone) assert.equal(got.tone, row.expect.tone, 'tone 不符')

    /* 文案只能取 copy_keys —— 页面里自造一句就会被这里拦下 */
    if (got.copyKey === null) {
      assert.equal(got.text, '')
      assert.equal(got.tone, 'muted')
    } else {
      assert.ok(COPY_KEYS[got.copyKey], '文案键不在 copy_keys 里：' + got.copyKey)
      assert.equal(got.text, COPY_KEYS[got.copyKey].zh, '文案与 copy_keys 不一致')
      assert.equal(got.tone, COPY_KEYS[got.copyKey].tone)
    }
  })
}

test('第 5 行的四种失败原因各自落到自己的文案键', () => {
  const row = table.rows.find((r) => r.row === 5)
  for (const reason of row.reason_group) {
    const got = deriveDisplayState({
      now_showing: null,
      last_command: Object.assign({}, row.given.last_command, { reason }),
      self: null,
      now: ''
    })
    assert.equal(got.state, 'not_shown')
    assert.equal(got.copyKey, 'not_shown.failed.' + reason)
    assert.equal(got.countsAsFailure, true)
    assert.equal(got.retryable, true)
    assert.equal(got.tone, 'warning')
  }
})

test('失败与未切换必须措辞与颜色都不同（failed 警示 / ignored 中性）', () => {
  const failed = deriveDisplayState({
    last_command: { result: 'failed', reason: 'storage_full' },
    now_showing: null, self: null, now: ''
  })
  const ignored = deriveDisplayState({
    last_command: { result: 'ignored', reason: null },
    now_showing: null, self: null, now: ''
  })
  assert.notEqual(failed.copyKey, ignored.copyKey)
  assert.notEqual(failed.tone, ignored.tone)
  assert.equal(failed.countsAsFailure, true)
  assert.equal(ignored.countsAsFailure, false)
})

test('晚到栅栏收敛优先于 accepted/expired，且缺 created_at 时不启用', () => {
  const showing = { asset_id: 'asset-a', since: '2026-12-13T10:00:04.000Z' }
  const late = {
    result: null, expired: false, asset_id: 'asset-a',
    created_at: '2026-12-13T10:00:00.000Z', acked_at: null
  }
  const hit = deriveDisplayState({
    now_showing: showing, last_command: late,
    self: { asset_id: 'asset-a', created_at: late.created_at }, now: ''
  })
  assert.equal(hit.state, 'shown', '晚到 ack 必须收敛，不能停在已受理')

  const noStamp = deriveDisplayState({
    now_showing: showing, last_command: late,
    self: { asset_id: 'asset-a', created_at: '' }, now: ''
  })
  assert.equal(noStamp.state, 'accepted', '没有受理时刻时不能靠空串把任意 since 都比成已显示')

  const other = deriveDisplayState({
    now_showing: showing, last_command: late,
    self: { asset_id: 'asset-b', created_at: late.created_at }, now: ''
  })
  assert.equal(other.state, 'accepted', '别家的 now_showing 不能触发本张的栅栏')
})
