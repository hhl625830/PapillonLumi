/* Host unit test for nest_lunar - 农历 date lookup.
 *
 * Compiles the *same* translation unit that ships in the firmware, with no
 * ESP-IDF and no board:

 *   cc -std=c11 -Wall -Wextra -Werror -I main \
 *      scripts/test_nest_lunar.c main/nest_lunar.c -o /tmp/test_nest_lunar
 *
 * Why it exists: the NATURE screen shows 农历 dates, and a lunar calendar is the
 * one thing in this firmware that cannot be checked by reasoning - a leap month
 * or a 朔 near midnight is decided by astronomy, not by code. The vectors below
 * were produced by scripts/gen_lunar_table.py's own source of truth (sxtwl,
 * GB/T 33661-2017), so this test is "does the firmware's table reader agree
 * with the library that generated the table", plus:
 *   1. leap months land on the right month number (1944 闰四月, 2025 闰六月,
 *      2055 闰六月)
 *   2. the timezone shift is applied (a UTC lookup would be a day early on
 *      every 朔 before 08:00 Beijing)
 *   3. out-of-range instants are refused instead of wrapping
 */

#include <stdio.h>
#include <string.h>

#include "nest_lunar.h"

static int failures;

#define CHECK(cond, ...)                              \
    do {                                              \
        if (!(cond)) {                                \
            ++failures;                               \
            printf("  FAIL: ");                       \
            printf(__VA_ARGS__);                      \
            printf("\n");                             \
        }                                             \
    } while (0)

/* UTC midnight of the listed Gregorian date, Beijing offset applied inside the
 * module - so the expected string is the lunar date of that Beijing day. */
static const struct {
    time_t      utc;
    const char *expect;
} k_vectors[] = {
    { -2206396800, "正月初一" },  /* 1900-01-31 */
    { -1784419200, "五月十二" },  /* 1913-06-16 */
    { -1662249600, "三月初十" },  /* 1917-04-30 */
    { -1552176000, "九月十四" },  /* 1920-10-25 */
    { -1539648000, "二月初十" },  /* 1921-03-19 */
    { -1417910400, "正月初三" },  /* 1925-01-26 */
    { -1388707200, "冬月十五" },  /* 1925-12-30 */
    { -1235692800, "九月十五" },  /* 1930-11-05 */
    { -1181779200, "六月十八" },  /* 1932-07-21 */
    { -1143072000, "八月廿三" },  /* 1933-10-12 */
    {  -807062400, "闰四月十五" },  /* 1944-06-05 */
    {  -500688000, "正月十七" },  /* 1954-02-19 */
    {   222307200, "冬月廿八" },  /* 1977-01-17 */
    {   319075200, "腊月廿五" },  /* 1980-02-11 */
    {   516412800, "四月初六" },  /* 1986-05-14 */
    {   946684800, "冬月廿五" },  /* 2000-01-01 */
    {  1458259200, "二月初十" },  /* 2016-03-18 */
    {  1579910400, "正月初一" },  /* 2020-01-25 */
    {  1738108800, "正月初一" },  /* 2025-01-29 */
    {  1754006400, "闰六月初八" },  /* 2025-08-01 */
    {  1756080000, "七月初三" },  /* 2025-08-25 */
    {  1766188800, "冬月初一" },  /* 2025-12-20 */
    {  1767225600, "冬月十三" },  /* 2026-01-01 */
    {  1771286400, "正月初一" },  /* 2026-02-17 */
    {  1790899200, "八月廿二" },  /* 2026-10-02 */
    {  1798675200, "冬月廿三" },  /* 2026-12-31 */
    {  1932249600, "三月初四" },  /* 2031-03-26 */
    {  1988150400, "腊月初一" },  /* 2033-01-01 */
    {  2262211200, "八月十三" },  /* 2041-09-08 */
    {  2526595200, "正月初二" },  /* 2050-01-24 */
    {  2598480000, "四月初七" },  /* 2052-05-05 */
    {  2701814400, "闰六月廿二" },  /* 2055-08-14 */
    {  3537475200, "正月初八" },  /* 2082-02-05 */
    {  3859660800, "三月十六" },  /* 2092-04-22 */
    {  4031337600, "八月廿五" },  /* 2097-09-30 */
    {  4194547200, "十月廿三" },  /* 2102-12-03 */
    {  4390848000, "正月廿二" },  /* 2109-02-21 */
    {  5162572800, "七月初六" },  /* 2133-08-06 */
    {  7091625600, "八月初八" },  /* 2194-09-22 */
    {  7154784000, "八月初一" },  /* 2196-09-22 */
};

int main(void)
{
    for (size_t i = 0; i < sizeof(k_vectors) / sizeof(k_vectors[0]); ++i) {
        nest_lunar_date_t d;
        char text[NEST_LUNAR_TEXT_MAX];
        const bool ok = nest_lunar_from_utc(k_vectors[i].utc, 480, &d);
        CHECK(ok, "vector %zu: lookup failed", i);
        if (!ok) {
            continue;
        }
        (void)nest_lunar_format(&d, text, sizeof(text));
        CHECK(strcmp(text, k_vectors[i].expect) == 0,
              "vector %zu: got \"%s\", want \"%s\"", i, text, k_vectors[i].expect);
    }

    /* The timezone matters: 2026-02-16 20:00 UTC is already 正月初一 in Beijing
     * (04:00 on the 17th, 春节) while UTC is still on the 16th - the last day of
     * a 29-day 腊月. A UTC-day lookup would show the wrong date for a whole day. */
    {
        nest_lunar_date_t bj;
        nest_lunar_date_t ut;
        const time_t t = 1771286400 - 4 * 3600; /* 2026-02-16 20:00 UTC */
        CHECK(nest_lunar_from_utc(t, 480, &bj), "bj lookup failed");
        CHECK(nest_lunar_from_utc(t, 0, &ut), "utc lookup failed");
        CHECK(bj.month == 1 && bj.day == 1, "Beijing: %d/%d, want 1/1", bj.month, bj.day);
        CHECK(ut.month == 12 && ut.day == 29, "UTC: %d/%d, want 12/29", ut.month, ut.day);
    }

    /* Out of range: before lunar 1900 and after the end of lunar 2200. */
    {
        nest_lunar_date_t d;
        CHECK(!nest_lunar_from_utc(-2206396800 - 86400 * 40, 480, &d), "pre-1900 must fail");
        CHECK(!nest_lunar_from_utc(7300000000, 480, &d), "post-2200 must fail");
    }

    printf(failures ? "nest_lunar: %d FAILURE(S)\n" : "nest_lunar: all checks passed\n", failures);
    return failures ? 1 : 0;
}
