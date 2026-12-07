/**
 * format.js — 展示层格式化
 */

/** 字节 → 人类可读，保留一位小数 */
function formatBytes(bytes) {
  if (!bytes || bytes < 0) return '0 MB'
  const mb = bytes / (1024 * 1024)
  if (mb >= 1024) return (mb / 1024).toFixed(1) + ' GB'
  return mb >= 10 ? Math.round(mb) + ' MB' : mb.toFixed(1) + ' MB'
}

/** 相对时间，只到「小时」粒度，超过 1 天显示日期 */
function formatRelative(iso) {
  if (!iso) return ''
  const t = new Date(iso).getTime()
  if (isNaN(t)) return ''
  const diff = Date.now() - t
  const min = Math.floor(diff / 60000)
  if (min < 1) return '刚刚'
  if (min < 60) return min + ' 分钟前'
  const hour = Math.floor(min / 60)
  if (hour < 24) return hour + ' 小时前'
  const d = new Date(t)
  return d.getMonth() + 1 + '月' + d.getDate() + '日'
}

/**
 * 照片状态徽标 —— **只返回异常态**，正常态返回 null（V1.4 §5 D3）
 *
 * 为什么删掉「可搜」/「索引中」：
 *   90% 的格子挂着同一句工程词，把真正异常的「上传失败」稀释掉了；而且
 *   「这张能不能被找到」只有在**找不到时**才是一个问题（答案给了找照片页的
 *   0 结果说明）。界面少一层噪音，异常态才立得住。
 *
 * 判定顺序仍是契约，不可调换（upload_status 与 index_status 是两条独立状态机）：
 *   upload_status=failed → 「上传失败」优先（照片根本没到云端，比索引更靠前）
 *   index_status=failed  → 「搜不到」（能显示但无法被检索到；原文案「识别失败」
 *                          是工程词，V1.4 改成用户能判断的「搜不到」）
 *   其余（含 index ready / indexing / 无索引状态）→ null，wxml 侧据此不渲染胶囊
 *
 * @param {object} asset 资产 DTO
 * @returns {{key:string, text:string}|null}
 */
function resolveAssetBadge(asset) {
  if (!asset) return null
  if (asset.upload_status === 'failed') return { key: 'upload_failed', text: '上传失败' }
  if (asset.index_status === 'failed') return { key: 'index_failed', text: '搜不到' }
  return null
}

module.exports = {
  formatBytes,
  formatRelative,
  resolveAssetBadge
}
