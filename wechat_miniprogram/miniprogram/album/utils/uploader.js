/**
 * uploader.js — 三层真实上传链路（开发文档 §4.3「上传三步」）
 *
 * 三步：
 *   1. POST /v1/uploads/tickets      拿三层预签名 PUT + upload_id/asset_id
 *   2. PUT  <预签名 URL> × 3         直传对象存储，回读 ETag
 *   3. POST /v1/assets/{id}/confirm  提交 etags，服务端校验后落库
 *
 * 三条不能绕开的平台事实（已查证，不是猜测）：
 *   1. 预签名 PUT 只能用 `wx.request` + `data: ArrayBuffer`。
 *      `wx.uploadFile` 发的是 multipart/form-data，与预签名 PUT 的签名不匹配，用不了。
 *   2. `wx.request` 的 `content-type` 默认是 application/json，而该类型会把 data 做 JSON 序列化。
 *      因此必须显式使用票面下发的 header，绝不能沿用默认值，否则二进制会被改写。
 *   3. 对象存储域名必须进「request 合法域名」，否则 fail 是 url not in domain list。
 *
 * 并发口径：并发单位是**照片**，不是单次 PUT。
 *   一张照片内部三层串行，最多 3 张同时传 → 在途 PUT ≤ 3（LIMITS.CONCURRENT_UPLOAD）。
 *   这样进度是逐张推进的，不会出现「6 个进度条同时卡在 20%」。
 */
const { API, ENV } = require('./constants')
const { callContainer } = require('./cloud-call')
const request = require('./request')
const auth = require('./auth')
const exif = require('./exif')
const place = require('./place')

/** 单层 PUT 超时：1MB 以内的图在弱网下 120s 足够（wx.request 通道） */
const PUT_TIMEOUT_MS = 120000
/** callContainer 平台硬上限 15s：超时按可重试处理，不换票 */
const CONTAINER_PUT_TIMEOUT_MS = 15000
/** 票面剩余有效期低于此值就不再开新层的 PUT：签着签着过期比直接换票更糟 */
const TICKET_SAFETY_MS = 5000
/** 整个上传最多换票一次：第二次仍失败说明不是过期问题 */
const MAX_ROUNDS = 2
/** 单层 PUT 在票有效期内最多重试次数（仅传输类错误） */
const PUT_RETRY = 2

/** 内部错误码：签名过期/被拒，需要换票重来。不暴露给 UI */
const EXPIRED = 'EXPIRED'

const LAYER_ORDER = ['L0', 'L1', 'L2']

/** 在途请求登记表：token -> Set<RequestTask>，用于页面卸载时中止 */
const inflight = new Map()

function fail(code, detail) {
  const err = new Error(detail || code)
  err.code = code
  return err
}

function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms))
}

function track(token, task) {
  if (!token || !task || typeof task.abort !== 'function') return
  if (!inflight.has(token)) inflight.set(token, new Set())
  inflight.get(token).add(task)
}

function untrack(token, task) {
  const set = inflight.get(token)
  if (!set) return
  set.delete(task)
  if (set.size === 0) inflight.delete(token)
}

/** 中止某个 token 下的全部在途请求（onUnload 必须调用） */
function abort(token) {
  const set = inflight.get(token)
  if (!set) return 0
  let n = 0
  set.forEach((task) => {
    try {
      task.abort()
      n += 1
    } catch (e) {
      /* 已完成的 task 再 abort 会抛，忽略 */
    }
  })
  inflight.delete(token)
  return n
}

/**
 * 切换家庭时中止全部在途 PUT。
 *
 * 预签名 URL 本身不带户归属，但 confirm 走的是会话 JWT —— 切户后旧的 confirm
 * 会把上一家的照片记到这一家。请求已经在路上撤不回，只能在途 PUT 全掐掉，
 * 再靠 epoch 门禁让票 / confirm 不再发出去。
 */
function abortAll() {
  let n = 0
  Array.from(inflight.keys()).forEach((token) => {
    n += abort(token)
  })
  return n
}

/** header 键名大小写不可靠（COS 回的是 ETag，部分网关回 etag），统一按小写比 */
function pickHeader(header, name) {
  if (!header) return ''
  const lower = name.toLowerCase()
  const keys = Object.keys(header)
  for (let i = 0; i < keys.length; i++) {
    if (keys[i].toLowerCase() === lower) return header[keys[i]]
  }
  return ''
}

/**
 * 组装 ticket 请求体。
 *
 * `bytes` 的语义在契约里没写明（示例只有一个数字）。这里按**三层合计落盘字节**发送：
 * 服务端配额扣减与实际存储量一致，也才能校验单张 ≤2MB 的上限。
 * 若后端理解为「原图字节」，双方需对齐后再改，不改会造成配额口径偏差。
 */
function ticketBody(item, includePlace) {
  const layers = []
  LAYER_ORDER.forEach((name) => {
    const l = item.layers[name]
    if (!l) return
    layers.push({ layer: name, width: l.width, height: l.height })
  })
  const body = {
    filename: item.name,
    content_sha256: item.contentSha256,
    bytes: totalBytes(item),
    layers
  }
  // captured_at 允许为空：取不到 EXIF 拍摄时间时不传该字段，而不是传 null
  if (item.capturedAt) body.captured_at = item.capturedAt
  /*
   * A02 契约透传：media_type 是归一后产物 MIME，perceptual_hash 是 L0 的 64bit dHash。
   * 与 captured_at 同一口径 —— 没有就不加键，保证老调用方的请求体逐字节不变；
   * 也不改 buffers 优先 / 换票 / 续传的业务逻辑（刚收口的真机修复保持原样）。
   */
  if (item.mediaType) body.media_type = item.mediaType
  if (item.perceptualHash) body.perceptual_hash = item.perceptualHash
  // V1.6：只传粗地名文本，绝不传坐标；没有就整个键不加
  const placeAllowed = typeof includePlace === 'boolean' ? includePlace : place.isEnabled()
  if (placeAllowed && (item.placeName || item.placeCity || item.placeDistrict)) {
    body.place = {
      name: item.placeName || '',
      city: item.placeCity || '',
      district: item.placeDistrict || '',
      // iOS 微信会清 EXIF，用户批量补录的必须显式标 manual，不能冒充自动逆地理
      source: item.placeSource === 'manual' ? 'manual' : 'exif'
    }
  }
  return body
}

function totalBytes(item) {
  return LAYER_ORDER.reduce((sum, name) => sum + ((item.layers[name] && item.layers[name].bytes) || 0), 0)
}

/** 票面剩余有效期（毫秒）：取所有层里最短的那个 */
function remainingMs(ticket) {
  if (!ticket || !ticket.__fetchedAt) return 0
  const puts = ticket.puts || []
  if (puts.length === 0) return 0
  let minExpire = Infinity
  puts.forEach((p) => {
    const sec = Number(p.expires_in) || 0
    if (sec < minExpire) minExpire = sec
  })
  if (!isFinite(minExpire) || minExpire <= 0) return 0
  return minExpire * 1000 - (Date.now() - ticket.__fetchedAt)
}

/**
 * 单层 PUT，返回 ETag。
 *
 * 有 put.container_path 时走 callContainer（prod 的默认路径），否则原样回落 wx.request。
 * 两条通道共用“状态判定 + ETag 提取”，但各自的超时/中止语义不同：
 *   · 容器通道 15s 硬上限，没有可 abort 的 task，超时按可重试处理（putWithRetry 不动）；
 *   · wx.request 仍是 120s，abort() 只登记这条路。
 */
function putLayer(url, buf, headers, token, put) {
  /*
   * 只有正式版才走 callContainer。开发版连的是局域网后端，container_path 虽然由票面
   * 下发，但它指向云托管环境的 host；在开发版用它，PUT 会绕过本机后端去云上（或直接
   * 因 Cloud API 未开而失败），表现为「ticket 都 201、一张图都没落盘」。
   * 开发版必须用票面 url + wx.request，才是本机 8000 这条链路。
   */
  const viaContainer = ENV === 'prod' && !!(put && put.container_path)
  const forwarded = Object.assign({}, headers || {}, (put && put.headers) || {})
  /*
   * callContainer 的 header 默认 content-type: application/json，会把 ArrayBuffer 序列化成
   * JSON 字符串，后端验签直接 403。这里必须显式带上票面的 Content-Type（默认 image/jpeg），
   * 且只保留一个规范写法，避免大小写两份头被网关合并。
   */
  Object.keys(forwarded).forEach((k) => {
    if (String(k).toLowerCase() === 'content-type' && k !== 'Content-Type') delete forwarded[k]
  })
  forwarded['Content-Type'] = pickHeader(forwarded, 'content-type') || 'image/jpeg'

  return new Promise((resolve, reject) => {
    const onSuccess = (res) => {
      if (!viaContainer) untrack(token, s_task)
      const status = res && typeof res.statusCode === 'number' ? res.statusCode : 200
      if (status >= 200 && status < 300) {
        /* callContainer 的 res.header 不一定透传 ETag，后端也在 body 里回了一份 */
        const etag = pickHeader(res && res.header, 'etag') ||
          ((res && res.data && res.data.etag) ? String(res.data.etag) : '')
        resolve(etag)
        return
      }
      /*
       * 401/403/404 几乎只有一个成因：签名过期或策略不匹配。
       * 重试同一个 URL 不会变好，必须换票 —— 归到内部码 EXPIRED。
       */
      const code =
        status === 401 || status === 403 || status === 404
          ? EXPIRED
          : status >= 500
          ? 'NETWORK'
          : 'SERVER'
      const e = fail(code, 'put_http_' + status)
      e.statusCode = status
      reject(e)
    }

    const onFail = (err) => {
      if (!viaContainer) untrack(token, s_task)
      const msg = (err && err.errMsg) || (err && err.message) || ''
      if (/abort/i.test(msg)) {
        const e = fail('ABORTED', msg)
        e.aborted = true
        reject(e)
        return
      }
      const e = fail(/timeout|超时/i.test(msg) ? 'UPLOAD_TIMEOUT' : 'NETWORK', msg)
      e.errMsg = msg
      reject(e)
    }

    let s_task = null
    if (viaContainer) {
      // path 原样传（含 %2F / + 的 query），不做二次编码
      callContainer({
        path: put.container_path,
        method: 'PUT',
        data: buf,
        header: forwarded
      }).then(onSuccess, onFail)
      return
    }

    s_task = wx.request({
      url,
      method: 'PUT',
      /*
       * data 必须是 ArrayBuffer 本身：传 typedaray 以外的包装、或漏掉 content-type，
       * 平台会按 JSON 序列化，对象存储收到的就不是图片字节。
       */
      data: buf,
      // 对象存储 200 的响应体为空，按 json 解析会走一遍无意义的 JSON.parse
      dataType: 'text',
      timeout: PUT_TIMEOUT_MS,
      header: Object.assign({}, headers || {}),
      success: onSuccess,
      fail: onFail
    })
    track(token, s_task)
  })
}

/** 带重试的单层上传：只重试传输类错误，业务类错误直接上抛 */
async function putWithRetry(put, buf, token) {
  let lastErr = null
  for (let attempt = 0; attempt <= PUT_RETRY; attempt++) {
    try {
      return await putLayer(put.url, buf, put.headers || {}, token, put)
    } catch (e) {
      lastErr = e
      if (e.aborted) throw e
      // EXPIRED / SERVER 立即上抛：换票或报错，重试同一个 URL 没有意义
      if (e.code === EXPIRED || e.code === 'SERVER') throw e
      if (attempt === PUT_RETRY) break
      await sleep(400 * Math.pow(2, attempt))
    }
  }
  throw lastErr
}

/** 三步之一：申请票 */
async function requestTicket(item, idemKey) {
  const res = await place.withTicket((includePlace) =>
    request.post(API.uploadTickets, ticketBody(item, includePlace), { idempotencyKey: idemKey })
  )
  if (!res || !res.asset_id) throw fail('SERVER', 'ticket missing asset_id')
  res.__fetchedAt = Date.now()
  return res
}

/**
 * 三步之三：confirm 回填 etags。
 *
 * 可选描述（caption / tags）是 P0 的接口级能力，**没有新增可见 UI 控件**：
 * 不传 label 时请求体仍是 { upload_id, etags }，逐字段、逐键序与现网一致（向后兼容）；
 * 传了才在末尾追加有值的键。校验与装配全在服务端 label-text.ts，这里只透传。
 */
async function confirm(assetId, uploadId, etags, idemKey, label) {
  const body = { upload_id: uploadId, etags: etags }
  if (label) {
    if (label.caption !== undefined && label.caption !== null) body.caption = label.caption
    if (label.tags !== undefined && label.tags !== null) body.tags = label.tags
  }
  const res = await request.post(API.assetConfirm(assetId), body, { idempotencyKey: idemKey })
  return res || {}
}

/** 已确认完成的层占多少字节（续传时进度条的起点） */
function etagBytes(item, etags) {
  return LAYER_ORDER.reduce((sum, name) => {
    if (!etags || !etags[name]) return sum
    return sum + ((item.layers[name] && item.layers[name].bytes) || 0)
  }, 0)
}

/** 回调一律不许打断上传：落盘失败是增强能力的失败，不是上传的失败 */
function safeCall(fn, ...args) {
  if (!fn) return
  try {
    fn(...args)
  } catch (e) {
    console.error('[uploader] callback failed', (e && e.message) || e)
  }
}

/**
 * 上传一张照片（含三层）。
 *
 * @param {object} opts
 * @param {object} opts.item          含 name / layers / contentSha256 / capturedAt，
 *                                    可选 mediaType / perceptualHash（A02 契约，有值才透传）
 * @param {object} [opts.buffers]     { L0,L1,L2 } 已剥离的字节，由页面持有到上传完成；
 *                                    不传则回退按路径读文件（续传场景）
 * @param {function} opts.onProgress  (percent, doneBytes, totalBytes)
 * @param {string} opts.token         中止令牌，一般用 item.id
 * @param {object} opts.keys          { ticket, confirm } 幂等键，重试时复用
 * @param {object} [opts.resume]      { ticket, etags } 续传起点；票由 resume.js 还原
 * @param {function} [opts.onTicket]  (ticket, { resuming, etags }) 拿到票（含换票后的新票）
 * @param {function} [opts.onLayerDone] (layer, etags) 每层 PUT 成功，用于落盘 ETag
 * @param {string} [opts.caption]      可选用户手填描述；服务端按 200 码点校验并写入 search_text
 * @param {Array<string>} [opts.tags]  可选用户手填标签；服务端按 12 条 / 单条 32 码点校验
 */
async function uploadAsset(opts) {
  const { item, buffers, onProgress, token, keys, resume: rsm, onTicket, onLayerDone, caption, tags } = opts
  const total = totalBytes(item)
  let best = 0

  /* 与 request.js 同一把锁：切户后禁止再申请票、再发层 PUT、再 confirm */
  const epochAtStart = auth.getEpoch()
  const guard = () => {
    if (auth.getEpoch() !== epochAtStart) throw auth.householdChangedError()
  }
  guard()

  const report = (n) => {
    const pct = total > 0 ? Math.min(100, Math.round((n / total) * 100)) : 0
    // 换票重来时不回退进度条，避免视觉上「倒退」
    if (pct > best) best = pct
    if (onProgress) onProgress(best, n, total)
  }

  for (let round = 0; round < MAX_ROUNDS; round++) {
    guard()
    /*
     * 只有第一轮、且票还没进安全期时才允许续传。
     * 票一旦过期，预签名 URL 全部失效，续传就无从谈起 —— 必须重新申请票，
     * 而重新申请会得到新的 upload_id，等于另一笔上传，旧 ETag 全部作废。
     */
    const resumeTicket =
      round === 0 && rsm && rsm.ticket && remainingMs(rsm.ticket) >= TICKET_SAFETY_MS
        ? rsm.ticket
        : null

    // 换票必须用新的幂等键：服务端按幂等键重放首次结果，
    // 沿用旧键拿回来的还是那张已经过期的票。
    const ticketKey = round === 0 ? keys.ticket : keys.ticket + '_r' + round
    const ticket = resumeTicket || (await requestTicket(item, ticketKey))

    // 去重命中：服务端已有同 content_sha256 的资产，不下发 puts，也不需要 confirm
    if (ticket.deduped) {
      report(total)
      return {
        assetId: ticket.asset_id,
        uploadId: ticket.upload_id || '',
        deduped: true,
        etags: {},
        resumed: false
      }
    }

    const puts = ticket.puts || []
    const etags = resumeTicket ? Object.assign({}, (rsm.etags || {})) : {}
    let done = resumeTicket ? etagBytes(item, etags) : 0

    // 续传时先把起点报出去：进入页面就该看到 70%，而不是从 0 重新爬。
    // 全新上传不报 0%，多一次无意义的回调只会让上层白刷一次视图。
    if (done > 0) report(done)

    safeCall(onTicket, ticket, { resuming: !!resumeTicket, etags: Object.assign({}, etags) })

    let retryRound = false

    for (let i = 0; i < puts.length; i++) {
      const put = puts[i]
      const layer = put.layer
      const meta = item.layers[layer]
      if (!meta) {
        // 票面下发了我们没有的层：契约/实现不一致，属于必须暴露的问题
        throw fail('SERVER', 'unknown layer ' + layer)
      }

      // 该层上次已经传完：跳过，不重复消耗流量
      if (etags[layer]) continue

      /*
       * 每层开始前检查一次票：三层串行，第一层成功不代表第三层还在有效期内。
       * 留 5s 余量（签名本身有网络传输耗时），不足就换票，别等 PUT 发出去才被 403 打回。
       */
      if (remainingMs(ticket) < TICKET_SAFETY_MS) {
        retryRound = true
        break
      }

      /*
       * 优先用转码时交到页面手里的剥离字节。不能重新按路径读：
       * exif 的路径缓存有淘汰上限，连选两批照片时排队项的缓存可能已被清掉，
       * 那会把未剥离的原图 PUT 上去（EXIF 泄漏 + 与 sha256/bytes 不符）。
       */
      guard()
      const buf = (buffers && buffers[layer]) || (await exif.readAll(meta.path))
      guard()
      try {
        const etag = await putWithRetry(put, buf, token)
        if (!etag) {
          /*
           * 没有 ETag 就无法 confirm —— 服务端要靠它校验上传完整性。
           * 少数网关会把 ETag 放在 body 或 x-cos-hash-crc64ecma 里，
           * 这里不猜，直接报错，让问题在联调期就暴露。
           */
          throw fail('SERVER', 'missing etag: ' + layer)
        }
        etags[layer] = etag
        done += meta.bytes || 0
        report(done)
        safeCall(onLayerDone, layer, Object.assign({}, etags))
      } catch (e) {
        if (e.aborted) throw e
        if (e.code === EXPIRED) {
          // 签名过期：换票后从第一层重来（下面 retryRound 分支会把进度与 ETag 全部作废）
          retryRound = true
          break
        }
        throw e
      }
    }

    if (retryRound) {
      if (round === MAX_ROUNDS - 1) {
        /*
         * 两轮都没传完：手上的 ETag 属于作废的 upload_id，标出来让调用方清掉记录，
         * 否则下次续传会拿旧 ETag 配新票，confirm 必然被拒。
         */
        const e = fail('UPLOAD_TIMEOUT', 'ticket expired twice')
        e.staleTicket = true
        throw e
      }
      continue
    }

    /* confirm 带的是当前会话 JWT：切户后绝不能把上一户的 etags 落到这一户 */
    guard()
    const res = await confirm(ticket.asset_id, ticket.upload_id, etags, keys.confirm, { caption, tags })
    return {
      assetId: ticket.asset_id,
      uploadId: ticket.upload_id,
      deduped: false,
      etags,
      resumed: !!resumeTicket,
      uploadStatus: (res && res.upload_status) || 'verified',
      indexStatus: (res && res.index_status) || 'queued'
    }
  }

  throw fail('UPLOAD_TIMEOUT', 'max rounds exceeded')
}

/**
 * 并发池：同时最多 limit 个 worker。
 * 单位是照片，不是 PUT（见文件头说明）。
 */
function runPool(items, limit, worker) {
  const queue = items.slice()
  const size = Math.max(1, Math.min(limit || 1, queue.length || 1))

  const next = () => {
    if (queue.length === 0) return Promise.resolve()
    const item = queue.shift()
    return Promise.resolve()
      .then(() => worker(item))
      .then(
        () => next(),
        // 单个失败不能中断整批：其余照片必须继续传完
        () => next()
      )
  }

  const lanes = []
  for (let i = 0; i < size; i++) lanes.push(next())
  return Promise.all(lanes)
}

/** 生成一组幂等键：同一次上传的重试必须复用，跨次重试才换新 */
function makeKeys() {
  return {
    ticket: request.makeIdempotencyKey(),
    confirm: request.makeIdempotencyKey()
  }
}

module.exports = {
  uploadAsset,
  runPool,
  makeKeys,
  abort,
  /** 切户时一次掐断所有在途 PUT（与 epoch 门禁配套） */
  abortAll,
  ticketBody,
  /* 单测可直接驱动一层 PUT（容器 / wx.request 两条分支） */
  putLayer,
  CONTAINER_PUT_TIMEOUT_MS
}
