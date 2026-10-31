// cloudfunctions/getNestManifest/index.js
//
// PAPILLON NEST 终端 OTA manifest 分发
//
// 设备侧的 CONFIG_PAPILLON_NEST_OTA_MANIFEST_URL 指向本云函数的 HTTP 触发地址:
//   https://<env>.tcloudbaseapp.com/getNestManifest
//
// 两种调用形态:
//   1) HTTP GET（设备拉取）→ 返回 Nest manifest JSON:
//        { "version": "1.1.0", "image": "<临时 HTTPS 直链>",
//          "size": 2840000, "sha256": "<64 hex>", "sig": "<hex DER>" }
//   2) wx.cloud.callFunction（小程序, manifestOnly:true）→ 只回版本信息,
//      不调 getTempFileURL,省配额:
//        wx.cloud.callFunction({ name: 'getNestManifest', data: { manifestOnly: true } })
//
// ---- 与蝴蝶 getFirmwareUrl 的三点差异,别照搬 ----
//
//   1) 形态:蝴蝶是 **302 重定向**到固件;Nest 是**返回 manifest JSON**,设备解析
//      出 image 后自己拉。这样设备全程只有一次到本函数的请求 + 一次到 COS 的
//      请求,不经过跨站重定向(重定向要重新做 TLS 握手,是 esp_http_client 上
//      没必要碰的雷区)。
//
//   2) 判新:蝴蝶用单调递增整数 version_code;Nest 用 semver `version` 字符串
//      (固件侧软防回滚 compare version >= PROJECT_VER)。两套口径不能混。
//
//   3) 信任根:Nest 镜像必须过 ECDSA P-256 验签,sig 覆盖 sha256,公钥内嵌在
//      固件里。**私钥只在本地 scripts/sign_ota.py 用,绝不进云函数、绝不上传。**
//      本函数只搬运已经签好的字段,不生成也不改写任何校验值。
//
// ---- 为什么 image 是临时直链且必须 no-store ----
//
//   getTempFileURL 给的链接 2 小时失效。manifest 一旦被任何一层缓存(CDN、
//   设备、中间代理),半小时后再拉就会拿到过期的 image,表现为"下载失败 err=11"
//   且查不出原因。所以 manifest 响应强制 Cache-Control: no-store。
//   设备是"拉 manifest → 立刻串行拉 image",2 小时绰绰有余。
//
// 路径约定(与 papillon_nest/scripts/release_nest_ota.py 强绑定,改这里必须同步):
//   cloud://<env>/ota-firmware/nest/manifest.json              版本元数据
//   cloud://<env>/ota-firmware/nest/papillon_nest-<version>.bin  镜像(不可变发布)

const cloud = require('wx-server-sdk')

cloud.init({ env: cloud.DYNAMIC_CURRENT_ENV })

const MANIFEST_PATH = 'ota-firmware/nest/manifest.json'
// 与 cloudfunctions/getFirmwareUrl 保持一致(同一云环境的两个消费方)。
const DEFAULT_ENV_ID = 'cloud1-d1g96ux6d1f8ebd63'
const DEFAULT_STORAGE_TENANT_ID = '636c-cloud1-d1g96ux6d1f8ebd63-1481101232'

// 必备字段(固件 nest_ota_http.c 逐个校验,缺一个就 INVALID_RESPONSE)
const REQUIRED_FIELDS = [
  'version',      // string, semver,固件软防回滚的判据
  'sha256',       // string,镜像 SHA-256(hex)
  'sig',          // string,ECDSA 签名(hex 或 base64 DER)
  'total_size',   // number,镜像字节数(固件也接受 `size`,这里统一用 total_size)
  'binFileID'     // string,cloud://...,发版脚本上传后写入
]

function resolveStorageFileID(fileID, storageNamespace) {
  // 发版脚本可能写的是 cloud:// 全路径,也可能只写了路径。两种都收。
  const value = String(fileID || '')
  if (value.startsWith('cloud://')) {
    return value
  }
  return `cloud://${storageNamespace}/${value.replace(/^\/+/, '')}`
}

function storageNamespaceOf() {
  const context = cloud.getWXContext()
  const environmentId = context && context.ENV
  const resolvedEnvironmentId = environmentId && environmentId !== 'release'
    ? environmentId
    : DEFAULT_ENV_ID
  return resolvedEnvironmentId === DEFAULT_ENV_ID
    ? `${resolvedEnvironmentId}.${DEFAULT_STORAGE_TENANT_ID}`
    : resolvedEnvironmentId
}

async function readManifest(storageNamespace) {
  const manifestFileID = `cloud://${storageNamespace}/${MANIFEST_PATH}`
  let res
  try {
    res = await cloud.downloadFile({ fileID: manifestFileID })
  } catch (e) {
    throw new Error(`manifest.json 不存在或为空: ${manifestFileID}，请先跑 papillon_nest/scripts/release_nest_ota.sh`)
  }
  const raw = res && res.fileContent
  if (!raw) {
    throw new Error(`manifest.json 为空: ${manifestFileID}`)
  }
  let manifest
  try {
    manifest = JSON.parse(raw.toString())
  } catch (e) {
    throw new Error('manifest.json 不是合法 JSON: ' + e.message)
  }
  if (!manifest || typeof manifest !== 'object' || Array.isArray(manifest)) {
    throw new Error('manifest 不是对象')
  }
  return manifest
}

// HTTP 触发(云接入)时 event 带 httpMethod / path / headers;callFunction 时没有。
function isHttpRequest(event) {
  return !!(event && (event.httpMethod || event.path || event.headers))
}

exports.main = async (event) => {
  const storageNamespace = storageNamespaceOf()

  let manifest
  try {
    manifest = await readManifest(storageNamespace)
  } catch (e) {
    return { errMsg: (e && e.message) || '读取 manifest 失败' }
  }

  const missing = REQUIRED_FIELDS.filter((k) => {
    const v = manifest[k]
    return v === undefined || v === null || v === ''
  })
  if (missing.length > 0) {
    return { errMsg: 'manifest 字段缺失: ' + missing.join(', ') }
  }

  // manifestOnly:小程序查最新版本用,不调 getTempFileURL(省配额,也不需要直链)
  if (event && event.manifestOnly) {
    return {
      code: 0,
      version: manifest.version,
      size: manifest.total_size,
      sha256: manifest.sha256,
      build_date: manifest.build_date || '',
      git_sha: manifest.git_sha || '',
      release_notes: manifest.release_notes || ''
    }
  }

  // 完整模式:换固件镜像的临时 HTTPS 直链(2 小时有效)
  const firmwareFileID = resolveStorageFileID(manifest.binFileID, storageNamespace)
  let tempRes
  try {
    tempRes = await cloud.getTempFileURL({
      fileList: [{ fileID: firmwareFileID, maxAge: 7200 }]
    })
  } catch (e) {
    return { errMsg: 'getTempFileURL 失败: ' + (e && e.message) }
  }

  const fileInfo = tempRes && tempRes.fileList && tempRes.fileList[0]
  if (!fileInfo || !fileInfo.tempFileURL) {
    return { errMsg: '固件 fileID 无效或文件已删除: ' + firmwareFileID }
  }

  // 只给固件真正会读的五个字段(nest_ota_http.c:397-435)。
  // image 用绝对 URL,不走 build_image_url 的相对路径解析 —— 相对路径会把
  // manifest 所在目录(云函数的 /getNestManifest)当基准,拼出错误地址。
  const body = {
    version: String(manifest.version),
    image: fileInfo.tempFileURL,
    size: Number(manifest.total_size) || 0,
    sha256: String(manifest.sha256),
    sig: String(manifest.sig)
  }

  if (isHttpRequest(event)) {
    return {
      statusCode: 200,
      headers: {
        'Content-Type': 'application/json',
        // 见文件头:临时直链 2h 失效,manifest 绝不能被缓存
        'Cache-Control': 'no-store'
      },
      body: JSON.stringify(body)
    }
  }

  return Object.assign({ code: 0 }, body)
}
