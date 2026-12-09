/**
 * exif-gps.test.js — V1.6 GPS IFD 解析
 *
 * 只锁两件事：经纬度读得对、坏 EXIF 不抛错。坐标是否上传由上传层决定，
 * 这里不碰网络、不碰 wx。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

const { parse } = require('../utils/exif')

const TIFF_START = 8
const IFD0_OFF = 8
const EXIF_IFD_OFF = 50
const GPS_IFD_OFF = 68
const DATE_TIME_OFF = 122
const DATE_ORIGINAL_OFF = 142
const LAT_RATIONAL_OFF = 162
const LNG_RATIONAL_OFF = 186
const TIFF_LEN = 210

function writeEntry(buf, off, tag, type, count, value) {
  buf.writeUInt16LE(tag, off)
  buf.writeUInt16LE(type, off + 2)
  buf.writeUInt32LE(count, off + 4)
  buf.writeUInt32LE(value >>> 0, off + 8)
}

function writeAscii(buf, off, text) {
  const s = String(text)
  buf.write(s, off, 'ascii')
  buf[off + s.length] = 0
}

function writeRationals(buf, off, pairs) {
  pairs.forEach(([num, den], i) => {
    buf.writeUInt32LE(num, off + i * 8)
    buf.writeUInt32LE(den, off + i * 8 + 4)
  })
}

/** 最小 JPEG + APP1/Exif；不含 SOS，parse() 扫到 APP1 就够 */
function buildJpeg(opts = {}) {
  const {
    latRef = 'N',
    lngRef = 'E',
    lat = [30, 15, 30],
    lng = [120, 10, 0],
    zeroLatDen = false
  } = opts
  const buf = Buffer.alloc(4 + 2 + 6 + TIFF_LEN)
  // SOI
  buf[0] = 0xff
  buf[1] = 0xd8
  // APP1 marker + length
  buf[2] = 0xff
  buf[3] = 0xe1
  buf.writeUInt16BE(2 + 6 + TIFF_LEN, 4)
  buf.write('Exif', 6, 'ascii')
  buf[6 + 4] = 0
  buf[6 + 5] = 0
  const tiff = 6 + 6

  // TIFF header
  buf.write('II', tiff, 'ascii')
  buf.writeUInt16LE(42, tiff + 2)
  buf.writeUInt32LE(IFD0_OFF, tiff + 4)

  // IFD0：3 个 entry，下一步偏移 0
  buf.writeUInt16LE(3, tiff + IFD0_OFF)
  let e = tiff + IFD0_OFF + 2
  writeEntry(buf, e, 0x0132, 2, 20, DATE_TIME_OFF); e += 12
  writeEntry(buf, e, 0x8769, 4, 1, EXIF_IFD_OFF); e += 12
  writeEntry(buf, e, 0x8825, 4, 1, GPS_IFD_OFF); e += 12
  buf.writeUInt32LE(0, e)

  // Exif IFD：DateTimeOriginal
  buf.writeUInt16LE(1, tiff + EXIF_IFD_OFF)
  writeEntry(buf, tiff + EXIF_IFD_OFF + 2, 0x9003, 2, 20, DATE_ORIGINAL_OFF)
  buf.writeUInt32LE(0, tiff + EXIF_IFD_OFF + 14)

  // GPS IFD：LatRef / Lat / LngRef / Lng
  buf.writeUInt16LE(4, tiff + GPS_IFD_OFF)
  e = tiff + GPS_IFD_OFF + 2
  writeEntry(buf, e, 0x0001, 2, 2, 0); buf.write(latRef, e + 8, 'ascii'); e += 12
  writeEntry(buf, e, 0x0002, 5, 3, LAT_RATIONAL_OFF); e += 12
  writeEntry(buf, e, 0x0003, 2, 2, 0); buf.write(lngRef, e + 8, 'ascii'); e += 12
  writeEntry(buf, e, 0x0004, 5, 3, LNG_RATIONAL_OFF); e += 12
  buf.writeUInt32LE(0, e)

  writeAscii(buf, tiff + DATE_TIME_OFF, '2024:05:01 12:00:00')
  writeAscii(buf, tiff + DATE_ORIGINAL_OFF, '2024:05:01 12:00:00')
  writeRationals(buf, tiff + LAT_RATIONAL_OFF, lat.map((v, i) => [v, zeroLatDen && i === 2 ? 0 : 1]))
  writeRationals(buf, tiff + LNG_RATIONAL_OFF, lng.map((v) => [v, 1]))

  return buf.buffer.slice(buf.byteOffset, buf.byteOffset + buf.length)
}

test('N/E：度分秒转十进制度', () => {
  const out = parse(buildJpeg())
  assert.equal(out.hasGps, true)
  assert.ok(out.gps)
  assert.ok(Math.abs(out.gps.lat - 30.2583333333) < 1e-6)
  assert.ok(Math.abs(out.gps.lng - 120.1666666667) < 1e-6)
  assert.equal(out.capturedAt, '2024-05-01T04:00:00.000Z')
})

test('S/W：南纬西经取负', () => {
  const out = parse(buildJpeg({ latRef: 'S', lngRef: 'W' }))
  assert.ok(Math.abs(out.gps.lat + 30.2583333333) < 1e-6)
  assert.ok(Math.abs(out.gps.lng + 120.1666666667) < 1e-6)
})

test('分母为 0：gps=null，不抛错', () => {
  const out = parse(buildJpeg({ zeroLatDen: true }))
  assert.equal(out.gps, null)
  assert.equal(out.hasGps, true)
})

test('非 JPEG：全空结果，不抛错', () => {
  const out = parse(new Uint8Array([1, 2, 3, 4]).buffer)
  assert.equal(out.isJpeg, false)
  assert.equal(out.gps, null)
})
