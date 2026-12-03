/**
 * duplicate.js — 重复候选组的用户确认计划。
 * keep_advice 是后端给出的完整优先序，只有第一项是建议保留项；其余仍是候选删除项。
 */
function planDuplicateRemoval(group) {
  const ids = Array.from(new Set((group && group.asset_ids) || []))
  const keepId = (group && group.keep_advice && group.keep_advice[0]) || ''
  if (!keepId || ids.indexOf(keepId) < 0) return { keepId: '', remove: [] }
  return { keepId, remove: ids.filter((id) => id !== keepId) }
}

module.exports = { planDuplicateRemoval }
