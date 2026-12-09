/**
 * exif.js — 轻量 EXIF 读取（只读三项，不做全量解析）
 *
 * 目的只有四个：
 *   1. 取 `captured_at`（Exif IFD 的 0x9003 DateTimeOriginal，缺失时退回 IFD0 的 0x0132）
 *      —— 上传 ticket 契约里有这个字段，缺了 chat 的「按时间找照片」就没有数据基础
 *   2. 判断原图是否带 GPS IFD（0x8825），用于日志留痕：剥离前有没有、剥离后是否归零
 *   3. **V1.6**：读取 GPS IFD 的经纬度（0x0002 / 0x0004），只用于一次逆地理换粗地名；
 *      坐标不写回文件、不写 ticket，L0 仍由 canvas 重编码 + stripApp1 彻底剥离
 *   4. 校验产物是否干净：canvas 重编码后 L0 不应再出现任何 APP1/Exif 段
 *
 * 刻意不做的事：
 *   - 不解析 GPS 海拔、速度、时间戳、方向；只取 lat/lng 两对 rational
 *   - 不解析完整 EXIF（含缩略图，可能上百 KB）。只读文件头 128KB
 *   - 不依赖 EXIF Orientation 做方向归一 —— 用 wx.getImageInfo 的 orientation 更可靠
 *
 * GPS / 设备标识 / 拍摄参数的**主要剥离**发生在 canvas 重编码时（重编码只保留像素）。
 * 但 iOS 真机实测：canvas 输出仍会带一个只含色彩空间/尺寸的 APP1 段（无害但触发 exifFree 断言）。
 * 因此本模块额外提供 stripApp1()：在字节层物理删除所有 APP1 段，不依赖平台编码器行为；
 * 剥离结果留在内存缓存（wxfile://tmp/ 的临时文件在 iOS 上只读，写回必然 permission denied），
 * 由 readAll()/statSize() 优先命中。transcode 随后重算 sha256 与 exifFree 校验，
 * uploader PUT 时也读同一份字节 —— 出端字节、申报体积、哈希三者一致。
 */

/** 只读文件头这么多字节；Exif APP1 段几乎总是紧跟在 SOI 之后 */
const HEAD_BYTES = 128 * 1024

/**
 * A02 EXIF 白名单：只保留 L0 派生副本真正需要的字段（契约先行，常量不落 DB）。
 *
 * 只列派生副本真正需要的三项：拍摄时间（两级来源）与方向。定位指针只在既有
 * parse() 里读「有没有」用于剥离留痕，不进白名单、不解析、不落到任何副本或契约。
 * 其余 EXIF（设备标识、镜头参数、缩略图等）一律不读不传：剥离仍由 canvas
 * 重编码 + stripApp1() 完成，下面的常量不改变任何既有解析/缓存行为
 * （iOS 内存缓存逻辑保持原样）。
 */
const EXIF_ALLOWLIST = Object.freeze({
  date_time_original: 0x9003,
  date_time: 0x0132,
  orientation: 0x0112,
  copy_to_derived: Object.freeze([0x9003, 0x0132, 0x0112])
})

/**
 * 剥离后的字节缓存在内存里，**不回写临时文件**。
 *
 * 真机实测（2026-11-25）：iOS 上 wx.canvasToTempFilePath 产出的 wxfile://tmp/ 文件
 * 是只读的，FileSystemManager.writeFile 一律 `permission denied`。所以剥离结果
 * 不能靠覆盖文件传递，只能留在内存里，由 readAll()/statSize() 优先命中。
 *
 * key 是临时文件路径，同一批上传内有效（transcode → uploader 都在同一 JS 上下文）。
 * 容量上限防止连续多批上传把缓存堆起来；超出时淘汰最早的一半（Map 保持插入序）。
 */
const strippedBytes = new Map()
const STRIP_CACHE_MAX = 40

function rememberStripped(filePath, buffer) {
  if (strippedBytes.size >= STRIP_CACHE_MAX) {
    let i = 0
    for (const key of strippedBytes.keys()) {
      if (i++ >= STRIP_CACHE_MAX / 2) break
      strippedBytes.delete(key)
    }
  }
  strippedBytes.set(filePath, buffer)
}

function getFs() {
  return wx.getFileSystemManager()
}

function statSize(filePath) {
  const cached = strippedBytes.get(filePath)
  if (cached) return Promise.resolve(cached.byteLength)
  return new Promise((resolve) => {
    getFs().stat({
      path: filePath,
      success: (res) => {
        const s = res && res.stats
        resolve(s && typeof s.size === 'number' ? s.size : 0)
      },
      fail: () => resolve(0)
    })
  })
}

function readRange(filePath, position, length) {
  return new Promise((resolve, reject) => {
    getFs().readFile({
      filePath,
      position,
      length,
      success: (res) => resolve(res.data),
      fail: (err) => reject(err)
    })
  })
}

/**
 * 整文件读入 ArrayBuffer，用于算 sha256 / 上传。
 * 已剥离的层优先走内存缓存 —— 这里返回的字节必须与 ticket 的 bytes、sha256
 * 以及最终 PUT 的字节是同一份，不能一处读缓存、一处读原文件。
 */
function readAll(filePath) {
  const cached = strippedBytes.get(filePath)
  if (cached) return Promise.resolve(cached)
  return new Promise((resolve, reject) => {
    getFs().readFile({
      filePath,
      success: (res) => resolve(res.data),
      fail: (err) => reject(err)
    })
  })
}

function readU16(dv, off, le) {
  return dv.getUint16(off, le)
}

function readU32(dv, off, le) {
  return dv.getUint32(off, le)
}

/** 解析单个 IFD，返回 { tag, type, count, valOff, value } 数组 */
function readIfd(dv, u8, tiffStart, ifdOffset, le) {
  const out = []
  const base = tiffStart + ifdOffset
  if (base < 0 || base + 2 > u8.length) return out
  const count = readU16(dv, base, le)
  if (count > 512) return out // 防御：异常文件

  for (let i = 0; i < count; i++) {
    const e = base + 2 + i * 12
    if (e + 12 > u8.length) break
    out.push({
      tag: readU16(dv, e, le),
      type: readU16(dv, e + 2, le),
      count: readU32(dv, e + 4, le),
      valOff: e + 8,
      value: readU32(dv, e + 8, le)
    })
  }
  return out
}

/**
 * 读 GPS 的 3 个 RATIONAL（度/分/秒）。
 * 每个 RATIONAL = 8 字节（numerator u32 + denominator u32），3 个共 24 字节。
 * 分母为 0、偏移越界、count != 3 一律返回 null —— 坏 EXIF 不阻断上传。
 */
function readRational3(u8, dv, tiffStart, entry, le) {
  if (!entry || entry.type !== 5 || entry.count !== 3) return null
  const start = tiffStart + entry.value
  if (start < 0 || start + 24 > u8.length) return null
  const out = []
  for (let i = 0; i < 3; i++) {
    const off = start + i * 8
    const num = readU32(dv, off, le)
    const den = readU32(dv, off + 4, le)
    if (!den) return null
    out.push(num / den)
  }
  return out
}

/** 度分秒 → 十进制度；非法值返回 null */
function dmsToDegrees(parts) {
  if (!parts || parts.length !== 3) return null
  const [d, m, s] = parts
  if (![d, m, s].every((v) => Number.isFinite(v))) return null
  if (d < 0 || m < 0 || m >= 60 || s < 0 || s >= 60) return null
  return d + m / 60 + s / 3600
}

/** 按 ASCII 读取条目值；count ≤ 4 时值内联在条目里，否则 value 是偏移 */
function readAscii(u8, tiffStart, entry) {
  const size = entry.count
  if (!size || size > 256) return null
  const start = size <= 4 ? entry.valOff : tiffStart + entry.value
  if (start < 0 || start + size > u8.length) return null

  let s = ''
  for (let i = 0; i < size; i++) {
    const c = u8[start + i]
    if (c === 0) break
    s += String.fromCharCode(c)
  }
  return s || null
}

/**
 * EXIF 时间戳转 ISO 8601。
 * 注意：EXIF 2.2 的 DateTimeOriginal 不带时区（2.31 才有 OffsetTimeOriginal），
 * 这里按**手机本地时区**解释后转 UTC。与拍摄地跨时区时会偏移，属于已知取舍。
 */
function exifTimeToIso(raw) {
  if (!raw) return null
  const m = /^(\d{4})[:\-](\d{2})[:\-](\d{2})[ T](\d{2}):(\d{2}):(\d{2})/.exec(String(raw).trim())
  if (!m) return null

  const y = +m[1], mo = +m[2], d = +m[3]
  const hh = +m[4], mi = +m[5], ss = +m[6]
  if (y < 1900 || y > 2200 || mo < 1 || mo > 12 || d < 1 || d > 31) return null
  if (hh > 23 || mi > 59 || ss > 60) return null

  const dt = new Date(y, mo - 1, d, hh, mi, ss, 0)
  if (isNaN(dt.getTime())) return null
  return dt.toISOString()
}

/**
 * 解析一段 JPEG 字节。
 * @returns {{ isJpeg:boolean, hasExif:boolean, hasGps:boolean,
 *             gps:{lat:number,lng:number}|null,
 *             orientation:number|null, capturedAt:string|null }}
 */
function parse(buffer) {
  const out = {
    isJpeg: false,
    hasExif: false,
    hasGps: false,
    gps: null,
    orientation: null,
    capturedAt: null
  }
  if (!buffer || buffer.byteLength < 4) return out

  const u8 = new Uint8Array(buffer)
  const dv = new DataView(buffer)
  if (u8[0] !== 0xFF || u8[1] !== 0xD8) return out
  out.isJpeg = true

  try {
    // ---- 1. 扫段，定位 APP1/Exif ----
    let tiffStart = -1
    let off = 2
    while (off + 4 <= u8.length) {
      if (u8[off] !== 0xFF) {
        off += 1
        continue
      }
      const marker = u8[off + 1]
      if (marker === 0xFF) {
        off += 1 // 填充
        continue
      }
      // 无长度字段的标记：TEM / RST0-7 / SOI / EOI
      if (marker === 0x01 || (marker >= 0xD0 && marker <= 0xD9)) {
        off += 2
        continue
      }
      if (marker === 0xDA) break // SOS 之后是压缩图像数据，不再有元数据段

      const segLen = dv.getUint16(off + 2)
      if (segLen < 2) break
      const dataStart = off + 4

      if (marker === 0xE1 && dataStart + 6 <= u8.length) {
        const isExif =
          u8[dataStart] === 0x45 && u8[dataStart + 1] === 0x78 &&
          u8[dataStart + 2] === 0x69 && u8[dataStart + 3] === 0x66 &&
          u8[dataStart + 4] === 0x00 && u8[dataStart + 5] === 0x00
        if (isExif) {
          out.hasExif = true
          tiffStart = dataStart + 6
          break
        }
      }
      off = off + 2 + segLen
    }

    if (tiffStart < 0 || tiffStart + 8 > u8.length) return out

    // ---- 2. TIFF 头 ----
    const bom = readU16(dv, tiffStart, true)
    let le
    if (bom === 0x4949) le = true            // "II" 小端
    else if (bom === 0x4D4D) le = false      // "MM" 大端
    else return out
    if (readU16(dv, tiffStart + 2, le) !== 0x002A) return out

    // ---- 3. IFD0 ----
    const ifd0 = readIfd(dv, u8, tiffStart, readU32(dv, tiffStart + 4, le), le)
    let exifIfdOffset = 0
    let gpsIfdOffset = 0
    let dateTime = null

    for (let i = 0; i < ifd0.length; i++) {
      const e = ifd0[i]
      if (e.tag === 0x8825) {
        out.hasGps = true
        gpsIfdOffset = e.value
      } else if (e.tag === 0x0112) out.orientation = e.value // Orientation (SHORT 内联)
      else if (e.tag === 0x8769) exifIfdOffset = e.value     // ExifIFDPointer
      else if (e.tag === 0x0132) dateTime = readAscii(u8, tiffStart, e)
    }

    // ---- 4. Exif IFD：优先 DateTimeOriginal ----
    let dateOriginal = null
    if (exifIfdOffset) {
      const ifdExif = readIfd(dv, u8, tiffStart, exifIfdOffset, le)
      for (let i = 0; i < ifdExif.length; i++) {
        if (ifdExif[i].tag === 0x9003) {
          dateOriginal = readAscii(u8, tiffStart, ifdExif[i])
          break
        }
      }
    }

    // ---- 5. GPS IFD：只取 lat/lng 两对 rational，不读海拔/速度/时间 ----
    if (gpsIfdOffset) {
      const ifdGps = readIfd(dv, u8, tiffStart, gpsIfdOffset, le)
      let latRef = ''
      let lngRef = ''
      let latParts = null
      let lngParts = null
      for (let i = 0; i < ifdGps.length; i++) {
        const e = ifdGps[i]
        if (e.tag === 0x0001) latRef = readAscii(u8, tiffStart, e) || ''
        else if (e.tag === 0x0002) latParts = readRational3(u8, dv, tiffStart, e, le)
        else if (e.tag === 0x0003) lngRef = readAscii(u8, tiffStart, e) || ''
        else if (e.tag === 0x0004) lngParts = readRational3(u8, dv, tiffStart, e, le)
      }
      const lat = dmsToDegrees(latParts)
      const lng = dmsToDegrees(lngParts)
      if (lat !== null && lng !== null && lat <= 90 && lng <= 180) {
        out.gps = {
          lat: /^s/i.test(latRef) ? -lat : lat,
          lng: /^w/i.test(lngRef) ? -lng : lng
        }
      }
    }

    // 两级回退：DateTimeOriginal 优先；它存在但格式非法时仍要退回 IFD0 的 DateTime，
    // 不能因为「读到了一个坏值」就整条时间链断掉
    out.capturedAt = exifTimeToIso(dateOriginal) || exifTimeToIso(dateTime)
    return out
  } catch (e) {
    // 异常 EXIF 一律按「没读到」处理，绝不因为元数据有问题就阻断上传
    return out
  }
}

/**
 * 字节级剥离 JPEG 的所有 APP1 段（Exif / XMP）。
 *
 * 纯函数，不碰 wx —— 可在 node 里直接单测。按 JPEG 段结构遍历：
 * SOI(FFD8) 之后是一串 [FF marker len-hi len-lo payload] 段，SOS(FFDA) 之后是压缩数据。
 * 只删 marker=E1 的段，其余逐字节原样保留（不重编码、不改质量、不破坏像素）。
 *
 * @returns {{buffer:ArrayBuffer, removed:number, removedBytes:number}|null}
 *          null 表示非 JPEG / 结构异常 / 无 APP1（无需改动）
 */
function stripApp1Segments(buffer) {
  if (!buffer || buffer.byteLength < 4) return null
  const u8 = new Uint8Array(buffer)
  const dv = new DataView(buffer)
  if (u8[0] !== 0xFF || u8[1] !== 0xD8) return null // 非 JPEG

  // 第一遍：收集待删除的 [start, end) 区间
  const cuts = []
  let off = 2
  while (off + 4 <= u8.length) {
    if (u8[off] !== 0xFF) { off += 1; continue }
    const marker = u8[off + 1]
    if (marker === 0xFF) { off += 1; continue } // 填充字节
    if (marker === 0x01 || (marker >= 0xD0 && marker <= 0xD9)) { off += 2; continue }
    if (marker === 0xDA) break // SOS：后面是压缩数据，无元数据段
    const segLen = dv.getUint16(off + 2)
    if (segLen < 2) break
    const segEnd = off + 2 + segLen
    if (segEnd > u8.length) break // 结构异常，保守停止
    if (marker === 0xE1) cuts.push([off, segEnd])
    off = segEnd
  }
  if (!cuts.length) return null

  // 第二遍：跳过待删区间，逐段拷贝
  let total = u8.length
  for (let i = 0; i < cuts.length; i++) total -= (cuts[i][1] - cuts[i][0])
  const out = new Uint8Array(total)
  let src = 0
  let dst = 0
  for (let i = 0; i < cuts.length; i++) {
    const n = cuts[i][0] - src
    if (n > 0) { out.set(u8.subarray(src, cuts[i][0]), dst); dst += n }
    src = cuts[i][1]
  }
  if (src < u8.length) out.set(u8.subarray(src), dst)
  return { buffer: out.buffer, removed: cuts.length, removedBytes: u8.length - total }
}

/**
 * 读文件 → 剥 APP1 → 结果留在内存缓存（不写回文件）。返回 { removed, removedBytes, failed? }。
 * 非 JPEG 或结构异常时原样不动，返回 removed=0，不抛错。
 *
 * ⚠️ 为什么不写回文件：iOS 上 wxfile://tmp/ 的 canvas 导出文件是只读的，
 * writeFile 必然 `permission denied`（2026-11-25 真机 Console 实证）。写回失败
 * 曾让整张照片转码失败，用户只看到「照片信息损坏，无法读取」。
 * 现在剥离结果进 strippedBytes，readAll()/statSize() 优先命中，保证
 * sha256、ticket.bytes、PUT 字节三者一致且都无 EXIF。
 * 读文件失败仍降级为「保留原文件继续上传」，不让增强能力挡住上传本身。
 */
async function stripApp1(filePath) {
  try {
    const buf = await readAll(filePath)
    const result = stripApp1Segments(buf)
    if (!result) return { removed: 0, removedBytes: 0 }
    rememberStripped(filePath, result.buffer)
    return { removed: result.removed, removedBytes: result.removedBytes }
  } catch (e) {
    console.warn('[exif] stripApp1 读文件失败，保留原文件继续上传', filePath, (e && e.errMsg) || e)
    return { removed: 0, removedBytes: 0, failed: true }
  }
}

/** 读文件头并解析。文件不存在 / 非 JPEG / 无 EXIF 都返回可用的空结果，不抛错 */
async function readExif(filePath) {
  const empty = {
    isJpeg: false,
    hasExif: false,
    hasGps: false,
    gps: null,
    orientation: null,
    capturedAt: null
  }
  try {
    const size = await statSize(filePath)
    if (!size) return empty
    const head = await readRange(filePath, 0, Math.min(size, HEAD_BYTES))
    return parse(head)
  } catch (e) {
    return empty
  }
}

module.exports = {
  HEAD_BYTES,
  EXIF_ALLOWLIST,
  parse,
  readExif,
  readAll,
  statSize,
  stripApp1,
  stripApp1Segments
}
