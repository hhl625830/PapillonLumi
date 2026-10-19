/*
 * nest_music.c - MUSIC player page: LVGL music-demo visuals, REAL audio drive.
 *
 * Visual language is the LVGL music demo's: a circular cover art disc in the
 * middle with a ring of spectrum bars growing out from behind it, a title /
 * artist pair, a thin progress slider with the demo knob, and a control row of
 * solid white prev / play-pause / next shapes. The demo's layout is re-fitted
 * to the 360x360 ROUND panel (see the geometry notes below).
 *
 * What is NOT taken from the demo:
 *   - the spectrum data. The demo drives its bars from pre-baked
 *     spectrum_1/2/3[][] tables, which animate identically no matter what the
 *     user is playing. Here every bar is derived from
 *     nest_player_get_music_energy() (0..255 real PCM RMS, refreshed by the
 *     decode task every frame), so the ring tracks the actual track (T37).
 *   - the four button PNGs. They are round translucent pads with a white glyph
 *     inside, and as a row they read as grey bubbles; the glyphs are drawn
 *     directly (ctrl_btn_draw_cb), which also keeps ~96 KB of flash out of the
 *     binary and lets the play button be 1.5x its old size.
 *
 * Touch is driven through nest_touch, not an LVGL input device, so hit testing
 * lives in nest_music_control_at() and the actions in nest_music_handle_control().
 *
 * Geometry: every element was checked against the round panel (distance from
 * (180,180) <= 180). Two constraints shape the layout:
 *   1. The five page dots (nest_ui.c:125) live on a r=176 arc with a 13 px hit
 *      radius, i.e. y 341..369 - and app_main.c:563 tests PAGE_DOT before the
 *      MUSIC controls. Anything of ours that reaches into that band is a page
 *      jump, so the control-row hit circles stop at y=324.
 *   2. The panel narrows towards the bottom, so the CONTROLS go in the widest
 *      band available below the ring (they are the only tappable things there)
 *      and the read-only time / progress row follows them into the tail.
 */

#include "nest_music.h"

#include <stdbool.h>
#include <stdint.h>

#include "esp_log.h"
#include "lvgl.h"
#include "nest_audio_source.h"
#include "nest_lcd.h"
#include "nest_player.h"

extern const lv_font_t nest_font_16;

static const char *TAG = "nest_music";

/* LVGL music demo assets (linked from the lvgl component, CONFIG_LV_USE_DEMO_MUSIC=y).
 * Only ONE cover is pulled in: three 176x175 ARGB8888 covers would cost ~370 KB
 * of flash for artwork the SD tracks do not actually own.
 *
 * The four demo button images are NOT declared: the control row draws its own
 * white shapes (see draw_play_btn_cb / draw_side_btn_cb), so the demo's round
 * translucent button pads - ~24 KB each, ~96 KB for the set - are never linked.
 * The slider knob is still the demo PNG: it is 20x20, i.e. ~1.6 KB. */
LV_IMAGE_DECLARE(img_lv_demo_music_cover_1);
LV_IMAGE_DECLARE(img_lv_demo_music_slider_knob);

/* ---- spectrum ring ---------------------------------------------------- */

/* Whole-circle spectrum: 60 bars, one every 6 degrees. The native demo uses 20
 * half-circle bars plus a mirrored copy (4.5 degrees apart); 60 unmirrored bars
 * gives the same visual density on a round screen. */
#define NEST_MUSIC_BAR_CNT 60
#define NEST_MUSIC_DEG_STEP (360 / NEST_MUSIC_BAR_CNT)
#define NEST_MUSIC_BAND_CNT 4
#define NEST_MUSIC_BAR_PER_BAND_CNT (NEST_MUSIC_BAR_CNT / NEST_MUSIC_BAND_CNT)

/* Bars are drawn from the centre outwards, exactly like the native demo: the
 * cover art covers their inner half, so only the outer part reads as a chunky
 * ring hugging the cover. Inner radius stays 0 for that reason. */
#define NEST_MUSIC_BAR_INNER_RADIUS 0

/* Rest radius sits just outside the 56 px cover radius, so a paused track shows
 * only a hairline ring and the bars have to grow out of the cover to be seen.
 * The native demo does the same: rest 82 against an 88 px cover. */
#define NEST_MUSIC_BAR_REST_RADIUS 60
#define NEST_MUSIC_BAR_MAX_LEVEL 36    /* px of growth above rest at full energy */
#define NEST_MUSIC_BAR_COLOR1_STOP 62
#define NEST_MUSIC_BAR_COLOR2_STOP 74
#define NEST_MUSIC_BAR_COLOR3_STOP 88

/* Ring centre and the square box that must contain it. 60 + 36 = 96 is the
 * longest bar; +2 px of margin keeps the triangle strokes inside the object so
 * the 30 fps tick only ever invalidates a 196x196 region instead of the whole
 * 360x360 screen (P0 redraw-bandwidth rule from acb3577).
 *
 * CY=180 pins the ring to the panel centre (the round screen's centre), so the
 * cover disc reads as centred instead of riding 22 px high with its title
 * crowding the top rim. Bottom edge lands at 180+96=276, 6 px clear of the
 * control row's 282 px top edge; the readout row follows below. (Was 158.) */
#define NEST_MUSIC_SPECTRUM_CX 180
#define NEST_MUSIC_SPECTRUM_CY 180
#define NEST_MUSIC_SPECTRUM_BOX_R (NEST_MUSIC_BAR_REST_RADIUS + NEST_MUSIC_BAR_MAX_LEVEL + 2)

/* Cover art: clipped to a circle, hides the bar roots. */
#define NEST_MUSIC_ALBUM_SIZE 112
#define NEST_MUSIC_ALBUM_SCALE 163 /* 176 px cover * 163/256 ~= 112 px */

/* ---- text / slider / controls ----------------------------------------- */

/* Vertical order, top to bottom: title / artist above the ring, then the
 * CONTROLS, then time and the progress bar. The controls come before the
 * progress readout on purpose - the controls are the only things down there
 * that can be tapped, so they get the widest part of the panel, while the
 * read-only progress row is pushed into the narrow tail below them.
 *
 * The binding constraint is the page-dot band (nest_ui.c:125, r=176 arc, hit
 * r=13): the dots sit at y 341..369 and app_main.c:563 tests PAGE_DOT before
 * the MUSIC controls, so anything reaching into that band is a page jump, not
 * a button. Every hit circle below stops at y=324 for that reason - and the
 * progress bar, which is not clickable, stays at y=332 where its knob is still
 * 24 px clear of dot2's hit circle.
 *
 * Panel half-width at the relevant y, sqrt(180^2 - (y-180)^2):
 *   y=254 -> 126   y=326 -> 105   y=332 -> 103   y=344 -> 74
 */
#define NEST_MUSIC_TITLE_Y 20
#define NEST_MUSIC_ARTIST_Y 38

/* 290 -> 300: the centred ring (CY=180) bottoms out at 276, so the control row
 * moves down 10 px to keep a 6 px clearance under the ring. Play box (36) top
 * edge is 282, prev/next (28) top edge 286; hit circles (r=17/15) still clear
 * the page-dot band and the dial. */
#define NEST_MUSIC_CTRL_ROW_Y 300
#define NEST_MUSIC_TIME_Y 326
#define NEST_MUSIC_TIME_INSET 110
#define NEST_MUSIC_SLIDER_Y 332
#define NEST_MUSIC_SLIDER_W 60

/* Control row: three white shape objects, no demo artwork. Sized at 0.5x the
 * 72/56 px the 1.5x pass used, so the play button is now 36x36 and the track
 * buttons 28x28; at 72 px of centre spacing the 17 + 15 px hit circles keep a
 * comfortable gap, each button owning a private target. See ctrl_btn_draw_cb for
 * the matching halved shape coordinates. */
#define NEST_MUSIC_PLAY_BOX 36
#define NEST_MUSIC_SIDE_BOX 28
#define NEST_MUSIC_PLAY_X 180
#define NEST_MUSIC_PREV_X 108
#define NEST_MUSIC_NEXT_X 252

/* Hit radii, grown with the buttons. Play is tested first. Page-dot clearance
 * grows after the shrink: prev (108,290) to dot0 (126,347) is 59.8 px apart
 * against 15 + 13 = 28 required; play (180,290) to dot2 (180,356) is 66 px
 * against 30. */
#define NEST_MUSIC_PLAY_HIT_R 17
#define NEST_MUSIC_SIDE_HIT_R 15
#define NEST_MUSIC_ALBUM_HIT_R 56

/* ---- colours ---------------------------------------------------------- */

#define NEST_MUSIC_TITLE_COLOR 0xE8EDF5
#define NEST_MUSIC_ARTIST_COLOR 0x9E9EB8
#define NEST_MUSIC_TIME_COLOR 0x9E9EB8
#define NEST_MUSIC_BAR_COLOR1 0xE0D4FC /* pale lavender */
#define NEST_MUSIC_BAR_COLOR2 0x7B8CF6 /* blue-violet */
#define NEST_MUSIC_BAR_COLOR3 0xFFFFFF /* white peak */

/* ---- timing ----------------------------------------------------------- */

#define NEST_MUSIC_VIZ_PERIOD_MS 50   /* 20 Hz: smooth spectrum, ~33% less redraw than 30 Hz */
/* Frames between rotation steps of the bar pattern (33 ms * 8 ~= 0.26 s). */
#define NEST_MUSIC_ROT_FRAMES 8

typedef struct {
    lv_obj_t *spectrum;   /* 232x232 canvas: the 60 bars */
    lv_obj_t *album;      /* circular clip container for the cover */
    lv_obj_t *album_img;  /* cover image, animated for track change / bass pulse */
    lv_obj_t *title;
    lv_obj_t *artist;
    lv_obj_t *prev_btn;
    lv_obj_t *play_btn;
    lv_obj_t *next_btn;
    lv_obj_t *slider;
    lv_obj_t *time_elapsed;
    lv_obj_t *time_total;
    lv_timer_t *ui_timer;   /* 1 s: state / title / slider sync */
    lv_timer_t *viz_timer;  /* ~30 fps: real-energy bars */
    uint16_t bar_level[NEST_MUSIC_BAR_CNT];
    uint32_t bar_rot;
    uint8_t rot_tick;
    uint32_t track_id;
    bool playing;
    bool player_available;
    bool visible;
    bool bars_at_rest; /* last rendered frame was a fully decayed ring */
    bool ready;
} nest_music_state_t;

static nest_music_state_t s_music;

/* Defined further down; ui_timer_cb needs them early. */
static void set_playing(bool playing);
static void set_player_available(bool available);

static bool playback_available(void)
{
    return nest_audio_source_is_available(NEST_AUDIO_SOURCE_SD) &&
           nest_player_is_ready();
}

static void show_unavailable_status(void)
{
    const size_t tracks = nest_player_get_track_count();
    lv_obj_set_style_text_font(s_music.title, &nest_font_16, 0);
    lv_label_set_text(s_music.title, "音频输出不可用");
    lv_label_set_text_fmt(s_music.artist, "%u tracks on SD", (unsigned)tracks);
    lv_label_set_text(s_music.time_elapsed, "");
    lv_label_set_text(s_music.time_total, "");
    lv_slider_set_range(s_music.slider, 0, 1);
    lv_slider_set_value(s_music.slider, 0, LV_ANIM_OFF);
    lv_obj_add_flag(s_music.slider, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_music.time_elapsed, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_music.time_total, LV_OBJ_FLAG_HIDDEN);
}

/* Static, per-bar gain table from the demo: it is what stops the ring from
 * looking like a uniform cog - neighbouring bars sit at different heights even
 * at a constant energy. */
static const uint16_t s_rnd_array[30] = {
    994, 285, 553, 11, 792, 707, 966, 641, 852, 827, 44, 352, 146, 581, 490,
    80, 729, 58, 695, 940, 724, 561, 124, 653, 27, 292, 557, 506, 382, 199,
};

/* Per-band weight, 256 = full scale. A single RMS value cannot give real
 * per-frequency data (no FFT, per AGENTS §10.8), so the ring is shaped: the
 * low band rides highest, the top band stays modest, and s_rnd_array plus the
 * slow rotation keeps it from freezing into a static pattern. */
static const uint16_t s_band_weight[NEST_MUSIC_BAND_CNT] = {256, 208, 160, 112};

static lv_anim_t s_album_anim[2];

static int32_t music_get_cos(int32_t deg, int32_t a)
{
    int32_t r = (lv_trigo_cos(deg) * a);
    r += LV_TRIGO_SIN_MAX / 2;
    return r >> LV_TRIGO_SHIFT;
}

static int32_t music_get_sin(int32_t deg, int32_t a)
{
    int32_t r = lv_trigo_sin(deg) * a;
    return (r + LV_TRIGO_SIN_MAX / 2) >> LV_TRIGO_SHIFT;
}

static lv_color_t spectrum_color(uint16_t v)
{
    if (v < NEST_MUSIC_BAR_COLOR1_STOP) {
        return lv_color_hex(NEST_MUSIC_BAR_COLOR1);
    }
    if (v > (uint32_t)NEST_MUSIC_BAR_COLOR3_STOP) {
        return lv_color_hex(NEST_MUSIC_BAR_COLOR3);
    }
    if (v > NEST_MUSIC_BAR_COLOR2_STOP) {
        return lv_color_mix(lv_color_hex(NEST_MUSIC_BAR_COLOR3),
                            lv_color_hex(NEST_MUSIC_BAR_COLOR2),
                            ((v - NEST_MUSIC_BAR_COLOR2_STOP) * 255) /
                            (NEST_MUSIC_BAR_COLOR3_STOP - NEST_MUSIC_BAR_COLOR2_STOP));
    }
    return lv_color_mix(lv_color_hex(NEST_MUSIC_BAR_COLOR2),
                        lv_color_hex(NEST_MUSIC_BAR_COLOR1),
                        ((v - NEST_MUSIC_BAR_COLOR1_STOP) * 255) /
                        (NEST_MUSIC_BAR_COLOR2_STOP - NEST_MUSIC_BAR_COLOR1_STOP));
}

static void spectrum_draw_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_REFR_EXT_DRAW_SIZE) {
        lv_event_set_ext_draw_size(e, 2);
    } else if (code == LV_EVENT_COVER_CHECK) {
        lv_event_set_cover_res(e, LV_COVER_RES_NOT_COVER);
    } else if (code == LV_EVENT_DRAW_MAIN_BEGIN) {
        lv_obj_t *obj = lv_event_get_target(e);
        lv_layer_t *layer = lv_event_get_layer(e);

        lv_opa_t opa = lv_obj_get_style_opa_recursive(obj, LV_PART_MAIN);
        if (opa < LV_OPA_MIN) {
            return;
        }

        /* The ring is pinned to a fixed screen position (the panel centre band),
         * not to whatever the canvas centre happens to be. */
        lv_point_t center = {NEST_MUSIC_SPECTRUM_CX, NEST_MUSIC_SPECTRUM_CY};

        lv_draw_triangle_dsc_t draw_dsc;
        lv_draw_triangle_dsc_init(&draw_dsc);
        draw_dsc.bg_opa = LV_OPA_COVER;

        for (uint32_t i = 0; i < NEST_MUSIC_BAR_CNT; i++) {
            /* Radius of this bar: rest height plus its smoothed level. */
            const uint16_t v = (uint16_t)(NEST_MUSIC_BAR_REST_RADIUS + s_music.bar_level[i]);
            const uint32_t deg_space = 1;
            /* Start at 12 o'clock and go clockwise. */
            uint32_t deg = i * NEST_MUSIC_DEG_STEP + 90;
            uint32_t di = deg + deg_space;

            draw_dsc.bg_color = spectrum_color(v);

            draw_dsc.p[0].x = center.x + music_get_cos(di, v);
            draw_dsc.p[0].y = center.y + music_get_sin(di, v);

            di += NEST_MUSIC_DEG_STEP - deg_space * 2;

            draw_dsc.p[1].x = center.x + music_get_cos(di, v);
            draw_dsc.p[1].y = center.y + music_get_sin(di, v);

            draw_dsc.p[2].x = center.x + music_get_cos(di, NEST_MUSIC_BAR_INNER_RADIUS);
            draw_dsc.p[2].y = center.y + music_get_sin(di, NEST_MUSIC_BAR_INNER_RADIUS);
            lv_draw_triangle(layer, &draw_dsc);
        }
    }
}

/* ---- white control shapes -------------------------------------------- */

/* The control row is drawn, not imported: three solid #FFFFFF shapes on the
 * dark panel. The demo's button PNGs are round translucent pads with a white
 * glyph inside, and on a 360 circle those pads read as a row of grey bubbles;
 * the shapes alone are what the user asked for and they cost no flash.
 *
 * Picked in the object's own coordinate space: every entry point below is an
 * offset from the object's top-left corner, so moving the row is a constant
 * change and not a re-derivation of the geometry. */

static void draw_white_triangle(lv_layer_t *layer, const lv_area_t *c, lv_coord_t x0,
                                lv_coord_t y0, lv_coord_t x1, lv_coord_t y1,
                                lv_coord_t x2, lv_coord_t y2)
{
    lv_draw_triangle_dsc_t dsc;
    lv_draw_triangle_dsc_init(&dsc);
    dsc.bg_color = lv_color_white();
    dsc.bg_opa = LV_OPA_COVER;
    dsc.p[0].x = c->x1 + x0;
    dsc.p[0].y = c->y1 + y0;
    dsc.p[1].x = c->x1 + x1;
    dsc.p[1].y = c->y1 + y1;
    dsc.p[2].x = c->x1 + x2;
    dsc.p[2].y = c->y1 + y2;
    lv_draw_triangle(layer, &dsc);
}

static void draw_white_rect(lv_layer_t *layer, const lv_area_t *c, lv_coord_t x,
                            lv_coord_t y, lv_coord_t w, lv_coord_t h)
{
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = lv_color_white();
    dsc.bg_opa = LV_OPA_COVER;
    dsc.radius = 0;
    lv_area_t a;
    a.x1 = c->x1 + x;
    a.y1 = c->y1 + y;
    a.x2 = a.x1 + w - 1;
    a.y2 = a.y1 + h - 1;
    lv_draw_rect(layer, &dsc, &a);
}

/* One hook for all three buttons; the target tells them apart. They take no
 * input - nest_music_control_at() owns the hit testing - so the two queries
 * LVGL makes before drawing are all that is needed besides the paint. */
static void ctrl_btn_draw_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_REFR_EXT_DRAW_SIZE) {
        lv_event_set_ext_draw_size(e, 2);
        return;
    }
    if (code == LV_EVENT_COVER_CHECK) {
        lv_event_set_cover_res(e, LV_COVER_RES_NOT_COVER);
        return;
    }
    if (code != LV_EVENT_DRAW_MAIN_BEGIN) {
        return;
    }

    lv_obj_t *obj = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);

    lv_opa_t opa = lv_obj_get_style_opa_recursive(obj, LV_PART_MAIN);
    if (opa < LV_OPA_MIN) {
        return;
    }

    lv_area_t c;
    lv_obj_get_coords(obj, &c);

    if (obj == s_music.play_btn) {
        if (s_music.playing) {
            /* Pause: two bars, ~3 px apart, centred in the 36 px box. */
            draw_white_rect(layer, &c, 11, 5, 9, 26);
            draw_white_rect(layer, &c, 23, 5, 9, 26);
        } else {
            /* Play: one right-pointing triangle. */
            draw_white_triangle(layer, &c, 12, 5, 12, 31, 32, 18);
        }
    } else if (obj == s_music.prev_btn) {
        /* "|<" - bar on the left, triangle apex pointing at it. */
        draw_white_rect(layer, &c, 2, 4, 3, 20);
        draw_white_triangle(layer, &c, 24, 4, 24, 24, 7, 14);
    } else {
        /* ">|" - the mirror of the above. */
        draw_white_triangle(layer, &c, 4, 4, 4, 24, 21, 14);
        draw_white_rect(layer, &c, 22, 4, 3, 20);
    }
}

static void album_fade_anim_cb(void *var, int32_t v)
{
    lv_obj_set_style_image_opa((lv_obj_t *)var, (lv_opa_t)v, 0);
}

static void album_scale_anim_cb(void *obj, int32_t scale)
{
    lv_image_set_scale((lv_obj_t *)obj, (uint32_t)scale);
}

/* Track change: bounce the cover instead of swapping artwork. With a single
 * cover image there is nothing to swap in, and re-parenting/recreating the clip
 * container (what the demo does) would push the new image outside the small
 * spectrum canvas mid-slide, leaving redraw garbage behind it. */
static void track_load(uint32_t id)
{
    (void)id;
    if (!s_music.album_img) {
        return;
    }

    lv_anim_t *a = &s_album_anim[0];
    lv_anim_init(a);
    lv_anim_set_var(a, s_music.album_img);
    lv_anim_set_values(a, NEST_MUSIC_ALBUM_SCALE, NEST_MUSIC_ALBUM_SCALE / 2);
    lv_anim_set_duration(a, 260);
    lv_anim_set_playback_duration(a, 320);
    lv_anim_set_path_cb(a, lv_anim_path_ease_in_out);
    lv_anim_set_exec_cb(a, album_scale_anim_cb);
    lv_anim_start(a);

    a = &s_album_anim[1];
    lv_anim_init(a);
    lv_anim_set_var(a, s_music.album_img);
    lv_anim_set_values(a, LV_OPA_COVER, LV_OPA_50);
    lv_anim_set_duration(a, 260);
    lv_anim_set_playback_duration(a, 320);
    lv_anim_set_exec_cb(a, album_fade_anim_cb);
    lv_anim_start(a);
}

/* ---- real-energy spectrum --------------------------------------------- */

static void viz_timer_cb(lv_timer_t *t)
{
    (void)t;

    const uint8_t energy = (s_music.playing && playback_available())
                               ? nest_player_get_music_energy()
                               : 0;

    /* Overall bar budget for this frame, 0..NEST_MUSIC_BAR_MAX_LEVEL px. */
    const uint32_t base = ((uint32_t)energy * NEST_MUSIC_BAR_MAX_LEVEL) / 255;

    bool changed = false;
    for (uint32_t i = 0; i < NEST_MUSIC_BAR_CNT; i++) {
        const uint32_t j = (i + s_music.bar_rot) % NEST_MUSIC_BAR_CNT;
        const uint32_t shape = s_rnd_array[j % 30];

        uint32_t target = (base * s_band_weight[i / NEST_MUSIC_BAR_PER_BAND_CNT]) >> 8;
        /* Per-bar spread 0.55 .. 1.45 so the ring never reads as a cog. */
        target = (target * (550 + (shape * 900) / 994)) / 1000;
        if (target > NEST_MUSIC_BAR_MAX_LEVEL) {
            target = NEST_MUSIC_BAR_MAX_LEVEL;
        }

        const uint16_t cur = s_music.bar_level[i];
        uint16_t next;
        if (target > cur) {
            /* Fast attack. */
            next = (uint16_t)(cur + (((target - cur) * 3) >> 2));
        } else {
            /* Slow decay. */
            next = (uint16_t)(cur - ((cur - target) >> 2));
        }
        if (next != cur) {
            s_music.bar_level[i] = next;
            changed = true;
        }
    }

    /* Slow rotation of the whole pattern. */
    if (++s_music.rot_tick >= NEST_MUSIC_ROT_FRAMES) {
        s_music.rot_tick = 0;
        s_music.bar_rot = (s_music.bar_rot + 1) % NEST_MUSIC_BAR_CNT;
        changed = true;
    }

    /* Bass pulse on the cover - skipped while the track-change bounce owns the
     * scale (both write the same property). */
    if (s_music.album_img &&
        lv_anim_get(s_music.album_img, album_scale_anim_cb) == NULL) {
        lv_image_set_scale(s_music.album_img, NEST_MUSIC_ALBUM_SCALE + (uint32_t)energy / 16);
    }

    /* Dirty check: a paused / idle page decays to a flat ring and stays there.
     * Re-invalidating a pixel-identical frame ~30x a second is pure bandwidth,
     * so stop once the ring has settled (P0 perf rule). */
    if (!changed && s_music.bars_at_rest) {
        return;
    }
    s_music.bars_at_rest = !changed;
    lv_obj_invalidate(s_music.spectrum);
}

static void ui_timer_cb(lv_timer_t *t)
{
    (void)t;

    if (playback_available()) {
        set_player_available(true);

        size_t index = nest_player_get_current_index();
        if (index != s_music.track_id) {
            s_music.track_id = index;
            lv_label_set_text(s_music.title, nest_player_track_name(index));
            lv_label_set_text(s_music.artist, "SD Card");
            track_load(index);
        }

        nest_player_state_t state = nest_player_get_state();
        if (state != NEST_PLAYER_STATE_PLAYING) {
            if (s_music.playing) {
                set_playing(false);
            }
            lv_label_set_text(s_music.time_elapsed, "0:00");
            lv_label_set_text(s_music.time_total, "0:00");
            lv_slider_set_value(s_music.slider, 0, LV_ANIM_OFF);
            return;
        }
        if (!s_music.playing) {
            set_playing(true);
        }

        uint32_t pos_s = nest_player_get_position_s();
        uint32_t dur_s = nest_player_get_duration_s();
        if (dur_s == 0) {
            dur_s = 1;
        }
        lv_slider_set_range(s_music.slider, 0, (int32_t)dur_s);
        lv_slider_set_value(s_music.slider, (int32_t)pos_s, LV_ANIM_ON);
        lv_label_set_text_fmt(s_music.time_elapsed, "%" LV_PRIu32 ":%02" LV_PRIu32, pos_s / 60,
                              pos_s % 60);
        lv_label_set_text_fmt(s_music.time_total, "%" LV_PRIu32 ":%02" LV_PRIu32, dur_s / 60,
                              dur_s % 60);
        return;
    }

    set_player_available(false);
    show_unavailable_status();
}

static void set_playing(bool playing)
{
    if (s_music.playing == playing) {
        return;
    }
    s_music.playing = playing;
    /* The viz timer reads s_music.playing to gate the energy source, and the
     * shape hook reads it to choose the triangle or the two bars - so flipping
     * the flag and asking for a repaint is the whole update. */
    if (s_music.play_btn) {
        lv_obj_invalidate(s_music.play_btn);
    }
}

static void set_player_available(bool available)
{
    if (available == s_music.player_available) {
        return;
    }

    s_music.player_available = available;
    if (available) {
        lv_obj_clear_flag(s_music.prev_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_music.play_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_music.next_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_music.slider, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_music.time_elapsed, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_music.time_total, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_text_font(s_music.title, &lv_font_montserrat_14, 0);
        size_t index = nest_player_get_current_index();
        s_music.track_id = index;
        lv_label_set_text(s_music.title, nest_player_track_name(index));
        lv_label_set_text(s_music.artist, "SD Card");
    } else {
        set_playing(false);
        lv_obj_add_flag(s_music.prev_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_music.play_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_music.next_btn, LV_OBJ_FLAG_HIDDEN);
    }
}

/* The cover is wrapped in a circular clipping container. Bars are drawn from
 * the centre outwards and the container hides their inner half, which is what
 * makes the spectrum read as a ring hugging the cover (the demo's trick). */
static lv_obj_t *album_image_create(void)
{
    lv_obj_t *cont = lv_obj_create(s_music.spectrum);
    lv_obj_remove_style_all(cont);
    lv_obj_set_size(cont, NEST_MUSIC_ALBUM_SIZE, NEST_MUSIC_ALBUM_SIZE);
    lv_obj_set_style_radius(cont, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_clip_corner(cont, true, 0);
    lv_obj_align(cont, LV_ALIGN_CENTER, 0, 0);

    lv_obj_t *img = lv_image_create(cont);
    lv_image_set_src(img, &img_lv_demo_music_cover_1);
    lv_image_set_antialias(img, false);
    lv_image_set_scale(img, NEST_MUSIC_ALBUM_SCALE);
    lv_obj_center(img);

    s_music.album_img = img;
    return cont;
}

void nest_music_create(lv_obj_t *parent)
{
    if (s_music.ready) {
        return;
    }

    s_music.visible = true;
    s_music.track_id = 0;
    s_music.playing = false;
    s_music.player_available = false;
    s_music.bar_rot = 0;
    s_music.rot_tick = 0;
    s_music.bars_at_rest = false;

    /* Spectrum canvas - deliberately NOT full screen: the 30 fps viz tick
     * invalidates only this 232x232 region. The cover art lives inside it. */
    s_music.spectrum = lv_obj_create(parent);
    lv_obj_remove_style_all(s_music.spectrum);
    lv_obj_set_pos(s_music.spectrum, NEST_MUSIC_SPECTRUM_CX - NEST_MUSIC_SPECTRUM_BOX_R,
                   NEST_MUSIC_SPECTRUM_CY - NEST_MUSIC_SPECTRUM_BOX_R);
    lv_obj_set_size(s_music.spectrum, NEST_MUSIC_SPECTRUM_BOX_R * 2,
                    NEST_MUSIC_SPECTRUM_BOX_R * 2);
    lv_obj_remove_flag(s_music.spectrum, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_music.spectrum, spectrum_draw_event_cb, LV_EVENT_ALL, NULL);
    lv_obj_refresh_ext_draw_size(s_music.spectrum);

    s_music.album = album_image_create();

    s_music.title = lv_label_create(parent);
    lv_obj_set_style_text_font(s_music.title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_music.title, lv_color_hex(NEST_MUSIC_TITLE_COLOR), 0);
    lv_label_set_text(s_music.title, "");
    lv_obj_align(s_music.title, LV_ALIGN_TOP_MID, 0, NEST_MUSIC_TITLE_Y);
    lv_obj_set_style_text_align(s_music.title, LV_TEXT_ALIGN_CENTER, 0);

    s_music.artist = lv_label_create(parent);
    lv_obj_set_style_text_font(s_music.artist, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_music.artist, lv_color_hex(NEST_MUSIC_ARTIST_COLOR), 0);
    lv_label_set_text(s_music.artist, "");
    lv_obj_align(s_music.artist, LV_ALIGN_TOP_MID, 0, NEST_MUSIC_ARTIST_Y);
    lv_obj_set_style_text_align(s_music.artist, LV_TEXT_ALIGN_CENTER, 0);

    /* Control row: previous / play-pause / next, three white shape objects.
     * They are plain lv_objs with no style at all - the shapes are painted by
     * ctrl_btn_draw_cb - and they are not clickable, because nest_touch drives
     * this page through nest_music_control_at() and an LVGL input device that
     * does not exist would only be a second, unconnected source of truth.
     * Play gets the 72 px box (1.5x its old footprint) and the largest hit
     * circle: it is the button that gets tapped. */
    s_music.prev_btn = lv_obj_create(parent);
    lv_obj_remove_style_all(s_music.prev_btn);
    lv_obj_set_size(s_music.prev_btn, NEST_MUSIC_SIDE_BOX, NEST_MUSIC_SIDE_BOX);
    lv_obj_set_pos(s_music.prev_btn, NEST_MUSIC_PREV_X - NEST_MUSIC_SIDE_BOX / 2,
                   NEST_MUSIC_CTRL_ROW_Y - NEST_MUSIC_SIDE_BOX / 2);
    lv_obj_remove_flag(s_music.prev_btn, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_music.prev_btn, ctrl_btn_draw_cb, LV_EVENT_ALL, NULL);

    s_music.next_btn = lv_obj_create(parent);
    lv_obj_remove_style_all(s_music.next_btn);
    lv_obj_set_size(s_music.next_btn, NEST_MUSIC_SIDE_BOX, NEST_MUSIC_SIDE_BOX);
    lv_obj_set_pos(s_music.next_btn, NEST_MUSIC_NEXT_X - NEST_MUSIC_SIDE_BOX / 2,
                   NEST_MUSIC_CTRL_ROW_Y - NEST_MUSIC_SIDE_BOX / 2);
    lv_obj_remove_flag(s_music.next_btn, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_music.next_btn, ctrl_btn_draw_cb, LV_EVENT_ALL, NULL);

    s_music.play_btn = lv_obj_create(parent);
    lv_obj_remove_style_all(s_music.play_btn);
    lv_obj_set_size(s_music.play_btn, NEST_MUSIC_PLAY_BOX, NEST_MUSIC_PLAY_BOX);
    lv_obj_set_pos(s_music.play_btn, NEST_MUSIC_PLAY_X - NEST_MUSIC_PLAY_BOX / 2,
                   NEST_MUSIC_CTRL_ROW_Y - NEST_MUSIC_PLAY_BOX / 2);
    lv_obj_remove_flag(s_music.play_btn, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_music.play_btn, ctrl_btn_draw_cb, LV_EVENT_ALL, NULL);

    /* Progress slider (display only) with elapsed / total time. */
    s_music.slider = lv_slider_create(parent);
    lv_obj_remove_flag(s_music.slider, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_music.slider, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
    lv_obj_set_size(s_music.slider, NEST_MUSIC_SLIDER_W, 3);
    lv_obj_set_pos(s_music.slider, (NEST_LCD_H_RES - NEST_MUSIC_SLIDER_W) / 2, NEST_MUSIC_SLIDER_Y);
    lv_slider_set_range(s_music.slider, 0, 1);
    lv_obj_set_style_bg_image_src(s_music.slider, &img_lv_demo_music_slider_knob, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(s_music.slider, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_pad_all(s_music.slider, 0, LV_PART_KNOB);
    lv_obj_set_style_bg_grad_dir(s_music.slider, LV_GRAD_DIR_HOR, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_music.slider, lv_color_hex(NEST_MUSIC_BAR_COLOR2), LV_PART_INDICATOR);
    lv_obj_set_style_bg_grad_color(s_music.slider, lv_color_hex(NEST_MUSIC_BAR_COLOR1),
                                   LV_PART_INDICATOR);
    lv_obj_set_style_outline_width(s_music.slider, 0, 0);

    s_music.time_elapsed = lv_label_create(parent);
    lv_obj_set_style_text_font(s_music.time_elapsed, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_music.time_elapsed, lv_color_hex(NEST_MUSIC_TIME_COLOR), 0);
    lv_label_set_text(s_music.time_elapsed, "0:00");
    lv_obj_align(s_music.time_elapsed, LV_ALIGN_TOP_LEFT, NEST_MUSIC_TIME_INSET, NEST_MUSIC_TIME_Y);

    s_music.time_total = lv_label_create(parent);
    lv_obj_set_style_text_font(s_music.time_total, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_music.time_total, lv_color_hex(NEST_MUSIC_TIME_COLOR), 0);
    lv_label_set_text(s_music.time_total, "0:00");
    lv_obj_align(s_music.time_total, LV_ALIGN_TOP_RIGHT, -NEST_MUSIC_TIME_INSET, NEST_MUSIC_TIME_Y);

    s_music.ui_timer = lv_timer_create(ui_timer_cb, 1000, NULL);
    s_music.viz_timer = lv_timer_create(viz_timer_cb, NEST_MUSIC_VIZ_PERIOD_MS, NULL);

    if (playback_available()) {
        set_player_available(true);
        set_playing(nest_player_get_state() == NEST_PLAYER_STATE_PLAYING);
    } else {
        show_unavailable_status();
        lv_obj_add_flag(s_music.prev_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_music.play_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_music.next_btn, LV_OBJ_FLAG_HIDDEN);
    }

    s_music.ready = true;
    ESP_LOGI(TAG, "music page ready; demo visuals + real-energy ring");
}

nest_music_control_t nest_music_control_at(uint16_t x, uint16_t y)
{
    if (!s_music.ready) {
        return NEST_MUSIC_CONTROL_NONE;
    }
    if (!playback_available()) {
        return NEST_MUSIC_CONTROL_NONE;
    }

    int32_t dx = (int32_t)x - NEST_MUSIC_PLAY_X;
    int32_t dy = (int32_t)y - NEST_MUSIC_CTRL_ROW_Y;
    if (dx * dx + dy * dy <= NEST_MUSIC_PLAY_HIT_R * NEST_MUSIC_PLAY_HIT_R) {
        return NEST_MUSIC_CONTROL_PLAY_TOGGLE;
    }

    dx = (int32_t)x - NEST_MUSIC_PREV_X;
    if (dx * dx + dy * dy <= NEST_MUSIC_SIDE_HIT_R * NEST_MUSIC_SIDE_HIT_R) {
        return NEST_MUSIC_CONTROL_PREV;
    }

    dx = (int32_t)x - NEST_MUSIC_NEXT_X;
    if (dx * dx + dy * dy <= NEST_MUSIC_SIDE_HIT_R * NEST_MUSIC_SIDE_HIT_R) {
        return NEST_MUSIC_CONTROL_NEXT;
    }

    /* Tapping the cover art also toggles playback. */
    dx = (int32_t)x - NEST_MUSIC_SPECTRUM_CX;
    dy = (int32_t)y - NEST_MUSIC_SPECTRUM_CY;
    if (dx * dx + dy * dy <= NEST_MUSIC_ALBUM_HIT_R * NEST_MUSIC_ALBUM_HIT_R) {
        return NEST_MUSIC_CONTROL_PLAY_TOGGLE;
    }

    return NEST_MUSIC_CONTROL_NONE;
}

void nest_music_handle_control(nest_music_control_t control)
{
    if (!s_music.ready || !playback_available()) {
        return;
    }

    /* Every player call below is a queue post, i.e. asynchronous: the decode
     * task picks it up on its own time. The UI must NOT flip its own artwork
     * from the state read back immediately after the post - that state is still
     * the old one, and painting the new one optimistically made a dropped or
     * rejected command look like a successful tap (tap, artwork flips, next
     * frame it flips back = "it does not play"). ui_timer_cb is the single
     * source of truth: it mirrors nest_player_get_state() onto the button, so
     * a toggle that did not take effect simply does not change anything. */
    switch (control) {
    case NEST_MUSIC_CONTROL_PREV:
        nest_player_prev();
        break;
    case NEST_MUSIC_CONTROL_NEXT:
        nest_player_next();
        break;
    case NEST_MUSIC_CONTROL_PLAY_TOGGLE:
        ESP_LOGI(TAG, "toggle tap: tracks=%u state=%d",
                 (unsigned)nest_player_get_track_count(), (int)nest_player_get_state());
        nest_player_toggle();
        break;
    default:
        break;
    }
}

void nest_music_set_visible(bool visible)
{
    if (!s_music.ready || visible == s_music.visible) {
        return;
    }
    s_music.visible = visible;

    if (visible) {
        if (s_music.ui_timer) {
            lv_timer_resume(s_music.ui_timer);
        }
        if (s_music.viz_timer) {
            lv_timer_resume(s_music.viz_timer);
        }
    } else {
        /* Keep the playing state; only stop the visuals while hidden. */
        if (s_music.viz_timer) {
            lv_timer_pause(s_music.viz_timer);
        }
        if (s_music.ui_timer) {
            lv_timer_pause(s_music.ui_timer);
        }
    }
}
