/**
 * constants.js — 环境与协议常量
 *
 * 📌 云托管迁移：正式版不再用 `wx.request` + 备案域名，改走 `wx.cloud.callContainer`。
 *    prod 的接口基址固定为空串（表示「无 host，走容器通道」）；环境 ID 与服务名在下面两项配置。
 */

/**
 * 云托管环境 ID（微信云托管控制台 → 环境 → 环境 ID）。
 * 2026-12-07 填入 cloud1 环境。不能在业务代码里散落，只在这里维护。
 *
 * ⚠️ detectEnv() 只在 envVersion==='release' 时返回 prod；开发版和体验版仍走 dev
 *    的局域网 wx.request。也就是说正式发布前 callContainer 链路不会被触发 ——
 *    想提前验证协议，要直接调 wx.cloud.callContainer，或临时把 ENV 置为 'prod'
 *    （临时值不要提交）。
 */
const CLOUD_ENV = 'cloud1-d1g96ux6d1f8ebd63'

/** 云托管服务名，即 X-WX-SERVICE 的值（服务管理 → 服务列表） */
const CLOUD_SERVICE = 'album-backend'

const API_BASE = {
  /**
   * 本地后端。**这个值是模拟器专用**（开发者工具与 Mac 同源），真机走
   * resolveApiBase() 的探测结果，见下方 DEV_LAN_CANDIDATES。
   *
   * 2026-11-20 迁入 PAPILLON 时这里是写死的 192.168.1.7，而当时这台 Mac 实际是
   * 192.168.1.17（DHCP 变过），请求打到不存在的主机上，界面只显示
   * 「加载失败 / 网络或服务异常」——排查时先怀疑了代码和后端，其实是地址过期。
   * 所以地址不再写死在唯一位置，而是"候选表 + 探测"，见 resolveApiBase。
   */
  dev: 'http://127.0.0.1:8000',
  /** 空串 = 走 wx.cloud.callContainer，不拼绝对 URL（host 不参与签名） */
  prod: ''
}

/**
 * 当前环境**由平台告知**，不由人手改。
 *
 * 原来这里是 `const ENV = 'dev'`：上传体验版时忘了改，所有请求打到 127.0.0.1，
 * 手机上表现为整个小程序白屏 —— 而「改完忘了改回来」恰恰是最容易发生的事。
 * 现在按 envVersion 派生：正式版 → prod，开发版/体验版 → dev。
 */
function detectEnv() {
  try {
    const info = wx.getAccountInfoSync()
    const version = info && info.miniProgram && info.miniProgram.envVersion
    return version === 'release' ? 'prod' : 'dev'
  } catch (e) {
    // 老基础库/非小程序环境：按开发环境处理，宁可连不上也不要误连生产
    return 'dev'
  }
}

const ENV = detectEnv()

/**
 * 开发固定登录码（默认空 = 走真实 wx.login）。
 * 后端 mock 的 openid = sha256(code)，而 wx.login 的 code 一次性随机 → 每次登录
 * openid 都变 → 每次新建家庭 → 已绑设备「看起来」永远在别人家（claim 409）。
 * 填非空值后同码恒得同一身份、同一家庭，与生产一致。提审/发布前必须置空。
 */
const DEV_FIXED_LOGIN_CODE = ''

/** 真机调试用的接口地址覆盖键（见 getApiBase） */
const API_BASE_OVERRIDE_KEY = 'api_base_override'

/** 追加局域网候选地址的存储键（见 readExtraCandidates） */
const API_BASE_CANDIDATES_KEY = 'api_base_candidates'

/**
 * 取接口根地址。**每次调用都重新解析**，不缓存 —— 真机调试改完覆盖地址不该重启才生效。
 *
 * 真机上的 127.0.0.1 指向手机自己，必然连不上，以前要在源码里手改 IP、
 * 改完还得记得改回来。现在用 `wx.setStorageSync('api_base_override', 'http://192.168.x.x:8000')`
 * 即可，不必动源码。
 *
 * 正式版**永不接受本地覆盖**：存储里遗留的一条键就能把线上流量引到别处，
 * 这个口子不能开。
 */
/** 读本地覆盖地址（仅开发版生效）。空串表示没设 */
function readOverride() {
  if (ENV === 'prod') return ''
  try {
    const v = wx.getStorageSync(API_BASE_OVERRIDE_KEY)
    if (v && /^https?:\/\//.test(v)) return String(v).replace(/\/+$/, '')
  } catch (e) {
    /* 存储不可用就当没设 */
  }
  return ''
}

function getApiBase() {
  const override = readOverride()
  return override || API_BASE[ENV]
}

/**
 * 局域网候选地址（真机专用）。
 *
 * 为什么需要这张表：模拟器里 `127.0.0.1` 就是 Mac，真机上它是**手机自己**，
 * 所以同一个常量不可能两种场景都对。以前靠人手动
 * `wx.setStorageSync('api_base_override', ...)`，但手机上存储是另一份，
 * 在开发者工具里设的不会带过去 —— 真机第一次跑必然是「网络中断」。
 *
 * 现在的做法：进来先并发探 `/healthz`（后端健康检查，无需鉴权），谁通用谁。
 *
 * ⚠️ 这张表**必然会过期**：DHCP 换租约后 Mac 的 IP 一变，这里就成了整表死地址，
 * 而症状和「后端根本没启动」完全一样（都是「网络中断」）。2026-12-03 就是这么坏的：
 * 表里还是 .29 / .17，机器实际已经是 .10。所以：
 *   1. 这里只放**最近一次确认可用**的地址（不确定时留空数组也能工作，靠回环 + 覆盖键）；
 *   2. 首选不动源码的覆盖方式：
 *        wx.setStorageSync('api_base_override', 'http://192.168.x.x:8000')   // 强制指定
 *        wx.setStorageSync('api_base_candidates', ['http://192.168.x.x:8000']) // 追加候选
 *   3. 全表探不通时不再假装「网络中断」，抛 BACKEND_UNREACHABLE 并列出试过的每个地址，
 *      见 makeUnreachableError 与 home 页的提示。
 */
const DEV_LAN_CANDIDATES = ['http://192.168.1.7:8000']

/** 探测超时。900ms 够局域网往返，又不至于让首屏白等 */
const PROBE_MS = 900

/**
 * 整轮探测的硬上限。
 * 真机上 wx.request 的 timeout 偶发不回调（fail 不来、success 也不来），
 * 只靠 PROBE_MS 会让 s_probing 永久挂起：之后所有业务请求都排在它后面，
 * 界面表现就是「上传中 0%」一直不动。到点一律按「这批地址没应答」收口。
 */
const PROBE_TOTAL_MS = 2500

/** 本次冷启动已选定的地址；失败不缓存，下次进页面重试 */
let s_resolved = ''
let s_probing = null

/**
 * 规整成 `http://host:port[path]` 形式。不合法的返回 ''（视为没设）。
 *
 * 三处刻意的清洗：
 *   · 去尾部斜杠 —— `base + '/healthz'` 拼出 `//healthz`，有些服务端会 404；
 *   · 剥掉误填的 `/healthz` 后缀 —— 覆盖键最常见的填错就是整条健康检查 URL
 *     复制进来。不剥的话探测会打到 `/healthz/healthz` 上拿 404，于是每次都被判
 *     `BACKEND_UNHEALTHY`：错误倒是会报出来（不会静默），但报的是「后端异常」，
 *     而真正的原因是「地址后缀填多了」——文案指向错的方向，等于白报；
 *   · 协议归一成小写 —— `HTTP://h` 与 `http://h` 是同一个地址，不归一会让
 *     覆盖键和候选表里的同一条被当成两条分别探测。
 * 只剥 `/healthz` 这一种 path，不剥任意 path：反向代理把服务挂在 `/album` 子路径下
 * 是合法部署，把 path 一律抹平会连正常配置一起弄坏。
 *
 * 实现上按「协议 / host / path」三段拆解，而不是对整串做 replace：后者会把主机名
 * 恰好叫 healthz 的地址（`http://healthz`）误削成 `http:`。
 */
function normalizeBase(v) {
  if (!v || typeof v !== 'string') return ''
  /* 按「协议 + host + path」三段拆，而不是拿正则到处 replace：
   * 直接对整个字符串剥 `/healthz` 会误伤主机名恰好叫 healthz 的地址
   * （`http://healthz` 会被削成 `http:`），拆开写就不会。 */
  const m = /^(https?):\/\/([^/?#]+)(\/.*)?$/i.exec(v.trim())
  if (!m) return ''
  const scheme = m[1].toLowerCase()
  const host = m[2]
  /* 没有 host 的地址必然连不上，唯一效果是往 tried 清单里塞噪声 */
  if (!host || host.charAt(0) === ':') return ''
  let path = (m[3] || '').replace(/\/+$/, '')
  /* 剥掉误填的健康检查路径；其它 path 保留（反代挂子路径是合法部署），
   * 保留也只会拼成 /album/healthz，不会出现双重 /healthz */
  if (/^\/healthz$/i.test(path)) path = ''
  return scheme + '://' + host + path
}

/**
 * 读额外候选地址（仅开发版）。支持数组与逗号分隔字符串。
 *
 * 存在的理由：源码里的候选表必然会过期（DHCP 换租约），而改源码再重启开发者工具
 * 是最慢的一条路。给一个存储入口，至少能不动代码把地址补上。
 *
 * 注意真机的存储和开发者工具是**两份**，所以在工具里设的对真机无效 ——
 * 真机需要靠「真机调试」时在 Console 里设，或直接改源码候选表。
 * 正式版一律不读：存储里一条遗留键就能把线上流量引到别处，这个口子不能开。
 */
function readExtraCandidates() {
  if (ENV === 'prod') return []
  try {
    const raw = wx.getStorageSync(API_BASE_CANDIDATES_KEY)
    const arr = Array.isArray(raw) ? raw : typeof raw === 'string' ? raw.split(',') : []
    return arr.map(normalizeBase).filter(Boolean)
  } catch (e) {
    return []
  }
}

/**
 * 拼出要探测的地址表（纯函数，便于离线测试）。
 *
 * 优先级：显式覆盖 > 存储追加的候选 > 源码候选表 > 本机回环。
 * 去重保序 —— 排前面的代表用户意图更强，命中它就等于尊重用户的选择。
 */
function buildCandidateList(override, extra, seeds, loopback) {
  const out = []
  const push = (v) => {
    const b = normalizeBase(v)
    if (b && out.indexOf(b) < 0) out.push(b)
  }
  const groups = [override].concat(extra || [], seeds || [], [loopback])
  groups.forEach(push)
  return out
}

/**
 * 探一个地址，并确认它**就是相册后端**。
 *
 * 判据 = HTTP 2xx **且** 响应体是对象 **且** `data.ok === true`
 * （后端 /healthz 实测返回 `{"ok":true,"db":"pglite","storage":"local",...}`）。
 *
 * 为什么不能只看「有人应答」：端口被别的服务占着时，它可能对一切路径回 404，
 * 也可能回 200 但内容是一张 HTML 页面。只凭状态码会把这类服务当成后端选中，
 * 业务请求随后拿到一串看不懂的 404 —— 比「没找到后端」更难查，等于把这次的
 * 修复意义打对折。宁可多一次 body 校验，也不要把诊断价值让出去。
 *
 * `reachable` 保留但**不参与选址**：它只用来区分「后端有响应但健康检查没过」
 * 和「压根没人应答」这两种错误，对应的下一步动作完全不同。
 */
function probe(base) {
  return new Promise((resolve) => {
    wx.request({
      url: base + '/healthz',
      method: 'GET',
      timeout: PROBE_MS,
      success: (res) => {
        const code = res && typeof res.statusCode === 'number' ? res.statusCode : 0
        const body = res && res.data
        /* 假服务回 HTML 时 data 是字符串；回 JSON 数组时也不是我们约定的形状 */
        const isObject = !!body && typeof body === 'object' && !Array.isArray(body)
        resolve({
          base,
          code,
          reachable: code > 0,
          healthy: code >= 200 && code < 300 && isObject && body.ok === true
        })
      },
      fail: () => resolve({ base, code: 0, reachable: false, healthy: false })
    })
  })
}

/** 并发探测整张表。probeFn 可注入，测试用 */
function probeAll(list, probeFn) {
  const fn = typeof probeFn === 'function' ? probeFn : probe
  return Promise.all((list || []).map(fn))
}

/**
 * 带整轮硬上限的 probeAll。
 * probeFn 永不给结果时，到点返回「全部没应答」，让 resolveApiBase 清掉 s_probing
 * 并抛出可重试错误，而不是让后续请求永久排队。
 */
function probeAllWithDeadline(list, probeFn, totalMs = PROBE_TOTAL_MS) {
  const rows = list || []
  return new Promise((resolve) => {
    let settled = false
    let timer = null
    const finish = (results) => {
      if (settled) return
      settled = true
      if (timer) clearTimeout(timer)
      resolve(results)
    }
    timer = setTimeout(() => {
      finish(rows.map((base) => ({ base, code: 0, reachable: false, healthy: false })))
    }, Math.max(1, totalMs))
    probeAll(rows, probeFn).then(finish, () => {
      finish(rows.map((base) => ({ base, code: 0, reachable: false, healthy: false })))
    })
  })
}

/**
 * 从探测结果里挑一个可用地址（纯函数）。没有 healthy 的返回 ''。
 *
 * **只认 healthy**：非 healthy 的地址一律不当候选。理由是「有响应」远不等于
 * 「是相册后端」—— 端口被别的服务占着时，把请求全打过去只会得到一串 404，
 * 比明说「没找到后端」更难定位。多个 healthy 按候选顺序取第一个（覆盖键在前，
 * 等于尊重用户的显式指定）。
 */
function pickResolvedBase(results) {
  const rows = (results || []).filter((r) => r && r.base)
  const healthy = rows.filter((r) => r.healthy)[0]
  return healthy ? healthy.base : ''
}

/**
 * 压根没人应答时的错误。
 *
 * 以前这种情况是返回 127.0.0.1 让请求自己失败，用户只看到「网络中断」——
 * 「后端没启动」「Mac 的 IP 变了」「手机不在同一个 Wi-Fi」三种原因被压成一句，
 * 排查只能靠猜。现在带上试过的地址清单，由页面给出可执行的下一步。
 */
function makeUnreachableError(tried) {
  const list = (tried || []).slice()
  const err = new Error('后端未响应，已尝试 ' + list.length + ' 个地址：' + list.join('、'))
  err.code = 'BACKEND_UNREACHABLE'
  err.statusCode = 0
  err.tried = list
  return err
}

/**
 * 有人在应答、但健康检查没过时的错误。
 *
 * 与 BACKEND_UNREACHABLE 分开是刻意的：前者该去「启动后端」，后者该去「看后端
 * 日志 / 查数据库」或者「查这个端口是不是被别的应用占了」—— 一个说自己没起，
 * 一个说自己起坏了，混成一句就是把用户往错误方向送。
 *
 * `alien` 是其中回 4xx 的地址（端口被别的应用占用最典型的形态）。它只是**附加线索**，
 * 主文案保持稳定，避免不同分支两句话把同一件事说成两件。
 */
function makeUnhealthyError(tried, reached, alien) {
  const list = (tried || []).slice()
  const reachedList = (reached || []).slice()
  const alienList = (alien || []).slice()
  const err = new Error(
    '后端有响应但健康检查未通过：' +
      (reachedList.length ? reachedList.join('、') : list.join('、')) +
      (alienList.length ? '（' + alienList.join('、') + ' 疑似被其它服务占用）' : '')
  )
  err.code = 'BACKEND_UNHEALTHY'
  err.statusCode = 0
  err.tried = list
  /** 有 HTTP 响应但不 healthy 的地址：页面据此提示查后端日志/端口占用 */
  err.reached = reachedList
  /** 其中回 4xx 的：更像是端口被别的应用占了，而不是后端自己坏 */
  err.alien = alienList
  return err
}

/**
 * 作废本次冷启动选定的地址。
 * 网络层连不上时调用：后端换端口重启、Mac 换了 IP 之后，下拉重试才能重新探测，
 * 否则整个进程生命周期都钉在第一条死地址上。
 */
function resetResolvedBase() {
  s_resolved = ''
}

/**
 * 取一个**真的连得上**的接口根地址。网络层一律用这个，不要用 getApiBase()。
 *
 * 优先级：正式版固定 prod > 覆盖键 / 候选表 / 回环 的探测命中。
 * 命中结果在本次冷启动内缓存；**全部失败时不缓存、也不返回假地址**，直接 reject：
 * 一个死地址被缓存到进程结束，用户下拉重试永远打在同一处，只能杀进程重进。
 */
function resolveApiBase() {
  /* 正式版没有「基址」这个概念：callContainer 只需要 path，平台自己选 host。
   * 返回空串而不是 URL，避免有人拿它去拼 wx.request（那样又要备案域名）。 */
  if (ENV === 'prod') return Promise.resolve('')

  if (s_resolved) return Promise.resolve(s_resolved)
  if (s_probing) return s_probing

  /* 覆盖键先规整再参与比较：`http://x:8000/healthz` 与 `http://x:8000` 是同一个地址，
   * 不规整就会在它明明可用时打出「覆盖地址不可达，改用…」的假告警 —— 一句假话
   * 足以把排查引到错方向，比不报还糟。 */
  const override = normalizeBase(readOverride())
  const list = buildCandidateList(override, readExtraCandidates(), DEV_LAN_CANDIDATES, API_BASE.dev)

  s_probing = probeAllWithDeadline(list).then(
    (results) => {
      s_probing = null
      const hit = pickResolvedBase(results)
      if (!hit) {
        /* 有人应答但都不 healthy → BACKEND_UNHEALTHY；全都没应答 → BACKEND_UNREACHABLE。
         * 两者的排查方向不同，不能合成一个「没找到后端」。 */
        const reached = results.filter((r) => r && r.reachable).map((r) => r.base)
        const alien = results.filter((r) => r && r.code >= 400 && r.code < 500).map((r) => r.base)
        throw reached.length ? makeUnhealthyError(list, reached, alien) : makeUnreachableError(list)
      }
      /* 覆盖地址不可达但别的地址通了：说明覆盖键是旧的。改用命中的那个，
       * 只 warn 不拦 —— 用户要的是页面能用，不是被自己的旧配置钉死。 */
      if (override && hit !== override) {
        console.warn('[album] 覆盖地址 ' + override + ' 不可达，改用 ' + hit)
      }
      s_resolved = hit
      console.log('[album] api base =', hit)
      return hit
    },
    (err) => {
      // probeAll 理论上不会 reject；真 reject 也要清掉 in-flight 标记，否则永久卡住
      s_probing = null
      throw err
    }
  )
  return s_probing
}

/**
 * 取**已经**解析到的接口基址（同步）。还没解析到（首次请求尚未发出、探测全灭、
 * 或正式版走固定域名）时返回 ''。
 *
 * 存在的理由：媒体 URL 归一化（utils/media-url.js）发生在**渲染赋值**这一同步时机，
 * 那里没法 await 一次探测 —— 也不该为了一张图的渲染去打一轮 /healthz。
 * 传图/列表页在渲染前必然已经发过请求，`s_resolved` 那时已经就绪。
 *
 * 不给正式版兜 `API_BASE.prod`：线上 PUBLIC_BASE 与请求域名本就应当一致，
 * 硬塞反而会把将来可能出现的 CDN / 独立图片域名改坏。
 */
function getResolvedApiBase() {
  return s_resolved
}

/** 接口路径（与 docs/电子相册开发文档.md §4.2 一一对应） */
const API = {
  login: '/v1/auth/wechat/login',
  refresh: '/v1/auth/refresh',
  householdMe: '/v1/households/me',
  /** 多家庭：我的家列表（切换页）；注意与 householdMe 是两条不同契约 */
  householdsMine: '/v1/households/mine',
  /** body 字段名必须是 target_household_id（全局 NoHouseholdIdGuard 拦 household_id） */
  householdSwitch: '/v1/households/switch',
  /** 邀请码加入；code 是 6 位数字，放在 path 上，body 里不带任何归属字段 */
  inviteAccept: (code) => `/v1/households/invites/${encodeURIComponent(String(code || ''))}/accept`,
  assets: '/v1/assets',
  /** A03 六个固定规则视图；设备端只消费有序 asset_id，规则只在云端 */
  albumTemplates: '/v1/albums/templates',
  albumItems: (templateId) => `/v1/albums/${templateId}/items`,
  /** A02 收藏状态唯一写入口 */
  assetFavorite: (id) => `/v1/assets/${id}/favorite`,
  /** A06 感知哈希候选组：只读候选，确认删除仍走 assetDelete */
  duplicateCandidates: '/v1/assets/duplicate-candidates',
  /**
   * 软删一张照片。服务端同时作废所有指向它的未执行展示命令 ——
   * 否则相框上线后会先拉到那条命令、取图 404，白跑一趟还把屏刷成错误态。
   */
  assetDelete: (id) => `/v1/assets/${id}`,
  uploadTickets: '/v1/uploads/tickets',
  assetConfirm: (id) => `/v1/assets/${id}/confirm`,
  /** V1.6：EXIF GPS → 城市/区县粗地名；坐标只进本次请求，不落库 */
  geoReverse: '/v1/geo/reverse',
  /** V1.6：关闭地点索引时清空本户粗地名 */
  geoPlaces: '/v1/geo/places',
  dialogQuery: '/v1/dialog/query',
  /**
   * 下发「当前展示哪张」（小程序 → 云）。202 受理，命令落 pending_command，
   * 再由 MQTT 通知设备拉 /v1/devices/pending —— 两个端点一个写一个读，不要混用。
   */
  deviceDisplay: (deviceId) => `/v1/devices/${deviceId}/display`,
  /** 家庭会话发起，生成一次性 6 位码（TTL 600s）供相框输入（小程序出码 / 相框输码） */
  deviceClaimCode: '/v1/devices/claim-code',
  /**
   * 扫码绑定：小程序凭 BLE 读到的 sn + nonce 直接定归属，不依赖设备联网 claim。
   * 与 claim-code 的本质区别：归属不再排在 Wi-Fi 之后，Wi-Fi 失败也能稍后补。
   */
  deviceBindByQr: '/v1/devices/bind-by-qr',
  /**
   * 解除绑定。服务端置 unbound_at 并清 secret_hash；
   * 相框下次拉 pending 得到 404，据此清掉本地准入窗口与缓存归属（设备侧自清理）。
   */
  deviceUnbind: (deviceId) => `/v1/devices/${deviceId}/unbind`,
  /**
   * 给相框改名（PUT，不是 PATCH —— 微信 wx.request 没有 PATCH）。
   *
   * 名字默认值「相框」来自设备 claim 上报，而固件从不传 name，所以每台都叫「相框」。
   * 一户只有一台时无所谓；两台以上时多台选择器里就是两行同名项，用户选不准。
   */
  deviceRename: (deviceId) => `/v1/devices/${deviceId}`,
  /** 设备侧拉取/ack（Device token 鉴权），小程序不调用，仅留作契约索引 */
  devicePending: '/v1/devices/pending',
  deviceAck: (commandId) => `/v1/devices/pending/${commandId}/ack`
}

/** 业务错误码 → 中文文案（开发文档 §6.2 一一对应，禁止合并） */
const UPLOAD_ERROR_TEXT = {
  HEIC_DECODE_FAIL: '这张 HEIC 格式无法转换',
  EXIF_INVALID: '照片信息损坏，无法读取',
  TOO_LARGE: '照片超过 30MB',
  UPLOAD_TIMEOUT: '上传超时',
  NETWORK: '网络中断',
  /*
   * 第 6 类：服务端故障（5xx / 票面异常 / 缺 ETag）。
   * 契约里的 5 类都是「用户可理解、可自行处理」的原因，服务端故障不属于其中任何一类。
   * 把它伪装成「网络中断」会让用户反复切网重试，所以单列，但同样可重试。
   * ⚠️ 设计稿 upload-v1.0.md §5 需补录此状态文案。
   */
  SERVER: '服务暂时不可用，请稍后再试',
  /*
   * 第 7 类：本地文件已失效（纯前端态，不来自服务端契约，也绝不上报）。
   * 触发场景：上次没传完，重进页面时系统已回收小程序临时文件 —— 三层派生图没了，
   * 既没法续传也没法重传，只能请用户重新选图。
   * 不给它一个明确文案，用户只会看到一张照片凭空消失。
   */
  SOURCE_LOST: '原图已失效，请重新选择',
  /*
   * 第 8 类：本地转码基础设施失败（canvas 解码 / 导出 / 节点缺失 / 未知异常）。
   * 与 EXIF_INVALID 严格区分：后者是「元数据损坏、不可重试」，前者是「这张照片
   * 本身没问题，只是本机处理失败，可以重试」。此前 upload.js 把所有无码异常都
   * 兜成 EXIF_INVALID，导致完好的照片被标成「照片信息损坏」且只能移除。
   * 同 SOURCE_LOST 一样是纯前端态，不上报服务端契约。
   */
  DECODE_FAIL: '照片处理失败，请重新选择',
  /* 切换家庭后，旧家庭的在途照片一律放弃：字节已在内存里，重试会把它们送进新家 */
  HOUSEHOLD_SWITCHED: '已切换家庭，这张照片需要重新选择',
  /*
   * 多户但还没选当前家时，网络层会拦下业务请求（request.js 的 NEED_SELECTION）。
   * 上传页拿到的就是这个码：要明确告诉用户「去选家」，而不是兜成「服务暂时不可用」。
   */
  NEED_SELECTION: '请先选择当前家庭',
  /*
   * 第 9 类：V1.8 T09 · GPS 残留闸门（纯前端态，绝不上报服务端契约）。
   * 触发场景：canvas 重编码 + stripApp1 之后，L0 复核仍能解析出 GPS IFD ——
   * 正常路径不可能发生，一旦发生说明**原图字节被误用**（剥离失效或读了未剥离的路径）。
   * 这是唯一一张「宁可不传」的照片：坐标一旦离开设备就收不回来。
   * 文案必须说清「已跳过」——用户看到的是这张没传，而不是整个批次失败。
   */
  PRIVACY_STRIP_FAILED: '这张照片的定位信息没能清除，已跳过'
}

/**
 * 转码层 EXIF_INVALID 的细分原因（**前端自有字段，不进服务端契约**）。
 *
 * 为什么必须有：EXIF_INVALID 的 6 个抛点（外加 passCompose 的空图保护）在界面上
 * 原本共用一句「照片信息损坏，无法读取」。真机一旦失败，用户和开发者都无法从
 * 列表看出究竟是读尺寸失败、解码失败还是 L0 导出为空 —— 上一轮正是因此无法
 * 一次定位。err.stage 随错误对象一起抛到 upload.js，由它换成下面的人话文案。
 *
 * 契约码仍是 EXIF_INVALID，服务端看到的错误码一个都没变；stage 只用于前端诊断。
 */
const EXIF_STAGE = Object.freeze({
  NO_PATH: 'NO_PATH',
  NO_CANVAS: 'NO_CANVAS',
  INFO_FAIL: 'INFO_FAIL',
  ZERO_SIZE: 'ZERO_SIZE',
  DECODE_FAIL: 'DECODE_FAIL',
  L0_EMPTY: 'L0_EMPTY',
  LAYER_EMPTY: 'LAYER_EMPTY'
})

/** 每个 stage 对应一句列表可见的短文案；用户不用开 Console 就能告诉我们卡在哪一步 */
const EXIF_STAGE_TEXT = Object.freeze({
  NO_PATH: '照片信息损坏·未找到文件',
  NO_CANVAS: '照片信息损坏·处理组件未就绪',
  INFO_FAIL: '照片信息损坏·读取尺寸失败',
  ZERO_SIZE: '照片信息损坏·尺寸为空',
  DECODE_FAIL: '照片信息损坏·解码失败',
  L0_EMPTY: '照片信息损坏·生成图片失败',
  LAYER_EMPTY: '照片信息损坏·缩略图生成失败'
})

/** 取细分文案。未知 stage / 非 EXIF_INVALID 返回空串，由调用方退回主文案 */
function exifStageText(stage) {
  return EXIF_STAGE_TEXT[stage] || ''
}

/** 不可重试的错误码：界面给「移除」而非「重试」 */
const UPLOAD_ERROR_RETRYABLE = {
  HEIC_DECODE_FAIL: false,
  EXIF_INVALID: false,
  TOO_LARGE: false,
  UPLOAD_TIMEOUT: true,
  NETWORK: true,
  SERVER: true,
  // 本地文件已经没了，重试只会再失败一次
  SOURCE_LOST: false,
  // 本机转码失败是可恢复的：不重试会把完好照片当成坏图丢掉
  DECODE_FAIL: true,
  /*
   * V1.8 T09：GPS 残留**不可重试**。
   * 重试等于再走一遍同一条转码链路，产物还是同一份字节；而给「重试」按钮反而
   * 会诱导用户反复点，让闸门看起来像偶发故障。正确出路是移除后重新选图。
   */
  PRIVACY_STRIP_FAILED: false,
  /* 换了家就没有旧家的图层字节契约，重试只会把上一家的照片写进这一家 */
  HOUSEHOLD_SWITCHED: false,
  /* 没选当前家时重试必然是同一个 NEED_SELECTION：先让用户去选户页 */
  NEED_SELECTION: false
}

/** 单张原始图上限 30MB，三层派生图合计上限 2MB（开发文档 §6.2） */
const LIMITS = {
  ORIGIN_MAX_BYTES: 30 * 1024 * 1024,
  DERIVED_MAX_BYTES: 2 * 1024 * 1024,
  CONCURRENT_UPLOAD: 3
}

/**
 * 三层派生图规格（开发文档 §6.2 + 技术方案 §149）
 *
 * L0：索引源。保原始比例，长边不超过 1024 且**不放大**（插值不增加信息，只增体积，
 *     还会让 content_sha256 依赖插值实现）。
 * L1：相框展示图。必须精确 800×480，设备端零二次缩放；默认完整适配留边，
 *     用户显式选填满或手动裁切时才按 5:3 裁切。
 * L2：结果列表缩略图。比例同 L1，0.4 倍。
 *
 * 三档统一压成 JPEG，重编码本身就是剥离 GPS / 设备标识 / 拍摄参数的唯一可靠手段。
 */
const LAYERS = {
  L0: { maxLongSide: 1024 },
  L1: { width: 800, height: 480 },
  L2: { width: 320, height: 192 }
}

/** JPEG 质量阶梯：三层合计超过 2MB 时逐级下调重编 */
const JPEG_QUALITY_LADDER = [0.82, 0.72, 0.62, 0.5]

/**
 * 相框 BLE 绑定页时序常量（album-ble）。
 *
 * 相框的 BLE 只在「需要配对的那一轮启动」里存在。app_main.c:187：
 *     need_ble = (net_init 返回 INVALID_STATE) || !net_is_paired()
 * 已绑定的机器上电直接跳过 ble_init（stage_skip name=ble reason=configured），
 * 35KB 整块还给麦克风 —— 所以**已绑定的相框根本不广播，扫不到是正常的**。
 * 配对成功后 on_pair_bound 起 pair_reboot 任务，PAIR_REBOOT_DELAY_MS=2000 后
 * esp_restart()，重启时 net_is_paired() 已为真，这次重启就是 BLE 的终点。
 * 注意别和组件内部行为混淆：app_ble.c 的 on_sync 确实无条件 advertise、断链后
 * 也会重播，但那是「已经被调起来之后」的行为，管不了「要不要起来」。
 * 排查「搜不到相框」的第一步就该确认：这台机器此前是否已经配对成功过。
 * 这组值只给绑定页编排用；UUID / MTU / STAGE / CODE 在 utils/ble-protocol.js 的 ALBUM_* 段。
 */
const ALBUM_BLE = {
  /** 扫不到设备多久后给可执行的提示：iOS 首次开适配器要 1~2s，太早提示等于误报 */
  SCAN_HINT_MS: 8000,
  /** 读 INFO / 等 STATUS 的窗口，与 album/utils/ble.js 的 INFO_WAIT_MS 同值 */
  STATUS_WAIT_MS: 3000,
  /** createBLEConnection 的 timeout，与 album/utils/ble.js 的 CONNECT_TIMEOUT_MS 同值 */
  CONNECT_TIMEOUT_MS: 12000,
  /** 固件在 EV_PAIR_BOUND 后 2s 重启回收 NimBLE（PAIR_REBOOT_DELAY_MS）；页面不据此开重连定时器 */
  REBOOT_GRACE_MS: 2000
}

module.exports = {
  ENV,
  CLOUD_ENV,
  CLOUD_SERVICE,
  detectEnv,
  readOverride,
  readExtraCandidates,
  DEV_FIXED_LOGIN_CODE,
  ALBUM_BLE,
  API_BASE,
  getApiBase,
  resolveApiBase,
  /** 同步读「已解析」的基址（媒体 URL 归一化用），详见函数注释 */
  getResolvedApiBase,
  resetResolvedBase,
  /* 纯函数 / 可注入版本，供离线单测使用（见 test/api-base.test.js） */
  buildCandidateList,
  pickResolvedBase,
  probeAll,
  probeAllWithDeadline,
  makeUnreachableError,
  makeUnhealthyError,
  normalizeBase,
  DEV_LAN_CANDIDATES,
  API_BASE_OVERRIDE_KEY,
  API_BASE_CANDIDATES_KEY,
  API,
  UPLOAD_ERROR_TEXT,
  UPLOAD_ERROR_RETRYABLE,
  EXIF_STAGE,
  EXIF_STAGE_TEXT,
  exifStageText,
  LIMITS,
  LAYERS,
  JPEG_QUALITY_LADDER
}
