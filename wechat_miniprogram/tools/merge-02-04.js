#!/usr/bin/env node
/**
 * 合并 02 BUTTERFLY 与 04 COSMOS（2026-09-16）
 *
 * 决策（用户确认 V2）：蝶缩到行星尺度，成为轨道图的背景层，在九颗行星**后面**穿行。
 *   02 原是「一个只剩飞行舞台的空章节」——蝶飞完什么都没留下；
 *   04 本来就画了蝶翼装饰（.orbit-wing-left/right），一直缺一只真的蝶。
 *   合并后：蝶从下方行星带飞入 → 穿过轨道 → 落定显形（避开正中的太阳）→ 向右上飞离。
 *
 * 章节序：合并章占原 02 位（II），03 EXPERIENCE 顺延，原 05~09 各减 1，全书 9 章 → 8 章。
 *   papillon(I) butterfly(II) experience(III) environment(IV) light(V) nature(VI) device(VII) maintenance(VIII)
 *
 * 幂等：靠「章节注释标记」定位，重复运行不会重复插入。
 */
const fs = require('fs')

const FILE = 'miniprogram/pages/index/index.wxml'
let src = fs.readFileSync(FILE, 'utf8')

if (src.includes('butterfly-cosmos')) {
  console.log('  已合并过，跳过（幂等）')
  process.exit(0)
}

const MARK = {
  s02: '  <!-- ================= 02 · BUTTERFLY — PL. II ================= -->',
  s03: '  <!-- ================= 03 · EXPERIENCE — PL. III ================= -->',
  s04: '  <!-- ================= 04 · COSMOS — PL. IV ================= -->',
  s05: '  <!-- ================= 05 · ENVIRONMENT — PL. V ================= -->',
  s06: '  <!-- ================= 06 · LIGHT — PL. VI ================= -->',
  s07: '  <!-- ================= 07 · NATURE — PL. VII ================= -->',
  s08: '  <!-- ================= 08 · DEVICE — PL. VIII ================= -->',
  s09: '  <!-- ================= 09 · MAINTENANCE — PL. IX ================= -->'
}
Object.entries(MARK).forEach(([k, v]) => {
  if (!src.includes(v)) throw new Error('找不到章节标记 ' + k + '：' + v)
})

// ── 1) 抽出原 04 块，改造成合并章 ──
const i04 = src.indexOf(MARK.s04)
const i05 = src.indexOf(MARK.s05)
const cosmosBlock = src.slice(i04, i05)

// 蝶层 DOM：从原 02 逐字搬来（四层结构不可改，各层动画同轴相乘）
const BUTTERFLY_LAYER = `      <!-- 蝶层（2026-09-16 合章）：DOM 排在所有行星**之前**，所以行星天然压在蝶上 ——
           蝶从九颗行星**后面**穿行，而不是盖住它们。
           ⚠️ .butterfly-scene 现在是 .planet-orbit-grid 的绝对定位子层（见 index.wxss）：
              top:-120rpx / bottom:120rpx 把落定点从轨道图中心（= 太阳）上移 120rpx，
              否则蝶一落定就被整个挡住。三层动画同轴照旧（--bfly-loop 8s）。
           ⚠️ pointer-events: none 必带 —— 九颗行星是 button，蝶层不能吃掉点击。 -->
      <view class="butterfly-scene">
        <view class="butterfly-flight">
          <view class="butterfly-stage">
            <!-- 辉光垫在蝶身**之下**（DOM 在前）：飞入段的剪影是不透明的，光整个被挡住，
                 正好等于「还没通电」。用径向渐变而非贴图 —— 见 index.wxss 的层说明。 -->
            <view class="butterfly-aura" style="opacity:{{butterflyStage.lightBase}}">
              <view class="butterfly-aura-rise">
                <view class="butterfly-lit {{butterflyStage.glowClass}}"></view>
              </view>
            </view>
            <!-- 银蝶剪影：飞入段（0~40.5%）＝ 还没通电的空蝶。
                 ⚠️ 贴图路径写死在 WXML，不走 view model —— 显形是纯 CSS 关键帧、不进 data，
                 这样它与飞行/振翅同轴，绝不会因为 setData 时机不同步而漂。 -->
            <view class="butterfly-swap butterfly-swap-silver">
              <view class="butterfly-swell">
                <image src="/assets/butterfly-silver.png" mode="aspectFit"></image>
              </view>
            </view>
            <!-- 彩蝶实体：落定那一刻（40.5%）显形，此后一直亮着直到飞离 -->
            <view class="butterfly-swap butterfly-swap-color">
              <view class="butterfly-swell">
                <image src="/assets/butterfly-color.png" mode="aspectFit"></image>
              </view>
            </view>
          </view>
        </view>
      </view>
`

// 标本编号（原 02 唯一留下的内容）：挪到轨道图之上
const META = `    <!-- 标本编号：只在已知设备时出现。⚠️ 这是**图鉴编号**，不是连接状态提示 ——
         全站唯一的连接状态仍是 01 封面那只蝴蝶（银=待连接 / 彩=已连接），别把这条读成状态位。
         2026-09-15：去掉原先写死的「Papillon」那一行 —— 它与上方那条拉丁学名几乎同名且
         紧挨着，读成重复（那条拉丁学名后来也一并删了）。整块挂 wx:if，未知时不渲染。
         2026-09-16：02 与 04 合章后，这一行留在轨道图之上（原 02 章唯一的内容）。 -->
    <view wx:if="{{butterflyStage.specimenNo}}" class="butterfly-meta">
      <text class="butterfly-no">Specimen No. {{butterflyStage.specimenNo}}</text>
    </view>
`

let merged = cosmosBlock
  // 章节标记改为 02
  .replace(MARK.s04, `  <!-- ================= 02 · BUTTERFLY — PL. II =================
       2026-09-16 合章：原 02（只有一只飞过的蝶，飞完什么都没留下）与原 04（九个世界）
       合成一章 —— 蝶飞进九颗行星之间，落定显形，再飞离。原 04 及之后各章序号顺延，
       全书 9 章 → 8 章。蝶在行星**后面**（DOM 在前 + pointer-events:none）。 -->`)
  .replace('id="cosmos"', 'id="butterfly" class="section butterfly-cosmos"'.replace(' class="section butterfly-cosmos"', ' class="section butterfly-cosmos"'))
  .replace('class="section">\n    <!-- 章节标题「九个世界」已删（2026-09-15）。此章不再有题头。 -->',
           'class="section butterfly-cosmos">\n    <!-- 章节标题「九个世界」已删（2026-09-15）。此章不再有题头。 -->')

// 插入标本编号（在 planet-label-row 之前）
merged = merged.replace('    <view wx:if="{{status.mode >= 6 && status.mode <= 14}}" class="planet-label-row">',
  META + '\n    <view wx:if="{{status.mode >= 6 && status.mode <= 14}}" class="planet-label-row">')

// 插入蝶层（在 planet-orbit-grid 开标签之后、orbit-wing 之前）
const gridOpen = '    <view class="planet-orbit-grid">\n'
if (!merged.includes(gridOpen)) throw new Error('找不到 planet-orbit-grid 开标签')
merged = merged.replace(gridOpen, gridOpen + BUTTERFLY_LAYER)

// ── 2) 用合并章替换原 02 块，删除原 04 块 ──
const i02 = src.indexOf(MARK.s02)
const i03 = src.indexOf(MARK.s03)

let out = src.slice(0, i02) + merged + src.slice(i03, i04) + src.slice(i05)

// ── 3) 后续章节序号 −1（09 → 08 … 05 → 04）；03 EXPERIENCE 保持不变 ──
const renames = [
  [MARK.s09, MARK.s09.replace('09 · MAINTENANCE — PL. IX', '08 · MAINTENANCE — PL. VIII')],
  [MARK.s08, MARK.s08.replace('08 · DEVICE — PL. VIII', '07 · DEVICE — PL. VII')],
  [MARK.s07, MARK.s07.replace('07 · NATURE — PL. VII', '06 · NATURE — PL. VI')],
  [MARK.s06, MARK.s06.replace('06 · LIGHT — PL. VI', '05 · LIGHT — PL. V')],
  [MARK.s05, MARK.s05.replace('05 · ENVIRONMENT — PL. V', '04 · ENVIRONMENT — PL. IV')]
]
renames.forEach(([a, b]) => {
  if (!out.includes(a)) throw new Error('重命名失败：' + a)
  out = out.replace(a, b)
})

// 正文里写死的章号引用
out = out.replace(/SECTION 08 · DEVICE — PL\. VIII/g, 'SECTION 07 · DEVICE — PL. VII')

fs.writeFileSync(FILE, out)
console.log('  合并完成：02 + 04 → 02（II），后续章号 −1，全书 8 章')
console.log('  行数 ' + src.split('\n').length + ' → ' + out.split('\n').length)
