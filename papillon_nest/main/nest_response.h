#pragma once

/* L1 DOMAIN: the cross-world semantic response contract.
 *
 * A world never speaks in protocol commands - it describes *what the butterfly
 * should feel like*, and nest_effect (L2) translates that into whatever the
 * current protocol can express, with throttling and single/multi-butterfly
 * degradation.
 *
 * Like every L1 header this one depends on the C standard library only: no
 * LVGL, no HAL, no NimBLE, no ESP-IDF headers.
 *
 * Field table follows Software Architecture Draft §5.1. Field ranges are
 * 0..255 except duration_ms / transition_ms / breath_period_ms (milliseconds)
 * and flow_direction (-127..127).
 */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BUTTERFLY_RESPONSE_SOURCE_TIME = 0,
    BUTTERFLY_RESPONSE_SOURCE_COSMOS,
    BUTTERFLY_RESPONSE_SOURCE_NATURE,
    BUTTERFLY_RESPONSE_SOURCE_MUSIC,
    BUTTERFLY_RESPONSE_SOURCE_RHYTHM,
} butterfly_response_source_t;

/* How many butterflies the response is addressed to. nest_effect uses this to
 * pick solo unicast or group broadcast. */
typedef enum {
    BUTTERFLY_GROUP_MODE_SOLO = 0,   /* 1 butterfly: BLE unicast */
    BUTTERFLY_GROUP_MODE_DUET,       /* 2 butterflies */
    BUTTERFLY_GROUP_MODE_SWARM,      /* 3+ butterflies: ESP-NOW broadcast */
} butterfly_group_mode_t;

typedef struct {
    butterfly_response_source_t source;
    butterfly_group_mode_t group_mode;
    uint16_t duration_ms;
    uint16_t transition_ms;
    uint16_t breath_period_ms;
    uint8_t breath_amplitude;
    uint8_t wing_spread;
    uint8_t body_core;
    uint8_t edge_light;
    uint8_t color_temperature;
    uint8_t clarity;
    uint8_t density;
    uint8_t activity;
    uint8_t stillness;
    int8_t flow_direction;
    uint8_t group_sync;
    /* Nature perception basics (manual §6.3), added with the T07 freeze so
     * T08 NATURE does not have to patch the struct afterwards (plan Q7,
     * option A). `coherence` from the same section is deliberately not part of
     * the contract yet - nothing derives it today. */
    uint8_t warmth;
    uint8_t moisture;
    uint8_t growth;
} butterfly_response_t;

/* duration_ms == 0 marks a *release*: the response asks the butterfly to let
 * go and settle back to its default behaviour instead of holding a state. The
 * MUSIC world uses it to leave music mode. Every other duration means "hold
 * this for at least so long". */
#define BUTTERFLY_RESPONSE_DURATION_RELEASE_MS 0

/* Zeroes every field so a producer only has to set what it means. */
static inline void butterfly_response_init(butterfly_response_t *out, butterfly_response_source_t source)
{
    if (!out) {
        return;
    }

    butterfly_response_t empty = {
        .source = source,
        .group_mode = BUTTERFLY_GROUP_MODE_SOLO,
        .duration_ms = BUTTERFLY_RESPONSE_DURATION_RELEASE_MS,
        .transition_ms = 0,
        .breath_period_ms = 0,
        .breath_amplitude = 0,
        .wing_spread = 0,
        .body_core = 0,
        .edge_light = 0,
        .color_temperature = 0,
        .clarity = 0,
        .density = 0,
        .activity = 0,
        .stillness = 0,
        .flow_direction = 0,
        .group_sync = 0,
        .warmth = 0,
        .moisture = 0,
        .growth = 0,
    };
    *out = empty;
}

/* Logging / diagnostics only. Inline so L1 stays header-only. */
static inline const char *butterfly_response_source_name(butterfly_response_source_t source)
{
    switch (source) {
    case BUTTERFLY_RESPONSE_SOURCE_TIME:
        return "TIME";
    case BUTTERFLY_RESPONSE_SOURCE_COSMOS:
        return "COSMOS";
    case BUTTERFLY_RESPONSE_SOURCE_NATURE:
        return "NATURE";
    case BUTTERFLY_RESPONSE_SOURCE_MUSIC:
        return "MUSIC";
    case BUTTERFLY_RESPONSE_SOURCE_RHYTHM:
        return "RHYTHM";
    default:
        return "UNKNOWN";
    }
}

#ifdef __cplusplus
}
#endif
