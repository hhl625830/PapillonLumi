# -*- coding: utf-8 -*-
"""
从 Hardware/Mechaniacl/papillon.svg 反推「蝶体几何」，产出 02 BUTTERFLY 的小程序素材。

产出（全部裁到同一包围盒，保证多层叠放对齐）：
  butterfly-light-{core,amber,moss,vermilion}.png   整版：翅底 + 发光翅脉 + 翅外柔光
  butterfly-veins-{core,amber,moss,vermilion}.png   只有发光翅脉（透明底）→ 光流层
  butterfly-ink.png                                 INK 墨线剪影 → 未点亮/离线态

为什么值得从这份 SVG 反推（而不是继续用 butterfly-white.png）：
  · papillon.svg 是**产品自己的图纸几何** —— 形态权威，且是**对称展翅的标本姿**
    （butterfly-white.png 是侧飞姿态，不是标本姿，与「THE LIVING SPECIMEN」不合）。
  · 它的 1500+ 条开放描边 = 真实的翅脉/分格结构，直接当「发光结构线」，不必随机生成斑点。
  · 它带触角、分节腹部、尾突 —— 现有剪影完全没有。

怎么反推剪影（关键，容易踩坑）：
  这份 SVG **没有填充区域**（1592 条子路径里只有 71 条闭合），所以不能靠 polygon 填充。
  实测可行的方法是「多源泛洪取外部」：
    1. 线稿栅格化成掩膜 → 蝶体轮廓本身兜得住（单点泛洪只到 13%~23.7%，没漏）。
    2. 但必须从**四角 + 四边中点**多个种子泛洪，才能覆盖被内部线条切开的各个外部区域
       （单点泛洪会漏掉别的区域，导致反推的蝶体里混进外部空白）。
    3. 蝶体 = 非线 且 不在外部。
  踩过的坑：
    · 种子点必须确认不在线上（`lm.getpixel(seed)>0` 就换一个）。
    · 只从 (0,0) 一个点泛洪会得到 1.3% 这种荒谬值 —— 不是文件的问题，是种子落在了线上。

用法：
  PY=/Users/huhonglin/.workbuddy/binaries/python/envs/default/bin/python
  # 出全套小程序素材
  $PY tools/svg_butterfly_geometry.py --svg Hardware/Mechaniacl/papillon.svg \
      --emit-assets miniprogram/assets --scale 1.25
  # 只看某一档的审视图（PAPER 底）
  $PY tools/svg_butterfly_geometry.py --svg ... --plate /tmp/plate.png --palette moss --preview /tmp/p.png
"""
import argparse
import math
import os
import re
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from svg_raster import parse  # noqa: E402

INK = '#1A1612'                      # 页面墨色，未点亮剪影用它（不再靠 CSS filter 压灰）
MODES = ['core', 'amber', 'moss', 'vermilion']

PALETTES = {
    # 九星呼吸：暖白 → 琥珀，最克制
    'core': ['#FFFBF0', '#FCEFD2', '#F2D18A', '#F2B15A', '#C28A3B', '#5A3A22'],
    # 日出 / 日落 / 彩虹 / 演示 / 行星：暖白 → 金 → 橙 → 珊瑚粉 → 紫
    'amber': ['#FFF6E6', '#F2D18A', '#F2B15A', '#E8823C', '#D9586A', '#8E4A7A', '#2E3350'],
    # 极光漫游 / 海洋水母：夜蓝 → 青 → 苔绿 → 黄绿 → 洋红
    'moss': ['#F6FCF2', '#CBDD8E', '#9DBE6A', '#6FA98C', '#3FA3C4', '#7B7FD0', '#C0608E', '#2E3350'],
    # 流星回响 / 告警：暖白 → 金 → 朱砂 → 紫红
    'vermilion': ['#FFF3E6', '#F2C879', '#E8823C', '#D9586A', '#B5394A', '#4A1420'],
}
GROUND = {
    'core': ('#4A4A88', '#0C0A1E'), 'amber': ('#47407C', '#0B0A1C'),
    'moss': ('#2A6E90', '#061420'), 'vermilion': ('#463564', '#0D0818'),
}


def hex_rgb(v):
    v = str(v).lstrip('#')
    return tuple(int(v[i:i + 2], 16) for i in (0, 2, 4))


def ramp(stops, t):
    t = min(1.0, max(0.0, t))
    seg = t * (len(stops) - 1)
    i = min(len(stops) - 2, int(seg))
    f = seg - i
    a, b = hex_rgb(stops[i]), hex_rgb(stops[i + 1])
    return tuple(int(round(a[k] + (b[k] - a[k]) * f)) for k in range(3))


def derive_body(items, size, scale, line_width, verbose=True):
    """多源泛洪反推蝶体掩膜。返回 (body_mask, line_mask)。"""
    W, H = size
    lm = Image.new('L', (W, H), 0)
    d = ImageDraw.Draw(lm)
    for _, subs in items:
        for s in subs:
            if len(s) >= 2:
                d.line([(x * scale, y * scale) for x, y in s], fill=255, width=line_width, joint='curve')

    work = lm.point(lambda v: 0 if v > 0 else 255)
    seeds = [(2, 2), (W - 3, 2), (2, H - 3), (W - 3, H - 3),
             (W // 2, 2), (W // 2, H - 3), (2, H // 2), (W - 3, H // 2)]
    used = 0
    for seed in seeds:
        if lm.getpixel(seed) == 0 and work.getpixel(seed) == 255:
            ImageDraw.floodfill(work, seed, 128, thresh=0)
            used += 1
    outside = work.point(lambda v: 255 if v == 128 else 0)

    body = ImageChops.subtract(Image.new('L', (W, H), 255), lm)
    body = ImageChops.subtract(body, outside)
    body = body.point(lambda v: 255 if v > 128 else 0)
    raw = sum(body.histogram()[200:]) / (W * H) * 100
    body = body.filter(ImageFilter.MedianFilter(5))
    body = body.filter(ImageFilter.MaxFilter(5)).filter(ImageFilter.MinFilter(5))
    cov = sum(body.histogram()[200:]) / (W * H) * 100
    if verbose:
        print(f'  泛洪种子 {used}/{len(seeds)} · 反推蝶体 {raw:.1f}% → 清理后 {cov:.1f}%')
    return body, lm


def radial_ground(size, g_in, g_out, center=(0.5, 0.42)):
    """翅底：由蝶身向外的暗色同心渐变（椭圆版）。"""
    W, H = size
    small = Image.new('L', (64, 64), 0)
    d = ImageDraw.Draw(small)
    for k in range(48, 0, -1):
        t = k / 48
        v = int(round(255 * t))
        rr = 48 * t
        d.ellipse([32 - rr, 32 - rr, 32 + rr, 32 + rr], fill=v)
    mask = small.resize((W, H), Image.BICUBIC).point(lambda v: int(v * 1.0))
    ground = Image.new('RGB', (W, H), hex_rgb(g_out))
    inner = Image.new('RGB', (W, H), hex_rgb(g_in))
    ground = Image.composite(inner, ground, mask)
    return ground


def build_layers(items, body, lm, size, scale, palette, line_width):
    """返回 (full_plate, veins_only)。都是 RGBA。"""
    W, H = size
    stops = PALETTES[palette]
    g_in, g_out = GROUND[palette]

    base = radial_ground(size, g_in, g_out)
    ground = base.convert('RGBA')
    ground.putalpha(body)

    lines = Image.new('RGB', (W, H), hex_rgb(g_out))
    dl = ImageDraw.Draw(lines)
    n = len(items)
    for i, (c, subs) in enumerate(items):
        col = ramp(stops, i / max(1, n - 1))
        for s in subs:
            if len(s) >= 2:
                dl.line([(x * scale, y * scale) for x, y in s], fill=col, width=line_width, joint='curve')
    lines = lines.convert('RGBA')
    lines.putalpha(lm)

    glow = lines.filter(ImageFilter.GaussianBlur(10))
    glow.putalpha(ImageChops.multiply(glow.getchannel('A'), Image.new('L', (W, H), 140)))
    crisp = lines.filter(ImageFilter.GaussianBlur(1.2))
    crisp.putalpha(ImageChops.multiply(crisp.getchannel('A'), Image.new('L', (W, H), 215)))

    veins = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    veins.alpha_composite(glow)
    veins.alpha_composite(crisp)

    bloom = Image.new('RGBA', (W, H), hex_rgb(stops[len(stops) // 2]) + (0,))
    bloom.putalpha(body.filter(ImageFilter.GaussianBlur(22)).point(lambda v: int(v * 0.42)))

    full = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    for layer in (bloom, ground, glow, crisp):
        full.alpha_composite(layer)
    return full, veins


def crop_box(body, size, margin_ratio=0.045, pad=24):
    """统一裁切框：蝶体包围盒 + 余量（余量要盖住 bloom 的外溢）。"""
    W, H = size
    b = body.getbbox()
    if not b:
        return (0, 0, W, H)
    m = int(max(W, H) * margin_ratio) + pad
    return (max(0, b[0] - m), max(0, b[1] - m), min(W, b[2] + m), min(H, b[3] + m))


def save_quant(img, path, colors=256):
    img.quantize(colors=colors, method=Image.FASTOCTREE).save(path, optimize=True)
    return os.path.getsize(path) // 1024


def emit_assets(items, scale, out_dir, quant=128):
    W, H = int(800 * scale), int(729 * scale)
    lw = max(2, int(round(2.4 * scale)))
    body, lm = derive_body(items, (W, H), scale, line_width=lw)
    box = crop_box(body, (W, H))
    print(f'  裁切框 {box} → {box[2] - box[0]}×{box[3] - box[1]}')

    # 墨线剪影：同一蝶体填 INK。UI 不再需要 filter 压灰。
    ink = Image.new('RGBA', (W, H), hex_rgb(INK) + (0,))
    soft = body.filter(ImageFilter.GaussianBlur(1.0)).point(lambda v: 255 if v > 96 else 0)
    ink.putalpha(soft)
    ink.crop(box).save(os.path.join(out_dir, 'butterfly-ink.png'), optimize=True)

    total = 0
    for mode in MODES:
        full, _ = build_layers(items, body, lm, (W, H), scale, mode, lw)
        # 不再产出 veins 光流层：翅脉外扩的「活」感交给 CSS transform（.butterfly-lit 的
        # 呼吸 keyframes 里带 scale），省下 ~640KB，且动画走渲染层不走 setData。
        p1 = save_quant(full.crop(box), os.path.join(out_dir, f'butterfly-light-{mode}.png'), quant)
        total += p1
        print(f'  {mode:10} 整版 {p1:3}KB')
    ink_kb = os.path.getsize(os.path.join(out_dir, 'butterfly-ink.png')) // 1024
    print(f'  五张合计 ≈ {total + ink_kb} KB（墨线 {ink_kb}KB）')


def main():
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    ap = argparse.ArgumentParser()
    ap.add_argument('--svg', default=os.path.join(here, '..', 'Hardware', 'Mechaniacl', 'papillon.svg'))
    ap.add_argument('--scale', type=float, default=1.0)
    ap.add_argument('--emit-assets', help='输出目录（产出一整套小程序素材）')
    ap.add_argument('--plate', help='输出单档图版 PNG（检查用）')
    ap.add_argument('--palette', default='moss', choices=MODES)
    ap.add_argument('--preview', help='PAPER 底审视图（配合 --plate）')
    args = ap.parse_args()

    svg = os.path.normpath(os.path.join(here, args.svg)) if not os.path.isabs(args.svg) else args.svg
    text = open(svg, encoding='utf-8', errors='replace').read()
    vb = [float(v) for v in re.search(r'viewBox="([\d.\-\s]+)"', text).group(1).split()]
    items = parse(text)
    W, H = int(vb[2] * args.scale), int(vb[3] * args.scale)
    lw = max(2, int(round(2.4 * args.scale)))
    print(f'viewBox {vb[2]:.0f}×{vb[3]:.0f} → 画布 {W}×{H} · path {len(items)} 条 · 线宽 {lw}')

    if args.emit_assets:
        out = os.path.normpath(os.path.join(here, args.emit_assets)) if not os.path.isabs(args.emit_assets) else args.emit_assets
        emit_assets(items, args.scale, out)
        return

    body, lm = derive_body(items, (W, H), args.scale, line_width=lw)
    full, _ = build_layers(items, body, lm, (W, H), args.scale, args.palette, lw)
    if args.plate:
        full.save(args.plate)
        print('  图版:', args.plate, os.path.getsize(args.plate) // 1024, 'KB')
    if args.preview:
        pad = 40
        sheet = Image.new('RGBA', (W + pad * 2, H + pad * 2), (0xEF, 0xE5, 0xD0, 255))
        sheet.alpha_composite(full, (pad, pad))
        sheet.convert('RGB').save(args.preview)
        print('  审视图:', args.preview)


if __name__ == '__main__':
    main()
