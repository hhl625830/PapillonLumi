#!/usr/bin/env python3
"""Collapse duplicate build entries in docs/FIRMWARE_RELEASES.md.

Why this exists
---------------
``scripts/build_v6_0_2.sh --release`` inserts a ``###`` section after
``## 发版历史``. Verification builds do not: they report the previous
version_code and are not releases, so logging them would claim releases that
never happened.

This tool exists for what is left over — a log that already accumulated
duplicates before the split, or a commit released twice. All but the newest
section are noise: the OTA manifest only ever points at the newest .bin, so
the older version_codes were superseded.

Grouping key is ``(version_name, git_sha)``, NOT version_name alone. Two
builds of the same semantic version from *different* commits are genuinely
different firmware and must stay as two entries.

Safety
------
* Default is dry-run. Nothing is written without ``--write``.
* Within a group the *metadata* comes from the highest version_code (that is
  the build whose .bin the OTA manifest actually points at), while the *body*
  comes from whichever member has the richest substantive text. A member whose
  body is a subset of that richest body is safe to drop — this is the common
  case: release notes are hand-written once, then every rebuild of the same
  commit appends only auto-generated placeholder lines.
* If two members carry genuinely different hand-written notes, neither is a
  subset of the other and the group is reported as NEEDS REVIEW and left
  alone.
* "Substantive" excludes the four metadata lines, the ``---`` rule, and the
  auto-generated placeholder / ``git log`` lines the build script emits.
* ``--write`` is guarded by a backup whose strategy is ``auto`` by default:
  if the log is tracked by git, no ``.bak`` is written (git already holds a
  recoverable copy, and a stray timestamped file would clutter ``git status``
  every build); otherwise a ``*.bak-YYYYMMDD-HHMM`` sibling is created.
  Force either behaviour with ``--backup`` / ``--no-backup``.

Usage
-----
    python3 scripts/merge_release_log.py                # dry-run
    python3 scripts/merge_release_log.py --write        # apply
    python3 scripts/merge_release_log.py --write -q     # apply, summary only
"""

from __future__ import annotations

import argparse
import datetime as _dt
import re
import shutil
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
LOG_PATH = REPO_ROOT / "docs" / "FIRMWARE_RELEASES.md"

HEADING_RE = re.compile(r"^### v(?P<ver>\d+\.\d+\.\d+)\s+\(version_code = (?P<code>\d+)\)\s+·\s+(?P<date>\S+)")
GIT_RE = re.compile(r"^- \*\*git:\*\*\s+`(?P<sha>[^`]+)`")

# Lines the build script writes by itself. They carry no information a human
# added, so they must not block a collapse.
AUTO_BODY_RES = (
    re.compile(r"^- 本次构建未检测到新的 Git 提交"),
    re.compile(r"^- 自动生成的固件构建记录"),
    re.compile(r"^- (build|feat|fix|chore|docs|refactor|perf|test|style|merge)\b.*\(\w{7,8}\)$"),
)
META_PREFIXES = (
    "- **git:**",
    "- **SHA256:**",
    "- **size:**",
    "- **build:**",
    # Written by this tool. Must count as metadata, otherwise each collapse
    # treats the previous note as hand-written prose and stacks a new one on
    # top of it.
    "- **重复构建:**",
)
REBUILD_NOTE_RE = re.compile(r"^- \*\*重复构建:\*\*")
# The build ordinal as recorded by build_v6_0_2.sh --release:
#   - **build:**  `2026-09-16T01:35:39Z` (UTC)  ·  build 71
BUILD_ORDINAL_RE = re.compile(r"·\s*build\s+(\d+)")


def parse(text: str):
    """Split the log into (header_lines, entries, tail_lines).

    ``entries`` is a list of dicts in file order (newest first).
    """
    lines = text.split("\n")
    header: list[str] = []
    entries: list[dict] = []
    tail: list[str] = []
    cur: dict | None = None

    for line in lines:
        m = HEADING_RE.match(line)
        if m:
            if cur is not None:
                entries.append(cur)
            cur = {
                "ver": m.group("ver"),
                "code": int(m.group("code")),
                "date": m.group("date"),
                "sha": "",
                "lines": [line],
            }
            continue
        if cur is None:
            header.append(line)
            continue
        g = GIT_RE.match(line)
        if g and not cur["sha"]:
            cur["sha"] = g.group("sha")
        cur["lines"].append(line)

    if cur is not None:
        entries.append(cur)

    # Trailing lines after the final section belong to the tail, not the entry.
    if entries:
        last = entries[-1]["lines"]
        while last and last[-1].strip() == "":
            tail.insert(0, last.pop())
        while last and last[-1].strip() == "---":
            tail.insert(0, last.pop())
            while last and last[-1].strip() == "":
                tail.insert(0, last.pop())
    return header, entries, tail


def substantive(lines: list[str]) -> list[str]:
    """Body lines that a human might have written."""
    out = []
    for line in lines[1:]:  # skip the heading
        s = line.strip()
        if not s or s == "---":
            continue
        if s.startswith(META_PREFIXES):
            continue
        if any(rx.match(s) for rx in AUTO_BODY_RES):
            continue
        out.append(s)
    return out


def strip_trailing_rule(lines: list[str]) -> list[str]:
    out = list(lines)
    while out and out[-1].strip() in ("", "---"):
        out.pop()
    return out


def plan(entries: list[dict]):
    """Group by (version_name, git_sha); newest entry in the group wins."""
    groups: dict[tuple[str, str], list[dict]] = {}
    order: list[tuple[str, str]] = []
    for e in entries:
        key = (e["ver"], e["sha"])
        if key not in groups:
            groups[key] = []
            order.append(key)
        groups[key].append(e)

    actions = []
    for key in order:
        members = groups[key]
        if len(members) < 2:
            continue
        # Metadata keeper: the build that actually shipped.
        keeper = max(members, key=lambda e: e["code"])
        # Body donor: whoever has the most hand-written text.
        donor = max(members, key=lambda e: (len(substantive(e["lines"])), e["code"]))
        donor_body = set(substantive(donor["lines"]))
        conflicts = [e for e in members if not set(substantive(e["lines"])).issubset(donor_body)]
        actions.append(
            {
                "key": key,
                "keeper": keeper,
                "donor": donor,
                "dropped": sorted([e for e in members if e is not keeper], key=lambda e: -e["code"]),
                "conflicts": conflicts,
                "auto": not conflicts,
            }
        )
    return actions


def apply_merge(header, entries, tail, actions):
    auto = {id(a["keeper"]): a for a in actions if a["auto"]}
    out = list(header)
    blocks = []
    for e in entries:
        action = auto.get(id(e))
        if action is None and any(id(e) == id(d) for a in actions if a["auto"] for d in a["dropped"]):
            continue
        lines = strip_rebuild_notes(rebuild_keeper(action)) if action else strip_trailing_rule(e["lines"])
        if action is not None:
            others = sorted(
                b for b in (build_ordinal_of(d) for d in action["dropped"]) if b is not None
            )
            if others:
                keep_build = build_ordinal_of(e)
                here = f"，本条 build {keep_build}" if keep_build is not None else ""
                note = (
                    "- **重复构建:** 同一 commit 另建过 build "
                    + ", ".join(str(b) for b in others)
                    + f"（共 {len(others) + 1} 次{here}）"
                )
                lines = insert_after_meta(lines, note)
        blocks.append(lines)

    for i, block in enumerate(blocks):
        out.extend(block)
        out.append("")
        if i != len(blocks) - 1:
            out.append("---")
            out.append("")
    if tail:
        out.extend(tail)
    return "\n".join(out).rstrip("\n") + "\n"


def rebuild_keeper(action: dict) -> list[str]:
    """Keeper's metadata + the group's richest body.

    Metadata (git/SHA256/size/build) must come from the highest version_code
    because that is the artifact the OTA manifest serves. The body comes from
    the donor, so hand-written notes authored on an earlier rebuild of the
    same commit survive the collapse.
    """
    keeper, donor = action["keeper"], action["donor"]
    if donor is keeper:
        return strip_trailing_rule(keeper["lines"])

    meta = [l for l in keeper["lines"] if l.strip().startswith(META_PREFIXES)]
    if len(meta) < 4:
        return strip_trailing_rule(keeper["lines"])

    body = [l for l in donor["lines"][1:] if not l.strip().startswith(META_PREFIXES)]
    while body and body[0].strip() == "":
        body.pop(0)
    return strip_trailing_rule([keeper["lines"][0], ""] + meta + body)


def git_tracks(path: Path) -> bool:
    """True when the log is committed to git, so git itself is the backup."""
    try:
        r = subprocess.run(
            ["git", "-C", str(path.parent), "ls-files", "--error-unmatch", path.name],
            capture_output=True,
            text=True,
        )
    except OSError:
        return False
    return r.returncode == 0


def build_ordinal_of(entry: dict) -> int | None:
    """The build ordinal recorded in the entry's metadata, if present.

    Needed because the 'rebuilt N times' note must enumerate *builds*, not
    version_codes: since the two counters were split, the entries being
    collapsed routinely share one version_code (a release record and the
    historical build-numbered record it supersedes), so diffing version_codes
    yields an empty list.
    """
    for line in entry["lines"]:
        m = BUILD_ORDINAL_RE.search(line)
        if m:
            return int(m.group(1))
    return None


def strip_rebuild_notes(lines: list[str]) -> list[str]:
    return [l for l in lines if not REBUILD_NOTE_RE.match(l.strip())]


def insert_after_meta(lines: list[str], note: str) -> list[str]:
    """Put the duplicate-build note right after the four metadata lines."""
    idx = 0
    for i, line in enumerate(lines):
        if line.strip().startswith(META_PREFIXES):
            idx = i + 1
    out = lines[:idx] + [note]
    # Markdown needs a blank line before the next block, but only if the next
    # line is not already blank.
    if idx < len(lines) and lines[idx].strip() != "":
        out.append("")
    return out + lines[idx:]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--write", action="store_true", help="actually rewrite the log (default is dry-run)")
    ap.add_argument("-q", "--quiet", action="store_true", help="only print the summary line")
    ap.add_argument("log", nargs="?", default=str(LOG_PATH), help="log file to process (default: docs/FIRMWARE_RELEASES.md)")
    bgrp = ap.add_mutually_exclusive_group()
    bgrp.add_argument("--backup", dest="backup", action="store_true", default=None,
                      help="always write a *.bak-YYYYMMDD-HHMM sibling")
    bgrp.add_argument("--no-backup", dest="backup", action="store_false", default=None,
                      help="never write a backup (use when git or another VCS covers the file)")
    args = ap.parse_args()

    log_path = Path(args.log)
    if not log_path.exists():
        print(f"error: not found: {log_path}", file=sys.stderr)
        return 1

    original = log_path.read_text(encoding="utf-8")
    header, entries, tail = parse(original)
    actions = plan(entries)
    auto = [a for a in actions if a["auto"]]
    manual = [a for a in actions if not a["auto"]]
    removed = sum(len(a["dropped"]) for a in auto)

    if not args.quiet:
        if not actions:
            print("没有可合并的重复条目。")
            return 0
        print(f"条目总数 {len(entries)} → 合并后 {len(entries) - removed}\n")
        print("== 自动合并（正文一致，安全） ==")
        for a in auto:
            ver, sha = a["key"]
            codes = sorted([a["keeper"]["code"]] + [d["code"] for d in a["dropped"]])
            src = "" if a["donor"] is a["keeper"] else f"，正文取自 build {a['donor']['code']}"
            print(f"  v{ver}  {sha}   {len(codes)} 条 codes={codes}  →  保留 build {a['keeper']['code']}{src}")
        if manual:
            print("\n== NEEDS REVIEW（正文有差异，未自动合并，需人工判断） ==")
            for a in manual:
                ver, sha = a["key"]
                print(f"  v{ver}  {sha}   保留 build {a['keeper']['code']}，以下条目的正文不同：")
                for d in a["conflicts"]:
                    print(f"      build {d['code']}:")
                    for line in substantive(d["lines"]):
                        print(f"        {line[:90]}")

    if not args.write:
        print(f"\n[dry-run] 可折叠 {removed} 条" + (f"，{len(manual)} 组需人工处理" if manual else ""))
        print("[dry-run] 加 --write 才会落盘。")
        return 0

    if not auto:
        print("没有可自动合并的条目，文件未改动。")
        return 0

    do_backup = args.backup
    if do_backup is None:
        do_backup = not git_tracks(log_path)
        backup_note = "（git 已覆盖该文件，未写备份）" if not do_backup else ""
    else:
        backup_note = "（已按 --no-backup 跳过备份）" if not do_backup else ""

    backup = None
    if do_backup:
        stamp = _dt.datetime.now().strftime("%Y%m%d-%H%M")
        backup = log_path.with_suffix(f"{log_path.suffix}.bak-{stamp}")
        shutil.copy2(log_path, backup)

    merged = apply_merge(header, entries, tail, actions)
    log_path.write_text(merged, encoding="utf-8")

    tail_msg = f"，备份：{backup.name}" if backup is not None else backup_note
    print(f"已合并 {removed} 条 → {len(entries) - removed} 条{tail_msg}")
    if manual:
        print(f"注意：{len(manual)} 组正文有差异，已原样保留，请人工处理。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
