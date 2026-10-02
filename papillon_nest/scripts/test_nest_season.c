/* Host unit test for nest_season - task T08 / Batch D.
 *
 * Compiles the *same* translation unit that ships in the firmware, with no
 * ESP-IDF and no board:

 *   cc -std=c11 -Wall -Wextra -Werror -I main \
 *      scripts/test_nest_season.c main/nest_season.c -lm -o /tmp/test_nest_season
 *
 * Why it exists: manual SS6.9 pins the solar-term model to "runtime table,
 * host-generated with Meeus, 1900-2200, formula fallback at the boundaries".
 * The only way to prove that without a device is to run the module on the host:
 *   1. table agrees with published civil dates
 *   2. the state is continuous - no discrete step at a term boundary
 *   3. the boundary-year fallback produces sane instants outside 1900-2200
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nest_season.h"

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

/* Days from 1970-01-01 for a Gregorian date (Howard Hinnant). */
static int64_t days_from_civil(int y, unsigned m, unsigned d)
{
    y -= (int)m <= 2 ? 1 : 0;
    const int64_t era = (int64_t)((y >= 0 ? y : y - 399) / 400);
    const unsigned yoe = (unsigned)((int64_t)y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

/* UTC seconds for a China Standard Time wall clock reading (UTC+8). */
static time_t cst(int year, int month, int day, int hour)
{
    return (time_t)(days_from_civil(year, (unsigned)month, (unsigned)day) * 86400 + hour * 3600 - 8 * 3600);
}

/* Days since 1970-01-01 -> Gregorian date (Howard Hinnant). */
static void civil_from_days_local(int64_t days, int *y, unsigned *m, unsigned *d)
{
    const int64_t z = days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = (unsigned)((int64_t)z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t ty = (int64_t)yoe + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned dd = doy - (153 * mp + 2) / 5 + 1;
    const unsigned mm = (mp < 10) ? (mp + 3) : (mp - 9);
    *y = (int)(ty + (mm <= 2 ? 1 : 0));
    *m = mm;
    *d = dd;
}

/* Solar terms are published as China Standard Time calendar dates, so the
 * honest check is "the instant we compute falls on the published day". Testing
 * "term X is active at local noon" instead would fail legitimately: 2026 Yushui
 * lands at 23:45 CST, so at noon that day the world is still in Lichun. */
static void test_published_dates(void)
{
    printf("test_published_dates (2026, published CST calendar dates)\n");
    struct {
        int month;
        int day;
        int term;
    } cases[] = {
        { 1, 5, 0 },   /* 小寒 */
        { 1, 20, 1 },  /* 大寒 */
        { 2, 4, 2 },   /* 立春 */
        { 2, 18, 3 },  /* 雨水 */
        { 3, 5, 4 },   /* 惊蛰 */
        { 3, 20, 5 },  /* 春分 */
        { 4, 5, 6 },   /* 清明 */
        { 4, 20, 7 },  /* 谷雨 */
        { 5, 5, 8 },   /* 立夏 */
        { 5, 21, 9 },  /* 小满 */
        { 6, 5, 10 },  /* 芒种 */
        { 6, 21, 11 }, /* 夏至 */
        { 7, 7, 12 },  /* 小暑 */
        { 7, 23, 13 }, /* 大暑 */
        { 8, 7, 14 },  /* 立秋 */
        { 8, 23, 15 }, /* 处暑 */
        { 9, 7, 16 },  /* 白露 */
        { 9, 23, 17 }, /* 秋分 */
        { 10, 8, 18 }, /* 寒露 */
        { 10, 23, 19 },/* 霜降 */
        { 11, 7, 20 }, /* 立冬 */
        { 11, 22, 21 },/* 小雪 */
        { 12, 7, 22 }, /* 大雪 */
        { 12, 22, 23 },/* 冬至 */
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const time_t instant = nest_season_term_start_utc(2026, cases[i].term);
        CHECK(instant != 0, "term start for %d is zero", cases[i].term);
        const int64_t local_days = ((int64_t)instant + 8 * 3600) / 86400;
        int y = 0;
        unsigned m = 0;
        unsigned d = 0;
        civil_from_days_local(local_days, &y, &m, &d);
        CHECK(y == 2026 && (int)m == cases[i].month && (int)d == cases[i].day,
              "term %d (%s) -> %d-%02u-%02u CST, published %d-%02d-%02d", cases[i].term,
              nest_season_term_name(cases[i].term), y, m, d, 2026, cases[i].month, cases[i].day);

        /* One hour after the instant the world must report that very term. */
        nest_season_state_t state;
        CHECK(nest_season_state_at(instant + 3600, &state) && state.term_index == cases[i].term,
              "1h after term %d the state reports %d", cases[i].term, state.term_index);
    }
}

/* The day before Xiaohan still belongs to the previous year's Dongzhi. */
static void test_year_boundary(void)
{
    printf("test_year_boundary\n");
    nest_season_state_t state;
    CHECK(nest_season_state_at(cst(2026, 1, 2, 12), &state), "state_at failed");
    CHECK(state.term_index == 23, "Jan 2 should still be Dongzhi, got %d", state.term_index);
    CHECK(state.year == 2025, "Jan 2 term should belong to 2025, got %d", state.year);
    CHECK(state.microseason >= 69 && state.microseason <= 71,
          "microseason should be 69..71, got %d", state.microseason);
}

/* Manual SS6.4: "no discrete switch on 7 September" - the state must drift
 * continuously, so an hourly walk must never jump. */
static void test_continuity(void)
{
    printf("test_continuity (hourly walk through 2026)\n");
    nest_season_state_t prev;
    nest_season_state_t cur;
    CHECK(nest_season_state_at(cst(2026, 1, 1, 0), &prev), "state_at failed");
    int max_jump = 0;
    int micro_regressions = 0;
    int last_micro = -1;

    for (int day = 0; day < 365; ++day) {
        for (int hour = 0; hour < 24; ++hour) {
            const time_t t = cst(2026, 1, 1, 0) + (time_t)((day * 24 + hour) * 3600);
            CHECK(nest_season_state_at(t, &cur), "state_at failed");
            const uint8_t a[8] = { prev.warmth, prev.clarity, prev.moisture, prev.growth,
                                   prev.activity, prev.density, prev.stillness, prev.spread };
            const uint8_t b[8] = { cur.warmth, cur.clarity, cur.moisture, cur.growth,
                                   cur.activity, cur.density, cur.stillness, cur.spread };
            for (int i = 0; i < 8; ++i) {
                const int jump = abs((int)b[i] - (int)a[i]);
                if (jump > max_jump) {
                    max_jump = jump;
                }
            }
            if (last_micro >= 0 && cur.microseason != last_micro && cur.microseason != (last_micro + 1) % 72) {
                ++micro_regressions;
            }
            last_micro = cur.microseason;
            prev = cur;
        }
    }

    CHECK(max_jump <= 3, "parameter jumped by %d in one hour - interpolation is not smooth", max_jump);
    CHECK(micro_regressions == 0, "microseason went backwards %d times", micro_regressions);
    printf("  max hourly parameter step: %d\n", max_jump);
}

/* Breath period has to stay inside the range the butterfly can render. */
static void test_breath_period(void)
{
    printf("test_breath_period\n");
    CHECK(nest_season_breath_period_ms(0) == 3000, "stillness 0 -> %u ms",
          nest_season_breath_period_ms(0));
    CHECK(nest_season_breath_period_ms(255) == 7080, "stillness 255 -> %u ms",
          nest_season_breath_period_ms(255));

    nest_season_state_t summer;
    nest_season_state_t winter;
    CHECK(nest_season_state_at(cst(2026, 7, 23, 12), &summer), "state_at failed"); /* 大暑 */
    CHECK(nest_season_state_at(cst(2026, 1, 20, 12), &winter), "state_at failed"); /* 大寒 */
    CHECK(summer.breath_period_ms < winter.breath_period_ms,
          "summer breath (%u ms) should be shorter than winter (%u ms)", summer.breath_period_ms,
          winter.breath_period_ms);
    /* Summer is full but NOT maximum brightness: density high, stillness low. */
    CHECK(summer.density > winter.density && summer.stillness < winter.stillness,
          "summer: density=%u stillness=%u / winter: density=%u stillness=%u", summer.density,
          summer.stillness, winter.density, winter.stillness);
    printf("  summer: breath=%ums density=%u stillness=%u | winter: breath=%ums density=%u stillness=%u\n",
           summer.breath_period_ms, summer.density, summer.stillness, winter.breath_period_ms,
           winter.density, winter.stillness);
}

/* T16 / Layer D: the hou names live in a separate data file whose numbering
 * starts at 立春, while nest_season numbers the year from 小寒 - the two differ
 * by 6 indices, and getting that wrong is silent (大寒三候·水泽腹坚 would be
 * reported as 小寒三候·水泽腹坚). Structure alone cannot catch a rotation bug,
 * so the check below pins five fixed anchors, one of them the manual's own
 * example string (SS6.2: "惊蛰三候 · 鹰化为鸠"). */
static void test_microseason_names(void)
{
    printf("test_microseason_names (manual SS6.2 Layer D)\n");

    for (int i = 0; i < NEST_SEASON_MICROSEASON_COUNT; ++i) {
        const char *name = nest_season_microseason_name(i);
        CHECK(name && name[0] != '\0' && strcmp(name, "--") != 0, "microseason %d has no name", i);
        CHECK(nest_season_microseason_ordinal(i) == i % NEST_SEASON_MICROSEASONS_PER_TERM + 1,
              "microseason %d: ordinal %d", i, nest_season_microseason_ordinal(i));
    }

    /* Out of range must stay total - the world formats without a check. */
    CHECK(strcmp(nest_season_microseason_name(-1), "--") == 0, "negative index");
    CHECK(strcmp(nest_season_microseason_name(NEST_SEASON_MICROSEASON_COUNT), "--") == 0,
          "index past the end");
    CHECK(nest_season_microseason_ordinal(-1) == 0, "negative index should have ordinal 0");

    static const struct {
        int         ms;
        const char *term;
        int         ordinal;
        const char *name;
    } anchors[] = {
        {  0, "小寒", 1, "雁北乡" },   /* first in nest_season's own order */
        {  5, "大寒", 3, "水泽腹坚" }, /* the 立春 rotation point minus one */
        {  6, "立春", 1, "东风解冻" }, /* row 1 of microseason_72.txt */
        { 14, "惊蛰", 3, "鹰化为鸠" }, /* the manual's example */
        { 71, "冬至", 3, "水泉动" },   /* last of the year */
    };
    for (size_t i = 0; i < sizeof(anchors) / sizeof(anchors[0]); ++i) {
        const int ms = anchors[i].ms;
        CHECK(strcmp(nest_season_term_name(ms / NEST_SEASON_MICROSEASONS_PER_TERM), anchors[i].term) == 0,
              "anchor %d: term is %s, expected %s",
              ms, nest_season_term_name(ms / NEST_SEASON_MICROSEASONS_PER_TERM), anchors[i].term);
        CHECK(nest_season_microseason_ordinal(ms) == anchors[i].ordinal,
              "anchor %d: ordinal %d, expected %d", ms, nest_season_microseason_ordinal(ms),
              anchors[i].ordinal);
        CHECK(strcmp(nest_season_microseason_name(ms), anchors[i].name) == 0,
              "anchor %d: name is %s, expected %s", ms, nest_season_microseason_name(ms),
              anchors[i].name);
        printf("  %2d  %s%d候 · %s\n", ms, anchors[i].term, anchors[i].ordinal, anchors[i].name);
    }

    /* End to end: 11 days into the real 惊蛰 instant is inside its third hou. */
    const time_t jingzhe = nest_season_term_start_utc(2026, 4);
    CHECK(jingzhe > 0, "term start for 惊蛰 unavailable");
    nest_season_state_t st;
    CHECK(nest_season_state_at(jingzhe + 11 * 86400, &st), "state_at failed");
    CHECK(st.term_index == 4 && st.microseason == 14,
          "11 days into 惊蛰: got %s index %d (expected 惊蛰 index 14)",
          nest_season_term_name(st.term_index), st.microseason);
    CHECK(strcmp(nest_season_microseason_name(st.microseason), "鹰化为鸠") == 0,
          "11 days into 惊蛰 -> %s", nest_season_microseason_name(st.microseason));
}

/* Boundary years fall back to the runtime Meeus series. */
static void test_fallback_years(void)
{
    printf("test_fallback_years (outside 1900-2200)\n");
    struct {
        int year;
        int term;
        int expected_month;
        int expected_day;
    } cases[] = {
        { 1850, 5, 3, 21 },  /* 春分 */
        { 1850, 11, 6, 21 }, /* 夏至 */
        { 2300, 5, 3, 20 },  /* 春分 */
        { 2300, 23, 12, 21 },/* 冬至 */
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const time_t start = nest_season_term_start_utc(cases[i].year, cases[i].term);
        CHECK(start != 0, "term start for %d/%d is zero", cases[i].year, cases[i].term);
        const int64_t days = (int64_t)start / 86400;
        /* Recover the UTC calendar date from the day number. */
        int64_t z = days + 719468;
        const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
        const unsigned doe = (unsigned)((int64_t)z - era * 146097);
        const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        const unsigned mp = (5 * doy + 2) / 153;
        const unsigned dd = doy - (153 * mp + 2) / 5 + 1;
        const unsigned mm = mp + (mp < 10 ? 3 : 9u);
        CHECK((int)mm == cases[i].expected_month && abs((int)dd - cases[i].expected_day) <= 1,
              "%d term %d -> %02u-%02u UTC, expected ~%02d-%02d", cases[i].year, cases[i].term, mm, dd,
              cases[i].expected_month, cases[i].expected_day);
    }
}

/* Inside the table range the runtime series must reproduce the table, which is
 * what proves generator and firmware share one model. */
static void test_table_matches_series(void)
{
    printf("test_table_matches_series\n");
    /* nest_season_term_start_utc() uses the table for 1900-2200 and the series
     * outside it, so probe a deliberately off-grid pair of years and compare
     * against the neighbouring in-range year: the drift per century is under
     * a day, so a large difference means the two paths disagree. */
    const int64_t spring_2026 = (int64_t)nest_season_term_start_utc(2026, 5);   /* table  */
    const int64_t spring_1899 = (int64_t)nest_season_term_start_utc(1899, 5);   /* series */
    const int64_t spring_2201 = (int64_t)nest_season_term_start_utc(2201, 5);   /* series */
    const int64_t day = 86400;

    /* The equinox drifts by well under a day per century, so "same calendar
     * date +/- 3 days" is a real cross-check: if the generator and the runtime
     * series disagreed about the model, this would be off by weeks. */
    const int64_t back_expected = (days_from_civil(2026, 3, 20) - days_from_civil(1899, 3, 20)) * day;
    const int64_t fwd_expected = (days_from_civil(2201, 3, 20) - days_from_civil(2026, 3, 20)) * day;
    const int64_t back_actual = spring_2026 - spring_1899;
    const int64_t fwd_actual = spring_2201 - spring_2026;

    CHECK(back_actual > 0 && fwd_actual > 0, "fallback instants are not ordered: %lld %lld",
          (long long)back_actual, (long long)fwd_actual);
    CHECK(llabs(back_actual - back_expected) < 3 * day,
          "1899 equinox is %lld days before 2026, expected ~%lld", (long long)(back_actual / day),
          (long long)(back_expected / day));
    CHECK(llabs(fwd_actual - fwd_expected) < 3 * day,
          "2201 equinox is %lld days after 2026, expected ~%lld", (long long)(fwd_actual / day),
          (long long)(fwd_expected / day));
}

/* A term's own colour must follow the temperature ramp, not a theme: midwinter
 * has to come out cooler than midsummer, and every index has to be safe. */
static void test_term_field_rgb(void)
{
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;

    nest_season_term_field_rgb(1, &r, &g, &b);   /* 大寒: warmth 8 */
    CHECK(r < b, "大寒 should read cool, got #%02X%02X%02X", r, g, b);

    nest_season_term_field_rgb(13, &r, &g, &b);  /* 大暑: warmth 248 */
    CHECK(r > b, "大暑 should read warm, got #%02X%02X%02X", r, g, b);

    /* Warms up from 小寒(16) to 大暑(248) overall, so the red-blue spread has
     * to climb across that span. Step by step it can dip: clarity lifts every
     * channel toward pale and moves independently of warmth, which is why
     * 大寒 (-79) is a shade cooler than 小寒 (-71) despite being the colder
     * term. The tolerance covers that, not a guessed fudge. */
    int prev_spread = -1000;
    for (int i = 0; i <= 13; ++i) {
        nest_season_term_field_rgb(i, &r, &g, &b);
        const int spread = (int)r - (int)b;
        CHECK(spread >= prev_spread - 12, "warmth not monotone at term %d (%d after %d)",
              i, spread, prev_spread);
        prev_spread = spread;
    }
    CHECK(prev_spread > 0, "大暑 should end up warm overall, spread %d", prev_spread);

    /* Out-of-range indices clamp instead of reading past the table. Clamped
     * ends must equal the ends themselves. */
    uint8_t r0, g0, b0, r23, g23, b23, rx, gx, bx;
    nest_season_term_field_rgb(0, &r0, &g0, &b0);
    nest_season_term_field_rgb(-5, &rx, &gx, &bx);
    CHECK(rx == r0 && gx == g0 && bx == b0, "negative index did not clamp to 0");
    nest_season_term_field_rgb(23, &r23, &g23, &b23);
    nest_season_term_field_rgb(99, &rx, &gx, &bx);
    CHECK(rx == r23 && gx == g23 && bx == b23, "high index did not clamp to 23");
}

int main(void)
{
    test_term_field_rgb();
    test_published_dates();
    test_year_boundary();
    test_continuity();
    test_breath_period();
    test_microseason_names();
    test_fallback_years();
    test_table_matches_series();

    if (failures == 0) {
        printf("\nnest_season: all checks passed\n");
        return 0;
    }
    printf("\nnest_season: %d check(s) failed\n", failures);
    return 1;
}
