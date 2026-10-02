#pragma once

/* L2 SERVICE: seasonal life state, the data source behind the NATURE world and
 * the BOOT solar-term element.
 *
 * Deliberately dependency-free: the only includes are the C standard library.
 * No LVGL, no HAL, no ESP-IDF - manual SS6.9 asks for a pure data/algorithm
 * module, and keeping it free of the SDK is what lets scripts/test_nest_season.c
 * compile the exact same translation unit on the host and check the table
 * against known dates without a board.
 *
 * Contract:
 *   - 24 solar terms per calendar year, chronological, starting at Xiaohan.
 *   - 72 microseasons (3 per term, ~5 days each).
 *   - Adjacent terms are interpolated continuously (manual SS6.4). Nothing here
 *     ever emits a discrete "term switched" step.
 */

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NEST_SEASON_TERM_COUNT        24
#define NEST_SEASON_MICROSEASON_COUNT 72   /* 24 terms x 3 */
#define NEST_SEASON_MICROSEASONS_PER_TERM 3

/* The eight microseason event classes of manual SS6.5. */
typedef enum {
    NEST_SEASON_EVENT_WAKE = 0,
    NEST_SEASON_EVENT_BUD,
    NEST_SEASON_EVENT_BLOOM,
    NEST_SEASON_EVENT_RAIN,
    NEST_SEASON_EVENT_FULLNESS,
    NEST_SEASON_EVENT_CLEAR,
    NEST_SEASON_EVENT_FALLING,
    NEST_SEASON_EVENT_DORMANT,
    NEST_SEASON_EVENT_COUNT,
} nest_season_event_t;

/* Continuous Nature State (manual SS6.3 + SS6.4).
 *
 * All eight perception parameters are 0..255 samples of a curve, not 24
 * discrete themes: winter high `stillness` coexists with a long breath period,
 * summer high `density` coexists with a wide `spread`. Brightness is *not* part
 * of this contract - manual SS6.6 is explicit that the summer solstice is not
 * "maximum brightness". */
typedef struct {
    int      year;              /* calendar year the current term belongs to */
    int      term_index;        /* 0..23 */
    int      next_term_index;   /* 0..23, wraps */
    int      microseason;       /* 0..71 */
    uint16_t progress_permille; /* 0..1000 through the current term */
    uint8_t  warmth;
    uint8_t  clarity;
    uint8_t  moisture;
    uint8_t  growth;
    uint8_t  activity;
    uint8_t  density;
    uint8_t  stillness;
    uint8_t  spread;
    uint16_t breath_period_ms;  /* derived: longer when the world is still */
    nest_season_event_t event;
    bool     valid;
} nest_season_state_t;

/* Pure evaluation: fills `out` for one instant. time_t is interpreted as UTC
 * seconds, which is what the system clock holds after SNTP sync.
 *
 * Safe to call from any task; no shared state, no allocation, bounded time
 * (a table lookup plus eight integer interpolations, or - outside the table
 * range - six Newton iterations of a closed-form series).
 * Returns false only for a NULL `out`. */
bool nest_season_state_at(time_t utc_seconds, nest_season_state_t *out);

/* Latched version for modules that only need "what season is it now". */
bool nest_season_update(time_t utc_seconds);
const nest_season_state_t *nest_season_get_state(void);

/* Breath period model, exposed so the UI and the butterfly response derive it
 * from one place. Summer breathes fast, winter breathes deep:
 * 3000 ms .. 7080 ms. */
uint16_t nest_season_breath_period_ms(uint8_t stillness);

/* Field colour for a continuous state: the single place where "how warm does
 * the world feel" becomes RGB.
 *
 * Both the NATURE screen (L3) and the butterfly colour command (via nest_effect,
 * L2) call this, so the screen and the wings can never drift apart. It is a
 * colour *temperature* ramp, not a season palette: manual SS6.7 forbids
 * "spring green / summer red / autumn yellow / winter blue".
 * None of the three pointers may be NULL. */
void nest_season_field_rgb(uint8_t warmth, uint8_t clarity, uint8_t moisture,
                           uint8_t *r, uint8_t *g, uint8_t *b);

/* The colour one single term "owns": its own anchor parameters run through the
 * same ramp as the live state, so a name can be tinted with the season it
 * belongs to instead of with a generic palette.
 *
 * This is still the temperature ramp - a term's colour is the field colour of
 * that term, not a themed hue - so it says "how warm the world is around
 * 大暑", never "summer is red". Out-of-range indices clamp. None of the three
 * pointers may be NULL. */
void nest_season_term_field_rgb(int term_index, uint8_t *r, uint8_t *g, uint8_t *b);

/* UTC instant at which `term` starts in `year`. Used by the host test to check
 * the generated table against published dates, and by diagnostics. */
time_t nest_season_term_start_utc(int year, int term);

const char *nest_season_term_name(int term_index);
const char *nest_season_event_name(nest_season_event_t event);

/* The two halves of manual SS6.2 Layer D ("SS / which hou / hou name").
 *
 * `microseason_index` is always nest_season_state_t.microseason, i.e. 0..71
 * with 小寒初候 at 0. Out of range the name is "--" and the ordinal 0, so a
 * caller can always format without a separate validity check.
 *
 * The ordinal is 1..3. The manual writes the hint as "惊蛰三候", so it is
 * deliberately the *number* and not a string: rendering 一/二/三 is the world's
 * business, keeping this module free of presentation. */
const char *nest_season_microseason_name(int microseason_index);
int nest_season_microseason_ordinal(int microseason_index);

#ifdef __cplusplus
}
#endif
