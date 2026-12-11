/**
 * preview-nav.js — 打开大图预览页的唯一入口
 *
 * 为什么要单独一个 util：gallery 与 home 都要跳这一页，而跳转前必须把
 * 「整份列表 + 当前索引」交接过去。两处各写一遍，迟早有一处忘了过滤没有
 * thumb_url 的项，索引就整体错位一格 —— 用户点 A 看到 B。
 *
 * 不走 URL query：assets 数组塞进 query 会超长，中文文件名还要反复编解码。
 */

/**
 * @param {Array}  items   候选列表（可含无效项，内部过滤）
 * @param {string} assetId 想先看的那一张；找不到时从第一张开始
 */
function openPreview(items, assetId) {
  const list = (items || []).filter((it) => it && (it.thumb_url || it.preview_url) && it.asset_id)
  if (list.length === 0) return

  const found = list.findIndex((it) => it.asset_id === assetId)
  const index = found >= 0 ? found : 0

  const app = typeof getApp === 'function' ? getApp() : null
  if (app && app.globalData) {
    app.globalData.albumPreview = { list, index }
  }

  wx.navigateTo({
    url: '/album/pages/preview/preview',
    /* 页面读的是 globalData，这里失败只会白屏一页，不如直接告诉用户 */
    fail: () => wx.showToast({ title: '打不开预览', icon: 'none' })
  })
}

module.exports = { openPreview }
