#include "nest_world_nature.h"

/* L3 UI / WORLD - NATURE, Layer A Nature Field + Layer D Information Hint.
 *
 * What this module is allowed to do: read the seasonal state (L2), draw it, and
 * describe it as a butterfly_response_t. What it must never do: call
 * nest_ble_central / nest_espnow / nest_radio, or hold an LVGL object across a
 * transport call. The response goes to nest_effect, which owns all of that.
 *
 * Timing: a private 100 ms lv_timer, paused while the world is off screen. The
 * page timer in nest_ui stays at 500 ms - the field needs its own cadence, and
 * manual SS18 wants render rate to be independent of the radio update rate.
 * The hint's fade envelope rides that same timer instead of adding a second one,
 * which also means a hint cannot animate while the world is off screen.
 */

#include <math.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "nest_effect.h"
#include "nest_lunar.h"
#include "nest_season.h"

#define TAG "nest_nature"

#define SCREEN_CENTER_PX     180
#define FIELD_R_MIN_PX       30
/* 150 -> 132: the solar-term dial needs a ring of its own, and this is also
 * the object LVGL repushes every tick, so a narrower field is a cheaper frame. */
#define FIELD_R_MAX_PX       132
/* How far one breath carries the field's radius, as a fraction of it: the
 * resting swing of the swell. Layer C may ask for a deeper one. */
#define BREATH_SWING         0.12f
#define PARTICLE_MAX         36
/* 50 -> 100: the LVGL task also has to ship 8-12 mote frames a second for the
 * field's breath to read on a 360x360 panel, and on the software renderer each
 * frame costs ~73 ms - measured via flush-call / SPI-wait / software-render
 * split. Asking for 20 fps only saturated the LVGL task (delivered 12 fps
 * jittery) and starved BLE. 10 fps is a regular, calm cadence for dust drifting
 * on a 4 s breath, hands back half the CPU, and reads the same: the eye sees
 * the mote's position, not the rate it is being redrawn at. */
#define TICK_PERIOD_MS       100
#define SEASON_REFRESH_MS    60000
#define RESPONSE_INTERVAL_MS 60000
#define DISTURB_DECAY_MS     1800

/* Layer C - Microseason Event (manual SS6.2 / SS6.5).
 *
 * "72 候不是 72 个页面，也不是列表。每一候只作为一个很小的生命事件:
 * 静止 -> 微弱变化 -> 被偶然发现 -> 回到自然状态。"
 *
 * An event is therefore a brief, missable departure from the resting field,
 * never a state the page settles into. The hou class decides *which* departure;
 * the envelope below decides its shape. Nothing here draws an icon - SS6.5
 * forbids it outright (no bug for 惊蛰, no droplet for 白露) - the whole
 * vocabulary is the behaviour of the light and of the motes carrying it.
 *
 * All eight classes are wired up (SS6.5). Each one is a different *kind* of
 * departure, not a different amount of the same one: the vocabulary is
 * direction (radial), motion (drift), density (motes), weight (opa), scale
 * (size), and - for the three that need it - wobble (jitter), spectral split
 * (dispersion) and the depth of the breath. A class only takes the dimensions
 * it can be told apart by; the rest stay at rest.
 *
 * Minutes apart, a few seconds long - often enough to be found, rare enough
 * that finding one is the point (SS6.5: "只表现为偶尔被发现的生命迹象"). */
#define MICRO_EVENT_MIN_GAP_MS   45000
#define MICRO_EVENT_MAX_GAP_MS   105000
#define MICRO_EVENT_DURATION_MS  5200   /* fallback for a profile without one */

typedef enum {
    MICRO_ENV_PULSE = 0,   /* 0 -> 1 -> 0: one departure, one return */
    MICRO_ENV_CYCLE,       /* sin(2*pi*p): in then out, zero at both ends */
} micro_env_t;

typedef struct {
    int16_t      radial;       /* radial push; the sign is the direction */
    float        drift_scale;  /* angular drift multiplier at full strength */
    int16_t      mote_delta;   /* visible motes added (negative: removed) */
    int16_t      opa_delta;    /* opacity added (negative: thinned) */
    float        size_scale;   /* mote diameter multiplier */
    float        jitter;       /* rad: irregular angular wobble (WAKE) */
    int16_t      dispersion;   /* chroma split at the outer edge (BLOOM) */
    float        breath_gain;  /* multiplier on the breath's radial swing */
    uint16_t     duration_ms;  /* 0 = MICRO_EVENT_DURATION_MS */
    micro_env_t  env;
} micro_event_profile_t;

/* Indexed by nest_season_event_t, in the order the year meets them: 立春 wakes,
 * 春分 buds, 清明 blooms, 谷雨 rains, 夏至 fills, 白露 clears, 霜降 falls,
 * 冬至 sleeps. */
static const micro_event_profile_t k_micro_event[NEST_SEASON_EVENT_COUNT] = {
    [NEST_SEASON_EVENT_WAKE] = {
        /* 惊蛰·蛰虫始振: 静止中出现第一次微动 - and "微动" is the whole of it.
         * Nothing grows, nothing thickens: the field *stirs*. A uniform speed-up
         * would read as "everything moved faster", so the motion is irregular -
         * each mote wobbles by its own amount (see s_motes_jitter) and the
         * wobble travels. Short, because a first movement is a moment. */
        .radial = 14, .drift_scale = 1.45f, .mote_delta = 0,
        .opa_delta = 12, .size_scale = 1.0f,
        .jitter = 0.11f, .dispersion = 0, .breath_gain = 1.0f,
        .duration_ms = 3000, .env = MICRO_ENV_PULSE,
    },
    [NEST_SEASON_EVENT_BUD] = {
        /* 立春·东风解冻 / 春分·玄鸟至: 光从中心向外生长 - direction is the
         * meaning here, so the push is outward and slightly faster than a
         * drift. New motes, small ones: a bud is not yet a leaf. */
        .radial = 78, .drift_scale = 0.92f, .mote_delta = 6,
        .opa_delta = 26, .size_scale = 0.88f,
        .jitter = 0.0f, .dispersion = 0, .breath_gain = 1.0f,
        .duration_ms = 4600, .env = MICRO_ENV_PULSE,
    },
    [NEST_SEASON_EVENT_BLOOM] = {
        /* 清明·虹始见: 光展开，边缘出现淡色散. The opening is a swing - out,
         * then back - while the spectral split at the outer edge stays for the
         * whole of it (CYCLE keeps `mag` up while the radial reverses). The
         * split is what makes this 虹 and not just "more light". */
        .radial = 58, .drift_scale = 1.05f, .mote_delta = 4,
        .opa_delta = 20, .size_scale = 1.08f,
        .jitter = 0.0f, .dispersion = 34, .breath_gain = 1.0f,
        .duration_ms = 5000, .env = MICRO_ENV_CYCLE,
    },
    [NEST_SEASON_EVENT_FULLNESS] = {
        /* 夏至: 空间范围、密度、活动性达到峰值 - and SS6.6 is explicit that
         * this is not "maximum brightness": the light gains weight, not
         * luminosity. The range peaks through breath_gain, which is what
         * widens the field's swell. Slow: a swell is not a flicker. */
        .radial = 30, .drift_scale = 1.35f, .mote_delta = 10,
        .opa_delta = 42, .size_scale = 1.12f,
        .jitter = 0.0f, .dispersion = 0, .breath_gain = 2.0f,
        .duration_ms = 6400, .env = MICRO_ENV_PULSE,
    },
    [NEST_SEASON_EVENT_CLEAR] = {
        /* 白露 / 寒露: 光变薄、清澈、凝聚 - the motes draw inward and thin. */
        .radial = -74, .drift_scale = 0.72f, .mote_delta = 0,
        .opa_delta = -46, .size_scale = 0.82f,
        .jitter = 0.0f, .dispersion = 0, .breath_gain = 1.0f,
        .duration_ms = 5200, .env = MICRO_ENV_PULSE,
    },
    [NEST_SEASON_EVENT_RAIN] = {
        /* 谷雨·萍始生: 粒子从空气感转为水感，向下沉降后向上生长 - which is
         * exactly what CYCLE is: inward first, outward on the way back, and
         * denser and fatter for the whole of it. */
        .radial = -96, .drift_scale = 0.85f, .mote_delta = 9,
        .opa_delta = -14, .size_scale = 1.25f,
        .jitter = 0.0f, .dispersion = 0, .breath_gain = 1.0f,
        .duration_ms = 5200, .env = MICRO_ENV_CYCLE,
    },
    [NEST_SEASON_EVENT_FALLING] = {
        /* 霜降·草木黄落: 粒子减少，光从外向内收敛 (SS6.7: 秋落 = 光从外向内收敛). */
        .radial = -104, .drift_scale = 1.15f, .mote_delta = -9,
        .opa_delta = -34, .size_scale = 0.90f,
        .jitter = 0.0f, .dispersion = 0, .breath_gain = 1.0f,
        .duration_ms = 5200, .env = MICRO_ENV_PULSE,
    },
    [NEST_SEASON_EVENT_DORMANT] = {
        /* 冬至 / 大寒: 低活动、长停顿、接近静止 - the drift all but stops. The
         * breath keeps its own swing: 冬至 is 深呼吸, period long, not shallow. */
        .radial = -26, .drift_scale = 0.12f, .mote_delta = -5,
        .opa_delta = -40, .size_scale = 1.0f,
        .jitter = 0.0f, .dispersion = 0, .breath_gain = 1.0f,
        .duration_ms = 5800, .env = MICRO_ENV_PULSE,
    },
};

/* Deterministic, like seed_particles(): no rand(), so a given build replays the
 * same sequence of events and a behaviour can be reproduced on the bench. */
static uint32_t micro_event_gap(void)
{
    static uint32_t lcg = 0x9E3779B9u;
    lcg = lcg * 1664525u + 1013904223u;
    return MICRO_EVENT_MIN_GAP_MS
         + (lcg >> 8) % (MICRO_EVENT_MAX_GAP_MS - MICRO_EVENT_MIN_GAP_MS);
}

/* 农历 is a Chinese civil calendar: its day boundary is a Beijing midnight. A
 * UTC-day lookup would show yesterday's lunar date for the first eight hours of
 * every Beijing day, and would disagree with the 朔 that defines each month. */
#define NATURE_TZ_MINUTES    480

/* Layer D envelope (manual SS6.2: "默认隐藏，短暂浮现"). Fade in, hold, fade out
 * - a step-in/step-out would read as a notification, and NATURE is explicitly
 * not a notification surface (SS6.10 forbids a detail page and a hou list). */
#define HINT_FADE_IN_MS      600
#define HINT_HOLD_MS         60000  /* 停留一分钟：候语从头到尾都在，想读随时能读到 */
#define HINT_FADE_OUT_MS     1400
#define HINT_VISIBLE_MS      (HINT_FADE_IN_MS + HINT_HOLD_MS + HINT_FADE_OUT_MS)
#define HINT_MAX_OPA         200
/* Attention is a tap, and taps are cheap. Without a cooldown a user tapping the
 * field repeatedly would keep the hint pinned on screen - which is exactly the
 * "information panel" the manual rejects. */
#define HINT_COOLDOWN_MS     20000
/* Worst case in the table is "小寒一候 · 天气上升地气下降": 40 UTF-8 bytes. */
#define HINT_TEXT_MAX        48

/* Solar-term dial (manual §4.3): all 24 names on the ring, one every 15 deg,
 * r = 145. The motes stop at FIELD_R_MAX_PX (132) and nest_ui's page dots sit
 * at 176, so 145 owns a clear ring. Arc pitch at this radius is 2*pi*145/24 =
 * 38 px against a 32 px two-glyph label, so names sit ~6 px apart - the reason
 * the 16 px font is used here and not the 32 px one.
 *
 * Legibility is adaptive, not fixed. nest_season_field_rgb() is a colour
 * temperature ramp and legitimately lands on a *pale* slate in late autumn -
 * on which the old fixed dim-grey-on-dark palette washed out completely
 * (measured on the board: every ring name and the white centre read as faint
 * smudges). The field colour is therefore classified by luminance into a light
 * and a dark class, and the whole dial re-styles from the matching palette:
 * dark ink on a light field, light ink on a dark one. The class only crosses a
 * few times a year, so the full-dial restyle it triggers is rare.
 *
 * Each name is inked in the colour of the term it names - 小寒 cold, 大暑 warm,
 * every hue straight from that term's own anchor parameters. The ring is a
 * year of weather, and a single grey legend could not say that. (SS6.7 is
 * still honoured: this is the temperature ramp per term, not a four-season
 * palette - nothing here is "spring green / autumn yellow".)
 *
 * Hue says which term; weight says when. A term's colour is pushed away from
 * the field before it is drawn - the ramp legitimately produces pale slates
 * and dark slates, neither legible on the field that produced it - and how
 * far, is what the temporal state decides: drained toward grey for terms
 * already gone, full strength for what is ahead, driven to the far end for
 * what comes next, one step short of that for the term you are in.
 *
 * Plates were tried and removed: a filled chip behind one name read as a
 * button trapped in a ring of text, and the guide circle plus progress arc
 * before it pulled the eye to the ring instead of to the term. Colour carries
 * the whole distinction.
 *
 * The same applies to the next-term readout under the centre: two bare labels,
 * no backing pill. The adaptive palette is what makes that safe - the plate
 * was only ever there because a fixed near-white text had no contrast to a
 * pale autumn field. */
#define TERM_DIAL_R            145
#define TERM_DIAL_LABEL_W      40
#define TERM_DIAL_LABEL_H      22
#define TERM_DIAL_DIM_COLOR    0x93A0B4   /* pre-palette default, dark class */

/* Next-term readout slot under the centre: fixed boxes so the pair cannot
 * shuffle when the date's length changes, anchored so the pair is centred. */
/* Next-term readout slot under the centre: two bare, content-sized labels
 * typeset as one centred pair with a fixed gap. Fixed boxes wide enough for
 * the worst-case date (闰腊月三十, 6 glyphs) were tried first and left a hole
 * between the halves that read as disconnection on the board. */
#define TERM_READOUT_GAP       16
#define TERM_READOUT_TOP_Y     199   /* centre + 30 - 11: the old box top */

typedef struct {
    uint32_t past;      /* grey that passed terms are drained toward */
    uint32_t strong;    /* the next term, and the readout under the centre */
    uint32_t hint;      /* Layer D hint text */
    uint8_t  mote_r;
    uint8_t  mote_g;
    uint8_t  mote_b;
} dial_palette_t;

/* "strong" is the page's heaviest ink rather than literal white: on a pale late
 * -autumn field white disappears, and what the screen needs is a weight, not a
 * colour value.
 *
 * Ring names do not use these greys as their colour - each name wears its own
 * term's colour (see nest_season_term_field_rgb). `past` is what a term that
 * has already gone is drained toward: its hue survives in part, its weight
 * does not. `strong` is the fixed ink for the readout under the centre, which
 * has no term of its own to borrow a hue from. */
static const dial_palette_t k_pal_dark = {
    .past      = 0x5E6776,
    .strong    = 0xFFFFFF,
    .hint      = 0xDCE4F0,
    .mote_r    = 240, .mote_g = 244, .mote_b = 250,
};

static const dial_palette_t k_pal_light = {
    .past      = 0x79828F,
    .strong    = 0x11161F,
    .hint      = 0x2A3342,
    .mote_r    = 58,  .mote_g = 68,  .mote_b = 84,
};

static bool s_palette_valid = false;
static bool s_palette_light = false;   /* dark class until the first season read */

typedef struct {
    float   radius;
    float   theta;
    uint8_t size;
} nature_particle_t;

/* == T48 v0.3: per-term sketch motif (节气素描母题) ==
 *
 * User direction (2026-10-24): on top of the existing field/dial/readout, add
 * ONLY one hand-drawn line sketch per solar term (夏至 -> 蝉, 寒露 -> 雁),
 * nothing else - no bitmap background, no extra text layer. The sketch lives
 * in a 60x40 box at (70,210): its farthest corner from the screen centre is
 * r ~= 130 px, inside the term ring's inner edge (TERM_DIAL_R 145 minus half
 * the 22 px label height = 134), so it never collides with the ring.
 *
 * Rendering: plain lv_line strokes over static point arrays - no copy, no
 * buffer, no per-frame copy. The 6 strokes live under one transparent
 * motif_group container so a single LVGL animation can translate/fade the whole
 * sketch. Each motif declares a motion archetype - cicada JUMPs in from below,
 * geese FLY up, leaves FALL with a sway - so the seasonal
 * material "comes alive" instead of sitting static. Only the motif's small
 * dirty region repaints per frame (same order as the existing particle field),
 * so the T47 full-frame DMA bounce path is untouched.
 * Ink follows the term's own colour, same ramp as the ring names.
 *
 * Cost: ~37 points per motif in flash (< 150 B); motifs not yet authored stay
 * hidden - the table grows one sketch at a time. */
#define MOTIF_MAX_STROKES 6
#define MOTIF_ORIGIN_X    70
#define MOTIF_ORIGIN_Y    210
/* 整组旋转/缩放的轴心（母题局部坐标），落叶翻滚、雁阵振翅绕此点转。 */
#define MOTIF_CENTER_X    22
#define MOTIF_CENTER_Y    12

/* Bench switch - ALWAYS SET BACK TO 0 BEFORE ANY BUILD GOES OUT.
 *
 * Only 夏至 and 寒露 carry a sketch today, so on a normal calendar day the
 * page is correctly bare and there is nothing to look at (that is the negative
 * control, not a bug). This overrides the *term* the whole page renders for -
 * dial highlight, ink colour, readout and sketch all follow it - so one bench
 * build can walk the entire year:
 *   0 = off (production)
 *   1 = pin 夏至 (cicada)
 *   2 = pin 寒露 (geese)
 *   3 = each tap advances to the next of the 24 terms
 * When != 0 the whole page is also forced into 节气日 mode (big centre name +
 * sketch, dial/readout hidden) so the term page can be previewed directly.
 * Tuning knobs: the box constants above, plus line width/opa in
 * nest_world_nature_create(). */
#define NATURE_TEST_TERM  0

typedef struct {
    const lv_point_precise_t *pts;
    uint16_t          cnt;
} motif_stroke_t;

typedef struct {
    const motif_stroke_t *strokes;
    uint8_t               stroke_cnt;
} motif_t;

/* How a motif enters and idles - drives the group animation. */
typedef enum {
    MOTIF_NONE = 0,
    MOTIF_JUMP,   /* 蝉：从下方弹入 */
    MOTIF_FLY,    /* 雁：向上飞入 */
    MOTIF_FALL,   /* 落叶：飘落 + 翻滚 */
} motif_behavior_t;

/* 夏至 · 蝉: head up-right, long wing sweep up-left, body diagonal. */
static const lv_point_precise_t k_cicada_wing[] = {
    {26, 2}, {19, 4}, {12, 8}, {7, 13}, {4, 19}, {5, 24}, {9, 27}, {15, 28}, {22, 27},
};
static const lv_point_precise_t k_cicada_wing2[] = {
    {33, 7}, {37, 11}, {39, 17}, {38, 23}, {34, 27}, {29, 28},
};
static const lv_point_precise_t k_cicada_body[] = {
    {40, 4}, {43, 8}, {44, 14}, {43, 20}, {40, 26}, {35, 31}, {29, 34}, {23, 35},
};
static const lv_point_precise_t k_cicada_head[] = {
    {40, 4}, {44, 2}, {47, 4}, {47, 8}, {44, 10}, {41, 9}, {40, 6}, {40, 4},
};
static const lv_point_precise_t k_cicada_leg1[] = { {35, 31}, {38, 35}, {40, 39} };
static const lv_point_precise_t k_cicada_leg2[] = { {29, 34}, {30, 38}, {28, 40} };

static const motif_stroke_t k_cicada_strokes[MOTIF_MAX_STROKES] = {
    {k_cicada_wing,  9},
    {k_cicada_wing2, 6},
    {k_cicada_body,  8},
    {k_cicada_head,  8},
    {k_cicada_leg1,  3},
    {k_cicada_leg2,  3},
};

/* 寒露 · 鸿雁来宾: three "m" geese drifting down-right. */
static const lv_point_precise_t k_goose1[] = { {4, 13}, {9, 8}, {13, 12}, {17, 7}, {22, 12} };
static const lv_point_precise_t k_goose2[] = { {30, 20}, {34, 16}, {37, 19}, {40, 15}, {44, 19} };
static const lv_point_precise_t k_goose3[] = { {20, 30}, {23, 27}, {25, 29}, {28, 26}, {30, 29} };

static const motif_stroke_t k_geese_strokes[3] = {
    {k_goose1, 5},
    {k_goose2, 5},
    {k_goose3, 5},
};

static const motif_t k_motif_cicada = { k_cicada_strokes, 6 };
static const motif_t k_motif_geese  = { k_geese_strokes,  3 };

/* 秋分/霜降 · 落叶：三片小葉随风飘落（每片 = 轮廓 + 叶脉）。 */
static const lv_point_precise_t k_leaf_a_out[] = {
    {-3, 4}, {1, 0}, {6, 0}, {10, 4}, {6, 8}, {1, 8}, {-3, 4}
};
static const lv_point_precise_t k_leaf_a_mid[] = { {-2, 4}, {9, 4} };
static const lv_point_precise_t k_leaf_b_out[] = {
    {16, 12}, {20, 8}, {25, 8}, {29, 12}, {25, 16}, {20, 16}, {16, 12}
};
static const lv_point_precise_t k_leaf_b_mid[] = { {17, 12}, {28, 12} };
static const lv_point_precise_t k_leaf_c_out[] = {
    {30, 6}, {34, 2}, {39, 2}, {43, 6}, {39, 10}, {34, 10}, {30, 6}
};
static const lv_point_precise_t k_leaf_c_mid[] = { {31, 6}, {42, 6} };

static const motif_stroke_t k_leaf_strokes[MOTIF_MAX_STROKES] = {
    {k_leaf_a_out, 7}, {k_leaf_a_mid, 2},
    {k_leaf_b_out, 7}, {k_leaf_b_mid, 2},
    {k_leaf_c_out, 7}, {k_leaf_c_mid, 2},
};

static const motif_t k_motif_leaf = { k_leaf_strokes, 6 };

/* Keyed on the term NAME, not the index, so a table re-order in nest_season
 * cannot silently hang the wrong sketch. Terms without a motif stay bare. */
static const motif_t *motif_for_term(const char *name)
{
    if (name && strcmp(name, "夏至") == 0) {
        return &k_motif_cicada;
    }
    if (name && strcmp(name, "寒露") == 0) {
        return &k_motif_geese;
    }
    if (name && (strcmp(name, "秋分") == 0 || strcmp(name, "霜降") == 0)) {
        return &k_motif_leaf;
    }
    return NULL;
}

/* Name -> index, so the bench override is immune to a table re-order too. */
static int term_index_by_name(const char *name)
{
    for (int i = 0; i < NEST_SEASON_TERM_COUNT; ++i) {
        if (strcmp(nest_season_term_name(i), name) == 0) {
            return i;
        }
    }
    return -1;
}

#if NATURE_TEST_TERM != 0
/* -1 = follow the real calendar; otherwise the term the page renders for. */
static int s_test_term = -1;
#endif

static struct {
    lv_obj_t          *field;
    /* One object draws every mote; see field_draw_event_cb() for why. */
    lv_obj_t          *motes;
    uint16_t           motes_visible;
    lv_obj_t          *term_labels[NEST_SEASON_TERM_COUNT];
    lv_obj_t          *term_name;      /* centre: today's 农历 date */
    lv_obj_t          *term_next;      /* next solar term, CJK 16 px */
    lv_obj_t          *term_date;      /* that term's 农历 date, CJK 16 px */
    int                term_shown;      /* -1 = nothing rendered yet */
    int                days_shown;
    int32_t            lunar_day_shown; /* Beijing day the centre was drawn for */
    nature_particle_t  state[PARTICLE_MAX];
    lv_obj_t          *hint;
    /* T48 v0.3: sketch motif strokes, one lv_line each, hidden until a term
     * with an authored sketch comes up. */
    lv_obj_t          *motif_lines[MOTIF_MAX_STROKES];
    lv_obj_t          *term_big;       /* 节气日：中央大号节气名覆盖层 */
    bool               term_day_shown; /* 上次应用的节气日模式（false=常规界面） */
    lv_timer_t        *timer;
    bool               created;
    bool               active;
    uint32_t           last_tick_ms;
    uint32_t           last_season_ms;
    uint32_t           last_response_ms;
    uint32_t           disturb_ms;
    bool               season_valid;
    nest_season_state_t season;
    butterfly_response_t response;
    bool               response_valid;
    uint32_t           hint_start_ms;   /* 0 = not showing */
    uint32_t           hint_shown_ms;   /* start of the last show, for the cooldown */
    int32_t            hint_day;        /* UTC day already greeted; -1 = none yet */
    bool               hint_pending;    /* enter() 置位：下次 tick 显示候语（每次进页都提示） */
    /* Layer C: one micro event at a time. start 0 = resting; next_ms is the
     * earliest instant the following one may begin. */
    uint32_t           evt_start_ms;
    uint32_t           evt_next_ms;
    uint32_t           evt_duration_ms;
    nest_season_event_t evt_type;
    bool               evt_hint_armed;  /* surface the hou name when it ends */
    lv_anim_t          term_enter_anim;  /* 节气日英雄页登场（boot 风格 fade+zoom） */
    lv_obj_t          *motif_group;      /* 母题容器：单条动画驱动整组位移/旋转/淡入 */
    motif_behavior_t   motif_behavior;   /* 当前母题运动原型 */
    uint32_t           motif_start_ms;   /* 本次登场起点（换节气重播） */
    lv_anim_t          motif_anim;       /* 母题持续运动动画 */
    bool               motif_anim_on;
} s_nature;

/* forward declarations (T48 节气日双模式) */
static bool nature_is_term_day(const nest_season_state_t *s, time_t now);
static void nature_apply_mode_locked(bool term_day);
static void hint_hide_locked(void);

/* Small deterministic scatter: no rand(), so the field looks identical on every
 * boot and the host-side reasoning stays reproducible. */
static void seed_particles(void)
{
    for (int i = 0; i < PARTICLE_MAX; ++i) {
        const uint32_t mix = (uint32_t)i * 2654435761u;
        s_nature.state[i].theta = (float)(i % 12) * (2.0f * (float)M_PI / 12.0f)
                                + (float)((mix >> 8) % 100) * 0.003f;
        s_nature.state[i].radius = FIELD_R_MIN_PX
                                 + (float)((mix >> 16) % 1000) * (FIELD_R_MAX_PX - FIELD_R_MIN_PX) / 1000.0f;
        s_nature.state[i].size = (uint8_t)(2 + (i % 3));
    }
}

/* Shared with field_draw_event_cb(): the per-tick breath, applied as a radial
 * scale and an opacity rather than as a per-object style write. */
static lv_opa_t s_motes_opa = LV_OPA_70;
static float    s_motes_breath_scale = 1.0f;
/* Layer C drives the mote diameter: 白露 thins the light, 谷雨 makes it heavy
 * with water. Applied at draw time so the integration keeps its own scale. */
static float    s_motes_size_scale = 1.0f;
/* Two more Layer C dimensions, both draw-only and both 0 at rest.
 *
 * jitter is the WAKE behaviour: an angular wobble, in radians, whose amount
 * differs per mote (it is a function of that mote's own theta) and which
 * travels as the phase advances - which is what makes the movement read as
 * irregular rather than as "the field sped up". Angular rather than radial
 * because a radial wobble would push motes out of the band this object owns
 * and get clipped; an angular one cannot leave the ring.
 *
 * dispersion is the BLOOM behaviour: the mote ink is split into three
 * channels 120 deg apart around the ring, strongest at the outer edge and
 * absent at the centre - 虹始见 as a faint spectral offset, not as a colour. */
static float    s_motes_jitter = 0.0f;         /* rad */
static float    s_motes_jitter_phase = 0.0f;   /* rad, advances with wall clock */
static int16_t  s_motes_dispersion = 0;        /* 0..64, per-channel ink offset */
/* Mote ink follows the palette: near-white on a dark field, dark ink on a
 * light one (a white mote on late autumn's pale slate is literally invisible,
 * which is half of why the page read as washed out). */
static uint8_t s_mote_r = 240;
static uint8_t s_mote_g = 244;
static uint8_t s_mote_b = 250;

/* A channel offset by the BLOOM split can leave 0..255 in either direction;
 * wrapping would turn a faint tint into a flash of the opposite colour. */
static uint8_t clamp_u8(int v)
{
    if (v < 0) {
        return 0;
    }
    if (v > 255) {
        return 255;
    }
    return (uint8_t)v;
}

/* Every mote used to be its own lv_obj: 36 objects moving per tick, and LVGL
 * invalidates both the old and the new rect of a moving object - 72 areas,
 * against a hard-coded LV_INV_BUF_SIZE of 32 (lv_display_private.h). Once that
 * buffer is full, lv_refr.c gives up on the granularity and invalidates the
 * whole screen, so a field of 36 four-pixel dots cost a full 360x360 repaint
 * on every frame. Measured: 70 ms/frame, 14 fps, and one frame's 18 partial
 * flushes smeared across 70 ms - which is what read as flicker on the panel.
 *
 * Drawing all of them from a single object keeps the invalid-area count at 1,
 * so the panel only ships the band the motes actually live in. */
/* --- T42 lean (2026-10-17) ---------------------------------------------
 * The mote field leans with the board. Two decisions worth writing down:
 *
 * 1. The lean is applied at DRAW time, not folded into the integration. The
 *    theta / radius integration is the season's own motion and it is what the
 *    host tests pin; leaning it would mean the drift and the lean can no
 *    longer be told apart on the glass.
 * 2. The offset scales with the mote's radius, so the centre of the field
 *    stays put and the outer ring travels. A rigid translation would slide
 *    the whole field off-centre and read as a glitch, not as gravity.
 *
 * 24 px at full scale: the field stops at FIELD_R_MAX_PX (132) and the panel
 * is a 360 px circle, so 132 + 24 = 156 still clears the edge. */
#define NATURE_TILT_MAX_PX 50
#define NATURE_TILT_SMOOTH_DIV 4

static int16_t s_tilt_in_x; /* permille - written by the app task */
static int16_t s_tilt_in_y;
static float s_tilt_px_x; /* smoothed, in pixels; read at draw time */
static float s_tilt_px_y;

void nest_world_nature_set_tilt(int16_t x_permille, int16_t y_permille)
{
    s_tilt_in_x = x_permille;
    s_tilt_in_y = y_permille;
}

/* Called from the world tick (10 fps) against a 20 Hz IMU, so the field
 * settles rather than snapping. Rounds away from zero for the same reason
 * nest_world_rhythm's follow does: a plain "/N" would strand the last pixels
 * short of level. */
static void nature_tilt_follow(void)
{
    const float tx = (float)s_tilt_in_x * (float)NATURE_TILT_MAX_PX / 1000.0f;
    const float ty = (float)s_tilt_in_y * (float)NATURE_TILT_MAX_PX / 1000.0f;
    float dx = tx - s_tilt_px_x;
    if (dx > 0.0f) {
        s_tilt_px_x += dx / (float)NATURE_TILT_SMOOTH_DIV;
        if (dx < 0.5f) {
            s_tilt_px_x = tx;
        }
    } else if (dx < 0.0f) {
        s_tilt_px_x += dx / (float)NATURE_TILT_SMOOTH_DIV;
        if (dx > -0.5f) {
            s_tilt_px_x = tx;
        }
    }
    float dy = ty - s_tilt_px_y;
    if (dy > 0.0f) {
        s_tilt_px_y += dy / (float)NATURE_TILT_SMOOTH_DIV;
        if (dy < 0.5f) {
            s_tilt_px_y = ty;
        }
    } else if (dy < 0.0f) {
        s_tilt_px_y += dy / (float)NATURE_TILT_SMOOTH_DIV;
        if (dy > -0.5f) {
            s_tilt_px_y = ty;
        }
    }
}

static void field_draw_event_cb(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    if (!layer) {
        return;
    }

    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = lv_color_make(s_mote_r, s_mote_g, s_mote_b);
    dsc.bg_opa = s_motes_opa;
    dsc.radius = LV_RADIUS_CIRCLE;

    const int visible = s_nature.motes_visible < PARTICLE_MAX ? (int)s_nature.motes_visible : PARTICLE_MAX;
    for (int i = 0; i < visible; ++i) {
        const nature_particle_t *p = &s_nature.state[i];
        const float rr = p->radius * s_motes_breath_scale;
        /* One trig pair per mote, jitter included: the wobble is folded into
         * the angle before it is resolved, so it costs nothing extra. */
        const float th = (s_motes_jitter != 0.0f)
                       ? p->theta + s_motes_jitter
                         * sinf(p->theta * 3.0f + s_motes_jitter_phase)
                       : p->theta;
        const float ca = cosf(th);
        const float sa = sinf(th);
        /* T42: the field leans with the board - outer ring most, centre barely
         * (see the note above NATURE_TILT_MAX_PX). */
        float lean = rr / (float)FIELD_R_MAX_PX;
        if (lean > 1.0f) {
            lean = 1.0f;
        }
        const float cx = (float)SCREEN_CENTER_PX + rr * ca + s_tilt_px_x * lean;
        const float cy = (float)SCREEN_CENTER_PX + rr * sa + s_tilt_px_y * lean;
        const float sz = (float)p->size * s_motes_size_scale;
        const float half = sz > 1.0f ? sz / 2.0f : 0.5f;
        if (s_motes_dispersion != 0) {
            /* Three channels 120 deg apart, taken from the same ca/sa: at one
             * side of the ring the light leans warm, at the other cool, and at
             * the centre it does not lean at all. */
            float edge = (rr - (float)FIELD_R_MIN_PX)
                       / (float)(FIELD_R_MAX_PX - FIELD_R_MIN_PX);
            if (edge < 0.0f) {
                edge = 0.0f;
            } else if (edge > 1.0f) {
                edge = 1.0f;
            }
            const float amp = (float)s_motes_dispersion * edge;
            dsc.bg_color = lv_color_make(
                clamp_u8((int)s_mote_r + (int)lroundf(amp * ca)),
                clamp_u8((int)s_mote_g + (int)lroundf(amp * (-0.5f * ca + 0.866f * sa))),
                clamp_u8((int)s_mote_b + (int)lroundf(amp * (-0.5f * ca - 0.866f * sa))));
        }
        /* Absolute panel coordinates: layers in a draw event are screen-space. */
        lv_area_t a = {
            .x1 = (lv_coord_t)lroundf(cx - half),
            .y1 = (lv_coord_t)lroundf(cy - half),
            .x2 = (lv_coord_t)lroundf(cx + half),
            .y2 = (lv_coord_t)lroundf(cy + half),
        };
        lv_draw_rect(layer, &dsc, &a);
        /* Dispersion is per mote: put the plain ink back before the next one,
         * so a mote drawn while no event is running is never tinted. */
        if (s_motes_dispersion != 0) {
            dsc.bg_color = lv_color_make(s_mote_r, s_mote_g, s_mote_b);
        }
    }
}

/* How far a name is pushed away from the field it sits on, as the largest
 * channel of its own colour. Hue stays the term's; the temporal state only
 * decides the ink weight, so "already gone" can be drained toward grey while
 * "coming next" is driven to the far end.
 *
 * Two things pull against each other here: a name pushed all the way to the
 * field's opposite is the most legible and the least colourful - at max 30 the
 * cool blue of 小寒 and the amber of 小暑 are both just dark. The light-class
 * values therefore stop short of maximum contrast, which is still a ~100 step
 * against a ~190 field. */
#define INK_FUTURE_LIGHT    92
#define INK_FUTURE_DARK     196
#define INK_CURRENT_LIGHT   64
#define INK_CURRENT_DARK    222
#define INK_NEXT_LIGHT      38
#define INK_NEXT_DARK       244

/* Blend in permille: 0 = keep `a`, 1000 = replace with `b`. */
static uint32_t mix_rgb(uint32_t a, uint32_t b, uint32_t permille)
{
    if (permille > 1000u) {
        permille = 1000u;
    }
    const uint32_t keep = 1000u - permille;
    const uint32_t r = ((a >> 16 & 0xFFu) * keep + (b >> 16 & 0xFFu) * permille) / 1000u;
    const uint32_t g = ((a >> 8 & 0xFFu) * keep + (b >> 8 & 0xFFu) * permille) / 1000u;
    const uint32_t bl = ((a & 0xFFu) * keep + (b & 0xFFu) * permille) / 1000u;
    return (r << 16) | (g << 8) | bl;
}

/* Scales a colour so its largest channel is `target`, hue preserved. The ramp
 * legitimately produces pale slates (秋分) and dark slates (小寒), and neither
 * is legible as text on the very field that produced it - so every name gets
 * pushed toward the opposite end before it is drawn. */
static uint32_t term_scaled_color(uint8_t r, uint8_t g, uint8_t b, uint8_t target)
{
    uint8_t mx = r;
    if (g > mx) {
        mx = g;
    }
    if (b > mx) {
        mx = b;
    }
    if (mx == 0) {
        return 0;
    }
    const float k = (float)target / (float)mx;
    uint16_t nr = (uint16_t)((float)r * k);
    uint16_t ng = (uint16_t)((float)g * k);
    uint16_t nb = (uint16_t)((float)b * k);
    r = (uint8_t)(nr > 255 ? 255 : nr);
    g = (uint8_t)(ng > 255 ? 255 : ng);
    b = (uint8_t)(nb > 255 ? 255 : nb);
    return (uint32_t)((uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b);
}

static uint32_t term_contrast_color(uint8_t r, uint8_t g, uint8_t b, bool light_bg)
{
    return term_scaled_color(r, g, b, light_bg ? INK_FUTURE_LIGHT : INK_FUTURE_DARK);
}

/* 候语的颜色 = **当前节气自己的特征色**（小寒偏冷、大暑偏暖），与环上当前那个
 * 节气名同色系，语义一致 —— 候语本来就说"某节气·某候"。再按场的明暗自适应
 * 缩放对比度，保证任何季节底色下都读得清。
 * 早前用的是调色板里固定的 pal->hint（只有明/暗两套），不随节气变，故改此。 */
static void hint_apply_term_color_locked(void)
{
    if (!s_nature.hint || !s_nature.season_valid) {
        return;
    }
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    nest_season_term_field_rgb(s_nature.season.term_index, &r, &g, &b);
    /* 强调级取 INK_NEXT_*（深场上 244 明显比 CURRENT 的 222 亮，浅场上 38 比
     * 64 更深）——两端都是"对比度更强"，候语在深色调季节里不再发暗。 */
    const uint32_t c = term_scaled_color(r, g, b,
                                         s_palette_light ? INK_NEXT_LIGHT : INK_NEXT_DARK);
    lv_obj_set_style_text_color(s_nature.hint, lv_color_hex(c), 0);
}

/* Re-styles the whole dial from the current season and palette: ring names
 * (past / next / future / current), the centre date, the mote ink and the hint
 * colour. Walks all 24 labels, so callers must be rare - a term change (twice a
 * month), a palette class flip (a few times a year) and the first season read
 * after entry. Never the 50 ms tick. */
/* Sketch motif (T48 v0.3): ink follows the term colour, set from the same
 * `mote` value term_dial_refresh_locked() already computes. */
static void motif_apply_color_locked(uint32_t color)
{
    for (int i = 0; i < MOTIF_MAX_STROKES; ++i) {
        if (s_nature.motif_lines[i]) {
            lv_obj_set_style_line_color(s_nature.motif_lines[i], lv_color_hex(color), 0);
        }
    }
}

/* Swap the sketch when the term changes. Strokes beyond the motif's count are
 * hidden; a term without an authored sketch hides everything. Points are
 * static arrays, so lv_line_set_points() keeps references without a copy. */
static motif_behavior_t behavior_for_motif(const motif_t *m)
{
    if (m == &k_motif_cicada) return MOTIF_JUMP;
    if (m == &k_motif_geese)  return MOTIF_FLY;
    if (m == &k_motif_leaf)   return MOTIF_FALL;
    return MOTIF_NONE;
}

/* ---- 母题运动（T48 v0.5）：让节气素材"活起来" ---- */

static float mtf_clamp01(float t) { return t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t); }
static float mtf_ease_out(float t)      { t = mtf_clamp01(t); float u = 1.0f - t; return 1.0f - u * u; }
static float mtf_ease_in_out(float t)   { t = mtf_clamp01(t); return t < 0.5f ? 2.0f*t*t : 1.0f - (1.0f - (2.0f*t - 1.0f)*(2.0f*t - 1.0f)) / 2.0f; }
static float mtf_ease_out_back(float t) { t = mtf_clamp01(t); float c1 = 1.70158f, c3 = c1 + 1.0f, u = t - 1.0f; return 1.0f + c3*u*u*u + c1*u*u; }

static bool motif_visible_locked(void)
{
    return s_nature.motif_group && !lv_obj_has_flag(s_nature.motif_group, LV_OBJ_FLAG_HIDDEN);
}

/* 单条持续动画：忽略 v，按真实时间计算整组位移/旋转/透明度。
 * 只重绘母题那一小块脏区，开销与粒子同量级，不碰 T47 整屏 DMA。 */
static void motif_anim_cb(void *var, int32_t v)
{
    (void)var; (void)v;
    if (!motif_visible_locked()) {
        return;
    }
    const int32_t el     = (int32_t)(lv_tick_get() - s_nature.motif_start_ms);
    const int32_t ENTER  = 1100;
    const float   p      = mtf_clamp01((float)el / (float)ENTER);
    float dx = 0.0f, dy = 0.0f, opa = 0.0f;

    /* 持续动画：入场 jump/fly/fall，落定后缓慢摆动，素材始终"活着"。
     *
     * 只用平移 + 淡入驱动，严禁 transform_rotation/zoom：变换绘制会让 LVGL
     * 额外申请一块变换缓冲(内部 DMA)。本页每次刷屏本身就要从 internal DMA
     * 借用一块连续 bounce 缓冲(nest_lcd.c: 帧缓冲在 PSRAM，SPI 不能直发)，
     * 再叠变换缓冲会把余量压得更薄。平移走普通重绘路径，与既有粒子场同量级。
     *
     * 2026-10-24 实测：真正把屏幕打死的不是这里的重绘频率，而是单次 bounce
     * 请求(5760 B)超过 internal DMA 的 largest 连续块(5632 B)。那次已通过把
     * NEST_LVGL_DRAW_BUF_LINES 降到 4 修复，largest 回到 10752 B、余量 3.7 倍，
     * 所以持续动画是安全的。 */
    switch (s_nature.motif_behavior) {
    case MOTIF_JUMP: {              /* 蝉：从下方弹入，落定后轻浮 */
        float pe = mtf_ease_out_back(p);
        dy  = (1.0f - pe) * 70.0f;
        opa = p;
        if (el > ENTER) dy += sinf((float)(el - ENTER) * 0.004f) * 3.0f;
        break;
    }
    case MOTIF_FLY: {                /* 雁：从下方缓升"飞起来"，落定后飘移 */
        float pe = mtf_ease_out(p);
        dy  =  (1.0f - pe) * 55.0f;
        dx  = -(1.0f - pe) * 12.0f;
        opa = p;
        if (el > ENTER) dx += sinf((float)(el - ENTER) * 0.0016f) * 7.0f;
        break;
    }
    case MOTIF_FALL: {               /* 落叶：从上方带摇摆飘落 */
        float pe = mtf_ease_in_out(p);
        dy  = -(1.0f - pe) * 130.0f;
        dx  = sinf(p * (float)M_PI) * 26.0f;
        opa = p;
        if (el > ENTER) dx += sinf((float)(el - ENTER) * 0.002f) * 12.0f;
        break;
    }
    default:
        opa = 1.0f;
        break;
    }

    lv_obj_set_x(s_nature.motif_group, MOTIF_ORIGIN_X + (int32_t)dx);
    lv_obj_set_y(s_nature.motif_group, MOTIF_ORIGIN_Y + (int32_t)dy);
    lv_obj_set_style_opa(s_nature.motif_group, (lv_opa_t)(mtf_clamp01(opa) * LV_OPA_60), 0);
}

static void motif_ensure_anim_locked(void)
{
    if (s_nature.motif_anim_on) {
        return;
    }
    lv_anim_init(&s_nature.motif_anim);
    lv_anim_set_var(&s_nature.motif_anim, s_nature.motif_group);
    lv_anim_set_exec_cb(&s_nature.motif_anim, motif_anim_cb);
    lv_anim_set_values(&s_nature.motif_anim, 0, 1000);
    lv_anim_set_time(&s_nature.motif_anim, 1000);
    lv_anim_set_repeat_count(&s_nature.motif_anim, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&s_nature.motif_anim, lv_anim_path_linear);
    lv_anim_start(&s_nature.motif_anim);
    s_nature.motif_anim_on = true;
}

static void motif_stop_anim_locked(void)
{
    if (!s_nature.motif_anim_on) {
        return;
    }
    lv_anim_del(s_nature.motif_group, motif_anim_cb);
    s_nature.motif_anim_on = false;
}

static void motif_update_locked(void)
{
    if (!s_nature.season_valid || !s_nature.motif_group) {
        return;
    }
    const motif_t *m = motif_for_term(nest_season_term_name(s_nature.season.term_index));
    if (m) {
        lv_obj_clear_flag(s_nature.motif_group, LV_OBJ_FLAG_HIDDEN);
        for (int i = 0; i < MOTIF_MAX_STROKES; ++i) {
            lv_obj_t *line = s_nature.motif_lines[i];
            if (!line) {
                continue;
            }
            if (i < m->stroke_cnt) {
                lv_line_set_points(line, m->strokes[i].pts, m->strokes[i].cnt);
                lv_obj_clear_flag(line, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(line, LV_OBJ_FLAG_HIDDEN);
            }
        }
        motif_behavior_t b = behavior_for_motif(m);
        if (b != s_nature.motif_behavior || !s_nature.motif_anim_on) {
            s_nature.motif_behavior = b;
            s_nature.motif_start_ms = lv_tick_get();   /* 换节气重播登场 */
        }
        motif_ensure_anim_locked();
    } else {
        lv_obj_add_flag(s_nature.motif_group, LV_OBJ_FLAG_HIDDEN);
        motif_stop_anim_locked();
        s_nature.motif_behavior = MOTIF_NONE;
    }
}

static void term_dial_refresh_locked(void)
{
    if (!s_nature.season_valid) {
        return;
    }
    const dial_palette_t *pal = s_palette_light ? &k_pal_light : &k_pal_dark;
    const nest_season_state_t *s = &s_nature.season;

    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    nest_season_field_rgb(s->warmth, s->clarity, s->moisture, &r, &g, &b);
    const uint32_t cur = term_contrast_color(r, g, b, s_palette_light);

    for (int i = 0; i < NEST_SEASON_TERM_COUNT; ++i) {
        lv_obj_t *lab = s_nature.term_labels[i];
        if (!lab) {
            continue;
        }
        /* Every name wears the colour of the term it names - 小寒 cold, 大暑
         * warm - so the ring reads as a year of weather rather than as one
         * grey legend. The temporal state then decides only how much ink that
         * colour gets: drained toward grey once a term is behind you, full for
         * what is ahead, driven to the far end for what comes next. */
        uint8_t tr = 0;
        uint8_t tg = 0;
        uint8_t tb = 0;
        nest_season_term_field_rgb(i, &tr, &tg, &tb);

        uint32_t c;
        if (i == s->term_index) {
            c = term_scaled_color(tr, tg, tb,
                                  s_palette_light ? INK_CURRENT_LIGHT : INK_CURRENT_DARK);
        } else if (i == s->next_term_index) {
            c = term_scaled_color(tr, tg, tb,
                                  s_palette_light ? INK_NEXT_LIGHT : INK_NEXT_DARK);
        } else if (i < s->term_index) {
            /* The ring runs 小寒 (January) to 冬至, so inside one calendar
             * year "already happened" is simply a lower index. At 冬至 the
             * next term is 小寒 of next year, which the branch above has
             * already claimed.
             * Drained, not deleted: enough of the term's own colour survives
             * to tell 立春 from 立秋, too little to compete with the future. */
            c = mix_rgb(term_scaled_color(tr, tg, tb,
                                          s_palette_light ? INK_FUTURE_LIGHT : INK_FUTURE_DARK),
                        pal->past, 600);
        } else {
            c = term_scaled_color(tr, tg, tb,
                                  s_palette_light ? INK_FUTURE_LIGHT : INK_FUTURE_DARK);
        }
        lv_obj_set_style_text_color(lab, lv_color_hex(c), 0);
        lv_obj_set_style_text_opa(lab, LV_OPA_COVER, 0);
    }
    if (s_nature.term_name) {
        lv_obj_set_style_text_color(s_nature.term_name, lv_color_hex(cur), 0);
    }
    /* 节气日大号名随当前节气同色（与环上当前节气名同色系），仅可见时刷新。 */
    if (s_nature.term_big && !lv_obj_has_flag(s_nature.term_big, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_set_style_text_color(s_nature.term_big, lv_color_hex(cur), 0);
    }
    /* The readout is bare text on the field, so it takes the strongest ink the
     * palette offers - it is the one thing on this page that must stay legible
     * whatever the season colour does. */
    if (s_nature.term_next) {
        lv_obj_set_style_text_color(s_nature.term_next, lv_color_hex(pal->strong), 0);
    }
    if (s_nature.term_date) {
        lv_obj_set_style_text_color(s_nature.term_date, lv_color_hex(pal->strong), 0);
    }
    /* 候语随当前节气特征变色（小寒冷 / 大暑暖），而非固定的明暗两套 hint 色。 */
    hint_apply_term_color_locked();
    /* 粒子穿应季色：取**当前节气的特征色**（小寒冷蓝 / 大暑暖赤），再按场的明暗
     * 缩放对比度，保证在季节底色上仍看得见。
     * 此前用的是调色板固定的 pal->mote_*（只有明暗两套），一年到头同一个色。
     * 注意不能用 nest_season_field_rgb()——那是场自己的底色，粒子会同色隐形。 */
    uint8_t mr = 0;
    uint8_t mg = 0;
    uint8_t mb = 0;
    nest_season_term_field_rgb(s->term_index, &mr, &mg, &mb);
    const uint32_t mote = term_scaled_color(mr, mg, mb,
                                            s_palette_light ? INK_CURRENT_LIGHT
                                                            : INK_CURRENT_DARK);
    s_mote_r = (uint8_t)((mote >> 16) & 0xFF);
    s_mote_g = (uint8_t)((mote >> 8) & 0xFF);
    s_mote_b = (uint8_t)(mote & 0xFF);
    /* The sketch wears the same term ink as the motes. */
    motif_apply_color_locked(mote);
}

/* Light-field / dark-field classification of the field colour. Recomputed on
 * the 60 s season cadence; a class flip is what triggers the whole-dial
 * restyle. */
static void palette_update_locked(void)
{
    const nest_season_state_t *s = &s_nature.season;
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    nest_season_field_rgb(s->warmth, s->clarity, s->moisture, &r, &g, &b);
    const bool light = (uint16_t)((r * 299u + g * 587u + b * 114u) / 1000u) > 128;
    if (s_palette_valid && light == s_palette_light) {
        return;
    }
    s_palette_valid = true;
    s_palette_light = light;
    term_dial_refresh_locked();
}

static int8_t field_flow_direction(const nest_season_state_t *season)
{
    /* Spring pushes light outward (growth high, stillness low), autumn and
     * winter pull it back toward the body (manual SS6.6 / SS6.7). */
    int flow = (int)season->growth - (int)season->stillness;
    if (flow > 127) {
        flow = 127;
    } else if (flow < -127) {
        flow = -127;
    }
    return (int8_t)flow;
}

static void build_response_locked(void)
{
    if (!s_nature.season_valid) {
        s_nature.response_valid = false;
        return;
    }

    const nest_season_state_t *s = &s_nature.season;
    butterfly_response_t out;
    butterfly_response_init(&out, BUTTERFLY_RESPONSE_SOURCE_NATURE);

    /* Hold, do not pulse: nature never asks the butterfly to snap to a state.
     * transition_ms is generous for the same reason - manual SS6.4 forbids a
     * visible step at a term boundary. */
    out.duration_ms = 5000;
    out.transition_ms = 2000;
    out.breath_period_ms = s->breath_period_ms;
    /* Summer breathes deepest but the peak stays well below full scale: the
     * solstice is "high life density", not "maximum brightness" (SS6.6). */
    out.breath_amplitude = (uint8_t)(90u + (uint16_t)s->density * 110u / 255u);
    out.wing_spread = s->spread;
    out.body_core = (uint8_t)(60u + (uint16_t)s->stillness * 60u / 255u);
    out.edge_light = (uint8_t)(60u + (uint16_t)s->clarity * 110u / 255u);
    out.color_temperature = s->warmth;
    out.clarity = s->clarity;
    out.density = s->density;
    out.activity = s->activity;
    out.stillness = s->stillness;
    out.warmth = s->warmth;
    out.moisture = s->moisture;
    out.growth = s->growth;
    out.flow_direction = field_flow_direction(s);
    /* Nine butterflies breathe together when life is dense, and drift apart
     * when the world goes still (SS6.8). */
    out.group_sync = (uint8_t)(60u + (uint16_t)s->density * 120u / 255u);

    s_nature.response = out;
    s_nature.response_valid = true;
}

static void emit_response_if_due(uint32_t now_ms)
{
    if (!s_nature.response_valid) {
        return;
    }
    if (s_nature.last_response_ms != 0 && (now_ms - s_nature.last_response_ms) < RESPONSE_INTERVAL_MS) {
        return;
    }

    const esp_err_t ret = nest_effect_apply_response(&s_nature.response);
    s_nature.last_response_ms = now_ms;
    if (ret != ESP_OK && ret != ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGD(TAG, "nature response -> %s", esp_err_to_name(ret));
    }
}

/* Readout: today's 农历 date in the centre, and - under it - the next solar
 * term together with that term's 农历 date.
 *
 * Driven from the same 60 s season refresh as the field colour, not from the
 * 50 ms animation tick: the lunar date changes once a day and the term twice a
 * month, so anything faster would only repaint text that has not moved.
 *
 * Both halves are pure CJK and must use a CJK font: nest_font_32 carries the
 * lunar vocabulary plus ASCII, nest_font_16 is the general-purpose one. The
 * date is never split across fonts - a mixed string would render the other
 * half blank, since neither CJK asset carries the other's glyphs. */
static void term_readout_relayout_locked(void)
{
    if (!s_nature.term_next || !s_nature.term_date) {
        return;
    }
    lv_obj_update_layout(s_nature.term_next);
    lv_obj_update_layout(s_nature.term_date);
    const lv_coord_t total = lv_obj_get_width(s_nature.term_next)
                           + TERM_READOUT_GAP + lv_obj_get_width(s_nature.term_date);
    lv_obj_align(s_nature.term_next, LV_ALIGN_TOP_MID, -total / 2, TERM_READOUT_TOP_Y);
    lv_obj_align_to(s_nature.term_date, s_nature.term_next,
                    LV_ALIGN_OUT_RIGHT_MID, TERM_READOUT_GAP, 0);
}

/* 节气日判定（北京时间 UTC+8）：当前节气起始瞬间所在的北京日历日 = 节气日。
 * 进入该节气后的第二天 0 点起即恢复常规界面，符合"到了对应节气那天"。
 * 角落：若起始落在 23:50（北京）则节气日仅当晚数分钟；落在 00:10 则为完整一天。
 * 一律以"起始瞬间所在北京日"为准，确定性、可复现。 */
static bool nature_is_term_day(const nest_season_state_t *s, time_t now)
{
    if (!s || !s->valid) {
        return false;
    }
    const time_t start = nest_season_term_start_utc(s->year, s->term_index);
    if (start <= 0) {
        return false;
    }
    const int32_t start_day = (int32_t)((start + (time_t)NATURE_TZ_MINUTES * 60) / 86400);
    const int32_t today     = (int32_t)((now  + (time_t)NATURE_TZ_MINUTES * 60) / 86400);
    return start_day == today;
}

/* 节气日英雄页登场动画（boot 风格）。单条进度动画同时驱动中央大号名
 * (淡入 + 缩放) 与母题线条 (淡入)，复刻开机动画的 fade+zoom 手法。
 * 只作用于中央小对象，绝不做整页 transform —— 与 T47 整屏帧缓冲 copy
 * 护栏正交。重触发前先删除旧动画，避免叠加。 */
static void term_day_enter_exec_cb(void *var, int32_t v)
{
    (void)var;
    const int32_t p = v;                              /* 0..256 */
    const int32_t big_opa   = (p * LV_OPA_COVER) / 256;
    const int32_t big_zoom  = 200 + (56 * p) / 256;   /* 200..256 ≈ 78%..100% */
    if (s_nature.term_big) {
        lv_obj_set_style_opa(s_nature.term_big, (lv_opa_t)big_opa, 0);
        lv_obj_set_style_transform_zoom(s_nature.term_big, big_zoom, 0);
    }
    /* 母题淡入/位移由 motif_anim_cb 单独驱动（group opa），此处不碰。 */
}

static void term_day_play_entrance_locked(void)
{
    if (!s_nature.term_big) {
        return;
    }
    lv_anim_del(s_nature.term_big, term_day_enter_exec_cb);
    term_day_enter_exec_cb(s_nature.term_big, 0);     /* 同步置初态，避免闪一帧 */
    lv_anim_init(&s_nature.term_enter_anim);
    lv_anim_set_var(&s_nature.term_enter_anim, s_nature.term_big);
    lv_anim_set_exec_cb(&s_nature.term_enter_anim, term_day_enter_exec_cb);
    lv_anim_set_values(&s_nature.term_enter_anim, 0, 256);
    lv_anim_set_time(&s_nature.term_enter_anim, 850);
    lv_anim_set_path_cb(&s_nature.term_enter_anim, lv_anim_path_ease_out);
    lv_anim_start(&s_nature.term_enter_anim);
}

/* 双模式切换（T48 v0.4）：
 *   节气日 -> 中央大号节气名 + 节气页：隐藏常规读数(农历/次节气)、表盘环、候语；
 *            母题(素描)与活场/粒子始终保留，是"节气页"的专属身份。
 *   常规日 -> 现有界面：表盘环 + 农历日期 + 次节气读数 + 候语，隐藏大号名。
 * term_day 为 true 时每帧刷新大号名文本（点击遍历/换节气都要跟着变）。 */
static void nature_apply_mode_locked(bool term_day)
{
    if (term_day) {
        if (s_nature.term_big) {
            lv_label_set_text(s_nature.term_big,
                              nest_season_term_name(s_nature.season.term_index));
            lv_obj_clear_flag(s_nature.term_big, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(s_nature.term_big);
            /* 以自身中心为缩放轴心，避免 fade+zoom 时漂移 */
            lv_obj_set_style_transform_pivot_x(s_nature.term_big,
                                               lv_obj_get_width(s_nature.term_big) / 2, 0);
            lv_obj_set_style_transform_pivot_y(s_nature.term_big,
                                               lv_obj_get_height(s_nature.term_big) / 2, 0);
        }
        /* 节气日模式开启瞬间播一次登场（boot 风格 fade+zoom） */
        if (!s_nature.term_day_shown) {
            s_nature.term_day_shown = true;
            ESP_LOGI(TAG, "term-day mode ON (节气页)");
            lv_obj_add_flag(s_nature.term_name, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_nature.term_next, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_nature.term_date, LV_OBJ_FLAG_HIDDEN);
            for (int i = 0; i < NEST_SEASON_TERM_COUNT; ++i) {
                if (s_nature.term_labels[i]) {
                    lv_obj_add_flag(s_nature.term_labels[i], LV_OBJ_FLAG_HIDDEN);
                }
            }
            /* 候语按自身生命周期淡入淡出（偶尔出现），节气日页不强制隐藏。
             * 母题素描保留在节气日英雄页（应节气的素材），随换节气刷新。 */
            term_day_play_entrance_locked();
        }
    } else {
        if (s_nature.term_day_shown) {
            s_nature.term_day_shown = false;
            ESP_LOGI(TAG, "term-day mode OFF (常规界面)");
            lv_anim_del(s_nature.term_big, term_day_enter_exec_cb);  /* 停止登场动画 */
            lv_obj_add_flag(s_nature.term_big, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_nature.term_name, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_nature.term_next, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_nature.term_date, LV_OBJ_FLAG_HIDDEN);
            for (int i = 0; i < NEST_SEASON_TERM_COUNT; ++i) {
                if (s_nature.term_labels[i]) {
                    lv_obj_clear_flag(s_nature.term_labels[i], LV_OBJ_FLAG_HIDDEN);
                }
            }
            /* 回到常规界面：恢复当前节气的母题素描（若有）。 */
            motif_update_locked();
        }
    }
}

static bool hint_show_locked(uint32_t now_ms);  /* forward decl: defined below */

static void update_term_info_locked(void)
{
    if (!s_nature.season_valid || !s_nature.term_name) {
        return;
    }

    const nest_season_state_t *s = &s_nature.season;

    /* 节气日双模式：进入节气起始当天 -> 大号名+节气页；其余 -> 常规界面。
     * 每 60s 季节刷新都会重判，故本地 0 点翻面最迟 60s 内生效。 */
    bool term_day = nature_is_term_day(s, time(NULL));
#if NATURE_TEST_TERM != 0
    term_day = true;   /* bench：每个预览节气都按节气日呈现，验证大号名+母题+候语 */
#endif
    nature_apply_mode_locked(term_day);

    const time_t now = time(NULL);
    time_t next_start = nest_season_term_start_utc(s->year, s->next_term_index);
    /* next_term_index wraps to 0 at the end of the year, and term 0 of `year`
     * is already in the past by then - roll the year forward and re-read. */
    if (next_start <= now) {
        next_start = nest_season_term_start_utc(s->year + 1, s->next_term_index);
    }
    const int days = (next_start > now) ? (int)((next_start - now + 86399) / 86400) : 1;

    /* Centre: today, in 农历, at Beijing time. Keyed on the Beijing day, not on
     * the text, so a day that starts while the page is open still rolls over
     * (the world's own 60 s refresh is what notices). */
    const int32_t today_local = (int32_t)((now + (time_t)NATURE_TZ_MINUTES * 60) / 86400);
    if (today_local != s_nature.lunar_day_shown) {
        nest_lunar_date_t lunar;
        char text[NEST_LUNAR_TEXT_MAX];
        if (nest_lunar_from_utc(now, NATURE_TZ_MINUTES, &lunar)) {
            (void)nest_lunar_format(&lunar, text, sizeof(text));
            lv_label_set_text(s_nature.term_name, text);
        } else {
            lv_label_set_text(s_nature.term_name, "--");
        }
        ESP_LOGI(TAG, "lunar today: %s", lv_label_get_text(s_nature.term_name));
        s_nature.lunar_day_shown = today_local;
    }

    if (s->term_index != s_nature.term_shown) {
        s_nature.term_shown = s->term_index;
        lv_label_set_text(s_nature.term_next, nest_season_term_name(s->next_term_index));
        /* The sub-line carries the next term's own 农历 date: which day of the
         * lunar month it lands on is the half a paper calendar would print. */
        nest_lunar_date_t next_lunar;
        char date_text[NEST_LUNAR_TEXT_MAX];
        if (nest_lunar_from_utc(next_start, NATURE_TZ_MINUTES, &next_lunar)) {
            (void)nest_lunar_format(&next_lunar, date_text, sizeof(date_text));
            lv_label_set_text(s_nature.term_date, date_text);
        } else {
            lv_label_set_text(s_nature.term_date, "--");
        }
        ESP_LOGI(TAG, "next %s falls on 农历 %s", nest_season_term_name(s->next_term_index),
                 lv_label_get_text(s_nature.term_date));
        /* Either half may have changed length: re-typeset the pair. */
        term_readout_relayout_locked();
        /* Term changed: the highlighted ring name moves, and the progress arc
         * with it. A full dial restyle, but only twice a month. */
        term_dial_refresh_locked();
        /* And the sketch motif swaps with the term (hidden when the term has
         * no authored sketch yet). Same rare cadence, same restyle cost class. */
        motif_update_locked();
        /* 换节气重播中央大号名登场（节气日页可见时才有意义）。 */
        term_day_play_entrance_locked();
#if NATURE_TEST_TERM != 0
        /* Bench: a term change must also refresh the 候语 so each previewed
         * term shows its own hou. The tap path reads the pre-override microseason
         * and is cooldown-gated, so re-show it here where s->microseason is
         * already the new term's first 候. */
        hint_show_locked(lv_tick_get());
#endif
    }

    if (days != s_nature.days_shown) {
        s_nature.days_shown = days;
        ESP_LOGI(TAG, "term: %s (%d/24) next=%s in %dd", nest_season_term_name(s->term_index),
                 s->term_index, nest_season_term_name(s->next_term_index), days);
    }
}

static void refresh_season(uint32_t now_ms)
{
    if (s_nature.season_valid && s_nature.last_season_ms != 0
        && (now_ms - s_nature.last_season_ms) < SEASON_REFRESH_MS) {
        return;
    }
    if (nest_season_update(time(NULL))) {
        s_nature.season = *nest_season_get_state();
        s_nature.season_valid = true;
#if NATURE_TEST_TERM != 0
        /* Bench: make the whole page render for one chosen term. Everything
         * downstream - dial highlight, ink colour, term readout, sketch -
         * reads s_nature.season, so this single override is enough. */
        if (s_test_term < 0 && NATURE_TEST_TERM != 3) {
            s_test_term = term_index_by_name(NATURE_TEST_TERM == 1 ? "夏至" : "寒露");
        }
        if (s_test_term >= 0) {
            s_nature.season.term_index = s_test_term;
            s_nature.season.next_term_index = (s_test_term + 1) % NEST_SEASON_TERM_COUNT;
            s_nature.season.microseason = s_test_term * NEST_SEASON_MICROSEASONS_PER_TERM;
        }
#endif
        s_nature.last_season_ms = now_ms;
        build_response_locked();
        /* Before the term readout: it may restyle the dial, which wants the
         * palette class settled first. */
        palette_update_locked();
        update_term_info_locked();
    }
}

/* ------------------------------------------------------------------ */
/* Layer D - Information Hint (manual SS6.2)                           */
/* ------------------------------------------------------------------ */

extern const lv_font_t nest_font_16; /* defined in nest_font_16_loader.c (own TU) */
/* 32 px, solar-term vocabulary only (scripts/nest_font_32_symbols.txt). The
 * 16 px asset is the only general-purpose CJK font on this board and two of its
 * glyphs read as decoration rather than as a headline in the middle of a 360 px
 * dial. Unlike nest_font_16 this one was generated with -r 0x20-0x7E, so it
 * does carry ASCII. */
extern const lv_font_t nest_font_32; /* defined in nest_font_32_loader.c (own TU) */

static void hint_hide_locked(void)
{
    s_nature.hint_start_ms = 0;
    if (s_nature.hint) {
        lv_obj_add_flag(s_nature.hint, LV_OBJ_FLAG_HIDDEN);
    }
}

/* Rebuilds the text from the current hou and restarts the envelope.
 * Returns true only when something was actually shown, so a caller that
 * consumes a trigger (the daily one) does not lose it on a no-op. */
static bool hint_show_locked(uint32_t now_ms)
{
    if (!s_nature.hint || !s_nature.season_valid) {
        return false;
    }

    const nest_season_state_t *s = &s_nature.season;
    const int ordinal = nest_season_microseason_ordinal(s->microseason);
    if (ordinal < 1 || ordinal > NEST_SEASON_MICROSEASONS_PER_TERM) {
        return false; /* unreachable: state_at() always yields 0..71 */
    }

    /* "惊蛰三候 · 鹰化为鸠" - the exact shape of the manual's example. The
     * ordinal becomes 一/二/三 here rather than in nest_season: that module
     * carries data, this one owns presentation.
     * Buffer is sized for the worst case in the table
     * ("小寒一候 · 天气上升地气下降" = 40 bytes + NUL). */
    static const char *const k_ordinal[] = { "一", "二", "三" };
    char text[HINT_TEXT_MAX];
    const int written = lv_snprintf(text, sizeof(text), "%s%s候 · %s",
                                    nest_season_term_name(s->term_index),
                                    k_ordinal[ordinal - 1],
                                    nest_season_microseason_name(s->microseason));
    if (written < 0 || written >= (int)sizeof(text)) {
        /* Truncation would cut a UTF-8 sequence in half and render as garbage;
         * better to log it than to show it. */
        ESP_LOGW(TAG, "hint text truncated (%d bytes)", written);
    }

    lv_label_set_text(s_nature.hint, text);
    /* 每次弹出都按当前节气重新取色，不依赖 dial 刷新的时机。 */
    hint_apply_term_color_locked();
    lv_obj_clear_flag(s_nature.hint, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_nature.hint);
    lv_obj_set_style_opa(s_nature.hint, LV_OPA_TRANSP, 0);

    s_nature.hint_start_ms = now_ms ? now_ms : 1u;
    s_nature.hint_shown_ms = s_nature.hint_start_ms;
    ESP_LOGI(TAG, "hint: %s", text);
    return true;
}

/* Fade envelope, driven by the world's own tick - no second timer, and a hint
 * can never animate while the world is off screen. */
static void hint_tick(uint32_t now_ms)
{
    if (!s_nature.hint) {
        return;
    }

    if (s_nature.hint_start_ms == 0) {
        /* 进入页面即提示（不再限每日一次）：只要 pending 且过了冷却就显示。
         * 节流由 HINT_COOLDOWN_MS 把关，来回切页不会刷屏。 */
        const bool armed = s_nature.hint_pending
            && s_nature.season_valid
            && (s_nature.hint_shown_ms == 0
                || (now_ms - s_nature.hint_shown_ms) >= HINT_COOLDOWN_MS);
        s_nature.hint_pending = false;
        if (armed) {
            hint_show_locked(now_ms);
        }
        return;
    }

    const uint32_t elapsed = now_ms - s_nature.hint_start_ms;
    lv_opa_t opa;
    if (elapsed < HINT_FADE_IN_MS) {
        opa = (lv_opa_t)((uint32_t)HINT_MAX_OPA * elapsed / HINT_FADE_IN_MS);
    } else if (elapsed < HINT_FADE_IN_MS + HINT_HOLD_MS) {
        opa = (lv_opa_t)HINT_MAX_OPA;
    } else if (elapsed < HINT_VISIBLE_MS) {
        opa = (lv_opa_t)((uint32_t)HINT_MAX_OPA * (HINT_VISIBLE_MS - elapsed) / HINT_FADE_OUT_MS);
    } else {
        hint_hide_locked();
        return;
    }
    lv_obj_set_style_opa(s_nature.hint, opa, 0);
}

/* Layer C scheduler: when the next event fires, and what happens when it ends.
 *
 * It rides the world's own 50 ms tick, so an event can only happen while the
 * page is on screen - an off-screen world is a paused one, and a paused world
 * discovers nothing.
 *
 * "被偶然发现" is load-bearing, not decoration: the end of an event is one of
 * the Layer D triggers SS6.2 names, so the hou name surfaces here. The hint's
 * own cooldown is what stops that from becoming the information panel the
 * manual rejects. */
static void micro_event_tick(uint32_t now_ms)
{
    if (!s_nature.season_valid) {
        return;
    }

    if (s_nature.evt_start_ms != 0) {
        if (now_ms - s_nature.evt_start_ms < s_nature.evt_duration_ms) {
            return;
        }
        /* 回到自然状态. The profile is dropped whole: there is no settling state
         * of its own, because the resting field *is* the target. */
        s_nature.evt_start_ms = 0;
        s_nature.evt_next_ms = now_ms + micro_event_gap();
        if (s_nature.evt_hint_armed) {
            s_nature.evt_hint_armed = false;
            (void)hint_show_locked(now_ms);
        }
        return;
    }

    if (s_nature.evt_next_ms == 0) {
        /* First tick on the page: wait a gap rather than firing the instant it
         * opens, which would read as an intro animation. */
        s_nature.evt_next_ms = now_ms + micro_event_gap();
        return;
    }
    if (now_ms < s_nature.evt_next_ms) {
        return;
    }

    /* The hou the year is in decides which of the eight plays; all eight do. */
    const nest_season_event_t ev = s_nature.season.event;
    uint32_t duration = k_micro_event[ev].duration_ms;
    if (duration == 0) {
        duration = MICRO_EVENT_DURATION_MS;
    }
    s_nature.evt_type = ev;
    s_nature.evt_start_ms = now_ms ? now_ms : 1u;
    s_nature.evt_duration_ms = duration;
    s_nature.evt_hint_armed = true;
    ESP_LOGI(TAG, "micro event: %s (%lu ms)", nest_season_event_name(ev),
             (unsigned long)duration);
}

/* Shape of a running event. `mag` is 0..1 - how far the field has departed.
 * `radial_unit` is the signed shape the radial push rides; it differs from
 * `mag` only for CYCLE, where the motes travel in and then back out while the
 * density and the weight stay lifted for the whole of it. */
static void micro_event_envelope(uint32_t elapsed, uint32_t duration, micro_env_t env,
                                 float *mag, float *radial_unit)
{
    const float p = (float)elapsed / (float)duration;
    float m;
    if (p < 0.28f) {
        m = p / 0.28f;
    } else if (p < 0.68f) {
        m = 1.0f;
    } else {
        m = (1.0f - p) / 0.32f;
    }
    if (m < 0.0f) {
        m = 0.0f;
    } else if (m > 1.0f) {
        m = 1.0f;
    }
    *mag = m;
    *radial_unit = (env == MICRO_ENV_CYCLE) ? sinf(2.0f * (float)M_PI * p) : m;
}

static uint8_t s_last_bg_r;
static uint8_t s_last_bg_g;
static uint8_t s_last_bg_b;

static void nature_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (!s_nature.created || !s_nature.active) {
        return;
    }

    const uint32_t now_ms = lv_tick_get();
    uint32_t dt_ms = now_ms - s_nature.last_tick_ms;
    if (dt_ms == 0) {
        return;
    }
    if (dt_ms > 500u) {
        dt_ms = 500u; /* a long stall must not teleport the field */
    }
    s_nature.last_tick_ms = now_ms;

    refresh_season(now_ms);
    /* Runs before the season_valid bail-out below: an envelope that is already
     * on screen must be able to finish even if a later season read fails. */
    hint_tick(now_ms);
    micro_event_tick(now_ms);
    if (!s_nature.season_valid) {
        return;
    }

    const nest_season_state_t *s = &s_nature.season;

    /* Spatial breathing: one cosine per breath period, phase-locked to the wall
     * clock so a re-entered page resumes the same breath. */
    const uint32_t phase = now_ms % (s->breath_period_ms ? s->breath_period_ms : 4000);
    const float breath = 0.5f - 0.5f * cosf(2.0f * (float)M_PI * (float)phase / (float)s->breath_period_ms);

    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    nest_season_field_rgb(s->warmth, s->clarity, s->moisture, &r, &g, &b);

    /* The field is a full 360x360 rect, so any per-frame change to it dirties
     * all 129,600 pixels and the panel has to ship 259,200 bytes per frame.
     * Measurable on this board: with the background refreshed every 50 ms,
     * lv_timer_handler() sat at 63 ms and the page ran at 15 fps, so one frame's
     * 18 partial flushes were smeared over 63 ms of wall clock - which is what
     * reads as flicker.
     *
     * The colour therefore only follows the season (a 60 s cadence, see
     * SEASON_REFRESH_MS) and is written only when it actually changed. The
     * breath is carried by the motes instead, which is also closer to what the
     * breath *is*: manual SS6.6 makes it the field's life, not its backdrop. */
    /* Deliberately no `lv_obj_set_style_*` call outside this branch. Setting a
     * style property invalidates the object even when the value is unchanged,
     * so an unconditional per-tick write would dirty all 129,600 pixels of the
     * field every frame and undo the whole point of this cache: measured, that
     * alone costs 7 ms/frame. */
    if (r != s_last_bg_r || g != s_last_bg_g || b != s_last_bg_b) {
        s_last_bg_r = r;
        s_last_bg_g = g;
        s_last_bg_b = b;
        lv_obj_set_style_bg_color(s_nature.field, lv_color_make(r, g, b), 0);
    }

    if (s_nature.disturb_ms > dt_ms) {
        s_nature.disturb_ms -= dt_ms;
    } else {
        s_nature.disturb_ms = 0;
    }

    /* Particle density is life density: 8..36 visible motes. */
    uint16_t visible = 8u + (uint16_t)s->density * (PARTICLE_MAX - 8) / 255u;
    const float disturb_boost = (float)s_nature.disturb_ms / (float)DISTURB_DECAY_MS;
    if (disturb_boost > 0.0f) {
        visible += (uint16_t)(disturb_boost * 6.0f);
    }
    if (visible > PARTICLE_MAX) {
        visible = PARTICLE_MAX;
    }

    /* Layer C: a running event biases the field's behaviour for the length of
     * its envelope. Every term is an offset or a multiplier on the resting
     * value, never a replacement, so the field returns to exactly what it was
     * - which is the whole of "回到自然状态". */
    float evt_radial = 0.0f;
    float evt_drift_scale = 1.0f;
    int   evt_mote_delta = 0;
    int   evt_opa_delta = 0;
    float evt_size_scale = 1.0f;
    float evt_jitter = 0.0f;
    int   evt_dispersion = 0;
    float evt_breath_gain = 1.0f;
    if (s_nature.evt_start_ms != 0) {
        const uint32_t elapsed = now_ms - s_nature.evt_start_ms;
        if (elapsed < s_nature.evt_duration_ms) {
            const micro_event_profile_t *pr = &k_micro_event[s_nature.evt_type];
            float mag = 0.0f;
            float unit = 0.0f;
            micro_event_envelope(elapsed, s_nature.evt_duration_ms, pr->env, &mag, &unit);
            evt_radial = (float)pr->radial * unit;
            evt_drift_scale = 1.0f + (pr->drift_scale - 1.0f) * mag;
            evt_mote_delta = (int)((float)pr->mote_delta * mag);
            evt_opa_delta  = (int)((float)pr->opa_delta * mag);
            evt_size_scale = 1.0f + (pr->size_scale - 1.0f) * mag;
            /* Wobble and spectral split ride `mag` too, so they arrive and
             * leave with the rest of the departure rather than snapping on. */
            evt_jitter = pr->jitter * mag;
            evt_dispersion = (int)((float)pr->dispersion * mag);
            evt_breath_gain = 1.0f + (pr->breath_gain - 1.0f) * mag;
        }
    }

    const int8_t flow = field_flow_direction(s);
    const float radial_speed = (6.0f + (float)s->activity * 26.0f / 255.0f)
                             * (1.0f + disturb_boost * 3.0f);
    const float drift = (0.05f + (float)s->activity * 0.20f / 255.0f)
                      * (1.0f + disturb_boost * 4.0f) * evt_drift_scale;
    const float dt_s = (float)dt_ms / 1000.0f;
    /* The event's push is added to the season's rather than blended into it:
     * the seasonal flow is a slow fact about the time of year, the event is a
     * brief departure on top of it, and the two must stay separable. */
    const float flow_total = (float)flow + evt_radial;
    /* Quantised to 16 steps so a 3-7 s breath reads as a swell rather than
     * shimmering one unit at a time. */
    const lv_opa_t mote_opa = (lv_opa_t)((70u + (uint16_t)(breath * 130.0f)) & ~7u);

    /* Integration only - nothing here touches an LVGL object. The motes are one
     * object now (field_draw_event_cb), so a tick advances the numbers and then
     * invalidates that single object once. */
    /* T42: catch up with whatever the app task last handed us. Before the
     * integration, so a frame never draws a lean the numbers have not got. */
    nature_tilt_follow();

    for (int i = 0; i < PARTICLE_MAX; ++i) {
        nature_particle_t *p = &s_nature.state[i];
        p->theta += drift * dt_s;
        p->radius += flow_total / 127.0f * radial_speed * dt_s;

        /* Recycle at the far edge in whichever direction the season pushes. */
        if (p->radius > FIELD_R_MAX_PX) {
            p->radius = FIELD_R_MIN_PX;
        } else if (p->radius < FIELD_R_MIN_PX) {
            p->radius = FIELD_R_MAX_PX;
        }
    }

    /* 霜降 takes motes away and 谷雨 adds them, but never down to nothing: an
     * empty field stops breathing, and this page is defined by its breath. */
    int vis = (int)visible + evt_mote_delta;
    if (vis < 4) {
        vis = 4;
    } else if (vis > PARTICLE_MAX) {
        vis = PARTICLE_MAX;
    }
    s_nature.motes_visible = (uint16_t)vis;

    int opa = (int)mote_opa + evt_opa_delta;
    if (opa < 24) {
        opa = 24;
    } else if (opa > 255) {
        opa = 255;
    }
    s_motes_opa = (lv_opa_t)opa;
    /* Radial breathing: the field swells and settles once per breath. Applied
     * at draw time, so the drift integration above keeps its own scale.
     * BREATH_SWING is how far it travels, and breath_gain is how far a
     * 夏至 event asks it to travel: the range of the field peaking, which is
     * what SS6.6 asks of the solstice - not a brighter one. */
    const float swing = BREATH_SWING * evt_breath_gain;
    s_motes_breath_scale = 1.0f - swing + swing * breath;
    s_motes_size_scale = evt_size_scale;
    s_motes_jitter = evt_jitter;
    s_motes_dispersion = (int16_t)evt_dispersion;
    /* The wobble travels; at ~2.4 rad/s a mote crosses its own wobble roughly
     * every 2.6 s, which is slow enough to read as stirring. Wrapped at 2*pi,
     * where the sine that consumes it is periodic. */
    s_motes_jitter_phase += dt_s * 2.4f;
    if (s_motes_jitter_phase > (float)(2.0 * M_PI)) {
        s_motes_jitter_phase -= (float)(2.0 * M_PI);
    }
    if (s_nature.motes) {
        lv_obj_invalidate(s_nature.motes);
    }

    emit_response_if_due(now_ms);
}

void nest_world_nature_create(lv_obj_t *parent)
{
    if (!parent || s_nature.created) {
        return;
    }

    s_nature.field = lv_obj_create(parent);
    lv_obj_set_size(s_nature.field, 360, 360);
    lv_obj_set_pos(s_nature.field, 0, 0);
    /* Round screen: the display is a circle of radius 180, so a square
     * background leaves clipped corners that read as the panel "cutting a block
     * off" every side. Make the field a circle concentric with the screen. */
    lv_obj_set_style_radius(s_nature.field, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_nature.field, 0, 0);
    lv_obj_set_style_bg_color(s_nature.field, lv_color_make(78, 118, 168), 0);
    /* Opaque, set once. A translucent field costs the software renderer a
     * read-modify-write blend on every pixel of every frame; an opaque one hits
     * the `lv_color_fill` memset-width fast path instead. */
    lv_obj_set_style_bg_opa(s_nature.field, LV_OPA_COVER, 0);

    seed_particles();
    /* Sized to the band the motes occupy (FIELD_R_MAX_PX either side of the
     * centre) rather than to the whole screen: this is the area that gets
     * repushed to the panel every tick, so every pixel outside it is free. */
    s_nature.motes = lv_obj_create(parent);
    lv_obj_remove_style_all(s_nature.motes);
    lv_obj_set_size(s_nature.motes, FIELD_R_MAX_PX * 2, FIELD_R_MAX_PX * 2);
    lv_obj_set_pos(s_nature.motes, SCREEN_CENTER_PX - FIELD_R_MAX_PX, SCREEN_CENTER_PX - FIELD_R_MAX_PX);
    lv_obj_set_style_bg_opa(s_nature.motes, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(s_nature.motes, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_nature.motes, field_draw_event_cb, LV_EVENT_DRAW_MAIN, NULL);

    /* T48 v0.5: the per-term sketch motif. All strokes live under one
     * transparent motif_group container so a single animation can translate /
     * rotate / fade the whole sketch (cicada jumps, geese fly, leaves fall).
     * Bare lv_line strokes over static point arrays (no copy, no buffer);
     * hidden until the first season read finds a term with an authored sketch.
     * Created before the dial so the ring stays on top of it. */
    s_nature.motif_group = lv_obj_create(parent);
    /* Size must cover the whole sketch (and its rotation arc) or the parent
     * will clip the strokes - the box itself is fully transparent. */
    lv_obj_set_size(s_nature.motif_group, 80, 80);
    lv_obj_set_pos(s_nature.motif_group, MOTIF_ORIGIN_X, MOTIF_ORIGIN_Y);
    lv_obj_set_style_bg_opa(s_nature.motif_group, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_opa(s_nature.motif_group, LV_OPA_TRANSP, 0);
    lv_obj_set_style_opa(s_nature.motif_group, LV_OPA_TRANSP, 0);
    lv_obj_set_style_transform_pivot_x(s_nature.motif_group, MOTIF_CENTER_X, 0);
    lv_obj_set_style_transform_pivot_y(s_nature.motif_group, MOTIF_CENTER_Y, 0);
    lv_obj_clear_flag(s_nature.motif_group, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_nature.motif_group, LV_OBJ_FLAG_HIDDEN);
    s_nature.motif_behavior = MOTIF_NONE;
    s_nature.motif_anim_on  = false;
    for (int i = 0; i < MOTIF_MAX_STROKES; ++i) {
        lv_obj_t *line = lv_line_create(s_nature.motif_group);
        lv_obj_set_style_line_width(line, 2, 0);
        lv_obj_set_style_line_rounded(line, true, 0);
        lv_obj_set_style_line_opa(line, LV_OPA_COVER, 0);
        lv_obj_set_style_line_color(line, lv_color_hex(0xFFFFFF), 0);
        lv_obj_set_pos(line, 0, 0);
        lv_obj_add_flag(line, LV_OBJ_FLAG_HIDDEN);
        s_nature.motif_lines[i] = line;
    }

    /* Solar-term dial + centre readout. Both live on the page rather than in
     * the field so the field's own colour cannot tint them, and they are
     * created after the motes so they stack on top. */
    for (int i = 0; i < NEST_SEASON_TERM_COUNT; ++i) {
        /* Term 0 (小寒) at the top, counting clockwise - the reading order of a
         * year that starts in midwinter. */
        const float angle = (float)i * (2.0f * (float)M_PI / (float)NEST_SEASON_TERM_COUNT)
                          - (float)M_PI / 2.0f;
        const lv_coord_t cx = (lv_coord_t)lroundf((float)SCREEN_CENTER_PX
                                                + cosf(angle) * (float)TERM_DIAL_R);
        const lv_coord_t cy = (lv_coord_t)lroundf((float)SCREEN_CENTER_PX
                                                + sinf(angle) * (float)TERM_DIAL_R);
        lv_obj_t *lab = lv_label_create(parent);
        lv_obj_set_style_text_font(lab, &nest_font_16, 0);
        lv_obj_set_style_text_color(lab, lv_color_hex(TERM_DIAL_DIM_COLOR), 0);
        lv_obj_set_style_text_opa(lab, LV_OPA_COVER, 0);
        lv_obj_set_style_text_align(lab, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_bg_opa(lab, LV_OPA_TRANSP, 0);
        lv_obj_set_size(lab, TERM_DIAL_LABEL_W, TERM_DIAL_LABEL_H);
        lv_label_set_text(lab, nest_season_term_name(i));
        lv_obj_set_pos(lab, cx - TERM_DIAL_LABEL_W / 2, cy - TERM_DIAL_LABEL_H / 2);
        s_nature.term_labels[i] = lab;
    }

    s_nature.term_name = lv_label_create(parent);
    lv_obj_set_style_text_font(s_nature.term_name, &nest_font_32, 0);
    lv_obj_set_style_text_color(s_nature.term_name, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_align(s_nature.term_name, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_opa(s_nature.term_name, LV_OPA_TRANSP, 0);
    lv_label_set_text(s_nature.term_name, "--");
    lv_obj_align(s_nature.term_name, LV_ALIGN_CENTER, 0, -18);

    /* Next-term readout: two bare labels, no plate. The 16 px CJK asset carries
     * no ASCII and montserrat no CJK, so the halves stay separate labels, and
     * the adaptive palette gives them enough contrast to sit directly on the
     * field - the rounded plate they used to share was only ever there to
     * rescue a fixed near-white text from a pale autumn field. Widths follow
     * the text; term_readout_relayout_locked() does the typesetting. */
    s_nature.term_next = lv_label_create(parent);
    lv_obj_set_style_text_font(s_nature.term_next, &nest_font_16, 0);
    lv_obj_set_style_text_color(s_nature.term_next, lv_color_hex(0xF2F5FA), 0);
    lv_obj_set_style_text_align(s_nature.term_next, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_opa(s_nature.term_next, LV_OPA_TRANSP, 0);
    lv_label_set_text(s_nature.term_next, "--");
    lv_obj_align(s_nature.term_next, LV_ALIGN_TOP_MID, -26, TERM_READOUT_TOP_Y);

    s_nature.term_date = lv_label_create(parent);
    lv_obj_set_style_text_font(s_nature.term_date, &nest_font_16, 0);
    lv_obj_set_style_text_color(s_nature.term_date, lv_color_hex(0xF2F5FA), 0);
    lv_obj_set_style_text_align(s_nature.term_date, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_opa(s_nature.term_date, LV_OPA_TRANSP, 0);
    lv_label_set_text(s_nature.term_date, "--");
    lv_obj_align(s_nature.term_date, LV_ALIGN_TOP_MID, 26, TERM_READOUT_TOP_Y);
    term_readout_relayout_locked();
    s_nature.term_shown = -1;
    s_nature.days_shown = -1;
    s_nature.lunar_day_shown = -1;
    s_nature.term_day_shown = false;

    /* Layer D: a single line, hidden by default. Lives on the page (not inside
     * the field) so the field's own opacity breathing cannot tint it, and it is
     * created last so it stacks on top.
     * Positioned at screen y = 180 + 60 = 240 (LV_ALIGN_CENTER, 0, 60): raised
     * from y~280 on request, it now hugs the underside of the centre readout
     * (which ends at y ~221) while staying well inside the 24-term dial
     * (radius 145, bottom term label at y ~325). No plate/capsule behind the
     * text - it is bare ink, coloured by the current term's own character. */
    s_nature.hint = lv_label_create(parent);
    lv_obj_set_style_text_font(s_nature.hint, &nest_font_16, 0);
    lv_obj_set_style_text_color(s_nature.hint, lv_color_hex(0xEAF0F8), 0);
    lv_obj_set_style_text_align(s_nature.hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_opa(s_nature.hint, LV_OPA_TRANSP, 0);
    lv_obj_set_style_opa(s_nature.hint, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(s_nature.hint, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_nature.hint, LV_OBJ_FLAG_HIDDEN);
    lv_obj_align(s_nature.hint, LV_ALIGN_CENTER, 0, 60);
    s_nature.hint_day = -1;
    s_nature.hint_pending = false;

    /* 节气日中央大号节气名：默认隐藏，仅节气日显示，覆盖常规读数。
     * 用现有 nest_font_32（已含 24 节气名子集），置于最上层。 */
    s_nature.term_big = lv_label_create(parent);
    lv_obj_set_style_text_font(s_nature.term_big, &nest_font_32, 0);
    lv_obj_set_style_text_color(s_nature.term_big, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_align(s_nature.term_big, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_opa(s_nature.term_big, LV_OPA_TRANSP, 0);
    lv_obj_set_style_opa(s_nature.term_big, LV_OPA_COVER, 0);
    lv_label_set_text(s_nature.term_big, "--");
    lv_obj_align(s_nature.term_big, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_flag(s_nature.term_big, LV_OBJ_FLAG_HIDDEN);

    s_nature.created = true;
    s_nature.last_tick_ms = lv_tick_get();
    s_nature.timer = lv_timer_create(nature_timer_cb, TICK_PERIOD_MS, NULL);
    lv_timer_pause(s_nature.timer);

    ESP_LOGI(TAG, "nature field created (%d motes, %d ms tick, layer D hint)", PARTICLE_MAX,
             TICK_PERIOD_MS);
}

void nest_world_nature_enter(void)
{
    if (!s_nature.created) {
        return;
    }
    s_nature.active = true;
    s_nature.last_tick_ms = lv_tick_get();
    /* Force a season read so the first frame already shows the real term. */
    s_nature.last_season_ms = 0;
    s_nature.last_response_ms = 0;
    /* Season only - no transport here: enter() is called from the UI thread
     * while the LVGL lock is around. The first 50 ms tick emits instead. */
    refresh_season(s_nature.last_tick_ms);
    /* 每次进入节气页都重新提示候语（不再限每日一次），让用户总能读到。
     * 真正的节流由 HINT_COOLDOWN_MS 把关，避免来回切页刷屏。 */
    s_nature.hint_pending = true;
    if (s_nature.timer) {
        lv_timer_resume(s_nature.timer);
    }
    /* 重新进入：确保母题运动动画已启动（离开时已停，避免后台空转）。 */
    motif_update_locked();
    if (s_nature.season_valid) {
        ESP_LOGI(TAG, "enter: %s (%d/24) hou=%d event=%s breath=%ums",
                 nest_season_term_name(s_nature.season.term_index), s_nature.season.term_index,
                 s_nature.season.microseason, nest_season_event_name(s_nature.season.event),
                 s_nature.season.breath_period_ms);
    }
}

void nest_world_nature_exit(void)
{
    if (!s_nature.created) {
        return;
    }
    s_nature.active = false;
    /* "默认隐藏": leaving the world never leaves a half-faded hint behind, and
     * the cooldown timestamp is deliberately kept so a swipe away and back does
     * not become a way to farm extra Attention triggers. */
    hint_hide_locked();
    /* A micro event belongs to the time spent looking at the field. Swiping
     * away and back cancels it and re-arms the scheduler from scratch, so the
     * page cannot be used to fast-forward to one. */
    s_nature.evt_start_ms = 0;
    s_nature.evt_next_ms = 0;
    s_nature.evt_hint_armed = false;
    /* The draw-only dimensions go with it: a paused world is a resting one,
     * and the next entry must not inherit a wobble or a spectral split. */
    s_motes_jitter = 0.0f;
    s_motes_dispersion = 0;
    s_motes_size_scale = 1.0f;
    motif_stop_anim_locked();   /* 离开停掉母题运动，省后台空转 */
    if (s_nature.timer) {
        lv_timer_pause(s_nature.timer);
    }
}

void nest_world_nature_disturb(uint16_t x, uint16_t y)
{
    (void)x;
    (void)y;
#if NATURE_TEST_TERM == 3
    /* Bench: advance the previewed term and let the next 100 ms tick repaint.
     * The seasonal read is throttled to SEASON_REFRESH_MS, so clear its stamp
     * - otherwise a tap would take up to 60 s to show up. */
    s_test_term = (s_test_term + 1) % NEST_SEASON_TERM_COUNT;
    s_nature.last_season_ms = 0;
    ESP_LOGW(TAG, "TEST preview term -> %s (%d/24)", nest_season_term_name(s_test_term),
             s_test_term);
#endif
    if (!s_nature.created) {
        return;
    }
    /* Manual SS6.10: touch disturbs the field, the field returns on its own.
     * No detail page, no term card - just an impulse that decays. */
    s_nature.disturb_ms = DISTURB_DECAY_MS;

    /* Layer D "Attention" trigger (manual SS6.2). Note the tap must NOT be
     * swallowed: it still only disturbs the field. The cooldown is what keeps
     * repeated taps from turning the hint into a permanent label, which is the
     * information panel the manual rejects. */
    const uint32_t now_ms = lv_tick_get();
    if (s_nature.hint_shown_ms == 0 || (now_ms - s_nature.hint_shown_ms) >= HINT_COOLDOWN_MS) {
        (void)hint_show_locked(now_ms);
    }
}

bool nest_world_nature_response(butterfly_response_t *out)
{
    if (!out || !s_nature.response_valid) {
        return false;
    }
    *out = s_nature.response;
    return true;
}
