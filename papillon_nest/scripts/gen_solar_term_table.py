#!/usr/bin/env python3
"""Generate main/nest_season_table.h for PAPILLON Nest (task T08 / Batch D).

Run from anywhere:

    python3 scripts/gen_solar_term_table.py

What it emits
-------------
1. `k_nest_season_instant_utc[year][term][2]`
   24 solar-term instants per calendar year, 1900-2200 inclusive, expressed as
   UTC (day-of-year, minute-of-day). Product manual v2.0 SS6.9 asks for exactly
   this: "runtime table lookup, host-generated with the Meeus formula, 1900-2200
   table, formula fallback for boundary years".

2. `k_nest_season_anchor[term][param]`
   The 24 seasonal anchor values for the eight continuous nature parameters of
   manual SS6.3 (warmth / clarity / moisture / growth / activity / density /
   stillness / spread).

   IMPORTANT - these anchors are *derived*, not authored. The manual freezes the
   parameter names and the qualitative behaviour (summer is full, winter is
   still, autumn is clear, spring grows) but never assigns numbers. Rather than
   inventing 192 magic values we sample eight documented sinusoids of the sun's
   apparent longitude (below). If product later freezes real numbers, replace
   this one function - nothing else in the firmware has to change.

Solar-term model
----------------
Apparent solar longitude (Meeus, Astronomical Algorithms ch. 25, low accuracy
series, good to ~0.01 deg over 1900-2200):

    T   = (JD_TT - 2451545.0) / 36525
    L0  = 280.46646 + 36000.76983 T + 0.0003032 T^2          (mean longitude)
    M   = 357.52911 + 35999.05029 T - 0.0001537 T^2          (mean anomaly)
    C   = (1.914602 - 0.004817 T) sin M
        + (0.019993 - 0.000101 T) sin 2M
        + 0.000289 sin 3M                                    (equation of centre)
    O   = L0 + C                                             (true longitude)
    lam = O - 0.00569 - 0.00478 sin(125.04 - 1934.136 T)     (apparent)

A term fires when lam crosses a multiple of 15 deg, offset so that lam = 285 deg
is Xiaohan (SS6.4/SS6.5 ordering: the table is chronological inside a calendar
year, so it starts with Xiaohan in early January).

Delta T (TT - UT) uses the Espenak & Meeus polynomials; ignoring it would shift
every instant by roughly a minute, which is invisible at the interpolation scale
we care about (a term spans ~15 days) but is cheap to include.
"""

from __future__ import annotations

import math
import os
import sys

FIRST_YEAR = 1900
LAST_YEAR = 2200

# Solar longitude of each term, chronological inside one calendar year.
# 285 deg = Xiaohan (early Jan) ... 270 deg = Dongzhi (late Dec).
TERM_NAMES = [
    "小寒", "大寒", "立春", "雨水", "惊蛰", "春分",
    "清明", "谷雨", "立夏", "小满", "芒种", "夏至",
    "小暑", "大暑", "立秋", "处暑", "白露", "秋分",
    "寒露", "霜降", "立冬", "小雪", "大雪", "冬至",
]
TERM_LONGS = [(285.0 + 15.0 * i) % 360.0 for i in range(24)]

# Event class per term, from the eight microseason types in manual SS6.5.
# Keyed by the manual's own examples: Wake(惊蛰/春生) Bud(萌动/始生)
# Bloom(花开/虹见) Rain(雨水/谷雨) Fullness(夏至/盛夏) Clear(白露/寒露)
# Falling(霜降/黄落) Dormant(冬至/大寒).
TERM_EVENTS = [
    "DORMANT", "DORMANT", "WAKE", "RAIN", "WAKE", "BUD",
    "BLOOM", "RAIN", "BUD", "BUD", "BUD", "FULLNESS",
    "FULLNESS", "FULLNESS", "CLEAR", "CLEAR", "CLEAR", "CLEAR",
    "CLEAR", "FALLING", "FALLING", "FALLING", "DORMANT", "DORMANT",
]

OBLIQUITY = 23.44  # deg, obliquity of the ecliptic (J2000 mean)


def delta_t_seconds(year: float) -> float:
    """TT - UT in seconds (Espenak & Meeus polynomials)."""
    t = year - 2000.0
    if year < 2005.0:
        u = (year - 1820.0) / 100.0
        return -20.0 + 32.0 * u * u
    if year < 2050.0:
        return 62.92 + 0.32217 * t + 0.005589 * t * t
    # 2050-2150 polynomial; extended to 2200 as a documented extrapolation.
    u = (year - 1820.0) / 100.0
    return -20.0 + 32.0 * u * u - 0.5628 * (2150.0 - year)


def julian_day(year: int, month: int, day_float: float) -> float:
    """Gregorian date (UT) -> Julian Day. day_float may carry a fraction."""
    if month <= 2:
        year -= 1
        month += 12
    a = year // 100
    b = 2 - a + a // 4
    return (
        math.floor(365.25 * (year + 4716))
        + math.floor(30.6001 * (month + 1))
        + day_float
        + b
        - 1524.5
    )


def year_start_jd(year: int) -> float:
    return julian_day(year, 1, 1.0)


def solar_longitude(jd_tt: float) -> float:
    """Apparent solar longitude in degrees, [0, 360)."""
    t = (jd_tt - 2451545.0) / 36525.0
    l0 = 280.46646 + 36000.76983 * t + 0.0003032 * t * t
    m = math.radians(357.52911 + 35999.05029 * t - 0.0001537 * t * t)
    c = (
        (1.914602 - 0.004817 * t) * math.sin(m)
        + (0.019993 - 0.000101 * t) * math.sin(2.0 * m)
        + 0.000289 * math.sin(3.0 * m)
    )
    omega = math.radians(125.04 - 1934.136 * t)
    lam = l0 + c - 0.00569 - 0.00478 * math.sin(omega)
    return lam % 360.0


def term_instant(year: int, target_longitude: float) -> float:
    """Julian Day (UT) at which the sun reaches `target_longitude`."""
    # First pass: walk forward from 1 Jan using the mean daily motion.
    jd = year_start_jd(year)
    dt_year = year + 0.5
    lam0 = solar_longitude(jd + delta_t_seconds(dt_year) / 86400.0)
    delta = (target_longitude - lam0) % 360.0
    jd += delta / 0.985647  # mean tropical motion, deg/day

    # Newton refine on a numerical derivative.
    for _ in range(6):
        dt = delta_t_seconds(year + (jd - year_start_jd(year)) / 365.25) / 86400.0
        lam = solar_longitude(jd + dt)
        err = (target_longitude - lam + 180.0) % 360.0 - 180.0
        if abs(err) < 1e-9:
            break
        h = 1.0 / 24.0
        dt2 = delta_t_seconds(year + (jd + h - year_start_jd(year)) / 365.25) / 86400.0
        lam2 = solar_longitude(jd + h + dt2)
        rate = ((lam2 - lam + 180.0) % 360.0 - 180.0) / h  # deg/day
        jd += err / rate
    return jd


def solar_declination(longitude_deg: float) -> float:
    return math.degrees(
        math.asin(math.sin(math.radians(OBLIQUITY)) * math.sin(math.radians(longitude_deg)))
    )


def clamp255(value: float) -> int:
    return max(0, min(255, int(round(value))))


def anchors_for_term(index: int):
    """Eight continuous nature parameters for one solar term.

    Every parameter is a documented sinusoid of the sun's apparent longitude
    `lam`, so the 24 anchors are samples of a continuous curve and the linear
    interpolation between them (manual SS6.4) cannot produce a visible step.

    warmth    peaks ~35 deg of ecliptic longitude after the solstice, i.e. in
              Dashu rather than Xiazhi: perceived heat lags insolation.
    activity  peaks in high summer.
    density   life density peaks around Xiazhi/Xiaoshu (manual SS6.6).
    growth    peaks in spring (Guyu) and bottoms out in autumn (Shuangjiang).
    moisture  peaks in the rainy season around Mangzhong.
    clarity   peaks in autumn (Bailu/Qiufen) with a secondary winter high.
    stillness peaks in winter (Xiaohan/Dahan).
    spread    light reaches furthest in high summer.
    """
    lam = TERM_LONGS[index]
    rad = math.radians

    # Perceived warmth: solar declination lagged by ~35 deg of ecliptic motion.
    decl_lag = solar_declination((lam - 35.0) % 360.0)
    warmth = 128.0 + 120.0 * (decl_lag / 23.44)
    activity = 128.0 + 110.0 * math.sin(rad(lam - 110.0))
    density = 128.0 + 110.0 * math.sin(rad(lam - 75.0))
    growth = 128.0 + 100.0 * math.cos(rad(lam - 30.0))
    moisture = 128.0 + 80.0 * math.cos(rad(lam - 75.0))
    clarity = 128.0 + 60.0 * math.cos(rad(lam - 180.0)) + 30.0 * math.cos(rad(lam - 270.0))
    stillness = 128.0 + 110.0 * math.cos(rad(lam - 285.0))
    spread = 128.0 + 90.0 * math.cos(rad(lam - 120.0))

    return [
        clamp255(warmth),
        clamp255(clarity),
        clamp255(moisture),
        clamp255(growth),
        clamp255(activity),
        clamp255(density),
        clamp255(stillness),
        clamp255(spread),
    ]


def generate() -> str:
    lines = []
    lines.append("/* GENERATED FILE - DO NOT EDIT.")
    lines.append(" *")
    lines.append(" * Source: scripts/gen_solar_term_table.py")
    lines.append(" * Coverage: %d-%d inclusive, 24 solar terms per year, UTC." % (FIRST_YEAR, LAST_YEAR))
    lines.append(" * Instants come from the Meeus low-accuracy apparent-solar-longitude")
    lines.append(" * series; anchors are documented sinusoids of that same longitude.")
    lines.append(" *")
    lines.append(" * Layout: k_nest_season_instant_utc[year_index][term] = "
                 "{ day_of_year, minute_of_day }.")
    lines.append(" */")
    lines.append("")
    lines.append("#pragma once")
    lines.append("")
    lines.append("#include <stdint.h>")
    lines.append("")
    lines.append("#define NEST_SEASON_TABLE_FIRST_YEAR %d" % FIRST_YEAR)
    lines.append("#define NEST_SEASON_TABLE_LAST_YEAR  %d" % LAST_YEAR)
    lines.append("#define NEST_SEASON_TABLE_YEARS      %d" % (LAST_YEAR - FIRST_YEAR + 1))
    lines.append("")
    lines.append("static const uint16_t k_nest_season_instant_utc"
                 "[NEST_SEASON_TABLE_YEARS][24][2] = {")

    for year in range(FIRST_YEAR, LAST_YEAR + 1):
        start = year_start_jd(year)
        rows = []
        for term in range(24):
            jd_ut = term_instant(year, TERM_LONGS[term])
            day_of_year = int(math.floor(jd_ut - start))
            minute_of_day = int(round((jd_ut - start - day_of_year) * 1440.0))
            if minute_of_day >= 1440:  # rounding at a day boundary
                minute_of_day -= 1440
                day_of_year += 1
            rows.append("    { %3d, %4d }" % (day_of_year, minute_of_day))
        lines.append("  {  /* %d */" % year)
        lines.append(",\n".join(rows))
        lines.append("  },")

    lines.append("};")
    lines.append("")
    lines.append("/* Anchor parameters per term, order:")

    lines.append(" * warmth, clarity, moisture, growth, activity, density, stillness, spread.")
    lines.append(" * Derived - see anchors_for_term() in the generator. */")
    lines.append("static const uint8_t k_nest_season_anchor[24][8] = {")
    for term in range(24):
        values = anchors_for_term(term)
        lines.append("    { %3d, %3d, %3d, %3d, %3d, %3d, %3d, %3d },  /* %s */"
                     % (*values, TERM_NAMES[term]))
    lines.append("};")
    lines.append("")
    return "\n".join(lines) + "\n"


def main() -> int:
    out_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "main")
    out_path = os.path.normpath(os.path.join(out_dir, "nest_season_table.h"))
    text = generate()
    with open(out_path, "w", encoding="utf-8") as handle:
        handle.write(text)
    print("wrote %s (%d bytes)" % (out_path, len(text.encode("utf-8"))))

    # Sanity print: 2026 terms, compared against the published civil calendar.
    for year in (2026,):
        start = year_start_jd(year)
        print("%d (UTC day-of-year / minute):" % year)
        for term in range(24):
            jd = term_instant(year, TERM_LONGS[term])
            doy = int(math.floor(jd - start))
            minute = int(round((jd - start - doy) * 1440.0))
            print("   %s  doy=%3d  %02d:%02d UTC"
                  % (TERM_NAMES[term], doy, minute // 60, minute % 60))
    return 0


if __name__ == "__main__":
    sys.exit(main())
