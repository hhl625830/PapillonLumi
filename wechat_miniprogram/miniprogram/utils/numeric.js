// 本文件由 tools/split-index.js 从 pages/index/index.js 自动拆出，请勿手改内容。
// 需要调整请先改 index.js 后重跑脚本，或直接编辑本文件并从 index.js 摘掉对应片段。

function clampNumber(value, min, max) {
  const number = Number(value)
  if (!Number.isFinite(number)) {
    return min
  }
  return Math.max(min, Math.min(max, number))
}

function pad(n) {
  return String(n).padStart(2, '0')
}

module.exports = {
  clampNumber,
  pad
}
