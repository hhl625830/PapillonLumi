#include "nest_lunar.h"

/* L2 SERVICE: Chinese lunar calendar (农历) - table lookup + rendering.
 *
 * The calendar itself is not computed here: every month length and every leap
 * month in main/nest_lunar_table.h was produced on the host by
 * scripts/gen_lunar_table.py with sxtwl (GB/T 33661-2017). This file is the
 * small, branch-light reader that turns "seconds since the epoch" into
 * "八月廿二" without pulling in any astronomy - the same split nest_season
 * uses for solar terms, and for the same reason: a 240 MHz Cortex-M with
 * 8 MB PSRAM should not be integrating lunar theory to draw a date.
 *
 * The only non-trivial part is the timezone: 农历 days are Beijing days. A
 * lunar month starts at 朔 in China time, so a UTC-day lookup would be off by
 * one on every 朔 that falls between 00:00 and 08:00 Beijing - which is
 * roughly one month in three.
 */

#include <stdio.h>

#include "nest_lunar_table.h"

#define SECONDS_PER_DAY 86400

/* C's / truncates toward zero; a day index needs floor (both operands can be
 * negative: the table starts in 1900, i.e. before the 1970 epoch). */
static int32_t floor_div(int64_t a, int32_t b)
{
    int64_t q = a / b;
    if ((a % b) != 0 && ((a < 0) != (b < 0))) {
        q -= 1;
    }
    return (int32_t)q;
}

/* Greatest index whose 正月初一 is on or before `local_day`, or -1. The table
 * is 301 entries and this runs a handful of times a day, so a linear scan is
 * cheaper than the branch predictor a binary search would cost. */
static int find_year_index(int32_t local_day)
{
    if (local_day < k_nest_lunar_year[0].start_day) {
        return -1;
    }
    int found = -1;
    for (int i = 0; i < NEST_LUNAR_TABLE_YEARS; ++i) {
        if (k_nest_lunar_year[i].start_day <= local_day) {
            found = i;
        } else {
            break;
        }
    }
    return found;
}

bool nest_lunar_from_utc(time_t utc_seconds, int32_t tz_minutes, nest_lunar_date_t *out)
{
    if (!out) {
        return false;
    }
    const int32_t local_day = floor_div((int64_t)utc_seconds + (int64_t)tz_minutes * 60,
                                        SECONDS_PER_DAY);
    const int yi = find_year_index(local_day);
    if (yi < 0) {
        return false;
    }

    const nest_lunar_year_t *y = &k_nest_lunar_year[yi];
    int32_t offset = local_day - y->start_day;

    int slot = -1;
    for (int k = 0; k < y->months; ++k) {
        if (offset < y->len[k]) {
            slot = k;
            break;
        }
        offset -= y->len[k];
    }
    if (slot < 0) {
        return false; /* past the end of the table's last lunar year */
    }

    /* Month number from the order and the leap slot (see the generator):
     * the leap month repeats the number of the month before it, and every
     * month after it shifts down by one. */
    const int k1 = slot + 1; /* 1-based */
    int month;
    bool leap = false;
    if (y->leap_pos == 0) {
        month = k1;
    } else if (k1 < y->leap_pos) {
        month = k1;
    } else if (k1 == y->leap_pos) {
        month = k1 - 1;
        leap = true;
    } else {
        month = k1 - 1;
    }

    out->year = NEST_LUNAR_TABLE_FIRST_YEAR + yi;
    out->month = month;
    out->day = (int)offset + 1;
    out->leap = leap;
    return true;
}

/* 正/冬/腊 rather than 一/十一/十二: it is how the month is written on a
 * Chinese calendar, and it keeps every month name two glyphs wide. */
static const char *const k_month_name[12] = {
    "正", "二", "三", "四", "五", "六", "七", "八", "九", "十", "冬", "腊"
};
/* Indexed 1..9; index 0 is unused. */
static const char *const k_digit[10] = {
    "", "一", "二", "三", "四", "五", "六", "七", "八", "九"
};

const char *nest_lunar_format(const nest_lunar_date_t *date, char *buf, size_t size)
{
    if (!date || !buf || size == 0) {
        return NULL;
    }
    if (date->month < 1 || date->month > 12 || date->day < 1 || date->day > 30) {
        (void)snprintf(buf, size, "--");
        return buf;
    }

    const char *day;
    char day_buf[8];
    if (date->day == 10) {
        day = "初十";
    } else if (date->day == 20) {
        day = "二十";
    } else if (date->day == 30) {
        day = "三十";
    } else if (date->day < 10) {
        (void)snprintf(day_buf, sizeof(day_buf), "初%s", k_digit[date->day]);
        day = day_buf;
    } else if (date->day < 20) {
        (void)snprintf(day_buf, sizeof(day_buf), "十%s", k_digit[date->day - 10]);
        day = day_buf;
    } else {
        (void)snprintf(day_buf, sizeof(day_buf), "廿%s", k_digit[date->day - 20]);
        day = day_buf;
    }

    (void)snprintf(buf, size, "%s%s月%s", date->leap ? "闰" : "",
                   k_month_name[date->month - 1], day);
    return buf;
}
