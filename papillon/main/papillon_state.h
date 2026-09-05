/* Papillon state module — separates protocol payload from app-level state.
 *
 * app_main.c owns the actual state variables (mode, color, brightness, sensor
 * filter, thresholds, ...). This module exposes a single function that
 * snapshots the live state into the wire-format structure. Protocol code in
 * papillon_ble.c only ever sees the wire format; the wire format can evolve
 * without touching app_main.c, and app_main.c can reorganize its internal
 * state without touching the BLE protocol. */

#pragma once

#include "papillon_ble.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Snapshot of all observable state, packed in the order papillon_ble.c
 * encodes onto the wire. */
papillon_ble_status_t papillon_state_snapshot(void);

#ifdef __cplusplus
}
#endif