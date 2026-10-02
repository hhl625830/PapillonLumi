#!/usr/bin/env python3
"""Generate main/nest_lunar_table.h for PAPILLON Nest.

Run from anywhere:

    python3 scripts/gen_lunar_table.py

Prerequisite
------------
    pip install sxtwl        # 寿星天文历 (Shouxing), the de-facto reference
                             # implementation of GB/T 33661-2017《农历的编算和颁行》

Why a table and not a formula
-----------------------------
The lunar calendar is not a closed-form function of the Gregorian date: it is
defined by *observed* new moons (朔) and by which 中气 each month contains, and
GB/T 33661-2017 requires both instants to one second. A cheap series (Meeus'
mean new moon) is good to a couple of minutes, which is not enough on the days
where a 朔 or a 中气 lands near local midnight - exactly the days that decide a
month boundary or a leap month. So, exactly like scripts/gen_solar_term_table.py,
the arithmetic is done once, here, on the host, with an authoritative library,
and the firmware ships the result as data.

What it emits
-------------
`k_nest_lunar_year[]` - one record per lunar year 1900-2200:

    start_day   days from 1970-01-01 to the local (UTC+8) date of 正月初一
    months      12, or 13 in a year with a leap month
    leap_pos    1-based index of the leap month inside the month order,
                0 when the year has no leap month
    len[]       length in days (29 or 30) of each month, in order

Month *numbers* are not stored: they follow from the order and from leap_pos.
For ordered index k (1-based):
    leap_pos == 0      -> number = k
    k <   leap_pos     -> number = k
    k ==  leap_pos     -> number = leap_pos - 1, and the month is 闰
    k >   leap_pos     -> number = k - 1
(2025: 闰六月 is the 7th month in order, leap_pos = 7, number 6, leap.)

Coverage note: sxtwl's own conversion is used day by day, so the table is by
construction self-consistent with the library for every day in range.
"""

from __future__ import annotations

import datetime as dt
import os

import sxtwl

FIRST_YEAR = 1900
LAST_YEAR = 2200

EPOCH = dt.date(1970, 1, 1)


def day_index(d: dt.date) -> int:
    return (d - EPOCH).days


def main() -> int:
    lunar = {}

    # 1900-01-01 is still 腊月 of lunar 1899, so the walk starts one partial year
    # early and simply ignores it; and it runs past 2200-12-31 until 正月初一 of
    # 2201 shows up, otherwise lunar 2200 would be truncated at its 冬月.
    start = dt.date(FIRST_YEAR, 1, 1)
    end = dt.date(LAST_YEAR + 2, 12, 31)
    one = dt.timedelta(days=1)

    prev_key = None
    d = start
    while d <= end:
        day = sxtwl.fromSolar(d.year, d.month, d.day)
        ly = day.getLunarYear()
        if ly > LAST_YEAR:
            break   # lunar year LAST_YEAR is now complete
        lm = day.getLunarMonth()
        leap = bool(day.isLunarLeap())
        key = (ly, lm, leap)
        if prev_key is None or key != prev_key:
            if ly < FIRST_YEAR:
                pass          # partial leading year, ignore
            elif ly in lunar:
                lunar[ly]["len"].append(1)
            else:
                if lm != 1 or leap:
                    raise SystemExit(f"lunar year {ly} starts at month {lm} leap={leap}")
                lunar[ly] = {"start_day": day_index(d), "len": [1]}
            prev_key = key
        else:
            if ly in lunar:
                lunar[ly]["len"][-1] += 1
        d += one

    # Leap position: the ordered index (1-based) of the month sxtwl marks 闰.
    for ly, rec in lunar.items():
        leap_pos = 0
        # Re-walk the year to read the leap flag per ordered month.
        cursor = EPOCH + dt.timedelta(days=rec["start_day"])
        idx = 0
        acc = 0
        while acc < sum(rec["len"]):
            day = sxtwl.fromSolar(cursor.year, cursor.month, cursor.day)
            if day.isLunarLeap():
                leap_pos = idx + 1
                break
            acc += rec["len"][idx]
            cursor += dt.timedelta(days=rec["len"][idx])
            idx += 1
        rec["leap_pos"] = leap_pos

    years = sorted(lunar)
    if years[0] != FIRST_YEAR or years[-1] != LAST_YEAR:
        raise SystemExit(f"unexpected lunar year range {years[0]}..{years[-1]}")

    out = []
    out.append("/* GENERATED FILE - DO NOT EDIT.")
    out.append(" *")
    out.append(" * Source: scripts/gen_lunar_table.py (sxtwl / GB-T 33661-2017)")
    out.append(f" * Coverage: lunar years {FIRST_YEAR}-{LAST_YEAR} inclusive, UTC+8 dates.")
    out.append(" *")
    out.append(" * start_day: days from 1970-01-01 to the local date of 正月初一.")
    out.append(" * leap_pos:  1-based index of the leap month in the month order, 0 = none.")
    out.append(" * len[]:     days in each month (29 or 30), in order; month numbers")
    out.append(" *            follow from the order and leap_pos - see the generator.")
    out.append(" */")
    out.append("")
    out.append("#pragma once")
    out.append("")
    out.append("#include <stdint.h>")
    out.append("")
    out.append(f"#define NEST_LUNAR_TABLE_FIRST_YEAR {FIRST_YEAR}")
    out.append(f"#define NEST_LUNAR_TABLE_LAST_YEAR  {LAST_YEAR}")
    out.append(f"#define NEST_LUNAR_TABLE_YEARS      {len(years)}")
    out.append("")
    out.append("typedef struct {")
    out.append("    int32_t  start_day;")
    out.append("    uint8_t  months;")
    out.append("    uint8_t  leap_pos;")
    out.append("    uint8_t  len[13];")
    out.append("} nest_lunar_year_t;")
    out.append("")
    out.append("static const nest_lunar_year_t k_nest_lunar_year[NEST_LUNAR_TABLE_YEARS] = {")
    for ly in years:
        rec = lunar[ly]
        lens = rec["len"]
        assert len(lens) in (12, 13), (ly, len(lens))
        for L in lens:
            if L not in (29, 30):
                raise SystemExit(f"lunar year {ly} has a {L}-day month")
        padded = lens + [0] * (13 - len(lens))
        body = ", ".join(f"{v:2d}" for v in padded)
        out.append(f"  {{ {rec['start_day']:6d}, {len(lens):2d}, {rec['leap_pos']:2d}, "
                   f"{{ {body} }} }},  /* {ly} */")
    out.append("};")
    out.append("")

    path = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                        "..", "main", "nest_lunar_table.h")
    with open(path, "w", encoding="utf-8") as fh:
        fh.write("\n".join(out))

    leap_years = [ly for ly in years if lunar[ly]["leap_pos"]]
    print(f"wrote {os.path.normpath(path)}")
    print(f"lunar years: {len(years)}  leap years: {len(leap_years)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
