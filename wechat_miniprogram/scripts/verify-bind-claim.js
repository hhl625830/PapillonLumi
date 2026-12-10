#!/usr/bin/env node
/**
 * verify-bind-claim.js — 绑定页「确认这一台」回归测试
 *
 * 背景：verify-album-ble.js 只抽取常量与调用形状，抓不到判定语义。这里有两个
 * **必然触发**的 bug，静态契约全绿时它们依然在线上：
 *
 *  P0-1 后端 households/me 的 devices[] 不返回 sn，而绑定页靠 d.sn 认设备 →
 *       mine 永远为空 → 已绑自己账号的相框被报成「绑定了别的账号」且 canRetry=false，
 *       用户没有任何出路。
 *  P0-2 checkBound 用「家里有设备」当「这台绑上了」→ 家里已有旧相框时，绑第二台
 *       会在第一轮 3s 轮询就宣布成功，deviceName 取 devices[0]（ORDER BY bound_at，
 *       是最老的一台），照片后续就发给旧相框。
 *
 * 本脚本只加载页面逻辑，网络与 BLE 全部打桩 —— 要验的是判定，不是通道。
 *
 * 运行：node scripts/verify-bind-claim.js
 * 无第三方依赖，不需要 npm install。
 */
const assert = require('assert')
const path = require('path')

const ROOT = path.join(__dirname, '..')
const MP = path.join(ROOT, 'miniprogram')
const BIND_PATH = path.join(MP, 'album/pages/bind/bind.js')
const COMMAND_PATH = path.join(MP, 'album/utils/command.js')

/** 网络层打桩：get/post 由各用例按需替换 */
let getImpl = () => Promise.resolve({ devices: [] })
let postImpl = () => Promise.resolve({})

function stubRequest() {
  const full = require.resolve(path.join(MP, 'album/utils/request.js'))
  require.cache[full] = {
    id: full,
    filename: full,
    loaded: true,
    exports: {
      get: (...a) => getImpl(...a),
      post: (...a) => postImpl(...a)
    }
  }
}

function installWx() {
  global.wx = {
    getStorageSync: () => '',
    setStorageSync: () => {},
    removeStorageSync: () => {},
    showToast: () => {},
    request: () => {},
    redirectTo: () => {}
  }
  global.getApp = () => ({ globalData: {} })
}

let pageConfig = null
function loadPage() {
  global.Page = (cfg) => {
    pageConfig = cfg
  }
  stubRequest()
  require(BIND_PATH)
  assert(pageConfig, 'bind.js 没有调用 Page()，加载方式可能变了')
}

/** 以页面配置为原型造一个可调用的实例（setData 就地合并） */
function makePage() {
  const page = {}
  Object.keys(pageConfig).forEach((k) => {
    page[k] = pageConfig[k]
  })
  page.data = Object.assign({}, pageConfig.data)
  page.setData = function (patch) {
    Object.assign(this.data, patch || {})
  }
  page._bindSn = ''
  page._baselineIds = null
  page._leaving = false
  page._bound = false
  page._pairing = false
  page._session = null
  page._unsubStatus = null
  page._poll = null
  page._tick = null
  page._hintTimer = null
  page._expiresAt = 0
  page._pollStartedAt = 0
  return page
}

let pass = 0
const failures = []
function chk(name, fn) {
  const p = fn()
  if (p && typeof p.then === 'function') {
    return p.then(
      () => {
        pass++
        console.log('  PASS ' + name)
      },
      (e) => {
        failures.push(name)
        console.log('  FAIL ' + name + '  → ' + (e && e.message ? e.message : e))
      }
    )
  }
  pass++
  console.log('  PASS ' + name)
  return Promise.resolve()
}

const OLD = { device_id: 'dev-old', sn: 'SN-OLD', name: '客厅旧相框' }
const NEW_ = { device_id: 'dev-new', sn: 'SN-NEW', name: '卧室新相框' }

async function main() {
  installWx()
  loadPage()

  console.log('\n[1] pickBoundDevice — 有 SN 时必须按 SN 认，不能取数组第一个')
  await chk('命中列表第二台（ORDER BY bound_at 里第一台是最老的）', () => {
    const page = makePage()
    page._bindSn = 'SN-NEW'
    const hit = page.pickBoundDevice([OLD, NEW_])
    assert(hit, '应命中，实际返回 null')
    assert.strictEqual(hit.device_id, 'dev-new')
    // 负对照：旧实现（devices.length>0 即成功、取 devices[0]）会报成旧相框
    assert.notStrictEqual([OLD, NEW_][0].name, hit.name)
  })

  await chk('列表里没有这个 SN → null（claim 还没落库时继续轮询）', () => {
    const page = makePage()
    page._bindSn = 'SN-NEW'
    assert.strictEqual(page.pickBoundDevice([OLD]), null)
  })

  await chk('空列表 → null', () => {
    const page = makePage()
    page._bindSn = 'SN-NEW'
    assert.strictEqual(page.pickBoundDevice([]), null)
  })

  console.log('\n[2] pickBoundDevice — 无 SN（配对码降级路）只认「相对基线新增」那台')
  await chk('基线里的设备不算，新增的才算', () => {
    const page = makePage()
    page._baselineIds = ['dev-old']
    const hit = page.pickBoundDevice([OLD, NEW_])
    assert(hit && hit.device_id === 'dev-new', '应认出新出现的那台')
  })

  await chk('列表与基线完全一致 → null（没绑成就不许宣布成功）', () => {
    const page = makePage()
    page._baselineIds = ['dev-old']
    assert.strictEqual(page.pickBoundDevice([OLD]), null)
  })

  await chk('没有基线 → null，绝不退回 devices[0]', () => {
    const page = makePage()
    assert.strictEqual(page.pickBoundDevice([OLD, NEW_]), null)
  })

  console.log('\n[3] finishIfAlreadyMine — 已绑自己账号的相框必须能认出来')
  await chk('SN 命中 → 进入 bound 场景且显示这台的名字', async () => {
    getImpl = () => Promise.resolve({ devices: [OLD, NEW_] })
    const page = makePage()
    await page.finishIfAlreadyMine({ sn: 'SN-NEW', paired: 1 })
    assert.strictEqual(page.data.scene, 'bound')
    assert.strictEqual(page.data.deviceName, '卧室新相框')
  })

  // 旧断言写的是 errorCanRetry===false，那是修复前的死路：用户在相框上解绑后
  // 无法在本页重试，只能退出重进。实现早已改为 true（并给出长按 3s + 确认框的
  // 具体手势），脚本没跟上，长期假失败。这里锁的是修复后的语义。
  await chk('SN 不命中 → 判为别人的相框，但可在相框解绑后重试', async () => {
    getImpl = () => Promise.resolve({ devices: [OLD] })
    const page = makePage()
    await page.finishIfAlreadyMine({ sn: 'SN-NEW', paired: 1 })
    assert.strictEqual(page.data.scene, 'error')
    assert.strictEqual(page.data.errorCanRetry, true)
    assert(/其他账号|别的账号/.test(page.data.errorText), '文案应指向「已绑在其他账号」')
    assert(/解除绑定/.test(page.data.errorText), '文案要给可执行的手势')
  })

  await chk('相框没上报 SN → 可重试，且不套用「别的账号」误导用户', async () => {
    getImpl = () => Promise.resolve({ devices: [OLD] })
    const page = makePage()
    await page.finishIfAlreadyMine({ paired: 1 })
    assert.strictEqual(page.data.scene, 'error')
    assert.strictEqual(page.data.errorCanRetry, true)
    assert(!/别的账号/.test(page.data.errorText), '没有 SN 就无从判断归属，不能说绑了别的账号')
  })

  console.log('\n[4] enterCodeScene — 没有判据就不给码')
  await chk('基线拿不到（网络异常）→ 停在 error，不出码、不显示码', async () => {
    let posted = 0
    getImpl = () => Promise.reject(new Error('network down'))
    postImpl = () => {
      posted++
      return Promise.resolve({ code: '123456', expires_in: 600 })
    }
    const page = makePage()
    await page.enterCodeScene('蓝牙不可用')
    assert.strictEqual(posted, 0, '拿不到基线时不该去申请配对码')
    assert.strictEqual(page.data.scene, 'error')
    assert.strictEqual(page.data.errorCanRetry, true)
  })

  await chk('基线拿得到 → 正常出码（happy path 未被破坏）', async () => {
    getImpl = () => Promise.resolve({ devices: [] })
    postImpl = () => Promise.resolve({ code: '654321', expires_in: 600 })
    const page = makePage()
    await page.enterCodeScene('')
    page.stopTimers()
    assert.strictEqual(page.data.scene, 'code')
    assert.strictEqual(page._baselineIds.length, 0, '空家庭也应记下基线（空数组是有效基线）')
    assert.strictEqual(page.data.digits.length, 6)
  })

  console.log('\n[5] resetCache — 绑定成功后不能让旧的设备摘要继续生效')
  await chk('清掉首页写进 globalData 的家庭摘要', () => {
    const command = require(COMMAND_PATH)
    const app = { globalData: { household: { devices: [OLD] } } }
    global.getApp = () => app
    command.resetCache()
    assert.strictEqual(app.globalData.household, null, '旧摘要不清掉，后续 ensureDevice 仍会选中旧相框')
  })

  console.log(`\n结果: ${pass} 通过 / ${failures.length} 失败${failures.length ? ' FAIL' : ' OK'}`)
  if (failures.length) {
    console.log('失败项: ' + failures.join(' | '))
    process.exitCode = 1
  }
}

main().catch((e) => {
  console.error('回归测试失败:', (e && e.stack) || e)
  process.exit(1)
})
