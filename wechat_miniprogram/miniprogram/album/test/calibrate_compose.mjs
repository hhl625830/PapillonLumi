/**
 * calibrate_compose.mjs — A01 构图主体质量核验工具（G07 收口，不虚构数值）
 *
 * 职责：把 QA 在真实照片评测集上逐张人工核验的结果，转成一份可复核报告 +
 * compose.config.js 写回片段。**工具绝不替填「主体完整」判断，也不编造权重**：
 * 构图是启发式，没有 phash 那种机械最优解，工具只做三件事——
 *   1) 校验评测集覆盖：7 类样本（横图/竖图/多人合照/边缘主体/宠物/低光/EXIF旋转）齐全；
 *   2) 汇总逐张核验结论（contain 回退数 / fill 成功数 / 主体被裁数）；
 *   3) 校验写回点键名与 compose.js 消费端一致，并输出写回骨架（值为占位，由 QA 填）。
 *
 * 子命令：
 *   check  <eval.json>   校验评测集 + 出报告 + 写回片段
 *   --self-test          合成样例验证工具逻辑（非标定结论）
 *
 * 运行：node album/test/calibrate_compose.mjs check album/test/fixtures/compose-eval.example.json
 */
import fs from 'node:fs'
import path from 'node:path'

const HERE = path.resolve(import.meta.dirname)
const ROOT = path.resolve(HERE, '..')
const CONFIG_FILE = path.join(ROOT, 'utils', 'compose.config.js')
const COMPOSE_FILE = path.join(ROOT, 'utils', 'compose.js')
const REQUIRED_CATEGORIES = ['landscape', 'portrait', 'group', 'edge_subject', 'pet', 'low_light', 'exif_rotated']
const DATE_RE = /^\d{4}-\d{2}-\d{2}$/

function loadEval(file) {
  const abs = path.resolve(file)
  if (!fs.existsSync(abs)) throw new Error(`评测集文件不存在：${abs}`)
  let doc
  try { doc = JSON.parse(fs.readFileSync(abs, 'utf8')) } catch (e) { throw new Error(`不是合法 JSON：${e.message}`) }
  if (!doc || typeof doc !== 'object') throw new Error('顶层必须是对象')
  if (typeof doc.eval_set !== 'string' || !doc.eval_set.trim()) throw new Error('缺 eval_set')
  if (!DATE_RE.test(String(doc.calibrated_at || ''))) throw new Error('calibrated_at 格式 YYYY-MM-DD')
  if (!Array.isArray(doc.samples) || !doc.samples.length) throw new Error('samples 必须是非空数组')
  const problems = []
  const samples = doc.samples.map((s, i) => {
    if (!REQUIRED_CATEGORIES.includes(s && s.category)) problems.push(`样本#${i}: category 必须是 ${REQUIRED_CATEGORIES.join('/')}`)
    // verdict 三选一：fill_ok（主体完整）/ contain_fallback（正确回退）/ subject_cut（主体被裁=构图失败）
    if (!['fill_ok', 'contain_fallback', 'subject_cut'].includes(s && s.verdict)) {
      problems.push(`样本#${i}: verdict 必须是 fill_ok|contain_fallback|subject_cut`)
    }
    return { id: (s && s.id) || `#${i}`, category: s && s.category, verdict: s && s.verdict }
  })
  if (problems.length) throw new Error(`评测集不合法（${problems.length} 项）：\n  ${problems.slice(0, 12).join('\n  ')}`)
  return { eval_set: doc.eval_set.trim(), calibrated_at: doc.calibrated_at, samples }
}

/** 校验写回点键名与 compose.js 消费的 WEIGHTS 维度一致（静态文本核对，不 require） */
export function checkWeightKeys() {
  const cfgSrc = fs.readFileSync(CONFIG_FILE, 'utf8')
  const compSrc = fs.readFileSync(COMPOSE_FILE, 'utf8')
  const cfgBlock = cfgSrc.match(/const SUBJECT_WEIGHTS\s*=\s*Object\.freeze\(\{([^}]*)\}\)/)
  if (!cfgBlock) return { ok: false, cfgKeys: [], expected: [], msg: '找不到 SUBJECT_WEIGHTS 定义' }
  const cfgKeys = [...cfgBlock[1].matchAll(/(\w+)\s*:/g)].map((m) => m[1]).sort()
  // compose.js 默认 WEIGHTS 的三个键就是实际消费维度
  const wBlock = compSrc.match(/const WEIGHTS\s*=\s*\{([\s\S]*?)\}\s*\n\s*const/)
  const expected = wBlock
    ? [...wBlock[1].matchAll(/^\s*(\w+)\s*:/gm)].map((m) => m[1]).sort()
    : ['edge', 'contrast', 'center'].sort()
  const ok = cfgKeys.length === expected.length && cfgKeys.every((k, i) => k === expected[i])
  return { ok, cfgKeys, expected, msg: ok ? '写回点键名与消费端一致' : `写回点 ${cfgKeys.join('/')} 与消费端 ${expected.join('/')} 不一致，标定写回将无效` }
}

function buildReport(evalDoc, keys) {
  const lines = []
  lines.push(`评测集：${evalDoc.eval_set}`)
  lines.push(`核验日期：${evalDoc.calibrated_at}`)
  lines.push(`样本数：${evalDoc.samples.length}`)
  lines.push('')
  lines.push('【写回点键名校验】')
  lines.push(`  compose.config.js SUBJECT_WEIGHTS: ${keys.cfgKeys.join(', ') || '(空)'}`)
  lines.push(`  compose.js 消费维度:             ${keys.expected.join(', ')}`)
  lines.push(`  ${keys.ok ? '✓ ' + keys.msg : '✗ ' + keys.msg}`)
  lines.push('')
  lines.push('【评测集覆盖】7 类样本是否齐全')
  for (const cat of REQUIRED_CATEGORIES) {
    const n = evalDoc.samples.filter((s) => s.category === cat).length
    lines.push(`  ${cat.padEnd(14)} ${n > 0 ? '✓' : '✗'} ${n} 张`)
  }
  lines.push('')
  const cut = evalDoc.samples.filter((s) => s.verdict === 'subject_cut')
  const fallback = evalDoc.samples.filter((s) => s.verdict === 'contain_fallback')
  const ok = evalDoc.samples.filter((s) => s.verdict === 'fill_ok')
  lines.push('【逐张核验汇总】（结论来自人工，工具不替填）')
  lines.push(`  fill_ok 主体完整       ${ok.length} 张`)
  lines.push(`  contain_fallback 正确回退 ${fallback.length} 张`)
  lines.push(`  subject_cut 主体被裁   ${cut.length} 张`)
  if (cut.length) {
    lines.push('  主体被裁样本（需调整权重/门槛后复测）：' + cut.map((s) => s.id).join(', '))
  }
  lines.push('')
  const allCats = REQUIRED_CATEGORIES.every((cat) => evalDoc.samples.some((s) => s.category === cat))
  if (!allCats || !keys.ok) {
    lines.push('【结论】门禁未过：' + (!allCats ? '评测集未覆盖全部 7 类；' : '') + (!keys.ok ? keys.msg : ''))
    lines.push('  拒绝生成标定结论。G07 保持未关闭。')
    return lines.join('\n')
  }
  lines.push('【结论】结构门禁通过（覆盖齐全 + 键名一致）。')
  lines.push('  注意：构图权重是启发式，无机械最优解。数值须由 QA 逐张核验后人工判断填写，')
  lines.push('  工具不编造权重，也不替填主体完整性。subject_cut 为 0 且评测集真实后，才允许标定。')
  lines.push('')
  lines.push('【写回骨架】人工确定数值后，粘贴到 album/utils/compose.config.js：')
  lines.push('  ---- 以下为骨架，值为占位，工具不自动写入 ----')
  lines.push('  const SUBJECT_WEIGHTS = Object.freeze({ edge: <QA填>, contrast: <QA填>, center: <QA填> })')
  lines.push('  const PAD_COLOR = <QA填，如 #000000>')
  lines.push('  const SUBJECT_MIN_CONF = <QA填，0..1>')
  lines.push(`  const CALIBRATION = Object.freeze({ source: '${evalDoc.eval_set}', date: '${evalDoc.calibrated_at}', calibrated: true })`)
  lines.push('  ---- 结束 ----')
  lines.push('')
  lines.push('写回后请复跑：cd album/test && node --test compose.test.js crop.test.js（零回归）。')
  return lines.join('\n')
}

function selfTest() {
  // 键名校验走真实文件：本仓库已对齐为 edge/contrast/center，应通过
  const keys = checkWeightKeys()
  if (!keys.ok) throw new Error(`self-test 失败：写回点键名应已对齐，实际 ${keys.msg}`)
  const fake = {
    eval_set: 't', calibrated_at: '2026-12-04',
    samples: REQUIRED_CATEGORIES.map((category, i) => ({ id: `s${i}`, category, verdict: 'fill_ok' }))
  }
  const lines = buildReport(fake, keys)
  if (!lines.includes('结构门禁通过')) throw new Error('self-test 失败：齐全评测集应过结构门禁')
  const missing = { ...fake, samples: fake.samples.slice(1) }
  if (!buildReport(missing, keys).includes('门禁未过')) throw new Error('self-test 失败：缺类评测集应被拒绝')
  console.log('self-test PASS：写回点键名一致 / 覆盖齐全通过 / 缺类拒绝（合成样例，非标定结论）')
}

function main() {
  const [cmd, a] = process.argv.slice(2)
  if (cmd === '--self-test' || cmd === 'selftest') return selfTest()
  if (cmd === 'check') {
    if (!a) throw new Error('用法：calibrate_compose.mjs check <eval.json>')
    const doc = loadEval(a)
    console.log(buildReport(doc, checkWeightKeys()))
    return
  }
  console.error('用法：node album/test/calibrate_compose.mjs check <eval.json> | --self-test')
  process.exit(2)
}

try {
  main()
} catch (e) {
  console.error(`核验失败：${e.message}`)
  process.exit(1)
}
