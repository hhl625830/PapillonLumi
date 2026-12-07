/**
 * media-url.js — 媒体地址（图片）归一化
 *
 * 问题形状：`GET /v1/assets` 返回的 `thumb_url` / `preview_url` 是**绝对 URL**，
 * 它的基址来自后端进程自己的 `PUBLIC_BASE`（backend/src/common/storage.ts 的
 * publicBase()，未配置时退化成 `http://127.0.0.1:<PORT>`）。
 * 而小程序侧的接口基址是 `resolveApiBase()` **探测**出来的（utils/constants.js：
 * 覆盖键 > 存储候选 > 源码候选 > 回环），两者是两份互不相干的配置。
 *
 * 两者不一致时的症状非常难查：接口全通（列表能拉出来、上传能成功、资产是
 * verified），但每张图位置都是一块灰 —— 因为 `<image>` 去的是**另一个主机**。
 * 2026-12-07 真机「上传成功但全部照片全灰」就是这一类：媒体 URL 换不到手机上
 * 能到达的地址，而 `<image>` 失败时默认什么都不说。
 *
 * 归一化规则（只动 origin，不动 path/query）：
 *   1. 入参是绝对 http(s) URL 且当前能拿到**已解析**的接口基址 → 把它的 origin
 *      换成该基址，路径与 query 原样保留；
 *   2. 入参是相对路径 / 非 http(s)（`wxfile://`、`blob:`、本地临时文件）→ 原样返回；
 *   3. 拿不到基址（探测尚未发生或全灭）→ **原样返回**，绝不因为一个辅助函数拿不到
 *      基址就把图拦掉。渲染一次失败，比让整页无图好。
 *
 * 为什么换 origin 不会破坏签名：`/dev/storage` 的签名是对 `op\nkey\nexp\ncontent-type`
 * 签的（见 storage.ts 的 sign()），**主机不在签名内容里**。同一个对象换一个
 * 能到达的主机请求，校验照样通过。
 *
 * 三条实现约束：
 *   · **幂等**：对结果再调一次，结果不变（测试锁死这一点，页面多处调用不会叠加前缀）；
 *   · **纯函数**：不写任何模块级缓存。基址一次解析、全进程有效（constants 内部已经
 *     缓存），这里再存一份只会在 IP 变化后继续用过期地址 —— 那正是这次事故的成因；
 *   · 正式版**不重写**：线上 `PUBLIC_BASE` 与请求域名本就应当一致，而把域名改回 API
 *     基址只会弄坏将来可能出现的 CDN / 独立图片域名。只处理「探测到的基址」。
 */

const { getResolvedApiBase, normalizeBase } = require('./constants')

/**
 * 小程序本地临时文件的「绝对 URL」主机名（iOS 上是 `http://tmp/…` / `http://usr/…`）。
 * 它们与后端媒体地址长得一样，但不能换 host —— 见 splitAbsolute 里的说明。
 */
const LOCAL_TEMP_HOSTS = ['tmp', 'usr']

/** 绝对 http(s) URL 拆成 { scheme, host, rest }；不是绝对地址（或本地临时文件）返回 null */
function splitAbsolute(url) {
  const m = /^(https?):\/\/([^/?#]+)([\s\S]*)$/i.exec(url)
  if (!m) return null
  /* 小程序本地临时文件在 iOS 上就是 `http://tmp/…` / `http://usr/…` 形态 —— 它同样是
   * 「绝对 http URL」，但换成后端 host 必然裂图。本地文件不归这个函数管，直接放过。 */
  if (LOCAL_TEMP_HOSTS.indexOf(m[2].toLowerCase()) >= 0) return null
  return { scheme: m[1].toLowerCase(), host: m[2], rest: m[3] || '' }
}

/** 空串 / `?a=1` → 以 `/` 开头，保证拼在 base 后面不会变成 `host?query` */
function asPath(rest) {
  if (!rest) return '/'
  return rest.charAt(0) === '/' ? rest : '/' + rest
}

/**
 * 纯函数：把 url 的 origin 换成 base 的 origin（base 带子路径时一并补上）。
 *
 * base 可能带反代子路径（`http://h:8000/album`），此时结果是
 * `http://h:8000/album/dev/storage?...`；已经有了该前缀就不再补第二次 —— 幂等靠这一句。
 *
 * @param {string} url  待归一化的地址（可能是绝对 URL）
 * @param {string} base 接口基址（可能为空）
 * @returns {string} 归一化后的地址；任何一步不成立都返回原值
 */
function rewriteOrigin(url, base) {
  if (typeof url !== 'string' || url === '') return url
  const abs = splitAbsolute(url)
  if (!abs) return url
  const b = normalizeBase(base)
  if (!b) return url
  const bm = /^(https?):\/\/([^/?#]+)(\/[\s\S]*)?$/i.exec(b)
  if (!bm) return url

  const basePath = (bm[3] || '').replace(/\/+$/, '')
  let rest = asPath(abs.rest)
  /* 已经是归一化过的形状（rest 以 basePath 开头）就不再补前缀，否则每调一次长一截 */
  const inside = !basePath || rest === basePath || rest.indexOf(basePath + '/') === 0
  if (!inside) rest = basePath + rest

  return bm[1].toLowerCase() + '://' + bm[2] + rest
}

/**
 * 媒体地址归一化入口。页面在**赋值时**调用（wxml 不支持任意函数调用），
 * 于是 `src="{{item.thumb_url}}"` 拿到的就已经是能到达的地址。
 *
 * @param {string} url  后端给的绝对 URL，或本地路径，或空
 * @param {string} [base] 仅供单测注入；不传则读当前已解析的接口基址
 * @returns 归一化后的地址；解析不到基址 / 非绝对地址时原样返回
 */
function resolveMediaUrl(url, base) {
  const b = base === undefined ? getResolvedApiBase() : base
  return rewriteOrigin(url, b)
}

module.exports = {
  resolveMediaUrl,
  /* 纯函数，测试直接用；页面不该绕过 resolveMediaUrl 自己拼 */
  rewriteOrigin
}
