/**
 * media-loader.js — 媒体「先下载到本地，再交给 <image> 显示」通道
 *
 * 为什么不能再让 `<image src="http://…/dev/storage?...">` 直连：
 *
 * 2026-12-07 的排查把服务端、对象、签名 URL、网络逐项排除了 —— 同一台手机用**浏览器**
 * 打开真实的 L2 签名 URL 能正常出图（服务器/网络/URL 全都没问题），而小程序里
 * `<image>` 拿到的就是灰块且不报错。也就是说故障点在「微信 `<image>` 组件加载
 * 远程 http 图片」这一层（iOS 微信对 http 图片、以及 query 里 `%2F` 编码的斜杠
 * 有明显限制），不是我们能从服务端修正的东西。
 *
 * 所以换成确定性更强的通道：先用 `wx.downloadFile`（走原生下载，不吃 `<image>`
 * 的网络图片限制）把图落到本地临时文件，再把**本地路径**交给 `<image>`。
 * 本地文件没有 host、没有 query、没有签名，`<image>` 只剩「读文件」这一件事。
 *
 * 云托管补充：prod 下没有合法域名，`wx.downloadFile` 直连绝对 URL 会失败。
 * 改为从绝对 URL 剥离 origin 得到 path+query（host 不参与签名），走 callContainer
 * 取 ArrayBuffer，再写进 USER_DATA_PATH；失败仍 resolve('')，兜底语义不变。
 *
 * 四条硬约束：
 *   1. **绝不阻断渲染**：下载失败返回空串，调用方继续用远程 URL 兜底 ——
 *      `src="{{item.thumb_local || item.thumb_url}}"`。图片可以裂，页面不能空；
 *   2. **并发有上限**（默认 6）：30 张一页 × 全量并发下载，弱网下会把接口请求挤掉；
 *   3. **失败必须留痕**：`console.error('[media] downloadFile 失败', url, errMsg, statusCode)`，
 *      这是 `<image>` 之外唯一能看到「下载这一步到底成不成」的地方；
 *   4. **纯逻辑可单测**：并发队列（mapWithLimit）、状态码判定、字段映射都不依赖 wx，
 *      `preload` 支持注入 downloader —— 模块顶层不调用 wx，测试里可以安全 require。
 */

const { ENV } = require('./constants')
const { callContainer } = require('./cloud-call')

/** 并发上限：6 已能跑满局域网带宽，再多会把同源的接口请求挤在后面 */
const DEFAULT_CONCURRENCY = 6

/**
 * 本地路径字段名：`thumb_url` → `thumb_local`，`preview_url` → `preview_local`，
 * 其它（如 `cover_url`）退化成 `key + '_local'`。
 *
 * 有独立映射而不是直接 `key + '_local'`，是因为 wxml 里要写 `item.thumb_local`：
 * `thumb_url_local` 既长又容易写错一个字母，而写错的后果是「字段永远为空」——
 * 也就是悄悄退回远程 URL，症状与这次的事故一模一样，看不出是拼错了名字。
 */
function localFieldName(key) {
  const k = typeof key === 'string' ? key : ''
  const m = /^(.*)_url$/.exec(k)
  return (m ? m[1] : k) + '_local'
}

/**
 * 限并发地跑一个异步 worker（纯函数，不碰 wx）。
 *
 * 实现是「固定 n 个 worker 从共享游标取任务」：任何时刻在跑的 promise 恰好 ≤ limit，
 * 且结果顺序与输入一一对应（图片要按列表顺序回填，顺序不能错）。
 *
 * @param {Array} items
 * @param {number} limit 并发上限（<1 时按 1 处理，避免零 worker 永不返回）
 * @param {function(*, number): Promise<*>} worker
 * @returns {Promise<Array>} 与 items 等长、顺序一致的结果
 */
function mapWithLimit(items, limit, worker) {
  const list = Array.isArray(items) ? items : []
  if (list.length === 0) return Promise.resolve([])
  const n = Math.max(1, Math.min(Math.floor(limit) || 1, list.length))
  const out = new Array(list.length)
  let next = 0

  const run = () =>
    new Promise((resolve) => {
      const step = () => {
        const i = next
        next += 1
        if (i >= list.length) {
          resolve()
          return
        }
        Promise.resolve()
          .then(() => worker(list[i], i))
          .then(
            (v) => {
              out[i] = v
              step()
            },
            /* worker 抛错也必须推进队列，否则一个坏 URL 会让整页图文全部卡住 */
            () => {
              out[i] = ''
              step()
            }
          )
      }
      step()
    })

  const runners = []
  for (let i = 0; i < n; i += 1) runners.push(run())
  return Promise.all(runners).then(() => out)
}

/**
 * 绝对 URL → callContainer 的 path（path + query，原样保留编码）。
 *
 * 这是 rewriteOrigin 的逆操作，只剥 origin，不解 query —— `%2F` / `+` 一旦被
 * decodeURIComponent 再拼回去，后端按原始 key 验签就会失败。
 * 非绝对 http(s) 地址（本地临时文件等）返回空串，由调用方走失败兜底。
 *
 * @param {string} url
 * @returns {string} 以 / 开头的相对路径；不适用时为空串
 */
function toContainerPath(url) {
  if (typeof url !== 'string') return ''
  /* 已经是相对路径（例如票据直接下发的 container_path）就原样用 */
  if (url.charAt(0) === '/') return url
  const m = /^(https?):\/\/([^/?#]+)([\s\S]*)$/i.exec(url)
  if (!m) return ''
  /* iOS 上本地临时文件就是 http://tmp/... / http://usr/...，不能发给容器 */
  if (['tmp', 'usr'].indexOf(m[2].toLowerCase()) >= 0) return ''
  const rest = m[3] || ''
  return rest.charAt(0) === '/' ? rest : '/' + rest
}

/** 把 ArrayBuffer 落进 USER_DATA_PATH 下的唯一文件名，返回本地路径；失败返回空串 */
function writeLocalImage(buf) {
  try {
    const fs = wx.getFileSystemManager && wx.getFileSystemManager()
    const dir = (wx.env && wx.env.USER_DATA_PATH) || ''
    if (!fs || typeof fs.writeFile !== 'function' || !dir) return ''
    const name = 'media_' + Date.now() + '_' + Math.random().toString(36).slice(2, 10) + '.jpg'
    const filePath = dir.replace(/\/$/, '') + '/' + name
    return new Promise((resolve) => {
      fs.writeFile({
        filePath,
        data: buf,
        success: () => resolve(filePath),
        fail: () => resolve('')
      })
    })
  } catch (e) {
    return Promise.resolve('')
  }
}

/**
 * 下载一个媒体 URL 到本地临时文件。
 *
 * **永远 resolve**：成功给本地路径，失败给 `''`。理由见文件头约束 1 ——
 * 一个 reject 会让调用方的 Promise.all 整体失败，等于让一张坏图带走整页。
 *
 * @param {string} url 已经归一化过的绝对 URL
 * @returns {Promise<string>} 本地临时文件路径；失败/非法入参为空串
 */
function downloadToLocal(url) {
  return new Promise((resolve) => {
    if (!url || typeof url !== 'string') {
      resolve('')
      return
    }
    if (ENV === 'prod') {
      /* prod 没有合法域名：把绝对 URL 的 origin 剥掉，走 callContainer 私有链路取字节 */
      const containerPath = toContainerPath(url)
      if (!containerPath) {
        resolve('')
        return
      }
      callContainer({ path: containerPath, method: 'GET', responseType: 'arraybuffer' }).then(
        (res) => {
          const status = res && typeof res.statusCode === 'number' ? res.statusCode : 200
          const buf = res && res.data
          const isBinary = typeof ArrayBuffer !== 'undefined' &&
            (buf instanceof ArrayBuffer || ArrayBuffer.isView(buf))
          if (!(status >= 200 && status < 300) || !isBinary) {
            console.error('[media] callContainer 失败', url, 'bad status/body', status)
            resolve('')
            return
          }
          Promise.resolve(writeLocalImage(buf)).then(resolve, () => resolve(''))
        },
        (err) => {
          console.error('[media] callContainer 失败', url, (err && err.errMsg) || 'download fail', 0)
          resolve('')
        }
      )
      return
    }
    if (typeof wx === 'undefined' || !wx || typeof wx.downloadFile !== 'function') {
      /* 非小程序环境（单测）走到这里：不打 error，避免测试输出被噪音淹没 */
      resolve('')
      return
    }
    wx.downloadFile({
      url: url,
      success: (res) => {
        const statusCode = res && typeof res.statusCode === 'number' ? res.statusCode : 0
        const tempFilePath = (res && res.tempFilePath) || ''
        /*
         * 200 **且** 拿到路径才算成功：downloadFile 在 4xx/5xx 时也可能走 success
         * （把错误页当成文件下下来了）。只看 tempFilePath 会把一张 HTML 错误页
         * 当图片塞给 <image>，界面同样是灰，而且看起来像「下载成功了」。
         */
        if (statusCode === 200 && tempFilePath) {
          resolve(tempFilePath)
          return
        }
        console.error(
          '[media] downloadFile 失败',
          url,
          (res && res.errMsg) || 'bad status',
          statusCode
        )
        resolve('')
      },
      fail: (err) => {
        console.error('[media] downloadFile 失败', url, (err && err.errMsg) || 'download fail', 0)
        resolve('')
      }
    })
  })
}

/**
 * 批量把 `items[].<key>` 下载到本地，写进 `items[].<key>_local`（例如 thumb_local）。
 *
 * 返回**新数组**，不原地改入参：调用方拿到结果后 setData 整列替换，
 * 数据引用变化才能稳定触发重新渲染（原地改对象在部分基础库上不刷新视图）。
 *
 * @param {Array} items 已经做过 URL 归一化的列表
 * @param {string} key  要本地化的字段名（'thumb_url' / 'preview_url'）
 * @param {{limit?: number, downloader?: function(string): Promise<string>}} [opts]
 *        仅供单测注入；生产调用不传
 * @returns {Promise<Array>} 下载失败/无 URL 的项原样返回（仍然只有远程 URL 兜底）
 */
function preload(items, key, opts) {
  const list = Array.isArray(items) ? items : []
  if (list.length === 0) return Promise.resolve([])

  const options = opts || {}
  const limit = options.limit || DEFAULT_CONCURRENCY
  const downloader = typeof options.downloader === 'function' ? options.downloader : downloadToLocal
  const field = localFieldName(key)

  return mapWithLimit(list, limit, (item) => {
    const url = item && item[key]
    if (!url || typeof url !== 'string') return ''
    return downloader(url).then((p) => p || '', () => '')
  }).then((paths) =>
    list.map((item, i) => {
      const local = paths[i]
      if (!local) return item
      return Object.assign({}, item, { [field]: local })
    })
  )
}

module.exports = {
  DEFAULT_CONCURRENCY,
  localFieldName,
  mapWithLimit,
  toContainerPath,
  downloadToLocal,
  preload
}
