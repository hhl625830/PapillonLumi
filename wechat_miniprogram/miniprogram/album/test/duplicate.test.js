const { test } = require('node:test')
const assert = require('node:assert/strict')
const { planDuplicateRemoval } = require('../utils/duplicate')

test('keep_advice 是完整排序时，只保留第一张，其余进入确认删除计划', () => {
  const plan = planDuplicateRemoval({
    asset_ids: ['a', 'b', 'c'],
    keep_advice: ['b', 'a', 'c']
  })
  assert.equal(plan.keepId, 'b')
  assert.deepEqual(plan.remove, ['a', 'c'])
})

test('保留建议缺失或不在组内时不给删除计划，避免误删全组', () => {
  assert.deepEqual(planDuplicateRemoval({ asset_ids: ['a', 'b'], keep_advice: [] }), { keepId: '', remove: [] })
  assert.deepEqual(planDuplicateRemoval({ asset_ids: ['a', 'b'], keep_advice: ['x'] }), { keepId: '', remove: [] })
})

test('重复 asset_id 去重，候选顺序稳定', () => {
  const plan = planDuplicateRemoval({ asset_ids: ['a', 'b', 'a'], keep_advice: ['a', 'b'] })
  assert.deepEqual(plan.remove, ['b'])
})
