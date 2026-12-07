/**
 * last-frame.test.js — 本机「连过哪台相框」记忆的生命周期
 *
 * 这个键（`last_known_frame`）只干一件事：`devices[]` 为空时决定说哪句文案 ——
 * 「没找到之前那台相框」还是「还没有连接相框」。
 *
 * 它有两条容易写错的纪律，这里各锁一遍：
 *
 *   1. **只选文案，不作判据**。绑定状态只认服务端 `devices[]`（H-R1）。
 *      所以读不到 / 形状不对时必须返回 null，而不是猜半个对象出来。
 *   2. **主动解绑必须清掉**。用户是自己删的，不是"丢了一台相框"。
 *      留着会在回首页时说「没找到之前那台相框」—— 替用户记错了他做过的事，
 *      而且那个"重新确认"按钮按多少次都是同一句。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

const store = require('../utils/store')

/** 最小 storage 桩：只实现真正被用到的三个方法 */
function installStorage(init) {
  const box = Object.assign({}, init || {})
  global.wx = Object.assign(global.wx || {}, {
    getStorageSync: (k) => (k in box ? box[k] : ''),
    setStorageSync: (k, v) => { box[k] = v },
    removeStorageSync: (k) => { delete box[k] }
  })
  return box
}

test('写入后能读回名字与时间戳', () => {
  const box = installStorage()
  store.writeLastFrame({ name: '客厅相框' })

  const got = store.readLastFrame()
  assert.equal(got.name, '客厅相框')
  assert.ok(got.lastSeenAt > 0)
  assert.ok(box[store.LAST_FRAME_KEY], '键名以 LAST_FRAME_KEY 为准，不允许各页各写字符串')
})

test('没有名字时给一个可读的兜底，不写空字符串进存储', () => {
  installStorage()
  store.writeLastFrame({})
  assert.equal(store.readLastFrame().name, '相框')
})

test('形状不对一律返回 null —— 读到半个对象就当没读到', () => {
  installStorage({ [store.LAST_FRAME_KEY]: { lastSeenAt: 123 } })
  assert.equal(store.readLastFrame(), null, '缺 name 不算记忆')

  installStorage({ [store.LAST_FRAME_KEY]: 'garbage' })
  assert.equal(store.readLastFrame(), null, '字符串不算记忆')
})

test('clear 之后读不到 —— 主动解绑/转赠后必须走这条', () => {
  const box = installStorage()
  store.writeLastFrame({ name: '客厅相框' })
  assert.ok(store.readLastFrame())

  store.clearLastFrame()
  assert.equal(store.readLastFrame(), null)
  assert.equal(box[store.LAST_FRAME_KEY], undefined)
})

test('宿主缺 storage 能力时静默降级，不把整页带崩', () => {
  global.wx = { getAccountInfoSync: () => ({ miniProgram: { envVersion: 'develop' } }) }
  assert.doesNotThrow(() => store.writeLastFrame({ name: 'x' }))
  assert.equal(store.readLastFrame(), null)
  assert.doesNotThrow(() => store.clearLastFrame())
})

test('storage 抛异常时也不外泄（隐私模式 / 配额满）', () => {
  global.wx = {
    getStorageSync: () => { throw new Error('denied') },
    setStorageSync: () => { throw new Error('quota') },
    removeStorageSync: () => { throw new Error('denied') }
  }
  assert.doesNotThrow(() => store.writeLastFrame({ name: 'x' }))
  assert.equal(store.readLastFrame(), null)
  assert.doesNotThrow(() => store.clearLastFrame())
})
