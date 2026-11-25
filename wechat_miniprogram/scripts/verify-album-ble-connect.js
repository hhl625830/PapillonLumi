#!/usr/bin/env node
/**
 * verify-album-ble-connect.js — album BLE 建链状态机回归测试（动态，模拟 wx 事件时序）
 *
 * 背景：verify-album-ble.js 只做静态契约抽取（常量、字符串、代码形状），88 项全绿
 * 却漏掉了一个必现的连接失败：微信 `onBLEConnectionStateChange` 在**连上**和**断开**
 * 时都会回调，`album/utils/ble.js` 的 onConnectionLost 早期版本没判断 `res.connected`，
 * 于是 createBLEConnection 成功后系统推送的 `connected:true` 被当成断链，清空
 * connectedId → connect() 的 150ms 观察窗判「被系统顶掉」→ 重连 3 次全失败 → 10006。
 *
 * 本脚本用 mock wx 复现真实时序，并做「负对照」：把守卫去掉后的源码必须失败，
 * 以此证明这个判断就是根因，而不是靠读注释猜的。
 *
 * 运行：node scripts/verify-album-ble-connect.js
 * 无第三方依赖，不需要 npm install。
 */
const assert = require('assert')
const fs = require('fs')
const path = require('path')
const Module = require('module')

const BLE_PATH = path.join(__dirname, '..', 'miniprogram', 'album', 'utils', 'ble.js')
const src = fs.readFileSync(BLE_PATH, 'utf8')

/* 用真实文件名为 module 编译源码，保证 ble.js 里的 ../../utils/* require 能解析 */
function loadBle(source) {
  const m = new Module(BLE_PATH, module)
  m.filename = BLE_PATH
  m.paths = Module._nodeModulePaths(path.dirname(BLE_PATH))
  m._compile(source, BLE_PATH)
  return m.exports
}

/** 把修复的守卫短路掉，模拟修复前的版本 */
const GUARD = /if \(res && res\.connected\) \{/
assert(GUARD.test(src), '源码里找不到 connected 守卫，修复可能被回退了')
const brokenSrc = src.replace(GUARD, 'if (false && res && res.connected) {')

/** 模拟微信蓝牙：createBLEConnection success 后异步推一次 connected:true */
function installWx() {
  const stateHandlers = []
  const foundHandlers = []
  const calls = { create: 0, close: 0, mtu: 0 }

  const ok = (fn) => (o = {}) => {
    if (typeof fn === 'function') fn(o)
    if (o && typeof o.success === 'function') o.success({})
  }

  const wx = {
    openBluetoothAdapter: ok(),
    closeBluetoothAdapter: ok(),
    onBluetoothDeviceFound: (h) => foundHandlers.push(h),
    offBluetoothDeviceFound: () => {},
    onBluetoothAdapterStateChange: () => {},
    offBluetoothAdapterStateChange: () => {},
    onBLEConnectionStateChange: (h) => stateHandlers.push(h),
    offBLEConnectionStateChange: () => {},
    startBluetoothDevicesDiscovery: (o = {}) => {
      calls.discovery = o
      if (o.success) o.success({})
    },
    stopBluetoothDevicesDiscovery: ok(),
    getBLEDeviceServices: ok((o) => { if (o.success) o.success({ services: [] }) }),
    getBLEDeviceCharacteristics: ok((o) => { if (o.success) o.success({ characteristics: [] }) }),
    readBLECharacteristicValue: ok(),
    writeBLECharacteristicValue: ok(),
    notifyBLECharacteristicValueChange: ok(),
    onBLECharacteristicValueChange: () => {},
    offBLECharacteristicValueChange: () => {},
    closeBLEConnection: ok(() => { calls.close += 1 }),
    createBLEConnection: (o = {}) => {
      calls.create += 1
      if (o.success) o.success({})
      // 微信真实时序：建连成功后 onBLEConnectionStateChange 推 connected:true
      setTimeout(() => {
        stateHandlers.slice().forEach((h) => h({ deviceId: o.deviceId, connected: true }))
      }, 0)
    },
    setBLEMTU: (o = {}) => {
      calls.mtu += 1
      if (o.success) o.success({ mtu: 64 })
    }
  }
  global.wx = wx
  return {
    calls,
    emitFound: (devices) => foundHandlers.slice().forEach((h) => h({ devices })),
    emitDisconnect: (deviceId) =>
      stateHandlers.slice().forEach((h) => h({ deviceId, connected: false }))
  }
}

/** 构造固件实际发的那种广播包：flags + Complete 128-bit UUID（小端存放） */
const ALBUM_SVC = '9f7d0020-3d5a-4f6b-9f8d-8b6f3a2c0001'
function advPacket(uuid, complete = true) {
  const hex = uuid.replace(/-/g, '')
  const le = new Uint8Array(16)
  for (let i = 0; i < 16; i += 1) {
    le[15 - i] = parseInt(hex.slice(i * 2, i * 2 + 2), 16)
  }
  return new Uint8Array([0x02, 0x01, 0x06, 0x11, complete ? 0x07 : 0x06, ...le]).buffer
}

const DEVICE = 'AA:BB:CC:DD:EE:FF'
let pass = 0
function chk(label, fn) {
  fn()
  pass += 1
  console.log(`  OK   ${label}`)
}

async function run(ble, expectSuccess) {
  const wx = installWx()
  const session = ble.createSession()
  await session.startScan(() => {})
  let err = null
  let chunk = null
  try {
    chunk = await session.connect(DEVICE)
  } catch (e) {
    err = e
  }
  return { wx, session, err, chunk }
}

async function main() {
  console.log('=== album BLE 建链状态机回归 ===\n')

  // 1) 修复版：建连成功推 connected:true 不应被误判为断链
  {
    const { wx, session, err, chunk } = await run(loadBle(src), true)
    chk('建连成功不抛错', () => assert.strictEqual(err, null))
    chk('connected:true 不触发重连（只 create 一次）', () =>
      assert.strictEqual(wx.calls.create, 1, `实际 create ${wx.calls.create} 次`))
    chk('150ms 观察窗后仍保持连接', () => assert.strictEqual(session.isConnected(), true))
    chk('MTU 协商成功 → 分片 61B', () => assert.strictEqual(chunk, 61))
    chk('订阅断链回调未被误触发', () => {
      let lost = 0
      session.onDisconnect(() => { lost += 1 })
      wx.emitDisconnect(DEVICE)
      assert.strictEqual(lost, 1)
      assert.strictEqual(session.isConnected(), false)
    })
  }

  // 2) 负对照：去掉守卫后，同一个时序必然失败（证明它就是根因）
  {
    const { wx, err } = await run(loadBle(brokenSrc), false)
    chk('[负对照] 去掉守卫后必然失败', () => {
      assert.ok(err, '去掉守卫竟然连上了，说明根因判断有误')
    })
    chk('[负对照] 失败表现为 10006', () =>
      assert.strictEqual(err && err.errCode, 10006))
    chk('[负对照] 触发 3 次重连', () =>
      assert.strictEqual(wx.calls.create, 3, `实际 create ${wx.calls.create} 次`))
  }

  // 3) 扫描层：不得用 services 预过滤（它是全有或全无的开关），且要能区分
  //    「一个广播都没收到」和「收到了但都不是相框」——这两类在界面上都是空列表
  {
    const wx = installWx()
    const found = []
    const session = loadBle(src).createSession()
    await session.startScan((d) => found.push(d))

    chk('startBluetoothDevicesDiscovery 不传 services', () => {
      assert.ok(wx.calls.discovery, '没有调用 startBluetoothDevicesDiscovery')
      assert.strictEqual(
        wx.calls.discovery.services,
        undefined,
        `传了 services=${JSON.stringify(wx.calls.discovery.services)}，会把 UUID 匹配不一致的设备整套静默滤掉`
      )
    })
    chk('一个广播都没收到时 callbacks=0（指向手机/相框侧）', () => {
      const s = session.scanStats()
      assert.strictEqual(s.callbacks, 0)
      assert.strictEqual(s.devices, 0)
    })

    wx.emitFound([{ deviceId: 'X1', name: '客厅电视', RSSI: -80 }])
    chk('陌生设备计入 devices 但不进列表、留名字样本', () => {
      const s = session.scanStats()
      assert.strictEqual(s.callbacks, 1)
      assert.strictEqual(s.devices, 1)
      assert.strictEqual(s.matched, 0)
      assert.strictEqual(found.length, 0)
      assert.deepStrictEqual(s.unknownNames, ['客厅电视'])
    })

    wx.emitFound([{ deviceId: 'P1', name: '', RSSI: -50, advertisData: advPacket(ALBUM_SVC) }])
    chk('只有 128 位 UUID、没有名字也能识别（iOS 常见）', () => {
      assert.strictEqual(session.scanStats().matched, 1)
      assert.strictEqual(found.length, 1)
      assert.strictEqual(found[0].deviceId, 'P1')
      assert.strictEqual(found[0].name, '相框')
    })

    wx.emitFound([{ deviceId: 'P2', name: '相册-6F2A', RSSI: -60 }])
    chk('只有名字前缀也能识别（UUID 被截断时的兜底）', () => {
      assert.strictEqual(found.length, 2)
      assert.strictEqual(found[1].shortName, '6F2A')
    })
  }

  console.log(`\n结果: ${pass} 通过 / 0 失败 OK`)
  delete global.wx
}

main().catch((e) => {
  console.error('回归测试失败:', e && e.stack || e)
  process.exit(1)
})
