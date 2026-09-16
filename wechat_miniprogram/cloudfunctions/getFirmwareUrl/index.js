// cloudfunctions/getFirmwareUrl/index.js
//
// PAPILLON 电子蝴蝶 OTA 固件分发云函数
//
// 设备侧的 CONFIG_PAPILLON_OTA_URL 指向本云函数的 HTTP 触发地址:
//   https://<env>.tcloudbaseapp.com/getFirmwareUrl
//
// 字段命名 snake_case,**严格对齐固件 firmware_manifest.json**:
//   version_name / version_code / size_bytes / sha256 / build_date / git_sha
// 固件没有但云端必需的字段(由 upload_to_cloud.sh 写入 manifest):
//   binFileID / release_notes / force_update
//
// 设备 OTA 流程:
//   1) GET 云函数?download=1 → 302 到固件临时 HTTPS URL
//   2) esp_https_ota 跟随重定向下载固件
//   3) 写到 ota_0 分区 + factory 回滚保护(见 docs/phase3_3_ota.md §3)
//
// 小程序侧也可以独立调用(manifestOnly:true)只查版本号:
//   wx.cloud.callFunction({ name: 'getFirmwareUrl', data: { currentVersionCode, manifestOnly: true } })

const cloud = require('wx-server-sdk')

cloud.init({ env: cloud.DYNAMIC_CURRENT_ENV })

// 路径约定 (与 papillon/scripts/upload_to_cloud.sh 强绑定,改这里必须同步更新):
//   cloud://<env>/ota-firmware/papillon-wing.bin  固件,发版时同名覆盖
//   cloud://<env>/ota-firmware/manifest.json      版本元数据,发版时同名覆盖
//   注意 upload_to_cloud.sh 里 BINARY_FILE=build_v6_0_2/papillon-wing.bin,
//   BIN_REMOTE_PATH="${TCB_PATH}papillon-wing.bin" —— 是 papillon-wing 不是 papillon。
const MANIFEST_PATH = 'ota-firmware/manifest.json'
const DEFAULT_ENV_ID = 'cloud1-d1g96ux6d1f8ebd63'
const DEFAULT_STORAGE_TENANT_ID = '636c-cloud1-d1g96ux6d1f8ebd63-1481101232'

// 必备字段(对齐固件 manifest + 云端特有)
const REQUIRED_FIELDS = [
  'version_name',       // string, semver 显示用
  'version_code',       // number, OTA 判新唯一依据(单调递增)
  'size_bytes',         // number, bin 字节数
  'sha256',             // string, bin SHA256(hex)
  'binFileID',          // string, cloud://...,upload_to_cloud.sh 写入
  'build_date',         // string, ISO 8601 UTC
  'git_sha'             // string, 8 chars
]

function resolveStorageFileID(fileID, storageNamespace) {
  const value = String(fileID || '').trim()
  if (value.indexOf('cloud://') === 0) {
    return value
  }
  return `cloud://${storageNamespace}/${value.replace(/^\/+/, '')}`
}

async function readManifest() {
  const context = cloud.getWXContext()
  const environmentId = context && context.ENV
  const resolvedEnvironmentId = environmentId && environmentId !== 'release'
    ? environmentId
    : DEFAULT_ENV_ID
  const storageNamespace = resolvedEnvironmentId === DEFAULT_ENV_ID
    ? `${resolvedEnvironmentId}.${DEFAULT_STORAGE_TENANT_ID}`
    : resolvedEnvironmentId
  const manifestFileID = `cloud://${storageNamespace}/${MANIFEST_PATH}`
  const res = await cloud.downloadFile({ fileID: manifestFileID })
  if (!res || !res.fileContent) {
    throw new Error(`manifest.json 不存在或为空: ${manifestFileID}，请先在云存储 ota-firmware/ 目录下上传(papillon/scripts/upload_to_cloud.sh)`)
  }
  const text = res.fileContent.toString('utf-8')
  let parsed
  try {
    parsed = JSON.parse(text)
  } catch (e) {
    throw new Error('manifest.json 不是合法 JSON: ' + e.message)
  }
  return parsed
}

function validateManifest(m) {
  if (!m || typeof m !== 'object') {
    return ['manifest 不是对象']
  }
  const missing = []
  for (const k of REQUIRED_FIELDS) {
    if (m[k] === undefined || m[k] === null || m[k] === '') {
      missing.push(k)
    }
  }
  return missing
}

function isBinaryDownloadRequest(event) {
  const query = (event && (event.queryStringParameters || event.queryString)) || {}
  return String(query.download || '') === '1'
}

exports.main = async (event) => {
  const currentVersionCode = Number(event && event.currentVersionCode) || 0
  const force = !!(event && event.force)
  const wantManifestOnly = !!(event && event.manifestOnly)

  let manifest
  try {
    manifest = await readManifest()
  } catch (err) {
    return { errMsg: (err && err.message) || '读取 manifest 失败' }
  }

  const missing = validateManifest(manifest)
  if (missing.length > 0) {
    return { errMsg: 'manifest 字段缺失: ' + missing.join(', ') }
  }

  // manifestOnly 模式:只返回版本信息,小程序查最新版本用,不调 getTempFileURL
  if (wantManifestOnly) {
    return {
      code: 0,
      need_update: manifest.version_code > currentVersionCode || manifest.force_update === true,
      version_name: manifest.version_name,
      version_code: manifest.version_code,
      build_date: manifest.build_date,
      git_sha: manifest.git_sha,
      size_bytes: manifest.size_bytes,
      sha256: manifest.sha256,
      release_notes: manifest.release_notes || '',
      force_update: !!manifest.force_update
    }
  }

  // 完整模式:判断是否需要升级
  const needUpdate = force
    || manifest.version_code > currentVersionCode
    || manifest.force_update === true

  if (!needUpdate) {
    return {
      code: 0,
      need_update: false,
      version_name: manifest.version_name,
      version_code: manifest.version_code
    }
  }

  // 取固件临时 HTTPS URL (2 小时有效,足够一次完整 OTA 流程)
  let tempRes
  const context = cloud.getWXContext()
  const environmentId = context && context.ENV
  const resolvedEnvironmentId = environmentId && environmentId !== 'release'
    ? environmentId
    : DEFAULT_ENV_ID
  const storageNamespace = resolvedEnvironmentId === DEFAULT_ENV_ID
    ? `${resolvedEnvironmentId}.${DEFAULT_STORAGE_TENANT_ID}`
    : resolvedEnvironmentId
  const firmwareFileID = resolveStorageFileID(manifest.binFileID, storageNamespace)
  try {
    tempRes = await cloud.getTempFileURL({
      fileList: [{ fileID: firmwareFileID, maxAge: 7200 }]
    })
  } catch (err) {
    return { errMsg: 'getTempFileURL 失败: ' + (err && err.message) }
  }

  const fileInfo = tempRes && tempRes.fileList && tempRes.fileList[0]
  if (!fileInfo || !fileInfo.tempFileURL) {
    return { errMsg: '固件 fileID 无效或文件已删除: ' + firmwareFileID }
  }

  if (isBinaryDownloadRequest(event)) {
    return {
      statusCode: 302,
      headers: {
        Location: fileInfo.tempFileURL,
        'Cache-Control': 'no-store'
      },
      body: ''
    }
  }

  return {
    code: 0,
    need_update: true,
    force_update: !!manifest.force_update,
    url: fileInfo.tempFileURL,
    sha256: manifest.sha256,
    size_bytes: manifest.size_bytes,
    version_name: manifest.version_name,
    version_code: manifest.version_code,
    build_date: manifest.build_date,
    git_sha: manifest.git_sha,
    release_notes: manifest.release_notes || ''
  }
}