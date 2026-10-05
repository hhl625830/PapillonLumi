/*
 * nest_music.c - MP3 player page ported from the LVGL music demo.
 *
 * The visual core (circular spectrum bars, pulsing album art, track
 * switching animations) is ported from
 * components/lvgl/demos/music/lv_demo_music_main.c and re-laid-out for the
 * 360x360 round screen with the nest black theme. Assets and spectrum data
 * come from the LVGL demo build (CONFIG_LV_USE_DEMO_MUSIC) instead of being
 * duplicated in main/assets.
 *
 * This project drives touch through nest_touch, not an LVGL input device, so
 * the demo's click callbacks are replaced by hit-testing in
 * nest_music_control_at() and actions in nest_music_handle_control().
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

/* LVGL music demo assets (linked from the lvgl component). */
LV_IMAGE_DECLARE(img_lv_demo_music_cover_1);
LV_IMAGE_DECLARE(img_lv_demo_music_cover_2);
LV_IMAGE_DECLARE(img_lv_demo_music_cover_3);
LV_IMAGE_DECLARE(img_lv_demo_music_btn_prev);
LV_IMAGE_DECLARE(img_lv_demo_music_btn_next);
LV_IMAGE_DECLARE(img_lv_demo_music_btn_play);
LV_IMAGE_DECLARE(img_lv_demo_music_btn_pause);
LV_IMAGE_DECLARE(img_lv_demo_music_slider_knob);

/* Spectrum tables are defined in the demo translation unit that includes
 * demos/music/assets/spectrum_*.h; reference them instead of re-including
 * the headers (which would create duplicate definitions). The row counts
 * must match the demo asset headers. */
extern const uint16_t spectrum_1[444][4];
extern const uint16_t spectrum_2[780][4];
extern const uint16_t spectrum_3[1023][4];

#define NEST_MUSIC_TRACK_CNT 3

/* Whole-circle spectrum: 60 bars, one every 6 degrees. The native demo uses
 * 20 half-circle bars plus a mirrored copy (4.5 degrees apart); 60 unmirrored
 * bars gives the same visual density on a round screen. */
#define NEST_MUSIC_BAR_CNT 60
#define NEST_MUSIC_DEG_STEP (360 / NEST_MUSIC_BAR_CNT)
#define NEST_MUSIC_BAND_CNT 4
#define NEST_MUSIC_BAR_PER_BAND_CNT (NEST_MUSIC_BAR_CNT / NEST_MUSIC_BAND_CNT)

/* Bars are drawn from the centre outwards, exactly like the native demo: the
 * album cover covers their inner half, so only the outer part shows as a
 * chunky ring hugging the cover. Cutting the bars short (a real ring with a
 * non-zero inner radius) loses that look, so keep the inner radius at 0.
 * 60 whole-circle bars keeps them dense enough to read as a solid band. */
#define NEST_MUSIC_BAR_INNER_RADIUS 0
/* Rest radius sits just outside the 70 px cover radius, so a paused track
 * shows only a hairline ring and the bars have to grow out of the cover to be
 * seen. The native demo does the same: rest 82 against an 88 px cover. */
#define NEST_MUSIC_BAR_REST_RADIUS 72
#define NEST_MUSIC_BAR_COLOR1_STOP 76
#define NEST_MUSIC_BAR_COLOR2_STOP 92
#define NEST_MUSIC_BAR_COLOR3_STOP 110

#define NEST_MUSIC_ALBUM_SIZE 140 /* clipped to a circle, hides the bar roots */
#define NEST_MUSIC_ALBUM_SCALE 204 /* 176 px cover * 204/256 ~= 140 px */

#define NEST_MUSIC_TITLE_COLOR 0xE8EDF5
#define NEST_MUSIC_ARTIST_COLOR 0x9E9EB8
#define NEST_MUSIC_TIME_COLOR 0x9E9EB8
#define NEST_MUSIC_BAR_COLOR1 0xE0D4FC /* pale lavender */
#define NEST_MUSIC_BAR_COLOR2 0x7B8CF6 /* blue-violet */
#define NEST_MUSIC_BAR_COLOR3 0xFFFFFF /* white peak */

#define NEST_MUSIC_TITLE_Y 32
#define NEST_MUSIC_ARTIST_Y 52
#define NEST_MUSIC_CTRL_ROW_Y 330
#define NEST_MUSIC_PLAY_X 180
#define NEST_MUSIC_PREV_X 120
#define NEST_MUSIC_NEXT_X 240
#define NEST_MUSIC_PLAY_HIT_R 44
#define NEST_MUSIC_SIDE_HIT_R 40
#define NEST_MUSIC_ALBUM_HIT_R 72

#define NEST_MUSIC_SLIDER_Y 300
#define NEST_MUSIC_SLIDER_W 160
#define NEST_MUSIC_TIME_Y 316

typedef struct {
    lv_obj_t *spectrum;
    lv_obj_t *album;     /* circular clip container, animated for track changes */
    lv_obj_t *album_img; /* cover image inside the clip, animated for bass pulse */
    lv_obj_t *title;
    lv_obj_t *artist;
    lv_obj_t *prev_btn;
    lv_obj_t *play_btn;
    lv_obj_t *next_btn;
    lv_obj_t *slider;
    lv_obj_t *time_label;
    lv_timer_t *sec_timer;
    const uint16_t (*spectrum_data)[4];
    uint32_t spectrum_len;
    uint32_t spectrum_i;
    uint32_t bar_ofs;
    uint32_t bar_rot;
    uint32_t track_id;
    uint32_t cover_id;
    bool playing;
    bool player_available;
    bool visible;
    bool ready;
} nest_music_state_t;

static nest_music_state_t s_music;

/* Defined further down; sec_timer_cb needs them early. */
static void stop_spectrum_anim(void);
static void start_spectrum_anim(void);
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
    lv_label_set_text(s_music.time_label, "");
    lv_slider_set_range(s_music.slider, 0, 1);
    lv_slider_set_value(s_music.slider, 0, LV_ANIM_OFF);
    lv_obj_add_flag(s_music.slider, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_music.time_label, LV_OBJ_FLAG_HIDDEN);
}

static const uint16_t s_rnd_array[30] = {
    994, 285, 553, 11, 792, 707, 966, 641, 852, 827, 44, 352, 146, 581, 490,
    80, 729, 58, 695, 940, 724, 561, 124, 653, 27, 292, 557, 506, 382, 199,
};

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
        lv_event_set_ext_draw_size(e, NEST_LCD_V_RES);
    } else if (code == LV_EVENT_COVER_CHECK) {
        lv_event_set_cover_res(e, LV_COVER_RES_NOT_COVER);
    } else if (code == LV_EVENT_DRAW_MAIN_BEGIN) {
        lv_obj_t *obj = lv_event_get_target(e);
        lv_layer_t *layer = lv_event_get_layer(e);

        lv_opa_t opa = lv_obj_get_style_opa_recursive(obj, LV_PART_MAIN);
        if (opa < LV_OPA_MIN) {
            return;
        }

        lv_point_t center;
        lv_area_t obj_coords;
        lv_obj_get_coords(obj, &obj_coords);
        center.x = obj_coords.x1 + lv_obj_get_width(obj) / 2;
        center.y = obj_coords.y1 + lv_obj_get_height(obj) / 2;

        lv_draw_triangle_dsc_t draw_dsc;
        lv_draw_triangle_dsc_init(&draw_dsc);
        draw_dsc.bg_opa = LV_OPA_COVER;

        uint16_t r[64];
        uint32_t i;
        for (i = 0; i < NEST_MUSIC_BAR_CNT; i++) {
            r[i] = NEST_MUSIC_BAR_REST_RADIUS;
        }

        uint32_t s;
        for (s = 0; s < 4; s++) {
            uint32_t band_w;
            switch (s) {
            case 0:
                band_w = 20;
                break;
            case 1:
                band_w = 8;
                break;
            case 2:
                band_w = 4;
                break;
            default:
                band_w = 2;
                break;
            }

            /* Add "side bars" with cosine characteristic. */
            for (uint32_t f = 0; f < band_w; f++) {
                uint32_t ampl_main = s_music.spectrum_data[s_music.spectrum_i][s];
                int32_t ampl_mod = music_get_cos(f * 360 / band_w + 180, 180) + 180;
                int32_t t = NEST_MUSIC_BAR_PER_BAND_CNT * s - band_w / 2 + f;
                if (t < 0) {
                    t = NEST_MUSIC_BAR_CNT + t;
                }
                if (t >= NEST_MUSIC_BAR_CNT) {
                    t = t - NEST_MUSIC_BAR_CNT;
                }
                r[t] += (ampl_main * ampl_mod) >> 9;
            }
        }

        const int32_t amax = 20;
        int32_t animv = (int32_t)s_music.spectrum_i;
        if (animv > amax) {
            animv = amax;
        }
        for (i = 0; i < NEST_MUSIC_BAR_CNT; i++) {
            uint32_t deg_space = 1;
            /* Start at the top (12 o'clock) and go clockwise. */
            uint32_t deg = i * NEST_MUSIC_DEG_STEP + 90;
            uint32_t j = (i + s_music.bar_rot + s_rnd_array[s_music.bar_ofs % 10]) % NEST_MUSIC_BAR_CNT;
            uint32_t k = (i + s_music.bar_rot + s_rnd_array[(s_music.bar_ofs + 1) % 10]) % NEST_MUSIC_BAR_CNT;

            uint32_t v = (r[k] * animv + r[j] * (amax - animv)) / amax;

            draw_dsc.bg_color = spectrum_color(v);

            uint32_t di = deg + deg_space;

            int32_t x1_out = music_get_cos(di, v);
            draw_dsc.p[0].x = center.x + x1_out;
            draw_dsc.p[0].y = center.y + music_get_sin(di, v);

            di += NEST_MUSIC_DEG_STEP - deg_space * 2;

            int32_t x2_out = music_get_cos(di, v);
            draw_dsc.p[1].x = center.x + x2_out;
            draw_dsc.p[1].y = center.y + music_get_sin(di, v);

            int32_t x2_in = music_get_cos(di, NEST_MUSIC_BAR_INNER_RADIUS);
            draw_dsc.p[2].x = center.x + x2_in;
            draw_dsc.p[2].y = center.y + music_get_sin(di, NEST_MUSIC_BAR_INNER_RADIUS);
            lv_draw_triangle(layer, &draw_dsc);
        }
    }
}

static void spectrum_anim_cb(void *a, int32_t v)
{
    lv_obj_t *obj = a;
    s_music.spectrum_i = (uint32_t)v;
    lv_obj_invalidate(obj);

    static uint32_t bass_cnt = 0;
    static int32_t last_bass = -1000;
    static int32_t dir = 1;

    if (s_music.spectrum_data[s_music.spectrum_i][0] > 12) {
        if ((int32_t)s_music.spectrum_i - last_bass > 5) {
            bass_cnt++;
            last_bass = (int32_t)s_music.spectrum_i;
            if (bass_cnt >= 2) {
                bass_cnt = 0;
                s_music.bar_ofs++;
            }
        }
    }
    if (s_music.spectrum_data[s_music.spectrum_i][0] < 4) {
        s_music.bar_rot += (uint32_t)dir;
    }

    /* Bass pulse on the album art. */
    lv_image_set_scale(s_music.album_img,
                       NEST_MUSIC_ALBUM_SCALE + s_music.spectrum_data[s_music.spectrum_i][0]);
}

static void spectrum_end_cb(lv_anim_t *a)
{
    (void)a;
    /* Track finished: advance like the demo does. */
    nest_music_handle_control(NEST_MUSIC_CONTROL_NEXT);
}

static void select_track_data(uint32_t track_id)
{
    switch (track_id) {
    case 2:
        s_music.spectrum_data = spectrum_3;
        s_music.spectrum_len = sizeof(spectrum_3) / sizeof(spectrum_3[0]);
        break;
    case 1:
        s_music.spectrum_data = spectrum_2;
        s_music.spectrum_len = sizeof(spectrum_2) / sizeof(spectrum_2[0]);
        break;
    default:
        s_music.spectrum_data = spectrum_1;
        s_music.spectrum_len = sizeof(spectrum_1) / sizeof(spectrum_1[0]);
        break;
    }
}

/* The cover is wrapped in a circular clipping container. Bars are drawn from
 * the centre outwards and the container hides their inner half, which is what
 * makes the spectrum read as a ring hugging the cover (same trick the native
 * demo uses). */
static lv_obj_t *album_image_create(void)
{
    lv_obj_t *cont = lv_obj_create(s_music.spectrum);
    lv_obj_remove_style_all(cont);
    lv_obj_set_size(cont, NEST_MUSIC_ALBUM_SIZE, NEST_MUSIC_ALBUM_SIZE);
    lv_obj_set_style_radius(cont, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_clip_corner(cont, true, 0);
    lv_obj_align(cont, LV_ALIGN_CENTER, 0, 0);

    lv_obj_t *img = lv_image_create(cont);
    switch (s_music.track_id) {
    case 2:
        lv_image_set_src(img, &img_lv_demo_music_cover_3);
        break;
    case 1:
        lv_image_set_src(img, &img_lv_demo_music_cover_2);
        break;
    default:
        lv_image_set_src(img, &img_lv_demo_music_cover_1);
        break;
    }
    select_track_data(s_music.track_id);
    lv_image_set_antialias(img, false);
    lv_image_set_scale(img, NEST_MUSIC_ALBUM_SCALE);
    lv_obj_center(img);

    s_music.album_img = img;
    return cont;
}

static void album_fade_anim_cb(void *var, int32_t v)
{
    lv_obj_set_style_image_opa(var, (lv_opa_t)v, 0);
}

static void album_scale_anim_cb(void *obj, int32_t scale)
{
    lv_image_set_scale((lv_obj_t *)obj, (uint32_t)scale);
}

static void album_x_anim_cb(void *obj, int32_t x)
{
    lv_obj_set_x((lv_obj_t *)obj, (int32_t)x);
}

/* Album-swap animations. They have to outlive track_load(): lv_anim_start()
 * keeps the pointer on its own list, and one stack variable re-inited per
 * animation would make all five share memory, leaving only the last alive. */
static lv_anim_t s_album_anim[5];
/* Spectrum sweep - only one ever runs, and LVGL drops the previous animation
 * for the same var + callback, so one slot is reusable. */
static lv_anim_t s_spectrum_anim;

static void track_load(uint32_t id)
{
    s_music.spectrum_i = 0;

    if (id == s_music.cover_id) {
        return;
    }

    bool next = ((s_music.cover_id + 1) % NEST_MUSIC_TRACK_CNT) == id;
    s_music.cover_id = id;

    /* Fade and slide the old album out. Opacity and scale act on the cover
     * image; sliding moves the whole clip container.
     *
     * One slot per animation: LVGL keeps the structure after lv_anim_start()
     * returns, so a single stack variable re-inited for each of them - the
     * obvious way to write this - makes them share memory and only the last
     * one survives. */
    lv_anim_t *a = &s_album_anim[0];
    lv_anim_init(a);
    lv_anim_set_var(a, s_music.album_img);
    lv_anim_set_values(a, lv_obj_get_style_image_opa(s_music.album_img, 0), LV_OPA_TRANSP);
    lv_anim_set_exec_cb(a, album_fade_anim_cb);
    lv_anim_set_duration(a, 500);
    lv_anim_start(a);

    a = &s_album_anim[1];
    lv_anim_init(a);
    lv_anim_set_var(a, s_music.album);
    lv_anim_set_duration(a, 500);
    lv_anim_set_path_cb(a, lv_anim_path_ease_out);
    lv_anim_set_values(a, 0, next ? -(int32_t)NEST_LCD_H_RES / 2 : (int32_t)NEST_LCD_H_RES / 2);
    lv_anim_set_exec_cb(a, album_x_anim_cb);
    lv_anim_set_completed_cb(a, lv_obj_delete_anim_completed_cb);
    lv_anim_start(a);

    a = &s_album_anim[2];
    lv_anim_init(a);
    lv_anim_set_var(a, s_music.album_img);
    lv_anim_set_duration(a, 500);
    lv_anim_set_path_cb(a, lv_anim_path_linear);
    lv_anim_set_values(a, NEST_MUSIC_ALBUM_SCALE, NEST_MUSIC_ALBUM_SCALE / 2);
    lv_anim_set_exec_cb(a, album_scale_anim_cb);
    lv_anim_start(a);

    /* Create the new album and pop it in. */
    s_music.album = album_image_create();

    a = &s_album_anim[3];
    lv_anim_init(a);
    lv_anim_set_var(a, s_music.album_img);
    lv_anim_set_duration(a, 500);
    lv_anim_set_delay(a, 100);
    lv_anim_set_path_cb(a, lv_anim_path_overshoot);
    lv_anim_set_values(a, NEST_MUSIC_ALBUM_SCALE / 4, NEST_MUSIC_ALBUM_SCALE);
    lv_anim_set_exec_cb(a, album_scale_anim_cb);
    lv_anim_start(a);

    a = &s_album_anim[4];
    lv_anim_init(a);
    lv_anim_set_var(a, s_music.album_img);
    lv_anim_set_values(a, 0, LV_OPA_COVER);
    lv_anim_set_exec_cb(a, album_fade_anim_cb);
    lv_anim_set_duration(a, 500);
    lv_anim_set_delay(a, 100);
    lv_anim_start(a);
}

static void sec_timer_cb(lv_timer_t *t)
{
    (void)t;

    /* Mirror real player state only while both the output source and media are
     * available. No demo progress is allowed in the degraded state. */
    if (playback_available()) {
        set_player_available(true);

        size_t index = nest_player_get_current_index();
        if (index != s_music.track_id) {
            s_music.track_id = index;
            lv_label_set_text(s_music.title, nest_player_track_name(index));
            lv_label_set_text(s_music.artist, "SD Card");
            track_load(index % NEST_MUSIC_TRACK_CNT);
            if (s_music.playing && s_music.visible) {
                start_spectrum_anim();
            }
        }

        nest_player_state_t state = nest_player_get_state();
        if (state != NEST_PLAYER_STATE_PLAYING) {
            if (s_music.playing) {
                set_playing(false);
            }
            lv_label_set_text(s_music.time_label, "0:00");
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
        lv_label_set_text_fmt(s_music.time_label, "%" LV_PRIu32 ":%02" LV_PRIu32, pos_s / 60,
                              pos_s % 60);
        return;
    }

    set_player_available(false);
    show_unavailable_status();
}

static void stop_spectrum_anim(void)
{
    lv_anim_delete(s_music.spectrum, spectrum_anim_cb);
    s_music.spectrum_i = 0;
    lv_obj_invalidate(s_music.spectrum);
    if (s_music.album_img) {
        lv_image_set_scale(s_music.album_img, NEST_MUSIC_ALBUM_SCALE);
    }
}

static void start_spectrum_anim(void)
{
    if (!s_music.spectrum_data || s_music.spectrum_len == 0) {
        return;
    }
    lv_anim_t *a = &s_spectrum_anim;
    lv_anim_init(a);
    lv_anim_set_values(a, (int32_t)s_music.spectrum_i, (int32_t)(s_music.spectrum_len - 1));
    lv_anim_set_exec_cb(a, spectrum_anim_cb);
    lv_anim_set_var(a, s_music.spectrum);
    lv_anim_set_duration(a, ((int32_t)s_music.spectrum_len - (int32_t)s_music.spectrum_i) * 1000 / 30);
    lv_anim_set_playback_duration(a, 0);
    lv_anim_set_completed_cb(a, spectrum_end_cb);
    lv_anim_start(a);
}

static void set_playing(bool playing)
{
    s_music.playing = playing;
    if (playing) {
        if (s_music.visible) {
            start_spectrum_anim();
        }
        if (s_music.play_btn) {
            lv_obj_add_state(s_music.play_btn, LV_STATE_CHECKED);
        }
    } else {
        stop_spectrum_anim();
        if (s_music.play_btn) {
            lv_obj_remove_state(s_music.play_btn, LV_STATE_CHECKED);
        }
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
        lv_obj_clear_flag(s_music.time_label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_text_font(s_music.title, &lv_font_montserrat_14, 0);
        size_t index = nest_player_get_current_index();
        s_music.track_id = index;
        lv_label_set_text(s_music.title, nest_player_track_name(index));
        lv_label_set_text(s_music.artist, "SD Card");
        track_load(index % NEST_MUSIC_TRACK_CNT);
    } else {
        set_playing(false);
        lv_obj_add_flag(s_music.prev_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_music.play_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_music.next_btn, LV_OBJ_FLAG_HIDDEN);
    }
}

void nest_music_create(lv_obj_t *parent)
{
    if (s_music.ready) {
        return;
    }

    s_music.visible = true;
    s_music.track_id = 0;
    s_music.cover_id = 0;
    select_track_data(0);

    /* Full-screen spectrum canvas; the album art lives inside it. */
    s_music.spectrum = lv_obj_create(parent);
    lv_obj_remove_style_all(s_music.spectrum);
    lv_obj_set_pos(s_music.spectrum, 0, 0);
    lv_obj_set_size(s_music.spectrum, NEST_LCD_H_RES, NEST_LCD_V_RES);
    lv_obj_remove_flag(s_music.spectrum, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_music.spectrum, spectrum_draw_event_cb, LV_EVENT_ALL, NULL);
    lv_obj_refresh_ext_draw_size(s_music.spectrum);

    s_music.album = album_image_create();

    s_music.title = lv_label_create(parent);
    lv_obj_set_style_text_font(s_music.title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_music.title, lv_color_hex(NEST_MUSIC_TITLE_COLOR), 0);
    lv_label_set_text(s_music.title, "");
    lv_obj_align(s_music.title, LV_ALIGN_TOP_MID, 0, NEST_MUSIC_TITLE_Y);

    s_music.artist = lv_label_create(parent);
    lv_obj_set_style_text_font(s_music.artist, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_music.artist, lv_color_hex(NEST_MUSIC_ARTIST_COLOR), 0);
    lv_label_set_text(s_music.artist, "");
    lv_obj_align_to(s_music.artist, s_music.title, LV_ALIGN_OUT_BOTTOM_MID, 0, 6);

    /* Control row: previous / play-pause / next. */
    s_music.prev_btn = lv_image_create(parent);
    lv_image_set_src(s_music.prev_btn, &img_lv_demo_music_btn_prev);
    lv_obj_set_pos(s_music.prev_btn, NEST_MUSIC_PREV_X - img_lv_demo_music_btn_prev.header.w / 2,
                   NEST_MUSIC_CTRL_ROW_Y - img_lv_demo_music_btn_prev.header.h / 2);

    s_music.play_btn = lv_imagebutton_create(parent);
    lv_imagebutton_set_src(s_music.play_btn, LV_IMAGEBUTTON_STATE_RELEASED, NULL, &img_lv_demo_music_btn_play, NULL);
    lv_imagebutton_set_src(s_music.play_btn, LV_IMAGEBUTTON_STATE_CHECKED_RELEASED, NULL, &img_lv_demo_music_btn_pause,
                           NULL);
    lv_obj_set_width(s_music.play_btn, img_lv_demo_music_btn_play.header.w);
    lv_obj_set_pos(s_music.play_btn, NEST_MUSIC_PLAY_X - img_lv_demo_music_btn_play.header.w / 2,
                   NEST_MUSIC_CTRL_ROW_Y - img_lv_demo_music_btn_play.header.h / 2);

    s_music.next_btn = lv_image_create(parent);
    lv_image_set_src(s_music.next_btn, &img_lv_demo_music_btn_next);
    lv_obj_set_pos(s_music.next_btn, NEST_MUSIC_NEXT_X - img_lv_demo_music_btn_next.header.w / 2,
                   NEST_MUSIC_CTRL_ROW_Y - img_lv_demo_music_btn_next.header.h / 2);

    /* Progress slider (display only) and elapsed time. */
    s_music.slider = lv_slider_create(parent);
    lv_obj_remove_flag(s_music.slider, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_music.slider, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
    lv_obj_set_size(s_music.slider, NEST_MUSIC_SLIDER_W, 3);
    lv_obj_set_pos(s_music.slider, (NEST_LCD_H_RES - NEST_MUSIC_SLIDER_W) / 2, NEST_MUSIC_SLIDER_Y);
    lv_slider_set_range(s_music.slider, 0, 1);
    lv_obj_set_style_bg_image_src(s_music.slider, &img_lv_demo_music_slider_knob, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(s_music.slider, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_pad_all(s_music.slider, 12, LV_PART_KNOB);
    lv_obj_set_style_bg_grad_dir(s_music.slider, LV_GRAD_DIR_HOR, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_music.slider, lv_color_hex(0x7B8CF6), LV_PART_INDICATOR);
    lv_obj_set_style_bg_grad_color(s_music.slider, lv_color_hex(0xE0D4FC), LV_PART_INDICATOR);
    lv_obj_set_style_outline_width(s_music.slider, 0, 0);

    s_music.time_label = lv_label_create(parent);
    lv_obj_set_style_text_font(s_music.time_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_music.time_label, lv_color_hex(NEST_MUSIC_TIME_COLOR), 0);
    lv_label_set_text(s_music.time_label, "--:--");
    lv_obj_align(s_music.time_label, LV_ALIGN_TOP_MID, 0, NEST_MUSIC_TIME_Y);

    s_music.sec_timer = lv_timer_create(sec_timer_cb, 1000, NULL);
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
    ESP_LOGI(TAG, "music page ready; LVGL assets are visuals, playback uses SD player");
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

    /* Tapping the album art also toggles playback. */
    dx = (int32_t)x - NEST_LCD_H_RES / 2;
    dy = (int32_t)y - NEST_LCD_V_RES / 2;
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
        if (s_music.sec_timer) {
            lv_timer_resume(s_music.sec_timer);
        }
        if (s_music.playing) {
            start_spectrum_anim();
        }
    } else {
        /* Keep the playing state; only stop the visuals while hidden. */
        lv_anim_delete(s_music.spectrum, spectrum_anim_cb);
        if (s_music.sec_timer) {
            lv_timer_pause(s_music.sec_timer);
        }
    }
}
