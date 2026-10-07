#!/usr/bin/env node
const assert = require('assert')
const bleMixin = require('../miniprogram/mixins/page-ble')
const { SERVICE_UUID } = require('../miniprogram/utils/ble-protocol')

function createHarness(wx) {
  const page = Object.assign({}, bleMixin)
  page.data = {
    activeDeviceId: '',
    busy: false,
    scanning: false,
    devices: []
  }
  page.sessions = {}
  page.logs = []
  page.syncSessionsToView = function (sessions, activeDeviceId, extra = {}) {
    this.sessions = sessions
    this.data.activeDeviceId = activeDeviceId || this.data.activeDeviceId
    Object.assign(this.data, extra)
  }
  page.updateSession = function (deviceId, update, callback) {
    const sessions = { ...this.sessions }
    update(sessions[deviceId])
    this.syncSessionsToView(sessions, this.data.activeDeviceId)
    if (typeof callback === 'function') {
      callback()
    }
  }
  page.setData = function (changes) {
    Object.assign(this.data, changes)
  }
  page.addLog = function (message) {
    this.logs.push(message)
  }
  page.track = function () {}
  page.resolveSunGeo = function () {}
  page.ensurePrivacyAuthorized = callback => callback(true)
  page.finalizedConnection = null
  page.finalizeConnectedSession = function (deviceId, name) {
    this.finalizedConnection = { deviceId, name }
  }
  global.wx = wx
  return page
}

function createWxMock() {
  return {
    openBluetoothAdapter(options) {
      options.success()
    },
    offBluetoothDeviceFound() {},
    onBluetoothDeviceFound(callback) {
      this.deviceFound = callback
    },
    startBluetoothDevicesDiscovery(options) {
      options.success()
    },
    stopBluetoothDevicesDiscovery(options) {
      this.stopDiscoveryOptions = options
    },
    createBLEConnection(options) {
      this.connectionOptions = options
    }
  }
}

function testScanStopPrecedesConnection() {
  const wxMock = createWxMock()
  const page = createHarness(wxMock)
  page.startScan()

  assert.strictEqual(page.data.scanning, true, 'scan should start')
  wxMock.deviceFound({
    devices: [{
      deviceId: 'wing-device-id',
      name: 'PAPILLON-A1B2C3',
      advertisServiceUUIDs: [SERVICE_UUID],
      RSSI: -40
    }]
  })
  assert.strictEqual(page.sessions['wing-device-id'].name, 'PAPILLON-A1B2C3', 'PAPILLON should be found')

  page.connectDevice({ currentTarget: { dataset: { deviceId: 'wing-device-id' } } })
  assert.ok(wxMock.stopDiscoveryOptions, 'connection should request discovery stop')
  assert.strictEqual(wxMock.connectionOptions, undefined, 'connection must wait for discovery stop')
  assert.strictEqual(page.sessions['wing-device-id'].connecting, true, 'device should enter connecting state')

  wxMock.stopDiscoveryOptions.success()
  assert.strictEqual(page.data.scanning, false, 'scan state should clear after stop confirmation')
  assert.strictEqual(wxMock.connectionOptions.deviceId, 'wing-device-id', 'connection should target discovered device')
  assert.strictEqual(wxMock.connectionOptions.timeout, 10000, 'connection timeout should remain configured')

  wxMock.connectionOptions.success()
  assert.deepStrictEqual(page.finalizedConnection, {
    deviceId: 'wing-device-id',
    name: 'PAPILLON-A1B2C3'
  }, 'successful BLE connection should enter common GATT initialization')
}

function testStopFailureAbortsConnection() {
  const wxMock = createWxMock()
  const page = createHarness(wxMock)
  page.data.scanning = true
  page.sessions['wing-device-id'] = {
    deviceId: 'wing-device-id',
    name: 'PAPILLON-A1B2C3',
    connecting: false,
    connected: false,
    ready: false
  }

  page.connectDevice({ currentTarget: { dataset: { deviceId: 'wing-device-id' } } })
  wxMock.stopDiscoveryOptions.fail({ errMsg: 'stopBluetoothDevicesDiscovery:fail' })

  assert.strictEqual(wxMock.connectionOptions, undefined, 'connection must not start when discovery stop fails')
  assert.strictEqual(page.data.busy, false, 'busy state should clear on stop failure')
  assert.strictEqual(page.sessions['wing-device-id'].connecting, false, 'connecting state should reset on stop failure')
  assert.ok(page.logs.some(message => message.indexOf('停止扫描失败') >= 0), 'stop failure should be visible in logs')
}

function testConnectionFailureResetsSession() {
  const wxMock = createWxMock()
  const page = createHarness(wxMock)
  page.sessions['wing-device-id'] = {
    deviceId: 'wing-device-id',
    name: 'PAPILLON-A1B2C3',
    connecting: false,
    connected: false,
    ready: false
  }

  page.connectDevice({ currentTarget: { dataset: { deviceId: 'wing-device-id' } } })
  wxMock.connectionOptions.fail({ errMsg: 'createBLEConnection:fail timeout' })

  assert.strictEqual(page.data.busy, false, 'busy state should clear on connection failure')
  assert.strictEqual(page.sessions['wing-device-id'].connecting, false, 'connecting state should reset on connection failure')
  assert.ok(page.logs.some(message => message.indexOf('createBLEConnection:fail timeout') >= 0), 'connection error should be visible')
}

try {
  testScanStopPrecedesConnection()
  testStopFailureAbortsConnection()
  testConnectionFailureResetsSession()
  console.log('✓ BLE scan-to-connect lifecycle passed (3 scenarios)')
} finally {
  delete global.wx
}
