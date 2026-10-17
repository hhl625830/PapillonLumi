/*
 * nest_music.c - MUSIC player page (Nest-native, no LVGL demo assets).
 *
 * Layout is a clean, original music-player arrangement in the spirit of modern
 * streaming apps (NOT a 1:1 copy of any third-party UI or artwork):
 *   - a large circular "disc" in the upper-centre as the album/cover stand-in
 *     (the user's own SD tracks carry no embedded art, so it is a themed disc);
 *   - song title + artist centred beneath the disc;
 *   - a thin progress bar with elapsed / total time;
 *   - a bottom row of vector controls: prev / play-pause / next.
 *
 * The disc edge breathes with the REAL playback energy
 * (nest_player_get_music_energy(), 0..255 RMS, refreshed every decode frame):
 * a soft halo halo hugs the disc and brightens/pulses with the music. When
 * paused or no track is playing the halo fades out - the disc stays still.
 *
 * Nothing is ported from the LVGL music demo and CONFIG_LV_USE_DEMO_MUSIC is
 * no longer enabled, so the ~170 KB of demo cover/button/slider images and the
 * pre-baked spectrum tables are gone from the firmware image.
 *
 * Touch is driven through nest_touch, not an LVGL input device, so the hit
 * testing lives in nest_music_control_at() and the actions in
 * nest_music_handle_control().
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

/* ---- layout ----------------------------------------------------------- */

/* Disc - large, upper-centre like NetEase cloud music. R 86 -> 100: the old
 * disc read as a small coin floating in empty space. At cy 142 the disc spans
 * y 42..242 and its widest chord stays well inside the round panel. */
#define NEST_MUSIC_DISC_CX 180
#define NEST_MUSIC_DISC_CY 142
#define NEST_MUSIC_DISC_R 100

/* Thin decorative concentric rings around the disc (the NetEase look).
 * r134 at cy142: farthest point from panel centre = 139 px < 180, visible. */
#define NEST_MUSIC_DECO_R1 118
#define NEST_MUSIC_DECO_R2 134
#define NEST_MUSIC_DECO_COLOR 0x3A4152

/* Breathing halo: how far the glow reaches past the disc edge at full energy
 * and how opaque it gets. Driven by the real playback energy. */
#define NEST_MUSIC_GLOW_MAX_PX 20
#define NEST_MUSIC_GLOW_MAX_OPA 150

/* The halo is drawn on its own, smaller object so the 30 fps viz tick only
 * ever invalidates this ~240x240 region instead of the whole 360x360 screen
 * (P0 perf fix). Box = disc radius + max glow reach, centred on the disc. */
#define NEST_MUSIC_GLOW_BOX_R (NEST_MUSIC_DISC_R + NEST_MUSIC_GLOW_MAX_PX)

/* Text / slider / controls. Every row was checked against the round panel
 * (distance from (180,180) <= 180): slider ends at (50,301) -> 178, time
 * labels at (70,320)/(290,320) -> 178, control bottom corners -> <=180. */
#define NEST_MUSIC_TITLE_Y 252
#define NEST_MUSIC_ARTIST_Y 274
#define NEST_MUSIC_SLIDER_Y 298
#define NEST_MUSIC_SLIDER_W 260
#define NEST_MUSIC_TIME_Y 306
#define NEST_MUSIC_TIME_INSET 70
#define NEST_MUSIC_CTRL_ROW_Y 326

#define NEST_MUSIC_PLAY_X 180
#define NEST_MUSIC_PREV_X 118
#define NEST_MUSIC_NEXT_X 242
#define NEST_MUSIC_PLAY_HIT_R 42
#define NEST_MUSIC_SIDE_HIT_R 38
#define NEST_MUSIC_ALBUM_HIT_R 100

/* ---- colours ---------------------------------------------------------- */

#define NEST_MUSIC_TITLE_COLOR 0xE8EDF5
#define NEST_MUSIC_ARTIST_COLOR 0x9E9EB8
#define NEST_MUSIC_TIME_COLOR 0x9E9EB8
#define NEST_MUSIC_GLOW_COLOR 0x8E7BF0 /* soft violet halo */
#define NEST_MUSIC_DISC_FILL 0x14161D   /* vinyl body */
#define NEST_MUSIC_DISC_RIM 0x2C3140    /* thin bright rim + groove rings */
#define NEST_MUSIC_DISC_LABEL 0x363052  /* coloured "cover" label disc */
#define NEST_MUSIC_DISC_LABEL_EDGE 0x554C86 /* cover label edge */
#define NEST_MUSIC_DISC_HUB 0x0A0B10    /* spindle hole */
#define NEST_MUSIC_CTRL_COLOR 0xD2D6E6

/* ---- timing ----------------------------------------------------------- */

#define NEST_MUSIC_VIZ_PERIOD_MS 33

typedef struct {
    lv_obj_t *canvas;     /* static layer: disc + deco rings + controls */
    lv_obj_t *glow_canvas; /* dynamic layer: breathing halo only (below canvas) */
    lv_obj_t *title;
    lv_obj_t *artist;
    lv_obj_t *slider;
    lv_obj_t *time_elapsed;
    lv_obj_t *time_total;
    lv_timer_t *ui_timer;  /* 1 s: state / title / slider sync */
    lv_timer_t *viz_timer; /* ~30 fps: energy halo */
    uint32_t glow;         /* smoothed halo intensity, 0..255 */
    uint32_t track_id;
    bool playing;
    bool player_available;
    bool visible;
    bool ready;
} nest_music_state_t;

static nest_music_state_t s_music;

/* Defined further down; ui_timer_cb and the draw helpers need them early. */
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

/* ---- vector helpers (no image assets) --------------------------------- */

static void draw_rect(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h,
                      lv_color_t color)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = color;
    d.bg_opa = LV_OPA_COVER;
    d.radius = 2;
    lv_area_t a;
    a.x1 = x;
    a.y1 = y;
    a.x2 = x + w - 1;
    a.y2 = y + h - 1;
    lv_draw_rect(layer, &d, &a);
}

static void draw_triangle(lv_layer_t *layer, lv_point_precise_t p0, lv_point_precise_t p1,
                          lv_point_precise_t p2, lv_color_t color)
{
    lv_draw_triangle_dsc_t d;
    lv_draw_triangle_dsc_init(&d);
    d.bg_color = color;
    d.bg_opa = LV_OPA_COVER;
    d.p[0] = p0;
    d.p[1] = p1;
    d.p[2] = p2;
    lv_draw_triangle(layer, &d);
}

/* Soft halo hugging the disc edge: a few concentric translucent rings whose
 * reach and opacity track the (already smoothed) energy. Drawn BEFORE the disc
 * so the disc covers the inner part, leaving only the outer glow. */
static void draw_glow(lv_layer_t *layer, lv_point_t c, uint32_t disc_r, uint32_t reach_px,
                      lv_opa_t opa)
{
    if (opa <= LV_OPA_MIN || reach_px == 0) {
        return;
    }
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(NEST_MUSIC_GLOW_COLOR);
    d.radius = LV_RADIUS_CIRCLE;
    lv_area_t a;
    const int rings = 4;
    for (int k = 0; k < rings; k++) {
        uint32_t rr = disc_r + reach_px * (k + 1) / rings;
        d.bg_opa = (lv_opa_t)((uint32_t)opa * (rings - k) / rings);
        a.x1 = c.x - (int32_t)rr;
        a.y1 = c.y - (int32_t)rr;
        a.x2 = c.x + (int32_t)rr;
        a.y2 = c.y + (int32_t)rr;
        lv_draw_rect(layer, &d, &a);
    }
}

/* Vinyl-style disc: dark body with fine groove rings, a coloured "cover"
 * label disc and a bright spindle dot - the NetEase record look. Rings are
 * drawn by overpainting (circle of groove colour, then circle of body colour
 * 2 px smaller); cheap and asset-free. */
static void draw_disc(lv_layer_t *layer, lv_point_t c, uint32_t radius)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;

    lv_area_t a;

    /* Body. */
    d.bg_color = lv_color_hex(NEST_MUSIC_DISC_FILL);
    d.bg_opa = LV_OPA_COVER;
    a.x1 = c.x - (int32_t)radius;
    a.y1 = c.y - (int32_t)radius;
    a.x2 = c.x + (int32_t)radius;
    a.y2 = c.y + (int32_t)radius;
    lv_draw_rect(layer, &d, &a);

    /* Thin bright rim: rim-coloured disc overdrawn by a 2 px smaller body. */
    d.bg_color = lv_color_hex(NEST_MUSIC_DISC_RIM);
    lv_draw_rect(layer, &d, &a);
    d.bg_color = lv_color_hex(NEST_MUSIC_DISC_FILL);
    a.x1 += 2;
    a.y1 += 2;
    a.x2 -= 2;
    a.y2 -= 2;
    lv_draw_rect(layer, &d, &a);

    /* Grooves: two fine rings in the outer vinyl area (r 0.88R and 0.76R). */
    static const uint8_t groove_pos[2] = {88, 76}; /* per-mille of radius */
    for (int i = 0; i < 2; i++) {
        const int32_t gr = (int32_t)(radius * groove_pos[i] / 100);
        d.bg_color = lv_color_hex(NEST_MUSIC_DISC_RIM);
        d.bg_opa = 110;
        a.x1 = c.x - gr;
        a.y1 = c.y - gr;
        a.x2 = c.x + gr;
        a.y2 = c.y + gr;
        lv_draw_rect(layer, &d, &a);
        d.bg_color = lv_color_hex(NEST_MUSIC_DISC_FILL);
        d.bg_opa = LV_OPA_COVER;
        a.x1 += 1;
        a.y1 += 1;
        a.x2 -= 1;
        a.y2 -= 1;
        lv_draw_rect(layer, &d, &a);
    }

    /* Coloured "cover" label disc with a slightly brighter edge - stands in
     * for the album art the SD tracks do not carry. */
    const int32_t lr = (int32_t)(radius * 55 / 100);
    d.bg_color = lv_color_hex(NEST_MUSIC_DISC_LABEL_EDGE);
    a.x1 = c.x - lr - 2;
    a.y1 = c.y - lr - 2;
    a.x2 = c.x + lr + 2;
    a.y2 = c.y + lr + 2;
    lv_draw_rect(layer, &d, &a);
    d.bg_color = lv_color_hex(NEST_MUSIC_DISC_LABEL);
    a.x1 += 2;
    a.y1 += 2;
    a.x2 -= 2;
    a.y2 -= 2;
    lv_draw_rect(layer, &d, &a);

    /* Spindle hole with a bright centre dot (NetEase has a white pin there). */
    const int32_t hr = lr / 4;
    d.bg_color = lv_color_hex(NEST_MUSIC_DISC_HUB);
    a.x1 = c.x - hr;
    a.y1 = c.y - hr;
    a.x2 = c.x + hr;
    a.y2 = c.y + hr;
    lv_draw_rect(layer, &d, &a);
    const int32_t pr = 4;
    d.bg_color = lv_color_hex(0xF2F5FA);
    a.x1 = c.x - pr;
    a.y1 = c.y - pr;
    a.x2 = c.x + pr;
    a.y2 = c.y + pr;
    lv_draw_rect(layer, &d, &a);
}

/* Two faint concentric rings around the disc - the ambient NetEase rings.
 * Drawn as arcs (stroke only), so they never cover the halo behind them. */
static void draw_deco_rings(lv_layer_t *layer, lv_point_t c)
{
    lv_draw_arc_dsc_t d;
    lv_draw_arc_dsc_init(&d);
    d.color = lv_color_hex(NEST_MUSIC_DECO_COLOR);
    d.width = 2;
    d.start_angle = 0;
    d.end_angle = 360;
    d.center = c;

    static const uint8_t rings[2] = {NEST_MUSIC_DECO_R1, NEST_MUSIC_DECO_R2};
    for (int i = 0; i < 2; i++) {
        d.opa = (i == 0) ? LV_OPA_70 : LV_OPA_40;
        d.radius = rings[i];
        lv_draw_arc(layer, &d);
    }
}

static void draw_controls(lv_layer_t *layer, lv_point_t center)
{
    (void)center;
    lv_color_t c = lv_color_hex(NEST_MUSIC_CTRL_COLOR);
    const int32_t cy = NEST_MUSIC_CTRL_ROW_Y;

    /* Previous: bar + left triangle. */
    draw_rect(layer, NEST_MUSIC_PREV_X - 18, cy - 15, 6, 30, c);
    {
        lv_point_precise_t p0 = {NEST_MUSIC_PREV_X - 8, cy - 15};
        lv_point_precise_t p1 = {NEST_MUSIC_PREV_X - 8, cy + 15};
        lv_point_precise_t p2 = {NEST_MUSIC_PREV_X + 12, cy};
        draw_triangle(layer, p0, p1, p2, c);
    }

    /* Next: right triangle + bar (mirror of prev). */
    {
        lv_point_precise_t p0 = {NEST_MUSIC_NEXT_X - 12, cy - 15};
        lv_point_precise_t p1 = {NEST_MUSIC_NEXT_X + 8, cy - 15};
        lv_point_precise_t p2 = {NEST_MUSIC_NEXT_X + 8, cy + 15};
        draw_triangle(layer, p0, p1, p2, c);
    }
    draw_rect(layer, NEST_MUSIC_NEXT_X + 10, cy - 15, 6, 30, c);

    /* Play / pause in the middle - noticeably larger than the sides, like
     * NetEase's dominant centre button. */
    if (s_music.playing) {
        draw_rect(layer, NEST_MUSIC_PLAY_X - 15, cy - 18, 8, 36, c);
        draw_rect(layer, NEST_MUSIC_PLAY_X + 7, cy - 18, 8, 36, c);
    } else {
        lv_point_precise_t p0 = {NEST_MUSIC_PLAY_X - 13, cy - 18};
        lv_point_precise_t p1 = {NEST_MUSIC_PLAY_X - 13, cy + 18};
        lv_point_precise_t p2 = {NEST_MUSIC_PLAY_X + 17, cy};
        draw_triangle(layer, p0, p1, p2, c);
    }
}

static void canvas_draw_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_REFR_EXT_DRAW_SIZE) {
        lv_event_set_ext_draw_size(e, 0);
    } else if (code == LV_EVENT_COVER_CHECK) {
        lv_event_set_cover_res(e, LV_COVER_RES_NOT_COVER);
    } else if (code == LV_EVENT_DRAW_MAIN_BEGIN) {
        lv_obj_t *obj = lv_event_get_target(e);
        lv_layer_t *layer = lv_event_get_layer(e);

        lv_opa_t opa = lv_obj_get_style_opa_recursive(obj, LV_PART_MAIN);
        if (opa < LV_OPA_MIN) {
            return;
        }

        /* Disc sits at a fixed screen position, not the canvas centre. */
        lv_point_t disc_c = {NEST_MUSIC_DISC_CX, NEST_MUSIC_DISC_CY};

        /* 1) ambient rings around the disc (NetEase look). */
        draw_deco_rings(layer, disc_c);

        /* 2) disc. */
        draw_disc(layer, disc_c, NEST_MUSIC_DISC_R);

        /* 3) controls (only when playback is actually possible). */
        if (s_music.player_available) {
            draw_controls(layer, disc_c);
        }
    }
}

/* The breathing halo lives on a smaller object BELOW the disc canvas. The disc
 * never touches it (the disc is opaque and covers the inner part), so only this
 * ~240x240 region is invalidated at 30 fps - not the whole 360x360 screen. */
static void glow_draw_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_REFR_EXT_DRAW_SIZE) {
        lv_event_set_ext_draw_size(e, 0);
    } else if (code == LV_EVENT_COVER_CHECK) {
        lv_event_set_cover_res(e, LV_COVER_RES_NOT_COVER);
    } else if (code == LV_EVENT_DRAW_MAIN_BEGIN) {
        lv_obj_t *obj = lv_event_get_target(e);
        lv_layer_t *layer = lv_event_get_layer(e);

        lv_opa_t opa = lv_obj_get_style_opa_recursive(obj, LV_PART_MAIN);
        if (opa < LV_OPA_MIN) {
            return;
        }

        /* The halo is always centred on the disc; in this object's local
         * coordinates that is simply the box centre. */
        lv_point_t c = {NEST_MUSIC_GLOW_BOX_R, NEST_MUSIC_GLOW_BOX_R};
        uint32_t reach = (s_music.glow * NEST_MUSIC_GLOW_MAX_PX) / 255;
        lv_opa_t glow_opa = (lv_opa_t)((s_music.glow * NEST_MUSIC_GLOW_MAX_OPA) / 255);
        draw_glow(layer, c, NEST_MUSIC_DISC_R, reach, glow_opa);
    }
}

/* ---- energy halo smoothing -------------------------------------------- */

static void viz_timer_cb(lv_timer_t *t)
{
    (void)t;

    uint8_t energy = (s_music.playing && playback_available())
                         ? nest_player_get_music_energy()
                         : 0;

    /* Fast attack, slow decay so the halo lingers like a real glow. */
    if (energy > s_music.glow) {
        s_music.glow += ((uint32_t)energy - s_music.glow) * 3 / 4;
    } else {
        s_music.glow -= (s_music.glow - energy) >> 3;
    }

    /* Dirty-check: the halo is the only thing the 30 fps tick animates. When
     * the smoothed value has not crossed a step (a steady track, or a paused /
     * idle page where it has decayed to rest) skip the redraw entirely instead
     * of invalidating the screen ~30 times a second for a pixel-identical
     * frame. This is the single biggest redraw-bandwidth saving on MUSIC. */
    static uint32_t s_last_drawn = 0xFFFFu;
    if (s_music.glow == s_last_drawn) {
        return;
    }
    s_last_drawn = s_music.glow;
    lv_obj_invalidate(s_music.glow_canvas);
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
            if (s_music.playing && s_music.visible) {
                lv_obj_invalidate(s_music.canvas);
            }
        }

        nest_player_state_t state = nest_player_get_state();
        if (state != NEST_PLAYER_STATE_PLAYING) {
            if (s_music.playing) {
                set_playing(false);
            }
            lv_label_set_text_fmt(s_music.time_elapsed, "0:00");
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

static void start_viz(void)
{
    if (s_music.viz_timer) {
        lv_timer_resume(s_music.viz_timer);
    }
}

static void stop_viz(void)
{
    if (s_music.viz_timer) {
        lv_timer_pause(s_music.viz_timer);
    }
}

static void set_playing(bool playing)
{
    s_music.playing = playing;
    /* The viz timer reads s_music.playing to gate the energy source, so there
     * is nothing to start/stop here besides refreshing the play/pause icon. */
    lv_obj_invalidate(s_music.canvas);
}

static void set_player_available(bool available)
{
    if (available == s_music.player_available) {
        return;
    }

    s_music.player_available = available;
    if (available) {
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
    }
    lv_obj_invalidate(s_music.canvas);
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
    s_music.glow = 0;

    /* Full-screen canvas: disc + deco rings + controls (the STATIC layer).
     * It only redraws when play/pause/track/availability changes. */
    s_music.canvas = lv_obj_create(parent);
    lv_obj_remove_style_all(s_music.canvas);
    lv_obj_set_pos(s_music.canvas, 0, 0);
    lv_obj_set_size(s_music.canvas, NEST_LCD_H_RES, NEST_LCD_V_RES);
    lv_obj_remove_flag(s_music.canvas, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_music.canvas, canvas_draw_event_cb, LV_EVENT_ALL, NULL);
    lv_obj_refresh_ext_draw_size(s_music.canvas);

    /* Breathing halo on its own smaller object, created BEFORE the disc canvas
     * so it sits underneath it. The 30 fps viz tick invalidates only this
     * ~240x240 region (see viz_timer_cb), not the whole screen. */
    s_music.glow_canvas = lv_obj_create(parent);
    lv_obj_remove_style_all(s_music.glow_canvas);
    lv_obj_set_pos(s_music.glow_canvas,
                   NEST_MUSIC_DISC_CX - NEST_MUSIC_GLOW_BOX_R,
                   NEST_MUSIC_DISC_CY - NEST_MUSIC_GLOW_BOX_R);
    lv_obj_set_size(s_music.glow_canvas, NEST_MUSIC_GLOW_BOX_R * 2,
                    NEST_MUSIC_GLOW_BOX_R * 2);
    lv_obj_remove_flag(s_music.glow_canvas, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_music.glow_canvas, glow_draw_event_cb, LV_EVENT_ALL, NULL);
    lv_obj_refresh_ext_draw_size(s_music.glow_canvas);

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

    /* Progress slider (display only) with elapsed / total time. */
    s_music.slider = lv_slider_create(parent);
    lv_obj_remove_flag(s_music.slider, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_music.slider, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
    lv_obj_set_size(s_music.slider, NEST_MUSIC_SLIDER_W, 3);
    lv_obj_set_pos(s_music.slider, (NEST_LCD_H_RES - NEST_MUSIC_SLIDER_W) / 2, NEST_MUSIC_SLIDER_Y);
    lv_slider_set_range(s_music.slider, 0, 1);
    lv_obj_set_style_bg_opa(s_music.slider, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_bg_color(s_music.slider, lv_color_hex(NEST_MUSIC_GLOW_COLOR), LV_PART_KNOB);
    lv_obj_set_style_pad_all(s_music.slider, 5, LV_PART_KNOB);
    lv_obj_set_style_bg_grad_dir(s_music.slider, LV_GRAD_DIR_HOR, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_music.slider, lv_color_hex(0x7B8CF6), LV_PART_INDICATOR);
    lv_obj_set_style_bg_grad_color(s_music.slider, lv_color_hex(NEST_MUSIC_GLOW_COLOR),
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
    }

    s_music.ready = true;
    ESP_LOGI(TAG, "music page ready; NetEase-spirit layout + energy halo, no demo assets");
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

    /* Tapping the disc also toggles playback. */
    dx = (int32_t)x - NEST_MUSIC_DISC_CX;
    dy = (int32_t)y - NEST_MUSIC_DISC_CY;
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

    switch (control) {
    case NEST_MUSIC_CONTROL_PREV:
        nest_player_prev();
        break;
    case NEST_MUSIC_CONTROL_NEXT:
        nest_player_next();
        break;
    case NEST_MUSIC_CONTROL_PLAY_TOGGLE:
        nest_player_toggle();
        set_playing(nest_player_get_state() != NEST_PLAYER_STATE_PLAYING);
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
        start_viz();
    } else {
        /* Keep the playing state; only stop the visuals while hidden. */
        stop_viz();
        if (s_music.ui_timer) {
            lv_timer_pause(s_music.ui_timer);
        }
    }
}
