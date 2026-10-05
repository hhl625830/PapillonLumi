#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Phase 4 - BLE provisioning channel (papillon_nest <-> WeChat mini program).
 *
 * The mini program's ONLY interaction with the nest is provisioning it over
 * Bluetooth; effects / music / sensors all live on the butterfly. See
 * docs/phase4_ble_provisioning.md.
 *
 * Wire format - service 9f7d0010-3d5a-4f6b-9f8d-8b6f3a2c0001:
 *   9f7d0011  write / write-no-rsp   [total_len]SSID\0PASSWORD, chunked
 *   9f7d0012  notify + read          4 bytes: state, flags, rssi, reserved
 *   9f7d0013  read                   current SSID (UTF-8, may be empty)
 *
 * The credential byte layout is deliberately IDENTICAL to papillon_wing, so
 * the mini program's existing chunking code runs unchanged against the nest;
 * only the service / characteristic UUIDs differ.
 *
 * Why a separate service instead of reusing the butterfly's 9f7d0001: once
 * connected the mini program has to do something completely different here -
 * no 20-byte butterfly status packet, no sensor gauges, no OTA, no version
 * comparison. Sharing the service would force a pile of "meaningless in nest
 * mode" special cases into the mini program.
 *
 * Semantics differ too, and that is the point: the butterfly's provisioning is
 * a *drop-off* (credentials are parked in RAM, the OTA task picks them up), the
 * nest's is a *join* (write NVS, connect now, stay connected - SNTP and the
 * sunrise/sunset maths depend on it).
 */

/* Register the GATT service table + the GAP device name, and create the
 * module's lock. MUST be called from nest_ble_central_init(), i.e. after
 * nimble_port_init() / ble_svc_gatt_init() but BEFORE
 * nimble_port_freertos_init().
 *
 * This ordering is not a style preference - it is enforced by NimBLE.
 * ble_gatts_add_svcs() refuses with BLE_HS_EBUSY whenever
 * ble_gatts_mutable() is false, and that predicate is "no active GAP
 * procedure and no established connection" (nimble/host/src/ble_gatts.c).
 * nest_ble_central's on-sync hook starts scanning immediately, so a later
 * registration would silently never appear in the GATT database. */
esp_err_t nest_wifi_prov_ble_register(void);

/* Enter / leave provisioning mode. Called by the on-screen setup overlay:
 * "the overlay is open" IS the provisioning mode, so the phone and the screen
 * can never drive nest_wifi_connect() at the same time (phase4 docs §5).
 * Only touches flags - the radio work happens in nest_wifi_prov_poll(). */
void nest_wifi_prov_set_mode(bool enabled);

/* Drain the provisioning state machine. Call from the app main loop.
 *
 * Everything that has to cross between tasks happens here, on the app task:
 *   - a completed credential blob is applied (NVS write + connect). NVS is
 *     never written from the NimBLE host task: flash access there stalls the
 *     BLE timing (papillon_wing parks credentials in RAM for the same reason).
 *   - the Wi-Fi state change is pushed as a notify.
 *   - advertising is reconciled with the requested mode.
 *
 * No LVGL call is made from a BLE callback and no NimBLE call is made while
 * the module lock is held - otherwise the host task (host lock -> module lock)
 * and the app task (module lock -> host lock) would deadlock. */
void nest_wifi_prov_poll(void);

#ifdef __cplusplus
}
#endif
