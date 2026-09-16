# -*- coding: utf-8 -*-
"""
把 Hardware/Mechaniacl/papillon.svg 栅格化成 PNG，用来目视检查形状与配色。

为什么自己写解析而不用 cairosvg / rsvg：这两个在 macOS 上要装 cairo 原生库，
  本项目的隔离 venv 里没有；而这份 SVG 结构极简（只有 <g><path>，无 transform、
  无 style、无 clipPath），把 M/L/H/V/C/S/Z 展平成折线再画就够，零依赖。

用法：
  PY=/Users/huhonglin/.workbuddy/binaries/python/envs/default/bin/python
  $PY tools/svg_raster.py --svg Hardware/Mechaniacl/papillon.svg \
      --out /tmp/papillon.svg.png --scale 1.5 --bg '#0B0E14' --stroke 1.0
"""
import argparse
import os
import re
from collections import Counter

from PIL import Image, ImageDraw

NUM = r'-?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?'
TOKEN = re.compile(r'([MmLlHhVvCcSsQqTtAaZz])|(' + NUM + r')')


def tokenize(d):
    out = []
    for m in TOKEN.finditer(d):
        out.append(m.group(1) if m.group(1) else float(m.group(2)))
    return out


def flatten(d, curve_steps=12):
    """把 SVG path 展平成若干条折线（每条子路径一条）。只支持本文件实际用到的命令。"""
    toks = tokenize(d)
    i, n = 0, len(toks)
    cur = (0.0, 0.0)
    start = (0.0, 0.0)
    cmd = None
    prev_c = None
    subs = []
    pts = []

    def num():
        nonlocal i
        v = toks[i]
        i += 1
        return v

    while i < n:
        t = toks[i]
        if isinstance(t, str):
            cmd = t
            i += 1
            if cmd in 'Zz':
                if pts:
                    pts.append(start)
                    subs.append(pts)
                    pts = []
                cur = start
                prev_c = None
                continue
        if cmd is None:
            i += 1
            continue

        rel = cmd.islower()
        c = cmd.upper()
        if c == 'M':
            x, y = num(), num()
            if rel:
                x, y = cur[0] + x, cur[1] + y
            if pts:
                subs.append(pts)
            pts = [(x, y)]
            cur = start = (x, y)
            cmd = 'l' if rel else 'L'          # M 之后的隐式指令是 L
            prev_c = None
        elif c == 'L':
            x, y = num(), num()
            if rel:
                x, y = cur[0] + x, cur[1] + y
            cur = (x, y)
            pts.append(cur)
            prev_c = None
        elif c == 'H':
            x = num()
            x = cur[0] + x if rel else x
            cur = (x, cur[1])
            pts.append(cur)
            prev_c = None
        elif c == 'V':
            y = num()
            y = cur[1] + y if rel else y
            cur = (cur[0], y)
            pts.append(cur)
            prev_c = None
        elif c == 'C' or c == 'S':
            if c == 'C':
                x1, y1, x2, y2, x, y = (num() for _ in range(6))
                if rel:
                    x1, y1 = cur[0] + x1, cur[1] + y1
                    x2, y2 = cur[0] + x2, cur[1] + y2
                    x, y = cur[0] + x, cur[1] + y
            else:
                x2, y2, x, y = (num() for _ in range(4))
                if rel:
                    x2, y2 = cur[0] + x2, cur[1] + y2
                    x, y = cur[0] + x, cur[1] + y
                if prev_c:                     # S：第一控制点 = 前一个控制点关于当前点的反射
                    x1, y1 = 2 * cur[0] - prev_c[0], 2 * cur[1] - prev_c[1]
                else:
                    x1, y1 = cur
            p0 = cur
            for k in range(1, curve_steps + 1):
                t = k / curve_steps
                mt = 1 - t
                pts.append((
                    mt ** 3 * p0[0] + 3 * mt * mt * t * x1 + 3 * mt * t * t * x2 + t ** 3 * x,
                    mt ** 3 * p0[1] + 3 * mt * mt * t * y1 + 3 * mt * t * t * y2 + t ** 3 * y,
                ))
            cur = (x, y)
            prev_c = (x2, y2)
        else:
            raise ValueError(f'未支持的命令 {cmd!r}')
    if pts:
        subs.append(pts)
    return subs


def parse(svg_text):
    """返回 [(stroke_color, [折线, ...]), ...]，顺序即文档顺序。"""
    items = []
    for g in re.findall(r'<g\b([^>]*)>(.*?)</g>', svg_text, re.S):
        attrs, body = g
        color = (re.search(r'stroke="([^"]*)"', attrs) or [None, '#ffffff'])[1]
        for d in re.findall(r'<path\b[^>]*\sd="([^"]*)"', body):
            items.append((color, flatten(d)))
    return items


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--svg', required=True)
    ap.add_argument('--out', default='/tmp/papillon.png')
    ap.add_argument('--scale', type=float, default=1.5)
    ap.add_argument('--bg', default='#0B0E14')
    ap.add_argument('--stroke', type=float, default=1.0)
    args = ap.parse_args()

    text = open(args.svg, encoding='utf-8', errors='replace').read()
    vb = re.search(r'viewBox="([\d.\-\s]+)"', text)
    x0, y0, vw, vh = [float(v) for v in vb.group(1).split()]

    items = parse(text)
    W, H = int(vw * args.scale), int(vh * args.scale)
    img = Image.new('RGB', (W, H), args.bg)
    d = ImageDraw.Draw(img)

    colors = Counter(c for c, _ in items)
    print(f'viewBox {x0},{y0} {vw}×{vh} → 画布 {W}×{H} · path {len(items)} 条')
    print('描边色（按文档顺序）:')
    for i, (c, subs) in enumerate(items):
        npt = sum(len(s) for s in subs)
        print(f'  {i:2}  {c}  {len(subs)} 子路径 / {npt} 点')
    for c, subs in items:
        for pts in subs:
            if len(pts) < 2:
                continue
            xy = [((px - x0) * args.scale, (py - y0) * args.scale) for px, py in pts]
            d.line(xy, fill=c, width=max(1, int(round(args.stroke))), joint='curve')
    img.save(args.out)
    print('输出:', args.out, f'({os.path.getsize(args.out) // 1024} KB)')


if __name__ == '__main__':
    main()
