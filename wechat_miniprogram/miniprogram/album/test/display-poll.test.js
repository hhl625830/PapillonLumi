/**
 * display-poll.test.js — 「命令已发出 → 相框已上屏」对账循环
 *
 * 轮询只应由预览页启动；其他流程不能自行发起显示命令或轮询。
 * 收成 utils/display-poll.js 一份之后，最容易回归的四件事由这里锁住：
 *
 *   1. 单次请求失败**不改判**，跑满 4 次才落 timeout
 *      —— 网络抖一下就说「没发出去」，比不说更糟；
 *   2. 命中就立刻停表（shown 是终态，后续不许再问，也不许被后面的 offline 翻回去）；
 *   3. 换了目标那张之后，上一张的定时器一个都不许再发请求；
 *   4. 页面已卸载不再发请求、不再回写。
 *
 * 时序用注入的 offsets 压缩到毫秒级，不真的等 30 秒；生产路径仍走
 * POLL_OFFSETS_MS = [2000, 6000, 14000, 30000]。
 */
const { test } = require('node:test')
const assert = require('node:assert/strict')

const {
  createTracker,
  POLL_OFFSETS_MS,
  ACCEPTED_STALL_COUNT,
  STALL_TEXT
} = require('../utils/display-poll')

/** 让所有已排队的 setTimeout 跑完（offsets 都是 1~4ms，20ms 足够） */
const flush = (ms) => new Promise((r) => setTimeout(r, ms || 40))

function makeGlobalApp() {
  return { globalData: {} }
}

test('时序常量是 §7.2 的 +2 / +6 / +14 / +30s，共 4 次', () => {
  assert.deepEqual(POLL_OFFSETS_MS, [2000, 6000, 14000, 30000])
})

test('单次请求失败不改判：跑满 4 次仍失败才落 timeout', async () => {
  const app = makeGlobalApp()
  global.getApp = () => app

  let calls = 0
  const verdicts = []
  const tracker = createTracker({
    fetchHousehold: () => {
      calls += 1
      return Promise.reject(new Error('offline'))
    },
    onVerdict: (v) => verdicts.push(v),
    offsets: [1, 2, 3, 4]
  })

  tracker.start('asset-a')
  await flush()

  assert.equal(calls, 4, '4 个时点各问一次')
  assert.equal(verdicts.length, 1, '前 3 次失败不产生任何结论')
  assert.equal(verdicts[0].state, 'timeout')
  assert.equal(verdicts[0].canRetry, true)
  assert.equal(verdicts[0].continuePolling, false)
})

test('命中 now_showing 立刻判 shown 并停表，后续时点不再发请求', async () => {
  const app = makeGlobalApp()
  global.getApp = () => app

  let calls = 0
  const verdicts = []
  const tracker = createTracker({
    fetchHousehold: () => {
      calls += 1
      return Promise.resolve({
        devices: [{ online: true, now_showing: { asset_id: 'asset-a' } }]
      })
    },
    onVerdict: (v) => verdicts.push(v),
    offsets: [1, 2, 3, 4]
  })

  tracker.start('asset-a')
  await flush()

  assert.equal(verdicts.length, 1)
  assert.equal(verdicts[0].state, 'shown')
  assert.equal(calls, 1, 'shown 是终态，后面 3 个定时器不该再问')
  assert.equal(tracker.polls().length, 1)
})

test('多设备时只用命令目标设备的 now_showing 和在线状态', async () => {
  global.getApp = () => makeGlobalApp()

  const verdicts = []
  const tracker = createTracker({
    fetchHousehold: () => Promise.resolve({
      devices: [
        { device_id: 'frame-1', online: true, now_showing: null },
        { device_id: 'frame-2', online: true, now_showing: { asset_id: 'asset-a' } }
      ]
    }),
    onVerdict: (v) => verdicts.push(v),
    offsets: [1]
  })

  tracker.start('asset-a', 'frame-2')
  await flush()

  assert.equal(verdicts.length, 1)
  assert.equal(verdicts[0].state, 'shown')
})

test('相框离线时判 offline，且不被后续的 shown 翻回去', async () => {
  const app = makeGlobalApp()
  global.getApp = () => app

  let calls = 0
  const verdicts = []
  const tracker = createTracker({
    fetchHousehold: () => {
      calls += 1
      /* 先离线，第二次就算「上线且已显示」也不许回滚 */
      return Promise.resolve(
        calls === 1
          ? { devices: [{ online: false, now_showing: null }] }
          : { devices: [{ online: true, now_showing: { asset_id: 'asset-a' } }] }
      )
    },
    onVerdict: (v) => verdicts.push(v),
    offsets: [1, 2, 3, 4]
  })

  tracker.start('asset-a')
  await flush()

  assert.equal(verdicts[0].state, 'offline')
  assert.equal(verdicts.length, 1, 'offline 是终态，不应再产生第二个结论')
  assert.equal(calls, 1)
})

test('换目标后，上一张的定时器一个请求都不许再发', async () => {
  const app = makeGlobalApp()
  global.getApp = () => app

  const asked = []
  const tracker = createTracker({
    fetchHousehold: () => {
      asked.push(tracker.assetId())
      return new Promise(() => {}) /* 永不 resolve：模拟请求在途 */
    },
    offsets: [30, 40, 50, 60]
  })

  tracker.start('asset-a')
  tracker.start('asset-b') /* 还没到第一个时点就换人 */
  await flush(120)

  assert.ok(asked.length > 0, '新目标应该被问')
  assert.ok(
    asked.every((id) => id === 'asset-b'),
    '旧目标 asset-a 的定时器必须全部作废，实际问到：' + JSON.stringify(asked)
  )
})

test('页面已卸载（isAlive=false）不发请求，也不回写 globalData', async () => {
  const app = makeGlobalApp()
  global.getApp = () => app

  let calls = 0
  const tracker = createTracker({
    fetchHousehold: () => {
      calls += 1
      return Promise.resolve({ devices: [] })
    },
    isAlive: () => false,
    offsets: [1, 2, 3, 4]
  })

  tracker.start('asset-a')
  await flush()

  assert.equal(calls, 0)
  assert.equal(app.globalData.displayState, undefined)
})

test('结论写进 globalData.displayState，assetId 就是被追的那张（跨页记忆唯一写者）', async () => {
  const app = makeGlobalApp()
  global.getApp = () => app

  const tracker = createTracker({
    fetchHousehold: () => Promise.resolve({ devices: [{ online: true, now_showing: null }] }),
    /* 只给一个时点：相框在线但还没换图，第 1 轮必然是 pending（不是 timeout） */
    offsets: [1]
  })

  tracker.start('asset-z')
  await flush()

  assert.ok(app.globalData.displayState, '必须有跨页记忆')
  assert.equal(app.globalData.displayState.assetId, 'asset-z')
  assert.equal(app.globalData.displayState.state, 'pending')
  assert.ok(typeof app.globalData.displayState.at === 'number')
})

test('stop() 之后不再发任何请求', async () => {
  global.getApp = () => makeGlobalApp()

  let calls = 0
  const tracker = createTracker({
    fetchHousehold: () => {
      calls += 1
      return Promise.resolve({ devices: [] })
    },
    offsets: [10, 20, 30, 40]
  })

  tracker.start('asset-a')
  tracker.stop()
  await flush(80)

  assert.equal(calls, 0)
})

test('createTracker 缺少 fetchHousehold 时立刻报错，不静默空转', () => {
  assert.throws(() => createTracker({}), /fetchHousehold/)
})

/* ============================ V1.7 P0-2：契约五态走新链路 ============================ */

test('新形状 last_command=failed → 具体原因文案 + 警示色 + 计入失败', async () => {
  const app = makeGlobalApp()
  global.getApp = () => app

  const verdicts = []
  const tracker = createTracker({
    fetchHousehold: () => Promise.resolve({
      devices: [{
        device_id: 'dev-1',
        online: true,
        /* 失败不吞上一张：now_showing 仍是上一张 */
        now_showing: { asset_id: 'asset-other' },
        last_command: { result: 'failed', reason: 'storage_full', expired: false }
      }]
    }),
    onVerdict: (v) => verdicts.push(v),
    offsets: [1]
  })

  tracker.start('asset-a', 'dev-1', '2026-12-13T10:00:00.000Z')
  await flush()

  const v = verdicts[0]
  assert.equal(v.state, 'not_shown')
  assert.equal(v.copyKey, 'not_shown.failed.storage_full')
  assert.match(v.text, /存储已满/)
  assert.equal(v.retryable, true)
  assert.equal(v.countsAsFailure, true)
  assert.equal(v.tone, 'warning')
  /* globalData 必须带上同一组字段，首页相框条直接读它，不再自造文案 */
  const ds = app.globalData.displayState
  assert.equal(ds.text, v.text)
  assert.equal(ds.copyKey, v.copyKey)
  assert.equal(ds.retryable, true)
  assert.equal(ds.countsAsFailure, true)
  assert.equal(ds.tone, 'warning')
})

test('新形状 last_command=ignored → 中性兜底文案，不计入失败', async () => {
  const verdicts = []
  const tracker = createTracker({
    fetchHousehold: () => Promise.resolve({
      devices: [{
        online: true,
        now_showing: { asset_id: 'asset-other' },
        last_command: { result: 'ignored', reason: null, expired: false }
      }]
    }),
    onVerdict: (v) => verdicts.push(v),
    offsets: [1]
  })
  tracker.start('asset-a')
  await flush()

  assert.equal(verdicts[0].state, 'not_shown')
  assert.equal(verdicts[0].copyKey, 'not_shown.ignored')
  assert.match(verdicts[0].text, /未切换/)
  assert.equal(verdicts[0].countsAsFailure, false, 'ignored 不算失败')
  assert.equal(verdicts[0].tone, 'neutral')
})

test('晚到栅栏：now_showing 已是本张 → 收敛为 shown，即使 last_command 还没 ack', async () => {
  const verdicts = []
  const tracker = createTracker({
    fetchHousehold: () => Promise.resolve({
      devices: [{
        device_id: 'dev-1',
        online: true,
        now_showing: { asset_id: 'asset-a', since: '2026-12-13T10:00:04.000Z' },
        last_command: { result: null, expired: false, created_at: '2026-12-13T10:00:00.000Z' }
      }]
    }),
    onVerdict: (v) => verdicts.push(v),
    offsets: [1]
  })
  tracker.start('asset-a', 'dev-1', '2026-12-13T10:00:00.000Z')
  await flush()

  assert.equal(verdicts[0].state, 'shown')
  assert.equal(verdicts[0].copyKey, 'shown')
})

test('accepted 连续 30 次只换本地文案，不改 state（契约 §6）', async () => {
  const verdicts = []
  const tracker = createTracker({
    fetchHousehold: () => Promise.resolve({
      devices: [{
        online: true,
        now_showing: null,
        last_command: { result: null, expired: false }
      }]
    }),
    onVerdict: (v) => verdicts.push(v),
    offsets: Array.from({ length: ACCEPTED_STALL_COUNT + 1 }, (_, i) => i + 1)
  })
  tracker.start('asset-a')
  await flush(120)

  assert.equal(verdicts.length, ACCEPTED_STALL_COUNT + 1)
  assert.ok(verdicts.some((v) => v.state === 'accepted' && v.text !== STALL_TEXT), '前 29 次应是正常文案')
  const last = verdicts[verdicts.length - 1]
  assert.equal(last.state, 'accepted', '不能为了换文案把 state 改成 error')
  assert.equal(last.text, STALL_TEXT)
})

test('新形状下设备离线仍是本地终态 offline，不被 failed 翻成警示态', async () => {
  const verdicts = []
  const tracker = createTracker({
    fetchHousehold: () => Promise.resolve({
      devices: [{ online: false, last_command: { result: 'failed', reason: 'asset_gone' } }]
    }),
    onVerdict: (v) => verdicts.push(v),
    offsets: [1]
  })
  tracker.start('asset-a')
  await flush()

  assert.equal(verdicts.length, 1)
  assert.equal(verdicts[0].state, 'offline')
  assert.equal(verdicts[0].retryable, false)
})
