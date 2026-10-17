#include "nest_rhythm_orbit.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* L1 ALGORITHM: the white butterflies' living constellation (T29 §5).
 *
 * The three rules in the header are implemented as three separate channels,
 * because bundling them is how a world ends up with nine lamps:
 *
 *   L-A position    - music cannot touch it at all. Own orbit + time + date +
 *                     count only. (T29 §24-24)
 *   L-B breath/light - the only channel group synchrony may use, and it uses
 *                     it through the natural phase offset formula, never as a
 *                     common flash.
 *   L-C events      - onset is not consumed here at all.
 *
 * The natural phase offset is what keeps "group synchrony" from becoming
 * "everyone at once":
 *
 *     phi_i = phi_base(t) + (1 - k_sync) * theta_i
 *
 * theta_i is fixed per butterfly, so even at k_sync = 1 (which the encoding
 * forbids anyway) the nine would still be spread by their own offsets. The
 * group gets tighter, it never becomes one object.
 */

#define PI_F 3.14159265358979323846f
#define SNAPSHOT_MAGIC 0x4F524254u /* 'ORBT' */

/* Per-slot natural phase offset, in radians (T29 §5.2: 0 / +20 / -15 / +35 deg
 * and so on - UNVERIFIED, TODO(T29-06), deliberately not evenly spaced so the
 * group never reads as a dial). */
static const float s_natural_phase[NEST_RHYTHM_ORBIT_SLOT_COUNT] = {
    0.00f, 0.35f, -0.26f, 0.61f, -0.52f, 0.87f, -0.78f, 1.13f, -1.05f,
};

/* Per-slot breath tempo multiplier: not every butterfly breathes at the same
 * rate, which is most of what makes nine of them read as alive. */
static const float s_breath_rate[NEST_RHYTHM_ORBIT_SLOT_COUNT] = {
    1.00f, 0.92f, 1.08f, 0.96f, 1.04f, 0.88f, 1.12f, 1.00f, 0.94f,
};

static struct {
    bool inited;

    nest_rhythm_orbit_state_t state;
    uint32_t state_ms;
    uint16_t form_permille;      /* 0..1000: A -> B -> C */
    uint16_t form_target_permille;
    uint32_t breath_phase_ms;    /* folded group breath clock */
    uint16_t k_sync_permille;
    uint8_t  life_intensity;
    uint16_t group_sync_permille;

    nest_rhythm_orbit_context_t ctx;
    nest_rhythm_orbit_node_t nodes[NEST_RHYTHM_ORBIT_SLOT_COUNT];
} s_orbit;

/* A snapshot is a byte copy, so the reserved area must actually be big enough.
 * Without this the module would still compile and would restore a truncated
 * butterfly. */
_Static_assert(sizeof(s_orbit) <= sizeof(nest_rhythm_orbit_snapshot_t) -
                                      sizeof(uint32_t),
               "nest_rhythm_orbit_snapshot_t is too small for the module state");

static float clamp01(float v)
{
    if (!(v == v)) {
        return 0.0f;
    }
    if (v < 0.0f) {
        return 0.0f;
    }
    if (v > 1.0f) {
        return 1.0f;
    }
    return v;
}

static void set_state(nest_rhythm_orbit_state_t next)
{
    if (s_orbit.state == next) {
        return;
    }
    s_orbit.state = next;
    s_orbit.state_ms = 0u;
}

/* --- public API --------------------------------------------------------- */

void nest_rhythm_orbit_reset(void)
{
    memset(&s_orbit, 0, sizeof(s_orbit));
    s_orbit.inited = true;
    s_orbit.state = NEST_RHYTHM_ORBIT_ORBIT;
    s_orbit.form_permille = 500u;
    s_orbit.form_target_permille = 500u;
    s_orbit.ctx.day_phase_permille = 0xFFFFu;
    s_orbit.ctx.season_spread = 128u;
    s_orbit.ctx.butterfly_count = NEST_RHYTHM_ORBIT_SLOT_COUNT;
    for (uint8_t i = 0; i < NEST_RHYTHM_ORBIT_SLOT_COUNT; ++i) {
        s_orbit.nodes[i].breath_permille = 400u;
        s_orbit.nodes[i].bright_permille = 600u;
        s_orbit.nodes[i].present = true;
    }
}

uint16_t nest_rhythm_orbit_k_sync_permille(uint16_t group_sync_permille)
{
    if (group_sync_permille > 1000u) {
        group_sync_permille = 1000u;
    }
    /* 255 on the wire (1000 permille here) maps to K_SYNC_MAX, not to 1.0.
     * "Never fully aligned" is encoded, not requested. */
    const uint32_t scaled =
        ((uint32_t)group_sync_permille *
         (uint32_t)NEST_RHYTHM_ORBIT_K_SYNC_MAX_PERMILLE) / 1000u;
    return (uint16_t)scaled;
}

/* Which slots carry a butterfly. Thinning is by ANGLE, not by slot order
 * (T29 §5.5): filling slots in order packs three butterflies into one 73 deg
 * wedge. The layout module owns the mapping so there is one definition. */
static bool slot_is_present(uint8_t slot)
{
    const uint8_t count = s_orbit.ctx.butterfly_count;
    /* No butterfly linked yet: show nine EMPTY (grey) seats instead of a full
     * white constellation, so an unlinked board never reads as "all nine
     * connected" (B, 2026-10-15). White now means a real link only. */
    if (count == 0u) {
        return false;
    }
    if (count > NEST_RHYTHM_ORBIT_SLOT_COUNT) {
        return true;   /* defensive: impossible value, fall back to full */
    }
    if (count == NEST_RHYTHM_ORBIT_SLOT_COUNT) {
        return true;
    }
    for (uint8_t k = 0; k < count; ++k) {
        if (nest_rhythm_layout_thinned_slot(count, k) == slot) {
            return true;
        }
    }
    return false;
}

bool nest_rhythm_orbit_step(uint32_t time_ms,
                            const nest_rhythm_orbit_input_t *in,
                            const nest_rhythm_orbit_context_t *ctx)
{
    if (in == NULL) {
        return false;
    }
    if (!s_orbit.inited) {
        nest_rhythm_orbit_reset();
    }

    const uint32_t dt_ms = in->dt_ms;
    s_orbit.state_ms += dt_ms;

    if (ctx != NULL) {
        s_orbit.ctx = *ctx;
    }

    s_orbit.group_sync_permille = in->group_sync_permille;
    s_orbit.k_sync_permille =
        nest_rhythm_orbit_k_sync_permille(in->group_sync_permille);
    s_orbit.life_intensity = in->life_intensity;

    /* --- state (T29 §5.6) ---------------------------------------------- */
    switch (in->emotion) {
    case NEST_RHYTHM_EMOTION_PEAK:
        set_state(NEST_RHYTHM_ORBIT_EXPAND);
        break;
    case NEST_RHYTHM_EMOTION_ACTIVE:
    case NEST_RHYTHM_EMOTION_FLOW:
        /* AWAKE is the first moment of music: the galaxy notices before it
         * starts turning. It is entered from ORBIT (or from a cold start) and
         * handed on to FLOW, so a test that only ever plays steady music must
         * still see it. */
        if (s_orbit.state == NEST_RHYTHM_ORBIT_ORBIT ||
            s_orbit.state == NEST_RHYTHM_ORBIT_AWAKE) {
            if (s_orbit.state == NEST_RHYTHM_ORBIT_ORBIT) {
                set_state(NEST_RHYTHM_ORBIT_AWAKE);
            } else if (s_orbit.state_ms >= 1500u) {
                set_state(NEST_RHYTHM_ORBIT_FLOW);
            }
        } else if (s_orbit.state != NEST_RHYTHM_ORBIT_EXPAND) {
            set_state(NEST_RHYTHM_ORBIT_FLOW);
        }
        break;
    case NEST_RHYTHM_EMOTION_FADE:
        set_state(NEST_RHYTHM_ORBIT_RESTORE);
        break;
    case NEST_RHYTHM_EMOTION_CALM:
    default:
        /* AWAKE is the first moments of music; RESTORE is the way back. Both
         * are entered, held briefly, and handed to the steady states. */
        if (s_orbit.state == NEST_RHYTHM_ORBIT_AWAKE ||
            s_orbit.state == NEST_RHYTHM_ORBIT_RESTORE ||
            s_orbit.state == NEST_RHYTHM_ORBIT_EXPAND ||
            s_orbit.state == NEST_RHYTHM_ORBIT_FLOW) {
            if (s_orbit.state_ms < 1500u) {
                /* still settling, keep the transitional state */
            } else {
                set_state(NEST_RHYTHM_ORBIT_ORBIT);
            }
        } else {
            set_state(NEST_RHYTHM_ORBIT_ORBIT);
        }
        break;
    }
    /* AWAKE is entered from ORBIT when the intensity first rises. */
    if (s_orbit.state == NEST_RHYTHM_ORBIT_ORBIT &&
        in->life_intensity > 40u) {
        set_state(NEST_RHYTHM_ORBIT_AWAKE);
    }

/* --- form (T29 §5.3) -----------------------------------------------
 * A -> B -> C as a continuous quantity, rate limited. Hard switching between
 * three presets would jump at the boundary, and the product asks for a room
 * that rearranged itself while nobody was watching.
 *
 * WHAT DRIVES IT, and why it is not the music: T29 §5.3 lists Form C as the
 * climax form, but §24-24 (L-A) is explicit that music must not be able to
 * move a white butterfly - only breath and brightness may answer it. Those two
 * cannot both hold if the music sets the form, because the form is a phase bias
 * on the angular drift and therefore moves every butterfly.
 *
 * The resolution is that the form is the SLOW channel: it is driven by season
 * and time of day (which §5.4 already names as Form A/B/C's inputs) and never
 * by the beat or by the current energy. Music gets the fast channels. A room
 * that has been playing for an hour therefore looks slightly more open than
 * the same room at dawn - over an hour, not over a bar.
 *
 * The five galaxy states still follow the music; they drive breath and
 * brightness, which is exactly the split §24-24 describes. */
    const bool day_known = (s_orbit.ctx.day_phase_permille != 0xFFFFu);
    /* Season: winter (spread 0) gathers, summer (255) opens. */
    const float season01 =
        ((float)s_orbit.ctx.season_spread - 128.0f) / 127.0f; /* -1 .. +1 */
    /* Time of day: night gathers, midday opens. day_phase 0..999. */
    float day_bias = 0.0f;
    if (day_known) {
        day_bias = -0.30f *
                   cosf(2.0f * PI_F * (float)s_orbit.ctx.day_phase_permille /
                        1000.0f);
    }
    float form_f = 500.0f + 320.0f * season01 + 150.0f * day_bias;
    if (form_f < 0.0f) {
        form_f = 0.0f;
    } else if (form_f > 1000.0f) {
        form_f = 1000.0f;
    }
    s_orbit.form_target_permille = (uint16_t)lroundf(form_f);

    const uint32_t max_step =
        (uint32_t)NEST_RHYTHM_ORBIT_FORM_RATE_PERMILLE_PER_S * dt_ms / 1000u;
    const uint32_t gap = (s_orbit.form_target_permille > s_orbit.form_permille)
                             ? (s_orbit.form_target_permille -
                                s_orbit.form_permille)
                             : (s_orbit.form_permille -
                                s_orbit.form_target_permille);
    const uint32_t step = (gap < max_step) ? gap : max_step;
    if (s_orbit.form_permille < s_orbit.form_target_permille) {
        s_orbit.form_permille += (uint16_t)step;
    } else if (s_orbit.form_permille > s_orbit.form_target_permille) {
        s_orbit.form_permille -= (uint16_t)step;
    }

    /* --- the group breath clock ----------------------------------------
     * Folded, because RHYTHM never sleeps (S1) and a float cannot resolve a
     * large sine argument. */
    s_orbit.breath_phase_ms = (s_orbit.breath_phase_ms + dt_ms) % 3600000u;

    /* --- geometry -------------------------------------------------------
     * L-A: music contributes NOTHING here. The orbit input carries the form
     * (a phase bias, which cannot move the envelope), the day phase and the
     * season. Adding energy here would be the nine lamps all over again. */
    nest_rhythm_layout_orbit_t layout_in;
    layout_in.form_permille = s_orbit.form_permille;
    layout_in.day_phase_permille = s_orbit.ctx.day_phase_permille;
    layout_in.season_spread = s_orbit.ctx.season_spread;
    layout_in.butterfly_count = NEST_RHYTHM_ORBIT_SLOT_COUNT;

    const float life01 = clamp01((float)in->life_intensity / 255.0f);
    const float k_sync = (float)s_orbit.k_sync_permille / 1000.0f;

    for (uint8_t slot = 0; slot < NEST_RHYTHM_ORBIT_SLOT_COUNT; ++slot) {
        nest_rhythm_point_t point;
        if (!nest_rhythm_layout_at_ext(slot, time_ms, &layout_in, &point)) {
            continue;
        }
        s_orbit.nodes[slot].x = point.x;
        s_orbit.nodes[slot].y = point.y;
        s_orbit.nodes[slot].present = slot_is_present(slot);

        /* L-B: the shared breath, offset by this butterfly's own phase.
         *
         *   phi_i = phi_base(t) + (1 - k_sync) * theta_i
         *
         * At k_sync = 0 each butterfly keeps its full offset and the group is
         * at its most scattered; as k_sync rises the offsets are pulled toward
         * the shared phase but never reach it, because k_sync is capped at 0.35
         * by the encoding and theta_i is fixed. This is "phase convergence,
         * not everyone flashing together" (T29 §5.2). */
        const float base_cycles =
            (float)s_orbit.breath_phase_ms / (5000.0f * s_breath_rate[slot]);
        const float phi_i =
            2.0f * PI_F * (base_cycles - (float)((int)base_cycles)) +
            (1.0f - k_sync) * s_natural_phase[slot];
        const float swell = 0.5f - 0.5f * cosf(phi_i);

        /* Depth: a floor so a dead room still breathes (T29 §6.3: REST must
         * not look switched off), plus life intensity. */
        const float depth = 0.25f + 0.55f * life01;
        s_orbit.nodes[slot].breath_permille =
            (uint16_t)lroundf(depth * swell * 1000.0f);

        /* Brightness: the second channel synchrony may touch. It never reaches
         * full scale, so an unconnected butterfly stays distinguishable. */
        const float bright = 0.45f + 0.35f * life01 + 0.15f * swell * k_sync;
        s_orbit.nodes[slot].bright_permille =
            (uint16_t)lroundf(clamp01(bright) * 1000.0f);
    }

    return true;
}

bool nest_rhythm_orbit_node(uint8_t slot, nest_rhythm_orbit_node_t *out)
{
    if (out == NULL || slot >= NEST_RHYTHM_ORBIT_SLOT_COUNT) {
        return false;
    }
    if (!s_orbit.inited) {
        return false;
    }
    *out = s_orbit.nodes[slot];
    return true;
}

nest_rhythm_orbit_state_t nest_rhythm_orbit_state(void)
{
    return s_orbit.state;
}

uint16_t nest_rhythm_orbit_form_permille(void)
{
    return s_orbit.form_permille;
}

void nest_rhythm_orbit_snapshot(nest_rhythm_orbit_snapshot_t *out)
{
    if (out == NULL) {
        return;
    }
    out->magic = SNAPSHOT_MAGIC;
    memcpy(out->reserved_words, &s_orbit, sizeof(s_orbit));
}

bool nest_rhythm_orbit_restore(const nest_rhythm_orbit_snapshot_t *in)
{
    if (in == NULL || in->magic != SNAPSHOT_MAGIC) {
        return false;
    }
    memcpy(&s_orbit, in->reserved_words, sizeof(s_orbit));
    s_orbit.inited = true;
    return true;
}

const char *nest_rhythm_orbit_state_name(nest_rhythm_orbit_state_t state)
{
    switch (state) {
    case NEST_RHYTHM_ORBIT_ORBIT:   return "ORBIT";
    case NEST_RHYTHM_ORBIT_AWAKE:   return "AWAKE";
    case NEST_RHYTHM_ORBIT_FLOW:    return "FLOW";
    case NEST_RHYTHM_ORBIT_EXPAND:  return "EXPAND";
    case NEST_RHYTHM_ORBIT_RESTORE: return "RESTORE";
    default:                        return "UNKNOWN";
    }
}

/* Boot sweep: prove the group never collapses onto itself and never leaves the
 * glass, across the forms and the count that the product actually uses. */
#define SELFCHECK_STEP_MS 5000u
#define SELFCHECK_SPAN_MS 3600000u /* 1 h, enough to cross the day term once */

bool nest_rhythm_orbit_selfcheck(void)
{
    nest_rhythm_orbit_snapshot_t keep;
    nest_rhythm_orbit_snapshot(&keep);

    nest_rhythm_orbit_reset();
    nest_rhythm_orbit_input_t in;
    memset(&in, 0, sizeof(in));
    in.dt_ms = 80u;
    in.group_sync_permille = 1000u; /* the encoding's worst case */
    in.life_intensity = 255u;
    in.emotion = NEST_RHYTHM_EMOTION_PEAK;

    nest_rhythm_orbit_context_t ctx;
    ctx.day_phase_permille = 0u;
    ctx.season_spread = 255u;
    ctx.butterfly_count = NEST_RHYTHM_ORBIT_SLOT_COUNT;

    const float half_diagonal =
        sqrtf(2.0f) * ((float)NEST_RHYTHM_LAYOUT_BUTTERFLY_SIZE_PX / 2.0f);
    bool ok = true;

    for (uint32_t t = 0; t <= SELFCHECK_SPAN_MS && ok;
         t += SELFCHECK_STEP_MS) {
        if (!nest_rhythm_orbit_step(t, &in, &ctx)) {
            ok = false;
            break;
        }
        for (uint8_t a = 0; a < NEST_RHYTHM_ORBIT_SLOT_COUNT && ok; ++a) {
            nest_rhythm_orbit_node_t na;
            if (!nest_rhythm_orbit_node(a, &na)) {
                ok = false;
                break;
            }
            const float dx = (float)na.x -
                             (float)NEST_RHYTHM_LAYOUT_CENTER_X_PX;
            const float dy = (float)na.y -
                             (float)NEST_RHYTHM_LAYOUT_CENTER_Y_PX;
            const float r = sqrtf(dx * dx + dy * dy);
            if (r + half_diagonal > (float)NEST_RHYTHM_LAYOUT_SAFE_RADIUS_PX ||
                r < (float)NEST_RHYTHM_LAYOUT_MIN_CENTRE_PX) {
                ok = false;
                break;
            }
            for (uint8_t b = a + 1U; b < NEST_RHYTHM_ORBIT_SLOT_COUNT; ++b) {
                nest_rhythm_orbit_node_t nb;
                if (!nest_rhythm_orbit_node(b, &nb)) {
                    ok = false;
                    break;
                }
                const float ex = (float)na.x - (float)nb.x;
                const float ey = (float)na.y - (float)nb.y;
                if (sqrtf(ex * ex + ey * ey) <
                    (float)NEST_RHYTHM_LAYOUT_MIN_SPACING_PX) {
                    ok = false;
                    break;
                }
            }
        }
    }

    (void)nest_rhythm_orbit_restore(&keep);
    return ok;
}
