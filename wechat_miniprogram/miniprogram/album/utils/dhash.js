/**
 * dhash.js — A06 手机侧 64bit dHash（零依赖、确定性）。
 *
 * 对归一后的 L0 缩到 9×8 灰度，每行比较相邻像素（左 > 右记 1），得到 64bit。
 * 输出 16 位小写 hex，随 upload tickets 的 perceptual_hash 上报；后端只分组、
 * 不补算、不自动删除。字节序固定：第一个比较是最低位，hex 与后端汉明距离同口径。
 */

/** 纯函数：gray 长度 = width*height，推荐 9×8；其他尺寸按每行 width-1 个 bit。 */
function dhash64FromGray(gray, width, height) {
  if (!gray || !Number.isInteger(width) || !Number.isInteger(height) || width < 2 || height < 1) {
    throw Object.assign(new Error('invalid dhash input'), { code: 'EXIF_INVALID' })
  }
  if (gray.length < width * height) {
    throw Object.assign(new Error('gray too short'), { code: 'EXIF_INVALID' })
  }
  const bits = []
  for (let y = 0; y < height; y += 1) {
    for (let x = 0; x < width - 1; x += 1) {
      bits.push(gray[y * width + x] > gray[y * width + x + 1] ? '1' : '0')
    }
  }
  // 标准用法是 9×8 = 64bit；异常尺寸也返回完整 bit 串的 hex，不静默截断。
  const padded = bits.join('').padStart(Math.ceil(bits.length / 4) * 4, '0')
  const hex = []
  for (let i = 0; i < padded.length; i += 4) hex.push(parseInt(padded.slice(i, i + 4), 2).toString(16))
  return hex.join('')
}

/** canvas 版：把传入图像缩到 9×8 后算 dHash。会重置 canvas 尺寸，调用方随后需重绘。 */
function dhashFromCanvas(canvas, img) {
  const w = 9
  const h = 8
  canvas.width = w
  canvas.height = h
  const ctx = canvas.getContext('2d')
  ctx.drawImage(img, 0, 0, w, h)
  const data = ctx.getImageData(0, 0, w, h).data
  const gray = new Uint8ClampedArray(w * h)
  for (let i = 0; i < w * h; i += 1) {
    gray[i] = (data[i * 4] * 299 + data[i * 4 + 1] * 587 + data[i * 4 + 2] * 114) / 1000
  }
  return dhash64FromGray(gray, w, h)
}

module.exports = { dhash64FromGray, dhashFromCanvas }
