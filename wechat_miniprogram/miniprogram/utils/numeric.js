// 首页通用数值工具。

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
