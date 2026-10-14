#pragma once

/* L1 ALGORITHM: the white butterflies' living constellation (T29 §5).
 *
 * Nine white butterflies are a slowly changing galaxy, not a row of lamps and
 * not a spectrum. Three things follow from that and all three are enforced
 * here rather than left to the renderer:
 *
 *   - the whites do NOT follow the beat. Beat belongs to the colour butterfly
 *     (§5.1). An onset must never move a white butterfly.
 *   - they do NOT move as a group. §5.9: nine things moving together turns a
 *     page into a screensaver.
 *   - position carries identity (row ⑦). A butterfly you cannot find again has
 *     lost its number, so each one stays in its own sector.
 *
 * Where position comes from: this module owns the group's STATE (five states,
 * Form A/B/C, breath and brightness), and it asks nest_rhythm_layout for the
 * GEOMETRY. Splitting those is deliberate - there used to be two copies of the
 * roost table and only one of them ever reached the glass.
 *
 * k_sync is the one number people get wrong, so the encoding is fixed here
 * rather than left to callers (T30 §4.2 / T29 §24-21):
 *
 *     k_sync = (group_sync / 255) * K_SYNC_MAX_PERMILLE / 1000
 *
 * group_sync == 255 maps to K_SYNC_MAX (0.35), never to 1.0. "Never fully
 * aligned" is a property of the ENCODING, not a note asking callers to behave.
 * And in V1 the displacement channel is switched off entirely: k_sync drives
 * breath and brightness only (T29 §24-18, §24-24).
 *
 * Pure computation only: C standard library, no LVGL, no ESP-IDF.
 */

#include <stdbool.h>
#include <stdint.h>

#include "nest_rhythm_flight.h"
#include "nest_rhythm_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NEST_RHYTHM_ORBIT_ORBIT = 0,   /* no music: the galaxy drifts on its own */
    NEST_RHYTHM_ORBIT_AWAKE,       /* music arrives: breathing deepens */
    NEST_RHYTHM_ORBIT_FLOW,        /* music continues: the group phase turns */
    NEST_RHYTHM_ORBIT_EXPAND,      /* climax: the galaxy opens */
    NEST_RHYTHM_ORBIT_RESTORE,     /* music ends: back to the natural orbit */
} nest_rhythm_orbit_state_t;

/* White butterflies only come in one size on the glass. */
#define NEST_RHYTHM_ORBIT_SLOT_COUNT NEST_RHYTHM_LAYOUT_SLOT_COUNT

/* The hard ceiling on group synchrony. 350 permille = 0.35: enough to read as
 * "the room is locking together", far enough from 1.0 that nine butterflies
 * never align. Both the screen and the value sent to the physical butterflies
 * must read this constant - two copies of it would drift apart. */
#define NEST_RHYTHM_ORBIT_K_SYNC_MAX_PERMILLE 350u

/* Displacement synchrony is OFF in V1 (T29 §24-18). It is declared as a
 * constant rather than merely omitted so that a test can assert it is still
 * zero and a reader cannot "helpfully" switch it on. */
#define NEST_RHYTHM_ORBIT_DISPLACEMENT_K_SYNC_PERMILLE 0u

/* How long the group takes to move between forms. A form change has to be
 * slower than the eye can follow: the product wants a room that has quietly
 * rearranged itself, not an animation the user watches happen. 40 permille/s
 * is 25 s end to end.
 *
 * The form is driven by season and time of day, NOT by the music - see
 * nest_rhythm_orbit_step() for why (T29 §5.3 vs §24-24 L-A). */
#define NEST_RHYTHM_ORBIT_FORM_RATE_PERMILLE_PER_S 40u

typedef struct {
    /* 0..1000 group synchrony as received on the wire: 255 -> K_SYNC_MAX. */
    uint16_t group_sync_permille;
    /* 0..255 life intensity from energy (drives breath depth). */
    uint8_t  life_intensity;
    /* Emotion from the L2 arbiter - decides the form and the state. */
    nest_rhythm_emotion_t emotion;
    uint32_t dt_ms;
} nest_rhythm_orbit_input_t;

typedef struct {
    int16_t  x;
    int16_t  y;
    /* 0..1000 breath depth for this slot: the group's shared breath, offset by
     * this butterfly's own natural phase. */
    uint16_t breath_permille;
    /* 0..1000 brightness. Together with breath this is the ONLY channel the
     * group synchrony is allowed to touch. */
    uint16_t bright_permille;
    /* False when this slot carries no butterfly (fewer than nine paired). */
    bool     present;
} nest_rhythm_orbit_node_t;

/* The L3-injected long-term inputs. They live here as a separate struct because
 * L1 must not call L2 (nest_season) or L0 (the RTC) to get them - the world
 * reads them and hands them down. */
typedef struct {
    uint16_t day_phase_permille; /* 0..999, 0xFFFF = unknown */
    uint8_t  season_spread;      /* 0..255, 128 = neutral */
    uint8_t  butterfly_count;    /* 1..9 */
} nest_rhythm_orbit_context_t;

void nest_rhythm_orbit_reset(void);

/* One step. `time_ms` is elapsed drift, owned by the caller and NOT reset when
 * the page is re-entered (T29 §7.5: coming back continues the same space). */
bool nest_rhythm_orbit_step(uint32_t time_ms,
                            const nest_rhythm_orbit_input_t *in,
                            const nest_rhythm_orbit_context_t *ctx);

/* Where slot `slot` (0-based, physical index) is right now. */
bool nest_rhythm_orbit_node(uint8_t slot, nest_rhythm_orbit_node_t *out);

nest_rhythm_orbit_state_t nest_rhythm_orbit_state(void);
uint16_t nest_rhythm_orbit_form_permille(void);

/* The synchrony the physical butterflies should be told about, already encoded
 * so that 255 on the wire can never mean "fully aligned". */
uint16_t nest_rhythm_orbit_k_sync_permille(uint16_t group_sync_permille);

/* Sized to hold the module state; nest_rhythm_orbit.c carries a static assert
 * so that growing the internals without growing this fails at compile time
 * instead of truncating a snapshot at runtime. */
typedef struct {
    uint32_t magic;
    uint32_t reserved_words[64];
} nest_rhythm_orbit_snapshot_t;

void nest_rhythm_orbit_snapshot(nest_rhythm_orbit_snapshot_t *out);
bool nest_rhythm_orbit_restore(const nest_rhythm_orbit_snapshot_t *in);

const char *nest_rhythm_orbit_state_name(nest_rhythm_orbit_state_t state);

bool nest_rhythm_orbit_selfcheck(void);

#ifdef __cplusplus
}
#endif
