#pragma once

/* L1 DOMAIN: transport-independent Butterfly pairing slots.
 *
 * Slot indices are zero based inside the firmware. The stable product-facing
 * number is returned by nest_pair_slot_number() and is always 01..09.
 * This module is pure C and owns its state privately so it is host-testable.
 */

#include <stdbool.h>
#include <stdint.h>

#include "nest_response.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef CONFIG_PAPILLON_NEST_MAX_DEVICES
#define CONFIG_PAPILLON_NEST_MAX_DEVICES 9
#endif

#if CONFIG_PAPILLON_NEST_MAX_DEVICES < 1 || CONFIG_PAPILLON_NEST_MAX_DEVICES > 9
#error "CONFIG_PAPILLON_NEST_MAX_DEVICES must be in the range 1..9"
#endif

#define NEST_PAIR_SLOT_COUNT_MAX 9
#define NEST_PAIR_MAC_LEN        6
#define NEST_PAIR_NAME_LEN       24
#define NEST_PAIR_SLOT_INVALID   INT8_C(-1)

typedef enum {
    NEST_PAIR_STATE_EMPTY = 0,
    NEST_PAIR_STATE_DISCOVERED,
    NEST_PAIR_STATE_CONNECTING,
    NEST_PAIR_STATE_CONNECTED,
    NEST_PAIR_STATE_READY,
    NEST_PAIR_STATE_DISCONNECTED,
} nest_pair_state_t;

typedef struct {
    uint8_t slot_number;
    uint8_t mac[NEST_PAIR_MAC_LEN];
    char name[NEST_PAIR_NAME_LEN];
    nest_pair_state_t state;
} nest_pair_slot_t;

/* Reset every configured slot to EMPTY. */
void nest_pair_init(void);

/* Claim the lowest EMPTY slot for mac and return its zero-based index.
 * A repeated MAC returns its original slot. Invalid input or a full table
 * returns NEST_PAIR_SLOT_INVALID. */
int8_t nest_pair_claim(const uint8_t mac[NEST_PAIR_MAC_LEN], const char *name);

/* Unpair one zero-based slot. Its product-facing number becomes reusable. */
void nest_pair_release(uint8_t slot);

/* Advance a claimed slot through the six product states. EMPTY is only entered
 * through nest_pair_release(), preventing a half-cleared pairing record. */
bool nest_pair_set_state(uint8_t slot, nest_pair_state_t state);

/* Copy a slot snapshot. Returns false for EMPTY/out-of-range slots. */
bool nest_pair_get_slot(uint8_t slot, nest_pair_slot_t *out);

/* Number of READY slots and number of in-flight/connected slots respectively. */
uint8_t nest_pair_ready_count(void);
uint8_t nest_pair_connection_count(void);

/* Convert zero-based storage slot to product identity 01..09; 0 means invalid. */
uint8_t nest_pair_slot_number(uint8_t slot);

/* 0/1 connection -> SOLO, 2 -> DUET, 3..9 -> SWARM. */
butterfly_group_mode_t nest_pair_group_mode(void);

#ifdef __cplusplus
}
#endif
