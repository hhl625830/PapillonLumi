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
 *   9f7d0012  notify + read          4 bytes: state, flags, rssi, reject
 *   9f7d0013  read                   current SSID (UTF-8, may be empty)
 *
 * The 4th byte of 9f7d0012 used to be a reserved 0. It now carries the reason
 * the last credential blob was refused, because except for it the phone cannot
 * tell "too long" apart from "garbled" - and the two need different advice:
 *   0 NEST_PROV_REJECT_NONE        nothing pending
 *   1 NEST_PROV_REJECT_TOO_LONG    SSID >= 32 B or password >= 64 B (BYTES)
 *   2 NEST_PROV_REJECT_MALFORMED   no NUL between SSID and password
 *
 * byte vs character is why this matters: the phone's input limits count
 * characters, these limits count bytes, so a Chinese SSID or password passes
 * everything on the phone side and is refused here on the very last chunk.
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

/* Enter / leave provisioning mode on this (BLE) channel. Only touches flags -
 * the radio work happens in nest_wifi_prov_poll().
 *
 * Leaving (false) and staying out (repeated false) are ordinary no-ops.
 * Entering while already in is NOT: it clears the "stopped once" latch, which
 * is the difference between the user being able to try again after a timeout
 * or a previous success and being stuck with a silent radio until reboot.
 *
 * The window's DURATION is not decided here. It is nest_radio_coex's single
 * 180 s clock, published as one edge and consumed once - see
 * nest_radio_coex_take_provision_timeout(). A second clock used to live in this
 * file and was reset on every disconnect and every failed join, which turned an
 * advertised 180 s into an unbounded window. Do not add one back. */
void nest_wifi_prov_set_mode(bool enabled);

/* True once the BLE provisioning service was registered into NimBLE and can be
 * offered as the primary phone channel. False means the UI should fall back to
 * the SoftAP channel if that one is available. */
bool nest_wifi_prov_ble_available(void);

/* Close this channel's advertising window. Called by the single consumer of
 * the coex timeout edge; reopening requires set_mode(true), i.e. a user gesture. */
void nest_wifi_prov_ble_stop_window(void);

/* The terminal's own identity as it is advertised on both channels, e.g.
 * "PAPILLON-NEST-A1B2C3". Read-only; empty until nest_wifi_prov_ble_register()
 * has run (it builds the string from the MAC).
 *
 * Exported rather than duplicated because the phone channel must offer the same
 * name this one advertises - two independent MAC reads would sooner or later
 * produce two different names for one device, which is exactly the thing a user
 * staring at "networks to join" cannot debug. This is a read-only query; no
 * SoftAP knowledge lives in this file. */
const char *nest_wifi_prov_device_name(void);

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
