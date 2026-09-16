#!/usr/bin/env node
/**
 * 原型：把 02 BUTTERFLY 的飞行场景并进 04 COSMOS 的轨道图，让蝶**在九大行星后面**飞。
 *
 * 做法（遵守渲染工作台的两条硬规则）：
 *   · 造型**全部来自真实 wxss** —— 只往 cosmos 章节的 HTML 里注入蝶的四层 DOM，
 *     不手写任何尺寸/颜色；新布局只加一小段明确标注为「原型壳」的覆盖样式。
 *   · 素材 base64 内联（Chrome 无头进程读不到 ~/Documents，相对路径必裂）。
 *
 * 用法：node tools/preview/cosmos_merge_proto.js [outPrefix]
 */
const fs = require('fs')
const path = require('path')
const { spawnSync } = require('child_process')

const ROOT = path.resolve(__dirname, '../..')
const OUT = process.argv[2] || 'preview/options/merge_02_04'
const argOf = (name, dflt) => {
  const a = process.argv.find(s => s.startsWith(`--${name}=`))
  return a ? a.split('=')[1] : dflt
}
const SCALE = parseFloat(argOf('scale', '1'))     // 蝶的尺度：1 = 原大，0.45 ≈ 行星尺度
const FREEZE = parseFloat(argOf('freeze', '4'))   // 冻结相位（秒）
const CHROME = '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome'
const NODE = process.execPath

// 1) 先用工作台生成 04 章节的真实渲染
const base = path.join('/tmp', 'pv_merge_base')
const r = spawnSync(NODE, [path.join(__dirname, 'build.js'), 'cosmos', 'connected', base], { encoding: 'utf8' })
if (r.status !== 0) { process.stderr.write(r.stderr || '生成基础渲染失败\n'); process.exit(1) }

const htmlPath = path.join('/tmp', 'pv_merge_base.html')
let html = fs.readFileSync(htmlPath, 'utf8')
const b64 = f => 'data:image/png;base64,' + fs.readFileSync(path.join(ROOT, 'miniprogram/assets', f)).toString('base64')

// 1b) 兜底内联：把 HTML 里所有 /assets/xxx 的 src 换成本地 base64。
//     工作台只内联它自己认得的引用，行星图标（/assets/assets_planet_backup/planet_*.png）
//     会漏掉 -> Chrome 读不到 ~/Documents 下的文件 -> 九颗行星整个看不见。
{
  let n = 0
  html = html.replace(/src="\/assets\/([^"]+)"/g, (all, rel) => {
    const f = path.join(ROOT, 'miniprogram/assets', rel)
    if (!fs.existsSync(f)) return all
    n += 1
    return 'src="' + b64(rel) + '"'
  })
  console.log(`  兜底内联素材 ${n} 处`)
}

// 2) 蝶的四层 DOM（与 index.wxml 的 02 章节逐字同构，只把模板值换成字面量）
const BUTTERFLY = `
<div class="pv-bfly-wrap">
  <div class="butterfly-scene">
    <div class="butterfly-flight">
      <div class="butterfly-stage">
        <div class="butterfly-aura" style="opacity:0.78">
          <div class="butterfly-aura-rise">
            <div class="butterfly-lit glow-moss"></div>
          </div>
        </div>
        <div class="butterfly-swap butterfly-swap-silver">
          <div class="butterfly-swell"><img src="${b64('butterfly-silver.png')}" mode="aspectFit"></div>
        </div>
        <div class="butterfly-swap butterfly-swap-color">
          <div class="butterfly-swell"><img src="${b64('butterfly-color.png')}" mode="aspectFit"></div>
        </div>
      </div>
    </div>
  </div>
</div>`

// 3) 原型壳样式（只写"位置与层级"，尺寸与颜色一律沿用真实 wxss）
const PROTO_CSS = `
/* ── 原型壳（仅预览，不进产品代码）──────────────────────────────
   目的：验证「蝶在九大行星后面飞」的观感。只动两件事：
     ① 蝶层塞进 .planet-orbit-grid 且排在**最前**（DOM 序 + z-index:0 ⇒ 被后面的
        轨道环/行星遮住，这就是「后面」的来源）
     ② 整个蝶景上移 120rpx —— 因为原落定点(舞台中心)正好压在太阳上，显形会被吞掉；
        上移后落点在 (347,295)，是火星与土星之间的一块空档。
   ⚠️ 真做进产品时必须重算飞行关键帧的纵向位移（与舞台高同源，见 index.wxss 注释），
      不能把这里的位移当成最终值。 */
.planet-orbit-grid { overflow: hidden; }
.pv-bfly-wrap { position: absolute; left: 0; right: 0; top: -120rpx; bottom: 120rpx; z-index: 0; pointer-events: none; }
.pv-bfly-wrap .butterfly-scene { position: absolute; left: 0; right: 0; top: 0; bottom: 0; height: auto; margin-top: 0; overflow: visible; }
${SCALE !== 1 ? `.pv-bfly-wrap { transform: scale(${SCALE}); transform-origin: 50% 50%; }` : ''}

/* 冻结在指定相位。不冻的话随机相位会拍到飞入/飞离段，而关键画面是「蝶停在行星之间、光起」那一帧。
   落定显形在 8s 轴的 40.5% ≈ 3.24s；再往后一点（4s ≈ 50%）彩蝶才完全显形、辉光最足。 */
.pv-bfly-wrap, .pv-bfly-wrap * { animation-play-state: paused !important; animation-delay: -${FREEZE}s !important; }
`
const DEBUG_CSS = process.argv.includes('--debug') ? `
/* 调试：标出容器与行星按钮的真实落点 */
.planet-orbit-grid { outline: 4rpx solid #0044ff !important; }
.orbit-planet { outline: 4rpx solid #ff0000 !important; background: rgba(255,0,0,0.12) !important; }
.pv-bfly-wrap { outline: 4rpx solid #00aa00 !important; }
` : ''
html = html.replace('</head>', `<style>${PROTO_CSS}${DEBUG_CSS}</style>\n</head>`)

// 注入到轨道图的最前（= 最底层）
const marker = 'class="planet-orbit-grid"'
const i = html.indexOf(marker)
if (i < 0) { console.error('✗ 找不到 .planet-orbit-grid'); process.exit(1) }
const gt = html.indexOf('>', i)
html = html.slice(0, gt + 1) + BUTTERFLY + html.slice(gt + 1)

// 5) ⚠️ 关键一步：把整份 HTML 里残留的 rpx 全换成 px。
//    工作台只换算从 .wxss 抽出来的样式，**不管内联 style=""**。而 rpx 不是合法 CSS 单位，
//    浏览器会整条丢弃 —— 行星坐标写在 style="left:365rpx" 里，于是九颗行星全叠在左上角
//    同一处（看起来像"少画了八颗"）。容器宽 750px ⇒ 1rpx = 1px，换算无损。
const before = (html.match(/\d+\.?\d*rpx/g) || []).length
html = html.replace(/(\d*\.?\d+)rpx/g, '$1px')
console.log(`  rpx -> px 换算 ${before} 处（含内联 style）`)

const outHtml = path.join('/tmp', 'pv_merge.html')
fs.writeFileSync(outHtml, html)

// 4) 截图
const png = '/tmp/pv_merge.png'
fs.rmSync(png, { force: true })
spawnSync('bash', ['-c',
  `("${CHROME}" --headless=new --disable-gpu --no-first-run --no-default-browser-check ` +
  `--hide-scrollbars --allow-file-access-from-files --user-data-dir=/tmp/chrome_merge ` +
  `--virtual-time-budget=3000 --window-size=1240,1500 --screenshot=${png} "file://${outHtml}" >/dev/null 2>&1 &) ; ` +
  `sleep 9; pkill -9 -f "user-data-dir=/tmp/chrome_merge" 2>/dev/null; true`
])
if (!fs.existsSync(png)) { console.error('✗ 截图失败'); process.exit(1) }
fs.mkdirSync(path.dirname(OUT), { recursive: true })
fs.copyFileSync(outHtml, OUT + '.html')
fs.copyFileSync(png, OUT + '.png')
console.log('✓ ' + OUT + '.png')
