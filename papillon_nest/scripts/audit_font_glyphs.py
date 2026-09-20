#!/usr/bin/env python3
"""PAPILLON Nest — 字库覆盖审计（T14）

回答一个问题：要显示 24 节气 + 72 候，现有 nest_font_16 还缺哪些字。

输入
    scripts/nest_font_16_symbols.txt   现有字集（生成 nest_font_16.c 用的 --symbols）
    scripts/microseason_72.txt         72 候名表

输出
    缺字清单（含每个缺字出现在哪一候），供人复核后追加回字集文件。
    --fix 时直接把缺字追加到字集文件末尾（追加，不重排，保证 diff 可读）。

用法
    python3 scripts/audit_font_glyphs.py            # 只报告
    python3 scripts/audit_font_glyphs.py --fix      # 追加缺字到字集文件
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SYMBOLS = ROOT / "scripts" / "nest_font_16_symbols.txt"
MICRO = ROOT / "scripts" / "microseason_72.txt"


def load_symbols(path: Path) -> list[str]:
    """字集文件是纯字符流，可以含 # 注释行（整行以 # 开头才当注释）。"""
    out: list[str] = []
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("#"):
            continue
        out.extend(ch for ch in line if ch not in "\r\n")
    return out


def load_micro(path: Path) -> list[tuple[int, str, str]]:
    rows: list[tuple[int, str, str]] = []
    for line in path.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split("\t")
        if len(parts) != 3:
            sys.exit(f"microseason_72.txt 格式错误（需 TAB 分隔三列）：{line!r}")
        rows.append((int(parts[0]), parts[1], parts[2]))
    return rows


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--fix", action="store_true", help="把缺字追加进字集文件")
    args = ap.parse_args()

    symbols = load_symbols(SYMBOLS)
    covered = set(symbols)
    rows = load_micro(MICRO)

    if len(rows) != 72:
        sys.exit(f"候名表应为 72 行，实际 {len(rows)} 行")

    needed: dict[str, list[str]] = {}
    for idx, term, name in rows:
        for ch in term + name:
            needed.setdefault(ch, []).append(f"{idx:02d} {term}·{name}")

    missing = {ch: hits for ch, hits in needed.items() if ch not in covered}
    # 按首次出现的候序号排序，输出稳定，便于复核
    missing_sorted = sorted(missing.items(), key=lambda kv: int(kv[1][0].split()[0]))

    print(f"字集现有字符            : {len(symbols)}（去重 {len(covered)}）")
    print(f"24 节气 + 72 候所需字符 : {len(needed)}")
    print(f"缺字                    : {len(missing)}")
    print()
    if missing_sorted:
        print("缺字清单：")
        for ch, hits in missing_sorted:
            where = "、".join(hits[:3]) + ("…" if len(hits) > 3 else "")
            print(f"  U+{ord(ch):04X} {ch}  出现 {len(hits)} 次  {where}")
    else:
        print("无缺字：字集已完整覆盖 24 节气 + 72 候。")

    if args.fix and missing_sorted:
        add = "".join(ch for ch, _ in missing_sorted)
        with SYMBOLS.open("a", encoding="utf-8") as f:
            f.write(add + "\n")
        print(f"\n已追加 {len(add)} 个缺字到 {SYMBOLS.name}，请重新生成字库。")

    return 0


if __name__ == "__main__":
    sys.exit(main())
