/**
 * display-state.test.js — display-state.decide() 的四态判定
 *
 * 这里断言的是**判据与文案关键词**，不钉整句：文案改标点/措辞是正常的，
 * 钉整句会让每次文案微调都红一片（现有 test/*.test.js 全用 assert.match）。
 *
 * 重点是四条"写错就会骗人"的边界：
 *   ① 命中即终态，后面掉线也不回退；
 *   ② 任一次离线就落 offline，绝不落 timeout；
 *   ③ 软删后 now_showing 仍返回目标 → 必须 shown（assetDeleted 被忽略）；
 *   ④ 空 polls → pending，且 continuePolling=true（调用方据此决定要不要继续轮询）。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

const { decide, TEXT, MAX_ATTEMPT } = require('../utils/display-state')

const WANT = 'asset-aaa'
const OTHER = 'asset-bbb'

/** 造一条轮询结果 */
function poll(attempt, nowShowingAssetId, deviceOnline, assetDeleted) {
  return {
    attempt,
    nowShowingAssetId,
    deviceOnline: deviceOnline !== false,
    assetDeleted: !!assetDeleted
  }
}

test('① 首次（attempt 1）即命中 → shown', () => {
  const r = decide({ wantAssetId: WANT, polls: [poll(1, WANT, true)] })
  assert.equal(r.state, 'shown')
  assert.match(r.text, /已在相框上/)
  assert.equal(r.canRetry, false)
  assert.equal(r.continuePolling, false)
})

test('② 第 2 次才命中 → shown（前面那次不命中不算超时）', () => {
  const r = decide({ wantAssetId: WANT, polls: [poll(1, OTHER, true), poll(2, WANT, true)] })
  assert.equal(r.state, 'shown')
  assert.equal(r.continuePolling, false)
})

test('③ 四次都不命中且始终在线 → timeout，且可重试', () => {
  const polls = [1, 2, 3, 4].map((n) => poll(n, OTHER, true))
  const r = decide({ wantAssetId: WANT, polls })
  assert.equal(r.state, 'timeout')
  assert.match(r.text, /相框还没换图/)
  assert.equal(r.canRetry, true)
  assert.equal(r.continuePolling, false)
})

test('④ 第 2 次掉线 → offline（不许因在线过就继续等）', () => {
  const r = decide({ wantAssetId: WANT, polls: [poll(1, OTHER, true), poll(2, OTHER, false)] })
  assert.equal(r.state, 'offline')
  assert.match(r.text, /离线/)
  assert.equal(r.canRetry, false)
  assert.equal(r.continuePolling, false)
})

test('⑤ attempt 0 就已离线（发送时相框不在线）→ offline，一次都不轮询', () => {
  const r = decide({ wantAssetId: WANT, polls: [poll(0, null, false)] })
  assert.equal(r.state, 'offline')
  assert.equal(r.continuePolling, false)
})

test('⑥ 软删后 now_showing 仍返回目标 → shown（assetDeleted 不参与判定）', () => {
  const r = decide({ wantAssetId: WANT, polls: [poll(1, WANT, true, true)] })
  assert.equal(r.state, 'shown', '软删不等于没上屏，相框上会留到你换下一张')
})

test('⑦ 未知 asset_id（想要的和相框显示的一直不同）→ 第 4 次后 timeout', () => {
  const polls = [1, 2, 3].map((n) => poll(n, 'asset-ghost', true))
  assert.equal(decide({ wantAssetId: WANT, polls }).state, 'pending', '第 3 次还不该判超时')
  polls.push(poll(4, 'asset-ghost', true))
  assert.equal(decide({ wantAssetId: WANT, polls }).state, 'timeout')
})

test('⑧ 命中后才掉线 → 仍是 shown，不回退', () => {
  const r = decide({
    wantAssetId: WANT,
    polls: [poll(1, OTHER, true), poll(2, WANT, true), poll(3, OTHER, false)]
  })
  assert.equal(r.state, 'shown', '已经亮上去了是不可逆事实')
  assert.equal(r.continuePolling, false)
})

test('⑨ 空 polls（刚受理，尚无结果）→ pending 且继续轮询', () => {
  const r = decide({ wantAssetId: WANT, polls: [] })
  assert.equal(r.state, 'pending')
  assert.match(r.text, /已发送，相框联网后会显示/)
  assert.equal(r.canRetry, false)
  assert.equal(r.continuePolling, true)
})

test('⑩ 缺参数不抛异常（页面拿不到 assetId 时的兜底）', () => {
  assert.equal(decide().state, 'pending')
  assert.equal(decide({}).state, 'pending')
  assert.equal(decide({ wantAssetId: WANT }).state, 'pending')
  assert.equal(decide({ wantAssetId: WANT, polls: null }).state, 'pending')
})

test('⑪ 四态文案互不相同（同一产品不许两种说法）', () => {
  const vals = Object.values(TEXT)
  assert.equal(new Set(vals).size, vals.length)
})

test('⑫ MAX_ATTEMPT 是 4（与页面 +2/+6/+14/+30s 时序一致）', () => {
  assert.equal(MAX_ATTEMPT, 4)
})
