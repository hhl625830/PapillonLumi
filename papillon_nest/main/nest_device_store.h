#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "nest_papillon_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef CONFIG_PAPILLON_NEST_MAX_DEVICES
#define CONFIG_PAPILLON_NEST_MAX_DEVICES 9
#endif

#if CONFIG_PAPILLON_NEST_MAX_DEVICES < 1 || CONFIG_PAPILLON_NEST_MAX_DEVICES > 9
#error "CONFIG_PAPILLON_NEST_MAX_DEVICES must be in the range 1..9"
#endif

/* Transport-independent device address (G-B).
 *
 * This store is L1 DOMAIN, but it used to carry NimBLE's ble_addr_t, which
 * forced `#include "host/ble_gap.h"` on every consumer - nest_ui.h includes
 * this header, so the entire BLE host stack was being dragged into the UI
 * translation unit. An address is only 6 bytes plus a type code, so the struct
 * is reproduced here and the conversion to / from ble_addr_t now lives in
 * nest_ble_central.c, the one module that actually talks to NimBLE. */

/* Sentinel for "no connection". Kept as a plain constant so the store has no
 * NimBLE dependency at all; nest_ble_central.c asserts at compile time that it
 * matches BLE_HS_CONN_HANDLE_NONE, so a drift fails the build instead of
 * silently changing behaviour. */
#define NEST_DEVICE_ADDR_LEN         6
#define NEST_DEVICE_CONN_HANDLE_NONE 0xFFFF

typedef struct {
    uint8_t bytes[NEST_DEVICE_ADDR_LEN];
    uint8_t type; /* BLE_ADDR_* value, carried through unchanged */
} nest_device_addr_t;

#define NEST_DEVICE_NAME_LEN 24

typedef enum {
    NEST_DEVICE_STATE_EMPTY = 0,
    NEST_DEVICE_STATE_DISCOVERED,
    NEST_DEVICE_STATE_CONNECTING,
    NEST_DEVICE_STATE_CONNECTED,
    NEST_DEVICE_STATE_READY,
    NEST_DEVICE_STATE_DISCONNECTED,
} nest_device_state_t;

typedef struct {
    bool in_use;
    uint8_t slot;
    nest_device_addr_t addr;
    char name[NEST_DEVICE_NAME_LEN];
    char mac_suffix[7];
    int8_t rssi;
    nest_device_state_t state;
    uint16_t conn_handle;
    uint16_t status_def_handle;
    uint16_t status_val_handle;
    uint16_t command_def_handle;
    uint16_t command_val_handle;
    uint16_t status_ccc_handle;
    uint16_t service_end_handle;
    int64_t last_seen_ms;
    int64_t last_status_ms;
    nest_papillon_status_t status;
    bool has_status;
} nest_device_t;

void nest_device_store_init(void);
nest_device_t *nest_device_store_upsert(const nest_device_addr_t *addr, const char *name, int8_t rssi);
nest_device_t *nest_device_store_find_by_addr(const nest_device_addr_t *addr);
nest_device_t *nest_device_store_find_by_conn(uint16_t conn_handle);
const nest_device_t *nest_device_store_get_slot(uint8_t slot);
nest_device_t *nest_device_store_first_discovered(void);
nest_device_t *nest_device_store_current(void);
uint8_t nest_device_store_connection_count(void);
void nest_device_store_set_current(uint8_t slot);
bool nest_device_store_select_next(int8_t direction);
void nest_device_store_mark_connecting(const nest_device_addr_t *addr);
void nest_device_store_mark_connected(uint16_t conn_handle, const nest_device_addr_t *addr);
void nest_device_store_mark_ready(uint16_t conn_handle, uint16_t status_val_handle, uint16_t command_val_handle,
                                 uint16_t status_ccc_handle);
void nest_device_store_mark_disconnected(uint16_t conn_handle);
void nest_device_store_update_status(uint16_t conn_handle, const nest_papillon_status_t *status);
void nest_device_store_for_each(void (*visitor)(const nest_device_t *device, void *ctx), void *ctx);

#ifdef __cplusplus
}
#endif
