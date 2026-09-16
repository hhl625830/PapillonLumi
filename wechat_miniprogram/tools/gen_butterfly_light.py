# -*- coding: utf-8 -*-
"""
02 BUTTERFLY · 蝶身光感素材生成器（构建期烘焙）

产出 miniprogram/assets/butterfly-light-{core,amber,moss,vermilion}.png

参数基准来自一张参考图的实测（不是凭感觉调的）：
  · 翅底以蓝色为主（#4D91BE H204° / #284485 H222°），不是中性暗色
  · 近黑面积占 54%，高饱和面积占 33% —— 深底 + 大面积发光
  · 亮斑横向宽度中位 ≈ 蝶体宽的 0.6% —— 是大量细碎斑点，不是大块圆斑
  · 亮点色偏亮偏粉调（#D3979A / #FCF4E5 / #B7DAA6）

为什么构建期烘焙而不是运行时渲染：
  小程序 WXSS 拿不到本地图片路径（官方报错文本：本地资源图片无法通过 WXSS 获取），
  mask-image 无官方支持承诺；canvas 2D 是原生组件，长滚动页面跟随在真机上有已知坑。
  烘焙贴图只需 <image> 换 src —— 这是小程序里唯一确定可靠的路径。

形态来源：butterfly-white.png 的 alpha（纯剪影，无翅纹）；翅纹由本脚本原创生成，
  斑点位置由「侵蚀后的内部区域」约束，保证全部落在翅内，朝向从蝶身向外辐射。

用法：
  PY=/Users/huhonglin/.workbuddy/binaries/python/envs/default/bin/python
  $PY tools/gen_butterfly_light.py              # 只出预览，不动 assets
  $PY tools/gen_butterfly_light.py --write      # 写入 assets
"""
import argparse
import math
import os
import random

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageOps

# ---------------------------------------------------------------------------
# 配色：每档 = 翅底（由内向外的暗色渐变）+ 斑点色带（由内向外，多点取色实现「多彩同现」）
# 翅底走蓝：参考图实测翅底就是蓝色系（H204° / H222°），各档只换蓝的冷暖与深浅。
# 斑点取色 = 品牌 Living Light Palette + 固件《PAPILLON_C3 灯效任务书》的真实色相主线。
# ---------------------------------------------------------------------------
VARIANTS = {
    # 九星呼吸 / 全亮：暖白蝶心 → 琥珀翅缘，翅底偏暖蓝紫
    'core': {
        'ground': ('#4C4A8E', '#0C0A1E'),
        'spots': ['#FFFBF0', '#FCEFD2', '#F2C879', '#F2B15A', '#E8823C', '#C28A3B'],
        'fleck': ['#FFFBF0', '#F2C879'],
        'bloom': '#F2B15A',
    },
    # 日出 / 日落 / 彩虹 / 演示 / 行星：暖白 → 金 → 橙 → 珊瑚粉 → 洋红 → 夜紫
    'amber': {
        'ground': ('#4A3F82', '#0B0A1C'),
        'spots': ['#FFF6E6', '#F2D18A', '#F2B15A', '#E8823C', '#D9586A', '#C0608E', '#6A3D8F'],
        'fleck': ['#FFF6E6', '#F2D18A', '#D9586A'],
        'bloom': '#E8823C',
    },
    # 极光漫游 / 海洋水母：夜蓝 → 青 → 苔绿 → 黄绿 → 洋红，翅底最偏青
    'moss': {
        'ground': ('#2B7094', '#061420'),
        'spots': ['#F6FCF2', '#CBDD8E', '#9DBE6A', '#6FA98C', '#3FA3C4', '#7B7FD0', '#C0608E'],
        'fleck': ['#F6FCF2', '#CBDD8E', '#3FA3C4'],
        'bloom': '#4FBFA8',
    },
    # 流星回响 / 告警：暖白 → 金 → 朱砂 → 紫红
    'vermilion': {
        'ground': ('#4A3768', '#0D0818'),
        'spots': ['#FFF3E6', '#F2C879', '#E8823C', '#D9586A', '#B5394A', '#8E4A7A'],
        'fleck': ['#FFF3E6', '#D9586A'],
        'bloom': '#D9586A',
    },
}

SEED = 20260912          # 固定种子：四档斑点布局完全一致，切档时图案不跳
SCALE = 2                # 图版在 @3x 屏上约 900px 宽；2x 是柔光够用与包体的折中
EROSION = 8              # 内部判定的降采样倍率
BLOOM_BLUR = 16          # 翅外柔光半径（全分辨率像素）

BIG_STEP = 46            # 主斑点候选点阵步距
BIG_MIN_GAP = 30         # 主斑点最小间距
BIG_SIZE = (14, 30)      # 主斑点长轴范围（画布 584 宽 → 约 2.4%~5%）
PATCH_STEP = 92          # 大色块步距：参考图里有整块绿/整块黄这类大面积色块
PATCH_MIN_GAP = 58
PATCH_SIZE = (40, 78)    # 大色块长轴范围 → 约 7%~13%
FLECK_STEP = 19          # 碎斑步距（细碎纹理的来源）
FLECK_SIZE = (3, 9)      # 碎斑长轴范围 → 约 0.5%~1.5%，对齐参考图的 0.6% 中位
FLECK_MIN_GAP = 11
SPOT_BLUR = 1.1          # 斑点边缘柔化
PALETTE_COLORS = 256     # 输出量化色数：直存 162KB → 量化后 29KB，且柔光无色带


def hex_rgb(value):
    """'#RRGGBB' → (r, g, b)。整套配色都以 hex 书写，绘制前统一转成元组。"""
    text = str(value).lstrip('#')
    return tuple(int(text[i:i + 2], 16) for i in (0, 2, 4))


def load_alpha(path, size):
    return Image.open(path).convert('RGBA').getchannel('A').resize(size, Image.LANCZOS)


def centroid(alpha, step=3):
    px = alpha.load()
    w, h = alpha.size
    sx = sy = sw = 0
    for y in range(0, h, step):
        for x in range(0, w, step):
            v = px[x, y]
            if v:
                sx += x * v
                sy += y * v
                sw += v
    return (sx / sw, sy / sw)


def build_interior_mask(alpha, factor, min_filter):
    """降采样 + 最小滤波 = 侵蚀。得到「离翅缘至少 factor*min_filter/2 像素」的安全区，
    斑点只在这里落点，因此永远不会戳出翅外。"""
    w, h = alpha.size
    small = alpha.resize((max(1, w // factor), max(1, h // factor)), Image.LANCZOS)
    inside = small.point(lambda v: 255 if v > 210 else 0)
    return inside.filter(ImageFilter.MinFilter(min_filter))


def radial_ramp(size, center, radius, gamma=1.0, outer=255):
    """径向渐变：中心 = 0，半径外 = outer。
    注意画布初值必须等于 outer —— 初值取 0 时圆外会被当作「中心色」，
    表现为最该染色的翅尖反而最亮。"""
    w, h = size
    ramp = Image.new('L', (w, h), outer)
    d = int(radius * 2)
    if d < 2:
        return ramp
    g = Image.radial_gradient('L').resize((d, d), Image.LANCZOS)
    ramp.paste(g, (int(center[0] - radius), int(center[1] - radius)))
    if gamma != 1.0:
        ramp = ramp.point(lambda v: min(255, int(255 * ((v / 255.0) ** gamma))))
    return ramp


def scatter(interior, size, rnd, step, min_gap, jitter_ratio=0.36):
    """在安全区内做抖动点阵 + 非极大值抑制，得到彼此够远的一组落点。"""
    w, h = size
    ip = interior.load()
    iw, ih = interior.size
    jitter = step * jitter_ratio
    cand = []
    gy = step * 0.5
    while gy < h:
        gx = step * 0.5
        while gx < w:
            x = gx + rnd.uniform(-jitter, jitter)
            y = gy + rnd.uniform(-jitter, jitter)
            ix, iy = int(x) // EROSION, int(y) // EROSION
            if 0 <= ix < iw and 0 <= iy < ih and ip[ix, iy] > 0:
                cand.append((x, y))
            gx += step
        gy += step
    rnd.shuffle(cand)
    kept = []
    gap2 = min_gap * min_gap
    for p in cand:
        if all((p[0] - q[0]) ** 2 + (p[1] - q[1]) ** 2 >= gap2 for q in kept):
            kept.append(p)
    return kept


def draw_marks(size, centers, center_pt, palette, rnd, size_range, jitter_color, alpha_boost=1.0):
    """把落点画成沿「蝶身 → 该点」方向拉长的椭圆。越靠翅缘越细长，
    读起来就是顺着翅脉向外辐射的斑纹。"""
    w, h = size
    layer = Image.new('RGBA', size, (0, 0, 0, 0))
    R = math.hypot(w, h) * 0.5
    n = len(palette)
    lo, hi = size_range
    for (x, y) in centers:
        dx, dy = x - center_pt[0], y - center_pt[1]
        t = min(1.0, math.hypot(dx, dy) / R)
        idx = t * (n - 1) + rnd.uniform(-jitter_color, jitter_color)
        idx = max(0, min(n - 1, int(round(idx))))
        color = palette[idx]
        elong = 1.0 if t < 0.22 else 1.0 + 1.7 * t
        long_side = rnd.uniform(lo, hi) * (0.80 + 0.42 * t)
        short_side = long_side / elong
        angle = math.degrees(math.atan2(dy, dx))
        pad = int(long_side) + 6
        patch = Image.new('RGBA', (pad * 2, pad * 2), (0, 0, 0, 0))
        d = ImageDraw.Draw(patch)
        d.ellipse([pad - long_side / 2, pad - short_side / 2,
                   pad + long_side / 2, pad + short_side / 2],
                  fill=hex_rgb(color) + (int(255 * alpha_boost),))
        patch = patch.rotate(-angle, resample=Image.BICUBIC, center=(pad, pad))
        layer.alpha_composite(patch, (int(x - pad), int(y - pad)))
    return layer.filter(ImageFilter.GaussianBlur(SPOT_BLUR))


def draw_veins(size, center_pt, color, count=30, alpha=40):
    """极淡的辐射细线，给翅面一点「翅脉」肌理。"""
    w, h = size
    layer = Image.new('L', size, 0)
    d = ImageDraw.Draw(layer)
    R = int(math.hypot(w, h))
    for i in range(count):
        a = 2 * math.pi * i / count + 0.11
        d.line([center_pt[0], center_pt[1],
                center_pt[0] + R * math.cos(a), center_pt[1] + R * math.sin(a)],
               fill=alpha, width=3)
    tinted = Image.new('RGBA', size, hex_rgb(color) + (0,))
    tinted.putalpha(layer.filter(ImageFilter.GaussianBlur(1.6)))
    return tinted


def render_variant(spec, size, alpha, center_pt, patches, big, flecks, rnd):
    w, h = size
    R = math.hypot(w, h) * 0.46

    # 1) 翅底：由内向外的暗色渐变（各档的蓝），形状由 alpha 剪出
    ground = ImageOps.colorize(
        radial_ramp(size, center_pt, R, gamma=1.3),
        black=spec['ground'][0], white=spec['ground'][1]
    ).convert('RGBA')
    ground.putalpha(alpha)

    # 2) 翅脉
    veins = draw_veins(size, center_pt, spec['spots'][1])

    # 3) 三层斑纹，由大到小叠：大色块打底 → 碎斑铺满 → 主斑点提亮。
    #    参考图不是整齐的波点，而是大小混杂的色块，单一尺寸会显得呆板。
    patch = draw_marks(size, patches, center_pt, spec['spots'], rnd, PATCH_SIZE, 1.1, alpha_boost=0.92)
    fleck = draw_marks(size, flecks, center_pt, spec['fleck'], rnd, FLECK_SIZE, 0.5, alpha_boost=0.85)
    spots = draw_marks(size, big, center_pt, spec['spots'], rnd, BIG_SIZE, 0.9)

    core = Image.new('RGBA', size, (0, 0, 0, 0))
    core.alpha_composite(ground)
    core.alpha_composite(veins)
    core.alpha_composite(patch)
    core.alpha_composite(fleck)
    core.alpha_composite(spots)
    core.putalpha(ImageChops.multiply(core.getchannel('A'), alpha))   # 再保险：一切裁进剪影

    # 5) 翅外柔光：让光落到纸面上，而不是一圈贴纸边
    bloom = Image.new('RGBA', size, hex_rgb(spec['bloom']) + (0,))
    bloom.putalpha(alpha.filter(ImageFilter.GaussianBlur(BLOOM_BLUR)).point(lambda v: int(v * 0.42)))

    out = Image.new('RGBA', size, (0, 0, 0, 0))
    out.alpha_composite(bloom)
    out.alpha_composite(core)
    return out


def main():
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', default=os.path.join(here, 'miniprogram', 'assets'))
    ap.add_argument('--src', default=os.path.join(here, 'miniprogram', 'assets', 'butterfly-white.png'))
    ap.add_argument('--scale', type=int, default=SCALE)
    ap.add_argument('--preview', default='/tmp/butterfly-light-preview.png')
    ap.add_argument('--write', action='store_true', help='真正写入 assets（缺省只出预览）')
    args = ap.parse_args()

    src = Image.open(args.src).convert('RGBA')
    size = (src.size[0] * args.scale, src.size[1] * args.scale)
    alpha = load_alpha(args.src, size)
    center_pt = centroid(alpha)
    interior = build_interior_mask(alpha, EROSION, 5)

    # 布局用固定种子生成一次，四个档位共用 → 切档时图案不跳
    patches = scatter(interior, size, random.Random(SEED + 13), PATCH_STEP, PATCH_MIN_GAP)
    big = scatter(interior, size, random.Random(SEED), BIG_STEP, BIG_MIN_GAP)
    flecks = scatter(interior, size, random.Random(SEED + 7), FLECK_STEP, FLECK_MIN_GAP)
    print(f'画布 {size[0]}×{size[1]} · 蝶身质心 ({center_pt[0]:.0f}, {center_pt[1]:.0f})'
          f' · 大色块 {len(patches)} · 主斑 {len(big)} · 碎斑 {len(flecks)}')

    imgs = []
    total = 0
    for name, spec in VARIANTS.items():
        img = render_variant(spec, size, alpha, center_pt, patches, big, flecks, random.Random(SEED + 3))
        imgs.append((name, img))
        path = os.path.join(args.out, f'butterfly-light-{name}.png') if args.write else f'/tmp/bl-{name}.png'
        # 量化成调色板 PNG：细节是「柔光 + 碎斑」，256 色无损观感，体积却降到 1/5.6
        img.quantize(colors=PALETTE_COLORS, method=Image.FASTOCTREE).save(path, optimize=True)
        kb = os.path.getsize(path) // 1024
        total += kb
        print(f'  {"写入" if args.write else "(dry)"} {name:10} {kb:4} KB')
    print(('四张合计 %d KB' % total) if args.write else ('干跑合计 %d KB（未写入 assets）' % total))

    pw, ph = size
    pad, cols = 36, 2
    rows = (len(imgs) + cols - 1) // cols
    sheet = Image.new('RGBA', (pw * cols + pad * (cols + 1), ph * rows + pad * (rows + 1)), (0xEF, 0xE5, 0xD0, 255))
    for i, (_, img) in enumerate(imgs):
        sheet.alpha_composite(img, (pad + (i % cols) * (pw + pad), pad + (i // cols) * (ph + pad)))
    sheet.convert('RGB').save(args.preview, optimize=True)
    print('预览:', args.preview, '· 顺序', ' / '.join(n for n, _ in imgs))


if __name__ == '__main__':
    main()
