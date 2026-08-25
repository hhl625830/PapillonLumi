#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "host/ble_gap.h"
#include "nest_papillon_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef CONFIG_PAPILLON_NEST_MAX_DEVICES
#define CONFIG_PAPILLON_NEST_MAX_DEVICES 3
#endif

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
    ble_addr_t addr;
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
nest_device_t *nest_device_store_upsert(const ble_addr_t *addr, const char *name, int8_t rssi);
nest_device_t *nest_device_store_find_by_addr(const ble_addr_t *addr);
nest_device_t *nest_device_store_find_by_conn(uint16_t conn_handle);
const nest_device_t *nest_device_store_get_slot(uint8_t slot);
nest_device_t *nest_device_store_first_discovered(void);
nest_device_t *nest_device_store_current(void);
uint8_t nest_device_store_connection_count(void);
void nest_device_store_set_current(uint8_t slot);
bool nest_device_store_select_next(int8_t direction);
void nest_device_store_mark_connecting(const ble_addr_t *addr);
void nest_device_store_mark_connected(uint16_t conn_handle, const ble_addr_t *addr);
void nest_device_store_mark_ready(uint16_t conn_handle, uint16_t status_val_handle, uint16_t command_val_handle,
                                 uint16_t status_ccc_handle);
void nest_device_store_mark_disconnected(uint16_t conn_handle);
void nest_device_store_update_status(uint16_t conn_handle, const nest_papillon_status_t *status);
void nest_device_store_for_each(void (*visitor)(const nest_device_t *device, void *ctx), void *ctx);

#ifdef __cplusplus
}
#endif
