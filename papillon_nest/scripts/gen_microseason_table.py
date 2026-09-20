#!/usr/bin/env python3
"""Generate main/nest_season_microseason_table.h for PAPILLON Nest (task T16).

Run from anywhere:

    python3 scripts/gen_microseason_table.py

Data source of truth
--------------------
`scripts/microseason_72.txt` - the same file T14 used to complete the font
glyph set. The manual (SS6.2, Layer D) wants "SS / which hou / hou name", so the
firmware needs the 72 names compiled in; this script is the only path from the
text file to the firmware. Never hand-edit the generated header.

The index rotation - read this before touching anything
-------------------------------------------------------
The two tables number the year from different starts:

  * `nest_season` (term_index 0..23)  starts at **小寒** - that is the first
    solar longitude of its table (285 deg).
  * `microseason_72.txt` (row 1..72)  starts at **立春·东风解冻** - the
    classical 七十二候 order, which is what any reference table uses.

So the row number is NOT the microseason index; they differ by 6 (= 立春 is
term_index 2, x3). Getting this wrong is silent and produces wrong information:
大寒三候·水泽腹坚 would be displayed as 小寒三候·水泽腹坚. The mapping below is
computed from the term name, not hard-coded as an offset, and every row is
checked against `nest_season`'s own term order - a rotation error, a wrong term
name or a mis-grouped triple all fail the generation.

Checks performed before writing anything
----------------------------------------
1. rows are exactly 72, numbered 1..72 in order.
2. each term name appears exactly 3 consecutive times.
3. the term sequence equals `k_term_names` (read out of main/nest_season.c)
   walked cyclically - this is the drift guard against the two files diverging.
4. every character of every 候名 is in the font's symbol set, i.e. it will
   render instead of showing a tofu box (G14 / T14 follow-through).

Any failure exits non-zero and writes nothing.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / "scripts" / "microseason_72.txt"
TERM_NAMES_C = ROOT / "main" / "nest_season.c"
SYMBOLS = ROOT / "scripts" / "nest_font_16_symbols.txt"
OUT = ROOT / "main" / "nest_season_microseason_table.h"

COUNT = 72
PER_TERM = 3


def fail(msg: str) -> None:
    sys.exit(f"生成失败：{msg}")


def read_terms(path: Path) -> list[str]:
    """The 24 term names, in the order nest_season uses them."""
    src = path.read_text(encoding="utf-8")
    m = re.search(r"k_term_names\[NEST_SEASON_TERM_COUNT\]\s*=\s*\{(.*?)\};", src, re.S)
    if not m:
        fail(f"无法从 {path.name} 里解析 k_term_names（数组声明变了？）")
    terms = re.findall(r'"([^"]+)"', m.group(1))
    if len(terms) != 24:
        fail(f"k_term_names 应有 24 项，实际 {len(terms)} 项")
    return terms


def read_rows(path: Path) -> list[tuple[int, str, str]]:
    rows: list[tuple[int, str, str]] = []
    for line in path.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split("\t")
        if len(parts) != 3:
            fail(f"{path.name} 第 {len(rows) + 1} 条数据格式错误（需 TAB 三列）：{line!r}")
        rows.append((int(parts[0]), parts[1], parts[2]))
    return rows


def read_symbols(path: Path) -> set[str]:
    """The font's symbol set: the generator input of nest_font_16.c, plus the
    forced 0x20-0x7E range (see scripts/gen_nest_font_16.sh)."""
    chars: set[str] = set()
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("#"):
            continue
        chars.update(ch for ch in line if ch not in "\r\n")
    chars.update(chr(c) for c in range(0x20, 0x7F))
    return chars


def main() -> int:
    terms = read_terms(TERM_NAMES_C)
    rows = read_rows(SOURCE)

    # --- 1. count and numbering -------------------------------------------
    if len(rows) != COUNT:
        fail(f"{SOURCE.name} 应为 {COUNT} 行，实际 {len(rows)} 行")
    for expected, (idx, _, _) in enumerate(rows, start=1):
        if idx != expected:
            fail(f"序号不连续：第 {expected} 行写的是 {idx}")

    # --- 2. three consecutive rows per term, in cyclic term order ---------
    seq = [term for _, term, _ in rows]
    for i in range(0, COUNT, PER_TERM):
        group = seq[i:i + PER_TERM]
        if len(set(group)) != 1:
            fail(f"第 {i + 1}-{i + PER_TERM} 行不是同一个节气：{group}")

    order = seq[0::PER_TERM]           # the 24 term names as the file lists them
    if len(order) != 24:
        fail(f"按 3 行一组应得 24 个节气，实际 {len(order)}")
    if len(set(order)) != 24:
        fail("候名表里有重复节气")
    start = terms.index(order[0]) if order[0] in terms else None
    if start is None:
        fail(f"候名表首行节气 {order[0]!r} 不在 nest_season 的节气表里")
    # walk nest_season cyclically from that start and require an exact match
    cyclic = [terms[(start + i) % len(terms)] for i in range(len(terms))]
    if order != cyclic:
        for i, (a, b) in enumerate(zip(order, cyclic)):
            if a != b:
                fail(f"第 {i + 1} 组的节气是 {a}，但 nest_season 顺序里应为 {b}"
                     f"（外圈/内圈起点差 {start * PER_TERM} 个候索引）")
        fail("候名表节气顺序与 nest_season 不一致")

    rotation = start * PER_TERM

    # --- 3. map each row onto nest_season's microseason index -------------
    names = [""] * COUNT
    origin = [""] * COUNT           # for the emitted per-entry comment
    for pos, (_, term, name) in enumerate(rows):
        sub = pos % PER_TERM
        ms = terms.index(term) * PER_TERM + sub
        if names[ms]:
            fail(f"候索引 {ms} 被写入了两次")
        names[ms] = name
        origin[ms] = f"{term}{'一二三'[sub]}候"
    if any(not n for n in names):
        fail("候索引有空洞，映射不完整")

    # --- 4. every glyph must exist in the font ----------------------------
    allowed = read_symbols(SYMBOLS)
    missing: dict[str, list[str]] = {}
    for ms, name in enumerate(names):
        for ch in name:
            if ch not in allowed:
                missing.setdefault(ch, []).append(f"{ms:02d} {origin[ms]}·{name}")
    if missing:
        for ch, where in sorted(missing.items(), key=lambda kv: ord(kv[0])):
            print(f"  缺字 U+{ord(ch):04X} {ch}  {where[0]}", file=sys.stderr)
        fail("候名用字不在字库符号集里——会显示成豆腐块。"
             "先跑 scripts/audit_font_glyphs.py --fix 并重新生成字库，再重跑本脚本")

    # --- emit -------------------------------------------------------------
    lines: list[str] = []
    a = lines.append
    a("/* GENERATED FILE - DO NOT EDIT.")
    a(" *")
    a(" * Source: scripts/gen_microseason_table.py")
    a(" * Data:   scripts/microseason_72.txt   <- the single source of truth")
    a(" *")
    a(f" * Layout: k_nest_season_microseason_names[{COUNT}], indexed by")
    a(" * nest_season_state_t.microseason (0..71), i.e. 小寒初候 first.")
    a(" *")
    a(f" * The 72 rows of the source file start at 立春 instead (classical order),")
    a(f" * so they are rotated by {rotation} indices here. The generator proves the")
    a(" * rotation by walking nest_season's own term table - see its docstring.")
    a(" *")
    a(" * Every name below is verified to be renderable with the current")
    a(" * nest_font_16 glyph set (G14 / T14).")
    a(" */")
    a("")
    a("#pragma once")
    a("")
    a("#include <stdint.h>")
    a("")
    a(f"#define NEST_SEASON_MICROSEASON_TABLE_COUNT {COUNT}")
    a("")
    a(f"static const char *const k_nest_season_microseason_names[NEST_SEASON_MICROSEASON_TABLE_COUNT] = {{")
    for ms, name in enumerate(names):
        a(f'    "{name}",  /* {ms:02d}  {origin[ms]} */')
    a("};")
    a("")

    OUT.write_text("\n".join(lines), encoding="utf-8")
    print(f"已写出 {OUT.relative_to(ROOT)}（{COUNT} 条候名，轮转 {rotation} 个索引）")
    print(f"  抽查  惊蛰三候 -> 索引 {terms.index('惊蛰') * PER_TERM + 2} = {names[terms.index('惊蛰') * PER_TERM + 2]}")
    print(f"        小寒初候 -> 索引 0 = {names[0]}")
    print(f"        大寒三候 -> 索引 {terms.index('大寒') * PER_TERM + 2} = {names[terms.index('大寒') * PER_TERM + 2]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
