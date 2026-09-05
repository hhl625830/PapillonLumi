// PAPILLON BLE 灯效控制小程序
App({
  onLaunch() {
    // 版本更新提示：审核迭代后保证用户尽快用上新版本
    if (!wx.getUpdateManager) {
      return
    }
    const updateManager = wx.getUpdateManager()
    updateManager.onUpdateReady(() => {
      wx.showModal({
        title: '更新提示',
        content: '新版本已经准备好，是否重启应用？',
        success(res) {
          if (res.confirm) {
            updateManager.applyUpdate()
          }
        }
      })
    })
  }
})
