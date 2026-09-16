Page({
  // 返回 02 章节。系统导航栏本身也有返回，这里给一个显式入口。
  goBack() {
    wx.navigateBack({ delta: 1 })
  },

  onShareAppMessage() {
    return {
      title: 'PAPILLON 智能蝴蝶灯 · 会呼吸的手工标本',
      path: '/pages/purchase/purchase'
    }
  }
})
