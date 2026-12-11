const { test } = require('node:test')
const assert = require('node:assert/strict')

const storage = {}
const deleteCalls = []
let deleteImpl = () => Promise.resolve({ cleared: 0 })

global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  getStorageSync: (key) => (Object.prototype.hasOwnProperty.call(storage, key) ? storage[key] : ''),
  setStorageSync: (key, value) => {
    storage[key] = value
  },
  request: () => {}
}
global.getApp = () => null

const request = require('../utils/request')
request.del = (path) => {
  deleteCalls.push(path)
  return deleteImpl(path)
}

const place = require('../utils/place')
const { ticketBody } = require('../utils/uploader')
const { API } = require('../utils/constants')

function reset() {
  Object.keys(storage).forEach((key) => delete storage[key])
  storage[place.KEY] = true
  storage[place.CLEAR_PENDING_KEY] = false
  deleteCalls.length = 0
  deleteImpl = () => Promise.resolve({ cleared: 0 })
}

const item = {
  name: 'photo.jpg',
  contentSha256: 'hash',
  layers: { L0: { width: 10, height: 10, bytes: 20 } },
  placeName: '杭州市',
  placeCity: '杭州',
  placeDistrict: '',
  placeSource: 'manual'
}

test('关闭后 ticket body 不再包含地点', async () => {
  reset()
  assert.equal(ticketBody(item).place.city, '杭州')

  await place.setEnabled(false)

  assert.equal(place.isEnabled(), false)
  assert.equal(ticketBody(item).place, undefined)
  assert.deepEqual(deleteCalls, [API.geoPlaces])
})

test('关闭地点索引时等待已登记 ticket 完成后再清理服务端地点', async () => {
  reset()
  const events = []
  deleteImpl = () => {
    events.push('delete')
    return Promise.resolve({ cleared: 0 })
  }
  let finishTicket
  let includedPlace = false
  const ticket = place.withTicket((includePlace) => {
    includedPlace = includePlace
    events.push('ticket-start')
    return new Promise((resolve) => {
      finishTicket = () => {
        events.push('ticket-complete')
        resolve()
      }
    })
  })

  await Promise.resolve()
  assert.equal(includedPlace, true)
  const closing = place.setEnabled(false)
  await Promise.resolve()
  assert.deepEqual(events, ['ticket-start'])
  assert.equal(deleteCalls.length, 0)

  finishTicket()
  await Promise.all([ticket, closing])

  assert.deepEqual(events, ['ticket-start', 'ticket-complete', 'delete'])
  assert.deepEqual(deleteCalls, [API.geoPlaces])
})

test('DELETE 失败保留关闭与待清理状态，重试成功后才解除待清理标记', async () => {
  reset()
  deleteImpl = () => Promise.reject(new Error('offline'))

  await assert.rejects(place.setEnabled(false), /offline/)
  assert.equal(place.isEnabled(), false)
  assert.equal(place.getState().cleanupPending, true)

  deleteImpl = () => Promise.resolve({ cleared: 4 })
  const result = await place.setEnabled(false)
  assert.equal(result.cleared, 4)
  assert.equal(place.getState().cleanupPending, false)
  assert.equal(place.isEnabled(), false)
  assert.deepEqual(deleteCalls, [API.geoPlaces, API.geoPlaces])
})

test('关闭状态无法持久化时明确失败且不发清理请求', async () => {
  reset()
  const writeStorage = global.wx.setStorageSync
  global.wx.setStorageSync = (key, value) => {
    if (key === place.CLEAR_PENDING_KEY) throw new Error('storage full')
    writeStorage(key, value)
  }

  try {
    await assert.rejects(place.setEnabled(false), { code: 'PLACE_STORAGE_FAILED' })
    assert.equal(deleteCalls.length, 0)
    assert.equal(place.isEnabled(), false)
  } finally {
    global.wx.setStorageSync = writeStorage
  }
})
