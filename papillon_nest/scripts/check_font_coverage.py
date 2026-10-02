#!/usr/bin/env python3
"""检查生成后的字库资源是否真的覆盖 24 节气 / 72 候 / 农历用字。

读 main/assets/nest_font_*.c 里的 /* U+xxxx "字" */ 注释还原字符集，
再对照 scripts/microseason_72.txt 与内置的节气 / 农历用字，输出缺字。

用法：python3 scripts/check_font_coverage.py
缺字时以非 0 退出，可直接用于 CI。
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
GLYPH_COMMENT = re.compile(r'/\* U\+[0-9A-Fa-f]+ "(.)')

SOLAR_TERMS = "小寒大寒立春雨水惊蛰春分清明谷雨立夏小满芒种夏至小暑大暑立秋处暑白露秋分寒露霜降立冬小雪大雪冬至"
LUNAR = "甲乙丙丁戊己庚辛壬癸子丑寅卯辰巳午未申酉戌亥正腊闰月初十廿卅年月日时分秒周星空白云·"


def glyphs_of(asset: Path) -> set[str]:
    if not asset.exists():
        sys.exit(f"缺少字库资源：{asset}")
    return set(GLYPH_COMMENT.findall(asset.read_text(encoding="utf-8")))


def microseason_chars() -> str:
    table = ROOT / "scripts" / "microseason_72.txt"
    if not table.exists():
        sys.exit(f"缺少候名表：{table}")
    names = []
    for line in table.read_text(encoding="utf-8").splitlines():
        parts = line.split("\t")
        if len(parts) >= 3:
            names.append(parts[2])
    if len(names) != 72:
        sys.exit(f"候名表应为 72 条，实际 {len(names)} 条")
    return "".join(names)


def main() -> int:
    micro = microseason_chars()
    fonts = {
        "nest_font_16": (ROOT / "main/assets/nest_font_16.c", SOLAR_TERMS + LUNAR + micro),
        "nest_font_32": (ROOT / "main/assets/nest_font_32.c", SOLAR_TERMS),
    }
    bad = False
    for name, (asset, required) in fonts.items():
        have = glyphs_of(asset)
        missing = "".join(sorted({c for c in required if c not in have}))
        print(f"{name}: 已收 {len(have)} 字，需 {len(set(required))} 字，缺 {len(missing)} 字 {missing}")
        if missing:
            bad = True
    print("全部覆盖" if not bad else "存在缺字，需补 scripts/nest_font_*_symbols.txt 后重跑 gen 脚本")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
