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
#include "nest_audio.h"
#include "nest_lcd.h"
#include "nest_player.h"
#include "nest_ui_tokens.h"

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
/* 38 -> 40（V1 P3，4 px 栅格）。标题/歌手块整体命中盒是 y 4..64，仍完整覆盖两行。 */
#define NEST_MUSIC_ARTIST_Y 40

/* 290 -> 300: the centred ring (CY=180) bottoms out at 276, so the control row
 * moves down 10 px to keep a 6 px clearance under the ring. Play box (36) top
 * edge is 282, prev/next (28) top edge 286; the hit boxes (72x52 / 60x52, see
 * below) still clear the page-dot band and the dial.
 *
 * (2026-11-01) The "hit circles (r=17/15)" this line used to describe were
 * replaced by rectangles on 2026-10-31 - circles missed the outer ring of the
 * glyph where a fingertip lands. The drawing is still 36/28 px shapes; only the
 * targets are bigger. */
#define NEST_MUSIC_CTRL_ROW_Y 300
#define NEST_MUSIC_TIME_Y 326
#define NEST_MUSIC_TIME_INSET 110
#define NEST_MUSIC_SLIDER_Y 332
#define NEST_MUSIC_SLIDER_W 60
#define NEST_MUSIC_VOLUME_X 320
#define NEST_MUSIC_VOLUME_Y 120
#define NEST_MUSIC_VOLUME_H 120

/* Grab sector: the right-hand crescent of the dial, several times the area of
 * the 44 px strip, so the control no longer has to be aimed at. Bounded in y
 * to stay clear of the LIST button above and the control-row hit boxes below.
 *
 * ROOT CAUSE FIX (2026-10-31): this used to be bounded to the DIAL (distance
 * from the centre <= 172 px), which silently excluded the band of panel running
 * along the right-hand rim - exactly where a thumb lands. A captured tap at
 * x=359, y=223 sits 184 px from the centre, so it failed the test on every
 * single attempt: the reported "volume cannot be moved at all". The round bezel
 * already bounds what a finger can physically reach; a second, tighter bound of
 * our own only deletes the strip users aim at. So the test is now a rectangle.
 *
 * That is safe with respect to page swipes: the sector only ARMS - it returns
 * false and consumes nothing - and the value changes only once the gesture has
 * committed to vertical travel. A horizontal swipe still turns the page. */
#define NEST_MUSIC_VOLUME_SECTOR_X0 250  /* 70 px right of the dial centre */
#define NEST_MUSIC_VOLUME_SECTOR_TOP 104
#define NEST_MUSIC_VOLUME_SECTOR_BOT 272
#define NEST_MUSIC_VOLUME_LOCK_DY 8      /* px of travel before claiming */
#define NEST_MUSIC_VOLUME_DRAG_SPAN 170  /* px for the full 0..100 sweep */
/* Playlist panel (2026-10-31): opened by tapping the song title, closed by
 * tapping anywhere else, dismissed by picking a row. Its height follows the
 * number of tracks - see playlist_refresh() - so with three files on the card
 * it is a short list instead of a mostly empty 6-row box.
 *
 * Farthest corner of the widest panel, (300, 75 + 5*44 + 16 = 311), sits
 * sqrt(120^2 + 131^2) = 177.6 px from the dial centre: inside the 180 px dial. */
/* V1 决策 P3（2026-11-01）：行高 30 -> 44（触控目标下限），代价是可见行 6 -> 5。
 * 为什么不两者都要：面板最远角必须留在圆内 ——
 *   6 行 x 44：75 + 6*44 + 16 = 355 -> 角 (300,355) 距圆心 212 px，出界 32 px；
 *   5 行 x 44：75 + 5*44 + 16 = 311 -> 角 (300,311) 距圆心 177.6 px，圆内 2.4 px 余量；
 *   左上角 (60,75) 距圆心 159.4 px。
 * 所以要么少一行、要么退回小于 44 的行高。取「少一行 + 真 44」：圆屏上宁可少看一行，
 * 也不要一颗按不准的行。宽度同时从 250 收到 240（4 的倍数，且给右侧 3 px 滚动条留位）。 */
#define NEST_MUSIC_LIST_X 60
#define NEST_MUSIC_LIST_Y 75
#define NEST_MUSIC_LIST_W 240
#define NEST_MUSIC_LIST_PAD 8
#define NEST_MUSIC_LIST_ROW_H 44
#define NEST_MUSIC_LIST_ROWS 5
#define NEST_MUSIC_LIST_TEXT_H 20 /* line height of the 14 px font */

/* Drag inside the list scrolls it; how far before a press turns into a
 * scroll instead of a pick. Below this the release is still a selection. */
#define NEST_MUSIC_LIST_SCROLL_SLOP 12

/* Scroll indicator: a 3 px bar on the panel's right edge, shown only when the
 * list is longer than the window. Without it there is no way to tell that
 * more tracks exist below the sixth row. */
#define NEST_MUSIC_LIST_BAR_W 3
#define NEST_MUSIC_LIST_BAR_X (NEST_MUSIC_LIST_W - 10)

/* The title / artist block IS the playlist button now.
 *
 * WHY: it used to be a 52x36 "LIST" chip at x 236..288, y 64..100. Two things
 * were wrong with it. It was a second, small target to aim at on a round panel
 * whose rim is the least precise place to press; and the song name right above
 * it is the thing users actually look at and prod when they want a different
 * track. Folding the trigger into the name removes a control rather than
 * adding one, which is what this page needs.
 *
 * The box covers both text lines (title top at y=20, artist at y=38, 14 px
 * font) and is deliberately wider than the text so it does not have to be
 * aimed at. Nothing else claims this band: the volume sector starts at y=104
 * and the album hit circle at y=124.
 *
 * Panel half-width over the box: y=20 -> 82 px, y=64 -> 137 px, so the lower
 * two thirds of the box is inside the visible dial; the top corners fall in
 * the cut-off area, which is unreachable-and-invisible rather than harmful. */
#define NEST_MUSIC_TITLE_HIT_X0 96
#define NEST_MUSIC_TITLE_HIT_X1 264
#define NEST_MUSIC_TITLE_HIT_Y0 4
#define NEST_MUSIC_TITLE_HIT_Y1 64

/* A press in that box opens the list only if the finger stayed put. The top of
 * the page is where a horizontal page swipe naturally starts, so the trigger
 * cannot consume the press - it arms, and the release opens the list only when
 * it lands within this radius of the press. Beyond it the gesture stays a
 * swipe and the page turns as before. */
#define NEST_MUSIC_TITLE_TAP_SLOP 14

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

/* Tapping the cover art also toggles playback. */
#define NEST_MUSIC_ALBUM_HIT_R 56

/* Rectangular hit boxes for the control row (2026-10-31).
 *
 * Circles were the reason "prev/next almost never respond": a 22 px circle
 * covers 1521 px² of a 28 px button, so the outer ring of the glyph - where a
 * fingertip actually lands - fell through to the gesture layer. These boxes
 * cover 72 x 52 = 3744 px² each and keep everyone's privacy:
 *   prev x 72..144        play x 150..210        next x 216..288
 *   row y 274..326, clear of the volume sector (ends 272) above and the
 *   page-dot band (starts 341) below. */
#define NEST_MUSIC_SIDE_HALF_W 36
#define NEST_MUSIC_SIDE_HALF_H 26
#define NEST_MUSIC_PLAY_HALF_W 30
#define NEST_MUSIC_PLAY_HALF_H 28

/* ---- colours ---------------------------------------------------------- */

/* V1 设计体系 2026-11-01：文字三级改引用 token，值不变。
 * 频谱三色是数据可视化专用渐变，不属于文字/状态色角色，留在本地。 */
#define NEST_MUSIC_TITLE_COLOR NEST_UI_C_INK_PRIMARY
#define NEST_MUSIC_ARTIST_COLOR NEST_UI_C_INK_SECONDARY
#define NEST_MUSIC_TIME_COLOR NEST_UI_C_INK_SECONDARY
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
    lv_obj_t *playlist;
    lv_obj_t *playlist_rows[NEST_MUSIC_LIST_ROWS];
    lv_obj_t *playlist_bar; /* scroll indicator; hidden when the list fits */
    int16_t playlist_h;     /* current panel height, follows the track count */
    lv_obj_t *volume;
    lv_obj_t *volume_value; /* transient % readout, shown only while dragging */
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
    bool playlist_open;
    bool title_candidate;  /* press seen on the title, not yet a tap */

    /* List scrolling. A press is a candidate pick; once the finger travels
     * past the slop the gesture becomes a scroll and the release no longer
     * selects - otherwise every attempt to scroll would also change track. */
    bool list_grab_active;
    bool list_dragging;
    uint16_t list_grab_y;
    size_t list_grab_offset;
    bool volume_dragging;
    bool volume_candidate; /* sector press seen, not yet claimed as vertical */
    bool volume_relative;  /* sector drag claimed; track from the grab point */
    uint16_t volume_grab_x;
    uint16_t volume_grab_y;
    uint16_t title_grab_x;
    uint16_t title_grab_y;
    uint8_t volume_grab_vol;
    size_t playlist_offset;
} nest_music_state_t;

static nest_music_state_t s_music;

/* Defined further down; ui_timer_cb needs them early. */
static void set_playing(bool playing);
static void set_player_available(bool available);

/* Rows are laid out on ONE geometry that both the drawing and the hit test
 * use:
 *     text_top(row) = PAD + row * ROW_H          (relative to the panel)
 *     hit band(row) = the same rectangle, ROW_H tall, text centred in it
 *
 * WHY (2026-10-31): they used to disagree. The labels were drawn at
 * PAD + row*ROW_H but the hit test divided by ROW_H from the panel's top with
 * no PAD, so every row's text sat 10 px lower than its own hit band and its
 * bottom edge fell INSIDE the next row's band. Captured taps confirmed it:
 * row 0 and row 2 were picked, row 1 - the one whose text straddled the worst
 * boundary - never was, in eight attempts. Alignment, not size, was the bug.
 *
 * The label objects are therefore given the full ROW_H height with the text
 * centred in it (see nest_music_create), so what the eye sees and what the
 * finger hits are the same rectangle. */
static void playlist_refresh(void)
{
    const size_t count = nest_player_get_track_count();
    const size_t current = nest_player_get_current_index();

    /* Clamp only. Re-centring on the current track happens when the list is
     * opened (playlist_recenter); doing it here would yank the list back on
     * every refresh and make scrolling impossible. */
    if (count > NEST_MUSIC_LIST_ROWS) {
        const size_t max_offset = count - NEST_MUSIC_LIST_ROWS;
        if (s_music.playlist_offset > max_offset) {
            s_music.playlist_offset = max_offset;
        }
    } else {
        s_music.playlist_offset = 0;
    }

    size_t visible = count - s_music.playlist_offset;
    if (visible > NEST_MUSIC_LIST_ROWS) {
        visible = NEST_MUSIC_LIST_ROWS;
    }

    for (size_t row = 0; row < NEST_MUSIC_LIST_ROWS; ++row) {
        const size_t index = s_music.playlist_offset + row;
        if (row < visible) {
            lv_label_set_text(s_music.playlist_rows[row], nest_player_track_name(index));
            lv_obj_clear_flag(s_music.playlist_rows[row], LV_OBJ_FLAG_HIDDEN);
            if (index == current) {
                lv_obj_set_style_text_color(s_music.playlist_rows[row],
                                            lv_color_hex(NEST_MUSIC_BAR_COLOR3), 0);
            } else {
                lv_obj_set_style_text_color(s_music.playlist_rows[row],
                                            lv_color_hex(NEST_MUSIC_ARTIST_COLOR), 0);
            }
        } else {
            lv_obj_add_flag(s_music.playlist_rows[row], LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* Panel height follows the content: rows + padding, never a fixed 6-row
     * box with empty lines in it. Also the bound the hit test uses, so
     * tapping below the last row is "outside" and closes the list instead of
     * silently doing nothing. */
    if (s_music.playlist) {
        const int32_t h = (int32_t)visible * NEST_MUSIC_LIST_ROW_H + 2 * NEST_MUSIC_LIST_PAD;
        if (h > 0 && h != s_music.playlist_h) {
            s_music.playlist_h = (int16_t)h;
            lv_obj_set_height(s_music.playlist, h);
        }
    }

    /* Scroll indicator: only meaningful when the list is longer than the
     * window. Thumb size and position are the window/list ratio and the
     * scrolled fraction of the remaining travel, both in integer maths. */
    if (s_music.playlist_bar) {
        const bool needed = count > NEST_MUSIC_LIST_ROWS;
        if (needed != !lv_obj_has_flag(s_music.playlist_bar, LV_OBJ_FLAG_HIDDEN)) {
            if (needed) {
                lv_obj_clear_flag(s_music.playlist_bar, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(s_music.playlist_bar, LV_OBJ_FLAG_HIDDEN);
            }
        }
        if (needed && visible > 0) {
            const int32_t track_h = (int32_t)visible * NEST_MUSIC_LIST_ROW_H;
            int32_t thumb_h = (track_h * NEST_MUSIC_LIST_ROWS) / (int32_t)count;
            if (thumb_h < 12) {
                thumb_h = 12;
            }
            if (thumb_h > track_h) {
                thumb_h = track_h;
            }
            const int32_t travel = (int32_t)count - NEST_MUSIC_LIST_ROWS;
            const int32_t top = NEST_MUSIC_LIST_PAD +
                                ((track_h - thumb_h) * (int32_t)s_music.playlist_offset) /
                                    (travel > 0 ? travel : 1);
            lv_obj_set_size(s_music.playlist_bar, NEST_MUSIC_LIST_BAR_W, thumb_h);
            lv_obj_set_pos(s_music.playlist_bar, NEST_MUSIC_LIST_BAR_X, top);
        }
    }
}

/* Put the playing track in the middle of the window when the list opens, so
 * there are neighbours above AND below it to scroll to. At the two ends the
 * clamp keeps the window full instead of centring on empty space. */
static void playlist_recenter(void)
{
    const size_t count = nest_player_get_track_count();
    if (count <= NEST_MUSIC_LIST_ROWS) {
        s_music.playlist_offset = 0;
        return;
    }
    const size_t current = nest_player_get_current_index();
    const size_t half = NEST_MUSIC_LIST_ROWS / 2;
    size_t offset = (current > half) ? (current - half) : 0;
    const size_t max_offset = count - NEST_MUSIC_LIST_ROWS;
    if (offset > max_offset) {
        offset = max_offset;
    }
    s_music.playlist_offset = offset;
}

static void playlist_set_open(bool open)
{
    s_music.playlist_open = open;
    if (s_music.playlist) {
        if (open) {
            playlist_recenter();
            playlist_refresh();
            lv_obj_clear_flag(s_music.playlist, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_music.playlist, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static bool playback_available(void)
{
    return nest_audio_source_is_available(NEST_AUDIO_SOURCE_SD) &&
           nest_player_is_ready();
}

static void show_unavailable_status(void)
{
    const size_t tracks = nest_player_get_track_count();
    lv_obj_set_style_text_font(s_music.title, NEST_UI_T_BODY_CJK, 0);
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

/* Colour per bar: hue walks the colour wheel once around the ring, and both
 * saturation and value ride that bar's height. So a resting ring reads as a
 * dim rainbow outline and a loud one lights up in full colour.
 *
 * This replaces a height-thresholded gradient (lavender -> blue-violet ->
 * white at v = 62/74/88). Real music tops out around v = 70, so the two upper
 * bands were unreachable and every bar rendered as the same pale lavender -
 * "one colour" and "not lively" were the same bug. Hue is per bar index, and
 * bar_level[] is already rotated, so the whole spectrum slowly drifts. */
static lv_color_t spectrum_color(uint32_t bar_idx, uint16_t level)
{
    const uint16_t hue = (uint16_t)((bar_idx * 360u) / NEST_MUSIC_BAR_CNT);
    const uint32_t lvl = (level > NEST_MUSIC_BAR_MAX_LEVEL) ? NEST_MUSIC_BAR_MAX_LEVEL : level;
    const uint8_t sat = (uint8_t)(150u + (lvl * 105u) / NEST_MUSIC_BAR_MAX_LEVEL); /* 150..255 */
    const uint8_t val = (uint8_t)(80u + (lvl * 175u) / NEST_MUSIC_BAR_MAX_LEVEL);  /*  80..255 */
    return lv_color_hsv_to_rgb(hue, sat, val);
}

/* ---- visualiser auto-gain ------------------------------------------- */

/* Mastered music is heavily compressed: its RMS only moves about +/-10 % (a
 * measured 60..73 out of 255), so ANY fixed mapping - linear, or normalising
 * against the peak alone - leaves the bars moving a few pixels out of 36 and
 * reads as dead. Dynamic range has to be created, not just scaled: track the
 * material's own slow floor and ceiling and stretch what lies between them
 * across the whole bar range. That is what a real auto-ranging meter does.
 *
 * NEGATIVE CONTROL: silence must still read as silence. Floor and ceiling
 * collapse together when nothing is playing, the span drops under the noise
 * threshold, and the output is forced to 0 - so quiet-room noise is never
 * amplified into a ring that looks alive while proving nothing about audio. */
#define NEST_MUSIC_AGC_MIN_SPAN 10u /* below this the window is too flat to stretch */
#define NEST_MUSIC_AGC_SHIFT 5      /* ~1.5 s to re-frame the window */
/* Fallback reference for material too flat to auto-range: roughly -14 dBFS on
 * the 0..255 RMS scale, i.e. where measured playback actually sits. */
#define NEST_MUSIC_AGC_FLAT_REF 96u
/* Gate: the peak-hold release leaves a short tail of 1..3 after playback
 * stops, and the flat fallback below would amplify that into a faintly
 * breathing ring. Nothing that quiet is music. */
#define NEST_MUSIC_AGC_NOISE_GATE 3u

static uint8_t s_agc_lo = 0;
static uint8_t s_agc_hi = 0;

static uint8_t agc_normalise(uint8_t energy)
{
    if (energy < NEST_MUSIC_AGC_NOISE_GATE) {
        return 0; /* silence is silence, before any gain is applied */
    }
    /* The +/-1 rounding term matters: a plain `diff >> N` is 0 for every diff
     * below 2^N, and real music moves by less than that (60 vs 73), so the
     * bounds would freeze and the window would never re-frame. */
    if (energy > s_agc_hi) {
        s_agc_hi = energy;                    /* instant: never clip a peak */
    } else {
        const uint32_t d = (uint32_t)s_agc_hi - energy;
        s_agc_hi -= (uint8_t)((d + (1u << NEST_MUSIC_AGC_SHIFT) - 1u) >> NEST_MUSIC_AGC_SHIFT);
    }
    if (energy < s_agc_lo) {
        s_agc_lo = energy;                    /* instant: catch quiet phrases */
    } else {
        const uint32_t d = energy - (uint32_t)s_agc_lo;
        s_agc_lo += (uint8_t)((d + (1u << NEST_MUSIC_AGC_SHIFT) - 1u) >> NEST_MUSIC_AGC_SHIFT);
    }

    const uint32_t span = (uint32_t)s_agc_hi - (uint32_t)s_agc_lo;
    if (span < NEST_MUSIC_AGC_MIN_SPAN) {
        /* Too flat to stretch - a very heavily compressed track. Fall back to
         * a gentle absolute response so it still breathes instead of freezing
         * at zero. Silence still lands here with energy == 0 and returns 0,
         * so the negative control above holds in this path too. */
        const uint32_t lvl = ((uint32_t)energy * 255u) / NEST_MUSIC_AGC_FLAT_REF;
        return (uint8_t)(lvl > 255u ? 255u : lvl);
    }
    const uint32_t lvl = ((uint32_t)(energy - s_agc_lo) * 255u) / span;
    return (uint8_t)(lvl > 255u ? 255u : lvl);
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

            draw_dsc.bg_color = spectrum_color(i, s_music.bar_level[i]);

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

/* Volume control helpers. Defined further down (next to the touch handling),
 * forward-declared here because the 20 Hz viz timer has to retire the transient
 * readout and C needs the prototype before that call. */
static void volume_apply(uint8_t percent);
static void volume_readout_tick(void);

static void viz_timer_cb(lv_timer_t *t)
{
    (void)t;

    /* Retire the volume % bubble once the value settles. Cheap: it returns
     * immediately while the bubble is already hidden. */
    volume_readout_tick();

    /* Always run the AGC, including on silence: that lets the peak fall back
     * to the floor when playback stops, so the next track does not open
     * slammed against a stale gain. */
    const uint8_t raw = (s_music.playing && playback_available())
                            ? nest_player_get_music_energy()
                            : 0;
    const uint8_t energy = agc_normalise(raw);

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
        playlist_refresh();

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
        lv_obj_set_style_text_font(s_music.title, NEST_UI_T_BODY, 0);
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
    s_music.playlist_open = false;
    s_music.playlist_offset = 0;
    s_music.title_candidate = false;
    s_music.list_grab_active = false;
    s_music.list_dragging = false;
    s_music.volume_dragging = false;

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
    lv_obj_set_style_text_font(s_music.title, NEST_UI_T_BODY, 0);
    lv_obj_set_style_text_color(s_music.title, lv_color_hex(NEST_MUSIC_TITLE_COLOR), 0);
    lv_label_set_text(s_music.title, "");
    lv_obj_align(s_music.title, LV_ALIGN_TOP_MID, 0, NEST_MUSIC_TITLE_Y);
    lv_obj_set_style_text_align(s_music.title, LV_TEXT_ALIGN_CENTER, 0);
    /* A 1 px rule under the name: the quietest way to say "tap me" on a page
     * that already carries a ring, a slider, a volume strip and three buttons.
     * The label is auto-sized, so the rule hugs the text instead of spanning
     * the panel. */
    lv_obj_set_style_border_side(s_music.title, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(s_music.title, 1, 0);
    lv_obj_set_style_border_color(s_music.title, lv_color_hex(NEST_MUSIC_ARTIST_COLOR), 0);
    lv_obj_set_style_border_opa(s_music.title, LV_OPA_40, 0);
    lv_obj_set_style_pad_bottom(s_music.title, 2, 0);

    s_music.artist = lv_label_create(parent);
    lv_obj_set_style_text_font(s_music.artist, NEST_UI_T_BODY, 0);
    lv_obj_set_style_text_color(s_music.artist, lv_color_hex(NEST_MUSIC_ARTIST_COLOR), 0);
    lv_label_set_text(s_music.artist, "");
    lv_obj_align(s_music.artist, LV_ALIGN_TOP_MID, 0, NEST_MUSIC_ARTIST_Y);
    lv_obj_set_style_text_align(s_music.artist, LV_TEXT_ALIGN_CENTER, 0);

    s_music.volume = lv_slider_create(parent);
    lv_obj_remove_flag(s_music.volume, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    /* Option B: a capsule track instead of the old 4 px bare bar. Widened 10 ->
     * 14 px (2026-10-31) because on a round panel the strip sits out on the rim
     * where a fingertip is least precise; the knob went 14 -> 18 px with it so
     * the level is readable at a glance. Both stay centred on VOLUME_X. */
    lv_obj_set_size(s_music.volume, 14, NEST_MUSIC_VOLUME_H);
    lv_obj_set_pos(s_music.volume, NEST_MUSIC_VOLUME_X - 7, NEST_MUSIC_VOLUME_Y);
    lv_slider_set_range(s_music.volume, 0, 100);
    lv_slider_set_value(s_music.volume, nest_audio_get_volume(), LV_ANIM_OFF);
    lv_obj_set_style_radius(s_music.volume, 5, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_music.volume, lv_color_hex(0x2A2A3A), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_music.volume, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_music.volume, 5, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_music.volume, lv_color_hex(NEST_MUSIC_BAR_COLOR2), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_music.volume, LV_OPA_COVER, LV_PART_INDICATOR);
    /* Knob: one clean white dot, no border - the only element allowed to be bright. */
    lv_obj_set_style_bg_color(s_music.volume, lv_color_hex(NEST_MUSIC_BAR_COLOR3), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(s_music.volume, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_width(s_music.volume, 18, LV_PART_KNOB);
    lv_obj_set_style_height(s_music.volume, 18, LV_PART_KNOB);
    lv_obj_set_style_radius(s_music.volume, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_border_width(s_music.volume, 0, LV_PART_KNOB);

    /* Transient % bubble - hidden until the user actually moves the control. */
    s_music.volume_value = lv_label_create(parent);
    lv_obj_set_style_text_font(s_music.volume_value, NEST_UI_T_BODY, 0);
    lv_obj_set_style_text_color(s_music.volume_value, lv_color_hex(0x15161F), 0);
    lv_obj_set_style_bg_color(s_music.volume_value, lv_color_hex(NEST_MUSIC_TITLE_COLOR), 0);
    lv_obj_set_style_bg_opa(s_music.volume_value, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_music.volume_value, 6, 0);
    lv_obj_set_style_pad_all(s_music.volume_value, 3, 0);
    lv_label_set_text(s_music.volume_value, "70");
    lv_obj_add_flag(s_music.volume_value, LV_OBJ_FLAG_HIDDEN);

    s_music.playlist = lv_obj_create(parent);
    lv_obj_remove_style_all(s_music.playlist);
    lv_obj_set_size(s_music.playlist, NEST_MUSIC_LIST_W, 2 * NEST_MUSIC_LIST_PAD);
    lv_obj_set_pos(s_music.playlist, NEST_MUSIC_LIST_X, NEST_MUSIC_LIST_Y);
    s_music.playlist_h = 2 * NEST_MUSIC_LIST_PAD;
    lv_obj_set_style_bg_color(s_music.playlist, lv_color_hex(0x171827), 0);
    lv_obj_set_style_bg_opa(s_music.playlist, LV_OPA_90, 0);
    lv_obj_set_style_radius(s_music.playlist, 12, 0);
    for (size_t row = 0; row < NEST_MUSIC_LIST_ROWS; ++row) {
        s_music.playlist_rows[row] = lv_label_create(s_music.playlist);
        lv_obj_set_width(s_music.playlist_rows[row], NEST_MUSIC_LIST_W - 30);
        /* The full row height, with the text centred inside it, so the text the
         * user aims at and the band the hit test measures are one rectangle
         * (see playlist_refresh for the bug this alignment fixes). */
        lv_obj_set_height(s_music.playlist_rows[row], NEST_MUSIC_LIST_ROW_H);
        lv_obj_set_style_pad_top(s_music.playlist_rows[row],
                                 (NEST_MUSIC_LIST_ROW_H - NEST_MUSIC_LIST_TEXT_H) / 2, 0);
        lv_obj_set_pos(s_music.playlist_rows[row], 14,
                       NEST_MUSIC_LIST_PAD + (int32_t)row * NEST_MUSIC_LIST_ROW_H);
        lv_obj_set_style_text_font(s_music.playlist_rows[row], NEST_UI_T_BODY, 0);
        lv_label_set_long_mode(s_music.playlist_rows[row], LV_LABEL_LONG_DOT);
    }

    /* Scroll indicator (see NEST_MUSIC_LIST_BAR_W): created after the rows so
     * it paints over them, and hidden until the list outgrows the window. */
    s_music.playlist_bar = lv_obj_create(s_music.playlist);
    lv_obj_remove_style_all(s_music.playlist_bar);
    lv_obj_remove_flag(s_music.playlist_bar, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(s_music.playlist_bar, lv_color_hex(NEST_MUSIC_ARTIST_COLOR), 0);
    lv_obj_set_style_bg_opa(s_music.playlist_bar, LV_OPA_50, 0);
    lv_obj_set_style_radius(s_music.playlist_bar, 2, 0);
    lv_obj_add_flag(s_music.playlist_bar, LV_OBJ_FLAG_HIDDEN);
    playlist_set_open(false);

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
    lv_obj_set_style_text_font(s_music.time_elapsed, NEST_UI_T_BODY, 0);
    lv_obj_set_style_text_color(s_music.time_elapsed, lv_color_hex(NEST_MUSIC_TIME_COLOR), 0);
    lv_label_set_text(s_music.time_elapsed, "0:00");
    lv_obj_align(s_music.time_elapsed, LV_ALIGN_TOP_LEFT, NEST_MUSIC_TIME_INSET, NEST_MUSIC_TIME_Y);

    s_music.time_total = lv_label_create(parent);
    lv_obj_set_style_text_font(s_music.time_total, NEST_UI_T_BODY, 0);
    lv_obj_set_style_text_color(s_music.time_total, lv_color_hex(NEST_MUSIC_TIME_COLOR), 0);
    lv_label_set_text(s_music.time_total, "0:00");
    lv_obj_align(s_music.time_total, LV_ALIGN_TOP_RIGHT, -NEST_MUSIC_TIME_INSET, NEST_MUSIC_TIME_Y);

    s_music.ui_timer = lv_timer_create(ui_timer_cb, 1000, NULL);
    s_music.viz_timer = lv_timer_create(viz_timer_cb, NEST_MUSIC_VIZ_PERIOD_MS, NULL);

    if (playback_available()) {
        set_player_available(true);
        set_playing(nest_player_get_state() == NEST_PLAYER_STATE_PLAYING);
        playlist_refresh();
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
    if (dx >= -NEST_MUSIC_PLAY_HALF_W && dx <= NEST_MUSIC_PLAY_HALF_W &&
        dy >= -NEST_MUSIC_PLAY_HALF_H && dy <= NEST_MUSIC_PLAY_HALF_H) {
        return NEST_MUSIC_CONTROL_PLAY_TOGGLE;
    }

    dx = (int32_t)x - NEST_MUSIC_PREV_X;
    if (dx >= -NEST_MUSIC_SIDE_HALF_W && dx <= NEST_MUSIC_SIDE_HALF_W &&
        dy >= -NEST_MUSIC_SIDE_HALF_H && dy <= NEST_MUSIC_SIDE_HALF_H) {
        return NEST_MUSIC_CONTROL_PREV;
    }

    dx = (int32_t)x - NEST_MUSIC_NEXT_X;
    if (dx >= -NEST_MUSIC_SIDE_HALF_W && dx <= NEST_MUSIC_SIDE_HALF_W &&
        dy >= -NEST_MUSIC_SIDE_HALF_H && dy <= NEST_MUSIC_SIDE_HALF_H) {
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

/* Volume UI (option B, 2026-10-31): a capsule track plus a transient numeric
 * readout. The number is shown only while the value is changing and fades out
 * about a second after release, so the control keeps the page's single-purpose
 * restraint instead of parking a permanent digit on screen. */

#define NEST_MUSIC_VOLUME_READOUT_MS 1000

static uint32_t s_volume_shown_ms = 0;

/* True over the right-hand crescent of the dial that grabs the volume.
 * Now a rectangle (see NEST_MUSIC_VOLUME_SECTOR_X0 for why the polar test was
 * dropped): the round bezel is the only bound that matters, and a tighter one
 * of our own just removed the rim band people aim at. */
static bool in_volume_sector(uint16_t x, uint16_t y)
{
    if (y < NEST_MUSIC_VOLUME_SECTOR_TOP || y > NEST_MUSIC_VOLUME_SECTOR_BOT) {
        return false;
    }
    if (x < NEST_MUSIC_VOLUME_SECTOR_X0) {
        return false;
    }
    return true;
}

/* True over the title / artist block, which is the playlist trigger. A plain
 * rectangle: the round bezel already bounds what a finger can reach, and a
 * second tighter bound of our own only removed the strip users aim at (the
 * lesson from the volume sector, same panel, same day). */
static bool in_title_box(uint16_t x, uint16_t y)
{
    return x >= NEST_MUSIC_TITLE_HIT_X0 && x <= NEST_MUSIC_TITLE_HIT_X1 &&
           y >= NEST_MUSIC_TITLE_HIT_Y0 && y <= NEST_MUSIC_TITLE_HIT_Y1;
}

/* Single writer for the volume control.
 *
 * The hit test and the drag branch used to each carry their own copy of
 * "clamp -> set audio -> set slider". Two copies of the same rule drift, and
 * this is one knob that has to stay honest, so both paths now call this. */
static void volume_apply(uint8_t percent)
{
    (void)nest_audio_set_volume(percent);
    lv_slider_set_value(s_music.volume, percent, LV_ANIM_OFF);

    if (!s_music.volume_value) {
        return;
    }
    lv_label_set_text_fmt(s_music.volume_value, "%u", (unsigned)percent);

    /* Track the knob using the SAME mapping the touch code uses - top of the
     * track is 100 %. LVGL's own knob placement depends on an internal reversed
     * flag, so deriving the position here keeps the bubble and the drag feel
     * consistent regardless of how the widget arranges itself. */
    const int32_t knob_y = NEST_MUSIC_VOLUME_Y +
                           (int32_t)((NEST_MUSIC_VOLUME_H * (100 - percent)) / 100);
    lv_obj_set_pos(s_music.volume_value, NEST_MUSIC_VOLUME_X - 40, knob_y - 11);
    lv_obj_clear_flag(s_music.volume_value, LV_OBJ_FLAG_HIDDEN);
    s_volume_shown_ms = lv_tick_get();
}

/* Called from the 20 Hz viz timer: retire the readout once the value settles. */
static void volume_readout_tick(void)
{
    if (!s_music.volume_value ||
        lv_obj_has_flag(s_music.volume_value, LV_OBJ_FLAG_HIDDEN)) {
        return;
    }
    if (lv_tick_elaps(s_volume_shown_ms) >= NEST_MUSIC_VOLUME_READOUT_MS) {
        lv_obj_add_flag(s_music.volume_value, LV_OBJ_FLAG_HIDDEN);
    }
}

bool nest_music_handle_touch(uint16_t x, uint16_t y, bool pressed)
{
    if (!s_music.ready || !playback_available()) {
        return false;
    }

    /* Any release ends a volume gesture, checked before anything else so an
     * overlay cannot strand a grab: a stale candidate would apply its stored
     * grab point to the next touch and jump the volume on its own. */
    if (!pressed) {
        const bool owned = s_music.volume_dragging || s_music.volume_candidate;
        s_music.volume_dragging = false;
        s_music.volume_candidate = false;
        s_music.volume_relative = false;
        if (owned) {
            return true;
        }
    }

    /* An open list owns the whole page: press, move and release are all
     * swallowed, so a swipe cannot both turn the page and leave the panel
     * hanging over the new one. */
    if (s_music.playlist_open) {
        const int32_t lx = (int32_t)x - NEST_MUSIC_LIST_X;
        const int32_t ly = (int32_t)y - NEST_MUSIC_LIST_Y;
        const bool inside = lx >= 0 && lx < NEST_MUSIC_LIST_W && ly >= 0 &&
                            ly < (int32_t)s_music.playlist_h;

        if (pressed) {
            /* handle_touch only knows pressed / released, so the first pressed
             * event of a gesture (the DOWN) is the one that starts the grab;
             * the release clears it and the next press starts a fresh one. */
            if (!s_music.list_grab_active) {
                s_music.list_grab_active = true;
                s_music.list_dragging = false;
                s_music.list_grab_y = y;
                s_music.list_grab_offset = s_music.playlist_offset;
                return true;
            }
            if (!inside) {
                return true; /* dragged off the panel: nothing to scroll to */
            }
            const int32_t dy = (int32_t)y - (int32_t)s_music.list_grab_y;
            if (!s_music.list_dragging) {
                if (dy > NEST_MUSIC_LIST_SCROLL_SLOP || dy < -NEST_MUSIC_LIST_SCROLL_SLOP) {
                    s_music.list_dragging = true;
                } else {
                    return true; /* still a pick candidate */
                }
            }
            /* Finger down = move towards the start of the list. Whole rows, so
             * the selection bands can never end up half-scrolled. */
            const int32_t rows = -dy / NEST_MUSIC_LIST_ROW_H;
            const size_t count = nest_player_get_track_count();
            if (count > NEST_MUSIC_LIST_ROWS) {
                const size_t max_offset = count - NEST_MUSIC_LIST_ROWS;
                int32_t want = (int32_t)s_music.list_grab_offset + rows;
                if (want < 0) {
                    want = 0;
                }
                if (want > (int32_t)max_offset) {
                    want = (int32_t)max_offset;
                }
                if ((size_t)want != s_music.playlist_offset) {
                    s_music.playlist_offset = (size_t)want;
                    playlist_refresh();
                }
            }
            return true;
        }

        /* Release. A scrolled gesture never selects - otherwise every attempt
         * to reach track 40 would drop you on whatever row the finger left. */
        const bool was_scrolling = s_music.list_dragging;
        s_music.list_grab_active = false;
        s_music.list_dragging = false;

        if (!was_scrolling && inside) {
            const int32_t row_y = ly - NEST_MUSIC_LIST_PAD;
            if (row_y >= 0) {
                const size_t row = (size_t)(row_y / NEST_MUSIC_LIST_ROW_H);
                const size_t index = s_music.playlist_offset + row;
                if (index < nest_player_get_track_count()) {
                    nest_player_play_index(index);
                }
            }
        }
        playlist_set_open(false);
        return true;
    }

    /* --- Song title opens the playlist ---------------------------------
     * Armed by the press, opened by the release, and only when the release
     * lands near the press. The press must NOT be consumed: the top of the
     * page is exactly where a horizontal page swipe starts, so arming here
     * and deciding at release keeps paging intact - the same rule the volume
     * sector uses for the same reason. */
    if (!pressed && s_music.title_candidate) {
        s_music.title_candidate = false;
        const int32_t ddx = (int32_t)x - (int32_t)s_music.title_grab_x;
        const int32_t ddy = (int32_t)y - (int32_t)s_music.title_grab_y;
        if (ddx * ddx + ddy * ddy <=
            NEST_MUSIC_TITLE_TAP_SLOP * NEST_MUSIC_TITLE_TAP_SLOP) {
            playlist_set_open(true);
            return true;
        }
        return false; /* it was a swipe; let the gesture layer finish it */
    }
    if (pressed && in_title_box(x, y)) {
        s_music.title_candidate = true;
        s_music.title_grab_x = x;
        s_music.title_grab_y = y;
        return false;
    }

    /* --- Volume --------------------------------------------------------
     * Three ways in:
     *   1. on the slider strip      -> absolute jump, immediately
     *   2. strip drag already live  -> keep following absolutely
     *   3. right-hand sector        -> relative slide, claimed only once the
     *                                  gesture has clearly gone vertical
     *
     * Path 3 exists because the strip is 44 px wide on the rim of a round
     * panel; aiming at it was the whole complaint. Note that arming on press
     * alone does NOT change the volume - every horizontal swipe starting on
     * the right would otherwise become a volume change instead of a page turn,
     * so the gesture is only claimed once it has committed to vertical. */

    /* 1. Directly on the strip: jump to the grabbed height. */
    const int32_t dx = (int32_t)x - NEST_MUSIC_VOLUME_X;
    if (dx >= -28 && dx <= 28) {
        const int32_t dy = (int32_t)y - NEST_MUSIC_VOLUME_Y;
        if (dy >= -16 && dy <= NEST_MUSIC_VOLUME_H + 16) {
            s_music.volume_dragging = true;
            s_music.volume_candidate = false;
            /* Clamp in SIGNED arithmetic first. The old code did
             * `(uint32_t)(H - dy)`; with dy up to H+12 the subtraction went
             * negative and wrapped to a huge unsigned value, so the "too big"
             * clamp fired and the volume snapped to 100 % - dragging past the
             * bottom of the slider jumped to full instead of to silence. */
            int32_t pos = dy;
            if (pos < 0) {
                pos = 0;
            }
            if (pos > NEST_MUSIC_VOLUME_H) {
                pos = NEST_MUSIC_VOLUME_H;
            }
            volume_apply((uint8_t)(((NEST_MUSIC_VOLUME_H - pos) * 100) / NEST_MUSIC_VOLUME_H));
            return true;
        }
    }

    /* 2. A strip drag already claimed: follow the finger anywhere. */
    if (s_music.volume_dragging) {
        int32_t pos = (int32_t)y - NEST_MUSIC_VOLUME_Y;
        if (pos < 0) {
            pos = 0;
        }
        if (pos > NEST_MUSIC_VOLUME_H) {
            pos = NEST_MUSIC_VOLUME_H;
        }
        volume_apply((uint8_t)(((NEST_MUSIC_VOLUME_H - pos) * 100) / NEST_MUSIC_VOLUME_H));
        return true;
    }

    /* 3. Sector drag: armed by the press, claimed once it turns vertical. */
    if (s_music.volume_candidate) {
        const int32_t ddx = (int32_t)x - (int32_t)s_music.volume_grab_x;
        const int32_t ddy = (int32_t)y - (int32_t)s_music.volume_grab_y;
        if (!s_music.volume_relative) {
            /* Not decisive yet - stay out of the way. */
            if (ddy * ddy < NEST_MUSIC_VOLUME_LOCK_DY * NEST_MUSIC_VOLUME_LOCK_DY) {
                return false;
            }
            /* More sideways than vertical: a page swipe, not the volume. */
            if (ddy * ddy < ddx * ddx) {
                s_music.volume_candidate = false;
                return false;
            }
            s_music.volume_relative = true;
        }
        /* Relative to the grab point, so the press never has to land on the
         * strip. Upwards is louder because the slider's top end is 100 %; the
         * span is wider than the slider itself to keep the feel fine. */
        int32_t pct = (int32_t)s_music.volume_grab_vol -
                      (ddy * 100) / NEST_MUSIC_VOLUME_DRAG_SPAN;
        if (pct < 0) {
            pct = 0;
        }
        if (pct > 100) {
            pct = 100;
        }
        volume_apply((uint8_t)pct);
        return true;
    }
    if (in_volume_sector(x, y)) {
        s_music.volume_candidate = true;
        s_music.volume_relative = false;
        s_music.volume_grab_x = x;
        s_music.volume_grab_y = y;
        s_music.volume_grab_vol = nest_audio_get_volume();
        return false; /* still free to become a horizontal page swipe */
    }
    return false;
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
        /* The list must not survive a page change: it would hang over whatever
         * page comes next and swallow its first tap. */
        playlist_set_open(false);
        s_music.list_grab_active = false;
        s_music.list_dragging = false;
        /* Keep the playing state; only stop the visuals while hidden. */
        if (s_music.viz_timer) {
            lv_timer_pause(s_music.viz_timer);
        }
        if (s_music.ui_timer) {
            lv_timer_pause(s_music.ui_timer);
        }
    }
}
