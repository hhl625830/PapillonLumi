// 图版渲染技术验证页（临时）
// 目的：确认三种「把渐变色带裁进蝶形」的候选在开发者工具与真机上是否真的能渲染、能否跟随滚动。
// 结论出来后本页应删除，并把结论回填到 miniprogram/styles/butterfly-lit.wxss 的注释里。
Page({
  data: {
    diag: '等待绘制…'
  },

  onReady() {
    this.drawProbe()
  },

  onCanvasError(event) {
    // canvas 同层渲染失败时会走到这里
    this.setData({
      diag: `canvas 报错（可能是同层渲染失败）：${JSON.stringify((event && event.detail) || {})}`
    })
  },

  drawProbe() {
    wx.createSelectorQuery()
      .in(this)
      .select('#probeCanvas')
      .fields({ node: true, size: true })
      .exec(res => {
        const info = res && res[0]
        if (!info || !info.node) {
          this.setData({ diag: '取不到 canvas 节点（检查 onReady 时机 / id）' })
          return
        }

        const canvas = info.node
        const ctx = canvas.getContext('2d')
        const width = info.width
        const height = info.height
        if (!width || !height) {
          this.setData({ diag: `canvas 尺寸为 0（${width}×${height}）—— 检查 WXSS 是否给了宽高` })
          return
        }

        const dpr = this.pixelRatio()
        canvas.width = Math.round(width * dpr)
        canvas.height = Math.round(height * dpr)
        ctx.scale(dpr, dpr)

        // createImage 是 canvas 节点上的方法；本地包内路径可用
        const image = canvas.createImage()
        image.onload = () => {
          const gradient = ctx.createLinearGradient(0, 0, width, height)
          gradient.addColorStop(0, '#2E3350')
          gradient.addColorStop(0.25, '#3E7A8C')
          gradient.addColorStop(0.5, '#8FA478')
          gradient.addColorStop(0.75, '#F2B15A')
          gradient.addColorStop(1, '#D9586A')

          ctx.clearRect(0, 0, width, height)
          ctx.globalCompositeOperation = 'source-over'
          ctx.fillStyle = gradient
          ctx.fillRect(0, 0, width, height)

          // 只保留蝶形剪影不透明的部分 —— 这就是「把渐变裁进蝶形」
          ctx.globalCompositeOperation = 'destination-in'
          ctx.drawImage(image, 0, 0, width, height)
          ctx.globalCompositeOperation = 'source-over'

          this.getOpenerDiag(width, height, dpr)
        }
        image.onerror = () => {
          this.setData({ diag: '蝴蝶图加载失败：canvas.createImage 读不到包内 PNG' })
        }
        image.src = '/assets/butterfly-white.png'
      })
  },

  getOpenerDiag(width, height, dpr) {
    const sameLayer = wx.canIUse ? wx.canIUse('canvas.type.2d') : true
    this.setData({
      diag: `已绘制 · CSS ${Math.round(width)}×${Math.round(height)} px · dpr ${dpr} · canvas2d 可用 ${sameLayer}`
    })
  },

  pixelRatio() {
    try {
      if (wx.getWindowInfo) {
        return wx.getWindowInfo().pixelRatio || 2
      }
      return wx.getSystemInfoSync().pixelRatio || 2
    } catch (error) {
      return 2
    }
  }
})
