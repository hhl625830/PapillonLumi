#!/usr/bin/env python3
"""
生成 tabBar 图标 → miniprogram/assets/icons/tab/*.png

为什么用脚本而不是直接塞 4 张图：
    tabBar 只吃 PNG（不支持 SVG），而两个图标必须同风格 —— 线宽、留白任何一处不一致，
    底栏就会显得「两个图标不是一套的」。把几何写成代码，改一处即四张同步。

画法（沿用电子相册项目的成熟做法）：
    4 倍画布（384×384）上按 96 网格坐标落笔，线宽 24（= 96 下 6px），
    再 LANCZOS 降到 96×96 得到抗锯齿边缘。

颜色与 app.json 的 tabBar.color / selectedColor 同源：
    未选中 #8E8E93（tertiary）· 选中 #17161A（--color-ink）

用法：python3 scripts/gen_tab_icons.py
"""
import os

from PIL import Image, ImageChops, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
OUT = os.path.join(ROOT, "miniprogram", "assets", "icons", "tab")

S = 4                    # 超采样倍数
N = 96                   # tabBar 图标边长（微信推荐 81~96，取 96 高清屏不糊）
CANVAS = N * S
LW = 24                  # 线宽：4 倍画布下 24 → 96 下 6px

COLOR_OFF = (0x8E, 0x8E, 0x93)   # 未选中
COLOR_ON = (0x17, 0x16, 0x1A)    # 选中


def sc(v):
    """96 网格坐标 → 画布坐标"""
    return int(round(v * S))


def blank():
    return Image.new("L", (CANVAS, CANVAS), 0)


def line(d, points, **kw):
    d.line([(sc(x), sc(y)) for x, y in points], fill=255, width=LW, joint="curve", **kw)


def box(d, l, t, r, b, **kw):
    d.rounded_rectangle((sc(l), sc(t), sc(r), sc(b)), **kw)


# ---------------------------------------------------------------- 图形

def butterfly(filled):
    """
    蝴蝶：四片多边形翅膀 + 细长身体 + 触角。

    为什么不用椭圆：第一版就是四个椭圆，96px 下读成「双筒望远镜」——
    椭圆没有尖角，四瓣等宽也凹不出腰，实心版更是糊成两个黑团加一条腿。
    蝶形靠三个特征立住，缺一个就不像：
      1. **前翅上扬带尖角**（远端收成一点，椭圆做不到）；
      2. **后翅较前翅窄且下垂**，前翅下缘与后翅上缘之间留 8px 缺口 → 腰部凹口；
      3. **细长身体贯穿**，顶端露出前翅之上，末端露出后翅之下。
    触角**不画**：前翅根部在 x=47/49，中间只有 2px 缝，6px 线宽的触角从这里
    穿过必然被翅膀盖住（试过，完全看不见）；要露出就得把翅膀内缘掰开一个 V 口，
    96px 下 V 口比触角本身还抢眼。蝶形靠「尖翅 + 凹腰 + 身体」已经立得住，
    相册图标也只有框、山、日三个元素，去掉触角两边反而更成套。

    坐标按 x → 96-x 严格镜像，左右不一致在底栏上比不对称更刺眼。
    """
    # 前翅（上扬，远端收尖）
    up_l = [(47, 40), (34, 15), (14, 19), (12, 33), (26, 43), (47, 45)]
    up_r = [(49, 40), (62, 15), (82, 19), (84, 33), (70, 43), (49, 45)]
    # 后翅（较窄、下垂），上缘 53 与前翅下缘 45 之间留缺口
    lo_l = [(47, 53), (30, 57), (15, 68), (17, 81), (33, 79), (47, 68)]
    lo_r = [(49, 53), (66, 57), (81, 68), (79, 81), (63, 79), (49, 68)]
    wings = (up_l, up_r, lo_l, lo_r)

    if filled:
        m = blank()
        d = ImageDraw.Draw(m)
        for pts in wings:
            d.polygon([(sc(x), sc(y)) for x, y in pts], fill=255)
        # 身体矩形要同时盖住左右翅的根（左翅止于 47、右翅起于 49），否则断成两半。
        # 末端 78 收在后翅外缘 81 之内 —— 超出会变成一根扎出来的针。
        d.rectangle((sc(45), sc(26), sc(51), sc(78)), fill=255)
        return m

    m = blank()
    d = ImageDraw.Draw(m)
    for pts in wings:
        # 显式首尾相接成闭合路径；根部的竖边贴在身体线上被盖住，不会露出接缝
        closed = [(sc(x), sc(y)) for x, y in pts] + [(sc(pts[0][0]), sc(pts[0][1]))]
        d.line(closed, fill=255, width=LW, joint="curve")
    line(d, [(48, 26), (48, 78)])
    return m


def picture(filled):
    """
    相册：圆角画框 + 太阳 + 山。
    太阳是**实心圆点**不是圆环：直径 10 与线宽 6 的环会糊成一个墨团。
    """
    frame = (13, 20, 83, 76)
    sun = (29, 32, 39, 42)
    hill = [(15, 70), (15, 68), (38, 47), (52, 60), (63, 50), (81, 67), (81, 70)]

    if filled:
        m = blank()
        box(ImageDraw.Draw(m), *frame, radius=sc(9), fill=255)
        hole = blank()
        hd = ImageDraw.Draw(hole)
        hd.ellipse([sc(v) for v in sun], fill=255)
        hd.polygon([(sc(x), sc(y)) for x, y in hill], fill=255)
        # 挖空区留 6px 实边，否则山的缺口会把下边框整条吃掉，看着像信封
        return ImageChops.subtract(m, hole)

    m = blank()
    d = ImageDraw.Draw(m)
    box(d, *frame, radius=sc(9), outline=255, width=LW)
    d.ellipse([sc(v) for v in sun], fill=255)
    line(d, [(17, 68), (38, 47), (52, 60), (63, 50), (79, 67)])
    return m


SHAPES = {
    "butterfly": butterfly,
    "album": picture,
}


# ---------------------------------------------------------------- 输出

def render(mask, color):
    """灰度蒙版按颜色着色到透明底，再降采样"""
    out = Image.new("RGBA", (CANVAS, CANVAS), color + (0,))
    out.putalpha(mask)
    return out.resize((N, N), Image.LANCZOS)


def main():
    os.makedirs(OUT, exist_ok=True)
    for name, build in SHAPES.items():
        for suffix, color, filled in (
            ("", COLOR_OFF, False),
            ("-fill", COLOR_ON, True),
        ):
            img = render(build(filled), color)
            path = os.path.join(OUT, name + suffix + ".png")
            img.save(path, optimize=True)
            print("wrote", os.path.relpath(path, ROOT), img.size)


if __name__ == "__main__":
    main()
