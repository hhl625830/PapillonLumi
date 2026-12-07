// PAPILLON Lumi — 电子蝴蝶 BLE 控制 + 电子相册
//
// 两条产品线共用一个壳：tabBar「蝴蝶」走 BLE 硬件控制（pages/index），
// 「相册」走自建 HTTP 后端（album/pages/*）。app.js 只承担全局职责，业务一律不外溢。

const albumPrivacy = require('./album/utils/privacy')
const { ENV, CLOUD_ENV } = require('./album/utils/constants')

App({
  globalData: {
    /** 相册家庭摘要缓存：相册首页拉到后写入，找照片页复用，避免重复打接口 */
    household: null,
    /** 照片集合变更时间戳：传图/删除后置位，相册首页据此跳过 30s 刷新节流 */
    assetsChangedAt: 0,
    /** 相册接口环境：release → prod，其余 → dev（见 album/utils/constants 的 detectEnv） */
    env: ENV
  },

  onLaunch() {
    /*
     * 相册隐私闸门必须最先注册：chooseMedia 等隐私接口在授权前调用是**直接失败**
     * （不是警告），且自绘的 privacy-sheet 依赖 onNeedPrivacyAuthorization 拿到 resolve。
     *
     * 这里刻意**不做**相册静默登录。相册后端是自建 HTTP 服务，蝴蝶功能完全用不到它；
     * 若在 onLaunch 登录，用户只开蝴蝶也会打一次远程请求，后端不通时白刷一屏报错。
     * 登录交给相册首个请求触发：无 token → 401 → refreshNow() → login()，链路自愈。
     */
    albumPrivacy.init()
    this.initCloud()
    this.checkUpdate()
  },

  /**
   * 云托管只能全局 init 一次。蝴蝶 BLE 页面完全用不到云能力，
   * 老基础库 / 未开通云开发的环境里 wx.cloud 可能不存在，必须静默跳过，
   * 绝不能因为一次云初始化失败把整个 App 白屏。
   */
  initCloud() {
    try {
      if (typeof wx === 'undefined' || !wx || !wx.cloud || typeof wx.cloud.init !== 'function') return
      // 显式带上 env：与 cloud-call.js 的 config.env 指向同一环境，
      // 避免以后新建第二个环境时 init 用默认环境、callContainer 用另一个。
      wx.cloud.init({ env: CLOUD_ENV, traceUser: true })
    } catch (e) {
      console.warn('[app] wx.cloud.init 失败，已跳过云能力', (e && e.errMsg) || e)
    }
  },

  /**
   * 小程序热更新：发现新版本后静默下载，下次冷启动生效。
   * 需基础库版本支持 wx.getUpdateManager，不支持时静默跳过。
   */
  checkUpdate() {
    if (!wx.getUpdateManager) return
    const updateManager = wx.getUpdateManager()
    updateManager.onUpdateReady(() => {
      wx.showModal({
        title: '更新提示',
        content: '新版本已经准备好，是否重启应用？',
        success(res) {
          if (res.confirm) updateManager.applyUpdate()
        }
      })
    })
  }
})
