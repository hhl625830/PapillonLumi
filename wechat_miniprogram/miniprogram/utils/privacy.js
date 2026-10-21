// 隐私接口失败文案。
//
// 微信对隐私接口的拦截返回的是英文 errMsg，比如
//   openBluetoothAdapter:fail api scope is not declared in the privacy agreement
// 直接把它甩进日志，用户看不懂，也做不了任何事 —— 因为这条错误的解法在
// 小程序管理后台，不在代码里。这里把它翻译成「谁该做什么」。
//
// 官方错误口径（《小程序隐私协议开发指南》五、常见错误说明）：
//   errno 112 / "api scope is not declared in the privacy agreement"
//     → 后台「设置-服务内容声明-用户隐私保护指引」没声明该信息类型，补声明 5 分钟生效
//   "appid privacy api banned"
//     → 提审时勾了「未采集隐私」或没声明隐私协议，接口权限被平台回收
//   103 / 104
//     → 用户在授权弹窗里拒绝 / 未同意（官方弹窗拒绝后 10 秒内不再弹）

const DECLARATION_HINT = {
  bluetooth: '后台未声明「访问你的蓝牙」',
  location: '后台未声明「收集你的位置信息」'
}

const DECLARATION_STEP = {
  bluetooth: '设置-服务内容声明-用户隐私保护指引 勾选「访问你的蓝牙」',
  location: '设置-服务内容声明-用户隐私保护指引 勾选「收集你的位置信息」'
}

// 返回 'undeclared' | 'banned' | 'denied' | 'gesture' | 'other'
function classifyPrivacyError(raw) {
  const text = String(raw || '')
  if (/privacy api banned/i.test(text)) {
    return 'banned'
  }
  if (/not declared in the privacy agreement|api scope is not declared/i.test(text)) {
    return 'undeclared'
  }
  // requirePrivacyAuthorize 必须在用户手势里调用，异步中转（比如先查
  // getPrivacySetting 再调）会丢手势，微信据此直接 fail。
  if (/can only be invoked by user tap gesture|not in a user tap/i.test(text)) {
    return 'gesture'
  }
  if (/privacy/i.test(text) || /103|104/.test(text)) {
    return 'denied'
  }
  return 'other'
}

// type: 'bluetooth' | 'location'
// 返回给日志区看的一句话：前半句说明「哪一步被拦」，后半句说明「怎么解」。
function privacyErrorText(err, type) {
  const raw = (err && (err.errMsg || err.message)) || String(err || '')
  const kind = classifyPrivacyError(raw)
  if (kind === 'undeclared' || kind === 'banned') {
    const hint = DECLARATION_HINT[type] || '隐私声明缺失'
    const step = DECLARATION_STEP[type] || '小程序管理后台-用户隐私保护指引'
    if (kind === 'banned') {
      return `隐私接口权限被回收（${hint}）：需在${step}，且提审时不能勾「未采集隐私」`
    }
    return `${hint}：请在${step}（约 5 分钟生效）`
  }
  if (kind === 'denied') {
    // 官方弹窗被拒后 10 秒内不再弹，直接报错 —— 用户很容易以为是自己点错了没法再试
    return '未同意隐私协议，该功能暂不可用（若刚误点拒绝，请等 10 秒再试）'
  }
  if (kind === 'gesture') {
    return '隐私授权需在点击时触发，请再点一次按钮'
  }
  // 与隐私无关的错误交给调用方原样展示（蓝牙还有 adapter 未开 / 超时等一堆码）
  return ''
}

module.exports = {
  classifyPrivacyError,
  privacyErrorText
}
