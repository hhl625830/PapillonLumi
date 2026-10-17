// 首页月相方法模块。方法体内的 this 指向 Page 实例。
//
// 定位策略：**月相卡自己不申请定位**。
//   月相（相 / 照射范围 / 下次朔望 / 距离）本来就不需要坐标，加载即有值；
//   只有月出月落需要经纬度 —— 由 page-sun 那条模糊定位链路（applySunGeo）
//   拿到坐标后守卫式回调进来联动补齐。这样：
//     · 不新增任何 scope 声明（提审面零增长）
//     · 不重复发起第二次 wx.getFuzzyLocation
//     · 未授权定位时卡片照样完整，只有月出月落两行是 '--:--'

const {
  buildMoonViewState,
  createDefaultMoonState
} = require('../utils/moon-times')

// setData 节流签名：月相一分钟内的变化通常不可见（变了也不影响展示），
// 只在文字真的变了才推给渲染层 —— 与本项目其它模块的 setData 签名节流同套路。
function moonSignature(view) {
  return [
    view.phaseNameText,
    view.illuminationText,
    view.ageText,
    view.nextMoonriseText,
    view.nextMoonsetText,
    view.nextFullMoonText,
    view.nextFullMoonDaysText
  ].join('|')
}

module.exports = {
  recomputeMoonView() {
    const state = this._moonState || createDefaultMoonState()
    const lat = Number(state.lat)
    const lng = Number(state.lng)
    const hasGeo = Number.isFinite(lat) && Number.isFinite(lng)
    const next = buildMoonViewState(new Date(), hasGeo ? lat : undefined, hasGeo ? lng : undefined)
    this._moonView = next
    return next
  },

  // 坐标到位（含日出卡降级出来的默认城市坐标）→ 月出月落立刻补齐。
  // 由 page-sun.applySunGeo 守卫式回调（typeof 检查），页面没有挂月相模块时静默跳过。
  applyMoonGeo(lat, lng) {
    if (!this._moonState) {
      return
    }
    this._moonState.lat = String(lat)
    this._moonState.lng = String(lng)
    this.tickMoon(true)
  },

  // force=true 时不看节流签名，无条件推一次（坐标刚变化时内容必变，直接推避免漏一帧）
  tickMoon(force) {
    if (!this._moonState) {
      return
    }
    const next = this.recomputeMoonView()
    const sig = moonSignature(next)
    if (!force && this._moonSig === sig) {
      return
    }
    this._moonSig = sig
    this.setData({ moon: next })
  }
}
