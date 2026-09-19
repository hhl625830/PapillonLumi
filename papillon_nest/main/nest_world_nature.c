#include "nest_world_nature.h"

/* L3 UI / WORLD - NATURE, Layer A Nature Field.
 *
 * What this module is allowed to do: read the seasonal state (L2), draw it, and
 * describe it as a butterfly_response_t. What it must never do: call
 * nest_ble_central / nest_espnow / nest_radio, or hold an LVGL object across a
 * transport call. The response goes to nest_effect, which owns all of that.
 *
 * Timing: a private 50 ms lv_timer, paused while the world is off screen. The
 * page timer in nest_ui stays at 500 ms - the field needs its own cadence, and
 * manual SS18 wants render rate to be independent of the radio update rate.
 */

#include <math.h>
#include <time.h>

#include "esp_log.h"
#include "nest_effect.h"
#include "nest_season.h"

#define TAG "nest_nature"

#define SCREEN_CENTER_PX     180
#define FIELD_R_MIN_PX       30
#define FIELD_R_MAX_PX       150
#define PARTICLE_MAX         36
#define TICK_PERIOD_MS       50
#define SEASON_REFRESH_MS    60000
#define RESPONSE_INTERVAL_MS 60000
#define DISTURB_DECAY_MS     1800

typedef struct {
    float   radius;
    float   theta;
    uint8_t size;
} nature_particle_t;

static struct {
    lv_obj_t          *field;
    lv_obj_t          *particles[PARTICLE_MAX];
    nature_particle_t  state[PARTICLE_MAX];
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
} s_nature;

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

static void refresh_season(uint32_t now_ms)
{
    if (s_nature.season_valid && s_nature.last_season_ms != 0
        && (now_ms - s_nature.last_season_ms) < SEASON_REFRESH_MS) {
        return;
    }
    if (nest_season_update(time(NULL))) {
        s_nature.season = *nest_season_get_state();
        s_nature.season_valid = true;
        s_nature.last_season_ms = now_ms;
        build_response_locked();
    }
}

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

    lv_obj_set_style_bg_color(s_nature.field, lv_color_make(r, g, b), 0);
    /* Breathing is a change of presence, not of hue: opacity rides the breath,
     * the colour itself only moves with the season. */
    lv_obj_set_style_bg_opa(s_nature.field, (lv_opa_t)(90u + (uint16_t)(breath * 110.0f)), 0);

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

    const int8_t flow = field_flow_direction(s);
    const float radial_speed = (6.0f + (float)s->activity * 26.0f / 255.0f)
                             * (1.0f + disturb_boost * 3.0f);
    const float drift = (0.05f + (float)s->activity * 0.20f / 255.0f) * (1.0f + disturb_boost * 4.0f);
    const float dt_s = (float)dt_ms / 1000.0f;
    const lv_opa_t mote_opa = (lv_opa_t)(70u + (uint16_t)(breath * 130.0f));

    for (int i = 0; i < PARTICLE_MAX; ++i) {
        lv_obj_t *mote = s_nature.particles[i];
        if (!mote) {
            continue;
        }
        if (i >= (int)visible) {
            if (!lv_obj_has_flag(mote, LV_OBJ_FLAG_HIDDEN)) {
                lv_obj_add_flag(mote, LV_OBJ_FLAG_HIDDEN);
            }
            continue;
        }
        if (lv_obj_has_flag(mote, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_clear_flag(mote, LV_OBJ_FLAG_HIDDEN);
        }

        nature_particle_t *p = &s_nature.state[i];
        p->theta += drift * dt_s;
        p->radius += (float)flow / 127.0f * radial_speed * dt_s;

        /* Recycle at the far edge in whichever direction the season pushes. */
        if (p->radius > FIELD_R_MAX_PX) {
            p->radius = FIELD_R_MIN_PX;
        } else if (p->radius < FIELD_R_MIN_PX) {
            p->radius = FIELD_R_MAX_PX;
        }

        const float x = (float)SCREEN_CENTER_PX + p->radius * cosf(p->theta);
        const float y = (float)SCREEN_CENTER_PX + p->radius * sinf(p->theta);
        lv_obj_set_pos(mote, (int32_t)(x - p->size / 2.0f), (int32_t)(y - p->size / 2.0f));
        lv_obj_set_style_bg_opa(mote, mote_opa, 0);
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
    lv_obj_set_style_radius(s_nature.field, 0, 0);
    lv_obj_set_style_border_width(s_nature.field, 0, 0);
    lv_obj_set_style_bg_color(s_nature.field, lv_color_make(78, 118, 168), 0);
    lv_obj_set_style_bg_opa(s_nature.field, LV_OPA_60, 0);

    seed_particles();
    for (int i = 0; i < PARTICLE_MAX; ++i) {
        lv_obj_t *mote = lv_obj_create(s_nature.field);
        lv_obj_set_size(mote, s_nature.state[i].size, s_nature.state[i].size);
        lv_obj_set_style_radius(mote, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(mote, 0, 0);
        lv_obj_set_style_bg_color(mote, lv_color_make(240, 244, 250), 0);
        lv_obj_set_style_bg_opa(mote, LV_OPA_70, 0);
        lv_obj_add_flag(mote, LV_OBJ_FLAG_HIDDEN);
        s_nature.particles[i] = mote;
    }

    s_nature.created = true;
    s_nature.last_tick_ms = lv_tick_get();
    s_nature.timer = lv_timer_create(nature_timer_cb, TICK_PERIOD_MS, NULL);
    lv_timer_pause(s_nature.timer);

    ESP_LOGI(TAG, "nature field created (%d motes, %d ms tick)", PARTICLE_MAX, TICK_PERIOD_MS);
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
    if (s_nature.timer) {
        lv_timer_resume(s_nature.timer);
    }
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
    if (s_nature.timer) {
        lv_timer_pause(s_nature.timer);
    }
}

void nest_world_nature_disturb(uint16_t x, uint16_t y)
{
    (void)x;
    (void)y;
    if (!s_nature.created) {
        return;
    }
    /* Manual SS6.10: touch disturbs the field, the field returns on its own.
     * No detail page, no term card - just an impulse that decays. */
    s_nature.disturb_ms = DISTURB_DECAY_MS;
}

bool nest_world_nature_response(butterfly_response_t *out)
{
    if (!out || !s_nature.response_valid) {
        return false;
    }
    *out = s_nature.response;
    return true;
}
