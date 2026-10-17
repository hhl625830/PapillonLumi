#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
V2 令牌静态核对 —— 替代「真机渲染」能抓到的两类致命问题：
  1) 未定义令牌：index.wxss 里 var(--x) 引用的 x 在 app.wxss 没有定义
     → 真机上该 CSS 属性失效，元素直接塌掉（最易踩）。
  2) 色值漂移：迁移引入的强调/阴影令牌，其值必须 == 被替换的原字面值
     → 否则视觉悄悄变了，零视觉变化承诺破功。

用法：
  python3 tools/verify_v2_tokens.py [index_wxss ...]
默认校验 pages/index/index.wxss（可传多个文件）。
退出码：0=通过，1=发现问题。
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP_WXSS = os.path.join(ROOT, "miniprogram", "app.wxss")
DEFAULT_INDEX = os.path.join(ROOT, "miniprogram", "pages", "index", "index.wxss")

# 迁移引入的令牌 → 期望的「原字面值」（精确，含大小写/空格无关的比对）。
# 来源：V2_MIGRATION_PLAN.md §3 + 01/06 章执行记录。
EXPECTED = {
    # 强调色（B 类收编，方案 A）
    "--accent-coral": "#ff6b7a",
    "--accent-coral-soft": "#ffb5be",
    "--accent-coral-bright": "#ff8a7a",
    "--accent-coral-deep": "#ff3863",
    "--accent-cyan": "#2dcdb5",          # = rgb(45,205,181)
    "--accent-blue": "#4c9aff",          # = rgb(76,154,255)
    "--accent-purple": "#a878ff",
    "--accent-moss-deep": "#127464",
    "--accent-green-bright": "#38d66b",
    # 同一组色的 RGB 通道拆分量（供 rgba(...,α) 复用）
    "--accent-coral-rgb": "255, 107, 122",
    "--accent-cyan-rgb": "45, 205, 181",
    "--accent-gold-rgb": "255, 154, 90",
    "--accent-purple-rgb": "168, 120, 255",
    "--accent-amber-rgb": "255, 179, 128",
    "--accent-blue-rgb": "76, 154, 255",
    # 墨色阴影基底
    "--ink-shadow-rgb": "23, 32, 51",
    "--ink-shadow-deep-rgb": "16, 24, 32",
    "--paper-on-dark-rgb": "232, 238, 255",
    # 深底次级灰蓝（= SVG 图标描边 #c7cde2）与暖光芯（= --glow-core #FCEFD2）的 RGB 拆分
    "--paper-on-dark-dim-rgb": "199, 205, 226",   # = #c7cde2
    "--glow-core-rgb": "252, 239, 210",          # = #fcefd2
    # 中性色（白描边 → paper-raised）
    "--color-paper-raised": "#FFFFFF",
}

TOKEN_DEF_RE = re.compile(r"^\s*(--[\w-]+)\s*:\s*([^;]+);", re.M)
VAR_USE_RE = re.compile(r"var\(\s*(--[\w-]+)\s*(?:,[^)]*)?\)")


def parse_tokens(path):
    """返回 {token: raw_value}。"""
    text = open(path, encoding="utf-8").read()
    out = {}
    for m in TOKEN_DEF_RE.finditer(text):
        out[m.group(1)] = m.group(2).strip()
    return out


def parse_uses(path):
    text = open(path, encoding="utf-8").read()
    return VAR_USE_RE.findall(text)


def norm_color(v):
    """归一化颜色字符串用于比对：去空格、转小写、#rgb→#rrggbb。"""
    v = v.strip().lower().replace(" ", "")
    m = re.fullmatch(r"#([0-9a-f]{3})$", v)
    if m:
        v = "#" + "".join(c * 2 for c in m.group(1))
    return v


def main():
    targets = sys.argv[1:] or [DEFAULT_INDEX]
    if not os.path.exists(APP_WXSS):
        print(f"[FAIL] 找不到 app.wxss: {APP_WXSS}")
        return 1

    defined = parse_tokens(APP_WXSS)
    # 目标文件自身也可能局部定义令牌（如 --bfly-loop 在 index.wxss 内定义），
    # 一并纳入定义源，避免把「本文件内已定义」误报为未定义。
    for path in targets:
        if os.path.exists(path):
            for k, v in parse_tokens(path).items():
                defined.setdefault(k, v)
    print(f"[定义源] app.wxss + 目标文件，共 {len(defined)} 个令牌\n")

    problems = 0

    # ---- 检查 1：01/06 引入令牌的值 == 期望原字面值 ----
    print("== 检查 1：迁移令牌色值等价（零视觉变化） ==")
    for tok, expect in EXPECTED.items():
        if tok not in defined:
            print(f"  [MISSING] {tok} 在 app.wxss 未定义（期望={expect}）")
            problems += 1
            continue
        got = defined[tok]
        if norm_color(got) != norm_color(expect):
            print(f"  [DRIFT] {tok}: 定义={got} 期望={expect}  ← 色值漂移！")
            problems += 1
        else:
            print(f"  [ok] {tok} = {got}")
    print()

    # ---- 检查 2：目标文件里所有 var(--x) 都已被定义 ----
    for path in targets:
        if not os.path.exists(path):
            print(f"[FAIL] 找不到目标文件: {path}")
            problems += 1
            continue
        print(f"== 检查 2：{os.path.relpath(path, ROOT)} 的 var() 引用完整性 ==")
        used = parse_uses(path)
        uniq = sorted(set(used))
        undefined = [t for t in uniq if t not in defined]
        if undefined:
            for t in undefined:
                cnt = used.count(t)
                print(f"  [UNDEFINED] {t} 出现 {cnt} 次，但 app.wxss 未定义！")
                problems += 1
        else:
            print(f"  [ok] 全部 {len(uniq)} 个被引用令牌均已定义"
                  f"（共 {len(used)} 处引用）")
        # 也列出本次 01/06 实际用到的迁移令牌，便于人工勾稽
        mig_used = [t for t in uniq if t in EXPECTED]
        if mig_used:
            print(f"  迁移令牌命中：{', '.join(sorted(mig_used))}")
        print()

    if problems:
        print(f"❌ 发现 {problems} 处问题，需修复后再上真机。")
        return 1
    print("✅ 静态核对通过：无未定义令牌、无色值漂移。"
          "（仅剩人工像素级渲染确认——布局/动画/主观观感，需你侧真机/开发者工具。）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
