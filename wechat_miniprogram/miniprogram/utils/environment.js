// 本文件由 tools/split-index.js 从 pages/index/index.js 自动拆出，请勿手改内容。
// 需要调整请先改 index.js 后重跑脚本，或直接编辑本文件并从 index.js 摘掉对应片段。

const {
  clampNumber
} = require('./numeric')

// 温湿度档位边界（唯一来源，V2.0_design_tokens.md §2.6）：图标切图 + tier 标签 + 告警点共用
// 温度 4 档：<=16 Cold · 16–26 Comfort · 26–30 Warm · >=30 Hot
// 湿度 3 档：<40 Dry · 40–65 Comfort · >65 Humid
const TEMPERATURE_COLD_C = 16

const TEMPERATURE_WARM_C = 26

const TEMPERATURE_WARNING_C = 30

const HUMIDITY_DRY_PERCENT = 40

const HUMIDITY_WARNING_PERCENT = 65

function formatLed(value) {
  if (value === 0xff) {
    return '-'
  }
  return `No.${value + 1}`
}

function formatSigned(value) {
  if (!Number.isFinite(value)) {
    return '--'
  }
  return `${value >= 0 ? '+' : ''}${value.toFixed(2)}`
}

function parseDecimal(value) {
  const text = String(value || '').trim()
  if (!text) {
    return null
  }

  const number = Number(text)
  return Number.isFinite(number) ? number : null
}

function clampOffset(offset) {
  const scaled = Math.round(offset * 100)
  return Math.max(-32768, Math.min(32767, scaled))
}

function toSignedOffsetBytes(offsetX100) {
  return [offsetX100 & 0xff, (offsetX100 >> 8) & 0xff]
}

function offsetTextFromX100(valueX100, unit) {
  return `${formatSigned(valueX100 / 100)} ${unit}`
}

function temperatureStateText(value, ready) {
  if (!ready || !Number.isFinite(value)) {
    return '等待'
  }
  if (value <= TEMPERATURE_COLD_C) {
    return '偏冷'
  }
  if (value >= TEMPERATURE_WARNING_C) {
    return '高温'
  }
  if (value > TEMPERATURE_WARM_C) {
    return '偏暖'
  }
  return '舒适'
}

function temperatureStateTone(value, ready) {
  if (!ready || !Number.isFinite(value)) {
    return 'waiting'
  }
  if (value <= TEMPERATURE_COLD_C) {
    return 'cold'
  }
  if (value >= TEMPERATURE_WARNING_C) {
    return 'hot'
  }
  if (value > TEMPERATURE_WARM_C) {
    return 'warm'
  }
  return 'comfort'
}

function humidityStateText(value, ready) {
  if (!ready || !Number.isFinite(value)) {
    return '等待'
  }
  if (value < HUMIDITY_DRY_PERCENT) {
    return '偏干'
  }
  if (value > HUMIDITY_WARNING_PERCENT) {
    return '高湿'
  }
  return '舒适'
}

function humidityStateTone(value, ready) {
  if (!ready || !Number.isFinite(value)) {
    return 'waiting'
  }
  if (value < HUMIDITY_DRY_PERCENT) {
    return 'dry'
  }
  if (value > HUMIDITY_WARNING_PERCENT) {
    return 'humid'
  }
  return 'comfort'
}

// tier 拉丁标签：由 tone 派生（单一档位源，不另开阈值表）。
// 未读数用 em dash，图鉴里表示「本格无记录」，不新造词、不撒谎。
// ⚠️ 2026-09-15（用户定）：值是**首字母大写**（Cold/Comfort/Warm/Hot/Dry/Humid），
//    与 02 的 Specimen No.、07 的 Sunset/Sunrise 同一套「图版标注」语汇 ——
//    全大写读起来像技术标志，首字母大写才像图鉴上的普通名词。
//    这里只改**显示文本**；逻辑侧一律认 `tone`（小写 cold/comfort/…），
//    所以改大小写不影响任何判断。同时 `.env-readout-tier-text` 的
//    `text-transform: uppercase` 必须删掉，否则样式会把文字又顶成全大写。
const READING_TIER_TEXT = {
  cold: 'Cold',
  comfort: 'Comfort',
  warm: 'Warm',
  hot: 'Hot',
  dry: 'Dry',
  humid: 'Humid',
  waiting: '—'
}

function readingTierText(tone) {
  return READING_TIER_TEXT[tone] || READING_TIER_TEXT.waiting
}

// 05 ENVIRONMENT 读数（V2.0_design_tokens.md §2.6 tier + §5.7 Readout，2026-09-13 按冻结稿落地）：
// tone 是唯一档位源 —— 图标切图（assets/icons/{temperature,humidity}-{tone}.svg）、
// tier 拉丁标签、tier 方点、告警线全部从它派生，不再各写一套阈值
// （历史 bug：图标档用 18/26、感受词用 18/30，两套漂移）。
// 变色点 = 档位边界（温度 16/26/30°C，湿度 40/65%），不会出现"图标已变色却没告警"的错位。
// 素材色 = V2 令牌（icon fill 已固化，换皮不用改 JS）：
//   waiting ink-32 #ABA393 · cold ink-48 #898275 · comfort moss #66755A ·
//   warm/dry ochre #C28A3B · hot vermilion #B5394A · humid ink-80 #453F38
// 全部是为 PAPER 底设计的墨/赭/苔色，不引入蓝、不引入青色。

function environmentStateText(temperatureText, humidityText, ready) {
  if (!ready) {
    return '等待温湿度'
  }
  if (temperatureText === '舒适' && humidityText === '舒适') {
    return '环境舒适'
  }
  return `${temperatureText} · ${humidityText}`
}

function gaugeStyle(percent) {
  const value = clampNumber(percent, 0, 100)
  return `width: ${Math.round(value)}%;`
}

function gaugeMarkerStyle(percent) {
  const value = clampNumber(percent, 0, 100)
  return `left: ${Math.round(value)}%;`
}

function temperatureGaugePercent(value, ready) {
  if (!ready || !Number.isFinite(value)) {
    return 0
  }
  return clampNumber(((value - 10) / 30) * 100, 0, 100)
}

function humidityGaugePercent(value, ready) {
  if (!ready || !Number.isFinite(value)) {
    return 0
  }
  return clampNumber(value, 0, 100)
}

function boardLightSummaryText(flags, hasStatus) {
  if (!hasStatus) {
    return '等待状态'
  }

  if (flags.temperatureAlertActive && flags.humidityAlertActive) {
    return '左翼温度 · 右翼湿度'
  }
  if (flags.humidityAlertActive) {
    return '全翼高湿提示'
  }
  if (flags.temperatureAlertActive) {
    return '全翼高温提示'
  }

  return '室内环境正常'
}

function boardLightItemText(active, hasStatus, activeText) {
  if (!hasStatus) {
    return '等待'
  }
  return active ? activeText : '正常'
}

function alertStageText(flags) {
  if (flags.envAlertFastFlash) {
    return '快闪提示'
  }
  if (flags.temperatureAlertActive || flags.humidityAlertActive) {
    return '轻呼吸'
  }
  return '原灯效'
}

module.exports = {
  HUMIDITY_DRY_PERCENT,
  HUMIDITY_WARNING_PERCENT,
  READING_TIER_TEXT,
  TEMPERATURE_COLD_C,
  TEMPERATURE_WARM_C,
  TEMPERATURE_WARNING_C,
  alertStageText,
  boardLightItemText,
  boardLightSummaryText,
  clampOffset,
  environmentStateText,
  formatLed,
  formatSigned,
  gaugeMarkerStyle,
  gaugeStyle,
  humidityGaugePercent,
  humidityStateText,
  humidityStateTone,
  offsetTextFromX100,
  parseDecimal,
  readingTierText,
  temperatureGaugePercent,
  temperatureStateText,
  temperatureStateTone,
  toSignedOffsetBytes
}
