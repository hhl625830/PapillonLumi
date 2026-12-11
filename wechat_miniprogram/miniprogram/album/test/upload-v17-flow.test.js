const { test } = require('node:test')
const assert = require('node:assert/strict')
const fs = require('node:fs')
const path = require('node:path')

global.wx = {
  getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }),
  getStorageSync: () => '',
  setStorageSync: () => {},
  showToast: () => {}
}
global.getApp = () => null

let page = null
global.Page = (definition) => {
  page = definition
}
require('../pages/upload/upload')

const place = require('../utils/place')
const originalIsEnabled = place.isEnabled

function makeInstance(items) {
  const instance = Object.create(page)
  instance.data = Object.assign({}, page.data, { items: items || [] })
  instance.setData = function (patch, callback) {
    Object.keys(patch).forEach((key) => {
      if (key.indexOf('.') < 0) {
        this.data[key] = patch[key]
        return
      }
      const [root, child] = key.split('.')
      this.data[root][child] = patch[key]
    })
    if (callback) callback()
  }
  return instance
}

test('批次任一照片缺少日期或地点时显示空日期补录卡；空表单不能应用', () => {
  place.isEnabled = () => true
  const items = [
    { id: 'a', status: 'pending', layers: {}, capturedAt: '', placeName: '', placeCity: '' },
    { id: 'b', status: 'pending', layers: {}, capturedAt: '2024-01-01T04:00:00.000Z', placeCity: '' }
  ]
  const instance = makeInstance(items)
  instance._batchIds = ['a', 'b']
  instance._metaPromptShown = false

  instance.maybePromptMeta()
  assert.equal(instance.data.metaPrompt.visible, true)
  assert.equal(instance.data.metaPrompt.date, '')
  assert.equal(instance.data.metaPrompt.cityVisible, true)
  assert.equal(instance.data.metaPrompt.applyDisabled, true)
  assert.deepEqual(instance._metaMissingIds, ['a', 'b'])

  instance.applyMetaPrompt()
  assert.equal(instance.data.metaPrompt.visible, true)
  assert.equal(instance.data.items[0].capturedAt, '')
})

test('应用补录只填缺失字段，不覆盖已有 EXIF 日期或地点', () => {
  place.isEnabled = () => true
  const existingDate = '2020-06-02T03:00:00.000Z'
  const existingCity = '温州'
  const instance = makeInstance([
    {
      id: 'date-present',
      status: 'pending',
      layers: {},
      capturedAt: existingDate,
      placeName: '',
      placeCity: '',
      placeDistrict: '',
      placeSource: ''
    },
    {
      id: 'place-present',
      status: 'pending',
      layers: {},
      capturedAt: '',
      placeName: '',
      placeCity: existingCity,
      placeDistrict: '鹿城区',
      placeSource: 'exif'
    }
  ])
  instance._metaMissingIds = ['date-present', 'place-present']
  instance.data.metaPrompt = {
    visible: true,
    date: '2024-05-01',
    city: '  杭州  ',
    cityVisible: true,
    cityError: '',
    applyDisabled: false
  }

  instance.applyMetaPrompt()

  const [datePresent, placePresent] = instance.data.items
  assert.equal(datePresent.capturedAt, existingDate)
  assert.equal(datePresent.placeCity, '杭州')
  assert.equal(datePresent.placeSource, 'manual')
  assert.equal(placePresent.capturedAt, new Date(2024, 4, 1, 12).toISOString())
  assert.equal(placePresent.placeCity, existingCity)
  assert.equal(placePresent.placeDistrict, '鹿城区')
  assert.equal(placePresent.placeSource, 'exif')
  assert.equal(instance.data.metaPrompt.visible, false)
})

test('地点索引关闭时隐藏城市；超出 32 个 Unicode code point 时拒绝应用', () => {
  place.isEnabled = () => false
  const hiddenCityInstance = makeInstance([
    { id: 'a', status: 'pending', layers: {}, capturedAt: '', placeName: '', placeCity: '' }
  ])
  hiddenCityInstance._batchIds = ['a']
  hiddenCityInstance._metaPromptShown = false
  hiddenCityInstance.maybePromptMeta()
  assert.equal(hiddenCityInstance.data.metaPrompt.cityVisible, false)

  place.isEnabled = () => true
  const instance = makeInstance([
    { id: 'b', status: 'pending', layers: {}, capturedAt: '', placeName: '', placeCity: '' }
  ])
  instance._metaMissingIds = ['b']
  instance.data.metaPrompt = {
    visible: true,
    date: '2024-05-01',
    city: '',
    cityVisible: true,
    cityError: '',
    applyDisabled: false
  }
  instance.onMetaCityInput({ detail: { value: '𐐷'.repeat(33) } })
  assert.equal(instance.data.metaPrompt.cityError, '城市名称不能超过 32 个字')
  assert.equal(instance.data.metaPrompt.applyDisabled, true)

  instance.onMetaDateChange({ detail: { value: '2024-05-01' } })
  assert.equal(instance.data.metaPrompt.applyDisabled, true)
  instance.applyMetaPrompt()
  assert.equal(instance.data.items[0].capturedAt, '')
  assert.equal(instance.data.metaPrompt.visible, true)
})

test('补录卡打开时关闭地点索引会禁用空日期提交，且不应用已输入城市', () => {
  place.isEnabled = () => true
  const instance = makeInstance([
    { id: 'a', status: 'pending', layers: {}, capturedAt: '', placeName: '', placeCity: '' }
  ])
  instance._metaMissingIds = ['a']
  instance.data.metaPrompt = {
    visible: true,
    date: '',
    city: '杭州',
    cityVisible: true,
    cityError: '',
    applyDisabled: false
  }

  place.isEnabled = () => false
  instance.onShow()

  assert.equal(instance.data.metaPrompt.cityVisible, false)
  assert.equal(instance.data.metaPrompt.applyDisabled, true)
  instance.applyMetaPrompt()
  assert.equal(instance.data.items[0].placeCity, '')
  assert.equal(instance.data.metaPrompt.visible, true)
})

test('上传页不调用显示命令，状态栏只报告部分上传结果', () => {
  const instance = makeInstance([
    { id: 'ok', status: 'done' },
    { id: 'failed', status: 'failed', retryable: true }
  ])
  instance.data.phase = 'done'
  instance.refreshButton()

  assert.equal(instance.data.statusBar.visible, true)
  assert.equal(instance.data.statusBar.text, '已收到 1 张，1 张未成功')
  assert.equal(typeof page.autoDisplayFirst, 'undefined')

  const source = fs.readFileSync(path.join(__dirname, '../pages/upload/upload.js'), 'utf8')
  assert.doesNotMatch(source, /command\.pushDisplay|autoDisplayFirst/)
})

test.after(() => {
  place.isEnabled = originalIsEnabled
})
