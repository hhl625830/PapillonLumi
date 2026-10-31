#pragma once

#include <stdbool.h>
#include <stddef.h>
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
 *   9f7d0016  read                   FIRMWARE_INFO "version|build_date|sha256"
 *                                     ('|' separated, no newline; the digest is
 *                                      the first 16 BYTES of app_elf_sha256 as
 *                                      32 hex CHARACTERS - not 16)
 *                                     (v1: lets the mini program read the running
 *                                      firmware version for OTA upgrade decisions)
 *   9f7d0014  write / write-no-rsp   FIRMWARE_DATA (M2 OTA): chunked image
 *                                     [offset:u32 LE][len:u16 LE][payload:len]
 *                                     offsets explicit => out-of-order + resume OK
 *   9f7d0015  write + read + notify  FIRMWARE_CTRL (M2 OTA):
 *             WRITE command byte first:
 *               0x01 START  [total:u32 LE][version:NUL-term ASCII, max 31]
 *                          [sha256:32][sig_len:u16 LE][sig:sig_len]
 *                          (BLE direct push - debug fallback since D1)
 *               0x02 COMMIT          (verify + set boot partition, then restart)
 *               0x03 ABORT
 *               0x04 START_WIFI_PULL [mode:u8, optional and ignored]
 *                          (product path since D1: no payload, the image is
 *                           fetched over HTTPS by nest_ota_http; answered on the
 *                           status channel, and by ATT error when the build has
 *                           no manifest URL)
 *             READ / notify status packet (11 bytes):
 *               [state:1][progress%:1][received:4 LE][total:4 LE][error:1]
 *               state: 0 idle 1 receiving 2 verifying 3 committed 4 failed 5 aborted
 *                      On the 0x04 path `state` stays 0 (idle) for the whole
 *                      download: nest_ota_http does not drive the session state
 *                      machine, so the phone keys its phases off `error` plus
 *                      its own deadline. progress% / received / total ARE live
 *                      on that path (published every 256 KB or 2 points).
 *               error: 0 none, 1 too_big, 2 rollback, 3 sig, 4 bounds,
 *                      5 state, 6 hash, 7 ota, 8 nvs, 9 wifi-ota disabled in
 *                      this build (not retryable), 10 wifi-ota not associated
 *                      (retryable; remedy: finish provisioning), 12 wifi-ota
 *                      out of internal RAM (retryable; remedy: reboot then
 *                      retry), 11 wifi-ota failed (manifest / digest /
 *                      signature / flash - do not retry blindly),
 *                      13 CTRL write refused (provisioning window closed).
 *                      Since 2026-10-25 only reachable for the session-gated
 *                      commands (0x01/0x02/0x03 and 0x14); 0x04 is capability-
 *                      gated and reports 9 or 10 instead. It is set after the
 *                      command byte is read but before any of it is acted on,
 *                      so it still deliberately replaces a 9/11/12 from an
 *                      earlier attempt: it answers "why did this one not
 *                      start". READ of 0x15 is NOT window-gated, which is what
 *                      lets the phone read this byte after a refused write.
 *                      (see nest_ota_errcode_t)
 *
 * Access gate (changed 2026-10-25, was "all OTA writes only while a
 * provisioning window is open" - FR9 / hallway-attack mitigation):
 *
 *   0x04 START_WIFI_PULL  accepted without a session, gated on capability
 *                         instead (manifest configured, STA associated).
 *   0x14 / 0x01 / 0x02 / 0x03  unchanged: still session-gated.
 *
 * Why FR9 no longer needs the session for 0x04: the session never was the
 * security boundary, the signature check is. A passer-by who triggers a pull
 * cannot choose the image - it must pass ECDSA verification and the soft
 * anti-rollback, so the worst reachable outcome is that the device fetches a
 * firmware *we* signed, i.e. an upgrade it would have taken anyway. The session
 * only ever stopped stray taps, and on a permanently-online device it also
 * stopped every legitimate one, which is why online upgrade had to be driven
 * from the screen.
 *
 * Residual risk that the session did cover: repeated triggering is a denial of
 * service (traffic, RAM, an unwanted reboot mid-use). Mitigated, not eliminated
 * - request_wifi_ota() returns false while a download is already running, so
 * retriggers collapse instead of queueing; and the device must be reachable
 * over BLE, which still implies proximity.
 *
 * The phone reads 9f7d0016 to decide whether an upgrade is even offered.
 *
 * Data plane (D1, 2026-10-17): the image is pulled over Wi-Fi/HTTPS, not pushed
 * over BLE. 2.98 MB at MTU 247 is 12,530 packets, i.e. 16.2 KB/s sustained to
 * fit the 180 s window, against 3-10 KB/s measured from the mini program. 0x14
 * / 0x01 remain as an offline-debug fallback, not as a supported product path.
 *
 * Firmware signature (D2 stage-1): the image SHA-256 is signed with our ECDSA
 * P-256 private key (scripts/ota_signing_key.pem, TEST KEY) and verified on-device
 * against the embedded public key (main/nest_ota_pubkey.h) before COMMIT. Soft
 * anti-rollback rejects versions below PROJECT_VER. See
 * docs/PLAN/OTA_固件空中升级_技术开发方案_2026-10-17.md (M2).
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
 * no 20-byte butterfly status packet, no sensor gauges, no OTA *data path* in
 * this module, no live version *comparison*. (The running version IS exposed
 * read-only on 9f7d0016 so the phone can decide whether to push an upgrade;
 * the upgrade *transfer* itself is intentionally a separate concern - see
 * docs/PLAN/OTA_*.md.) Sharing the service would force a pile of "meaningless
 * in nest mode" special cases into the mini program.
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
 * offered to the mini program. This is the ONLY provisioning channel: false
 * means provisioning is unavailable, full stop - there is no fallback. */
bool nest_wifi_prov_ble_available(void);

/* Close this channel's advertising window. Called by the single consumer of
 * the coex timeout edge; reopening requires set_mode(true), i.e. a user gesture. */
void nest_wifi_prov_ble_stop_window(void);

/* ---------------------------------------------------- OTA advertising window
 *
 * A separate, shorter-lived reason to be discoverable, and it exists because
 * reusing the provisioning window for an upgrade is self-defeating: entering
 * that window *disconnects the current association* (session_start_radio()),
 * and an upgrade is the one operation that needs that association to still be
 * there - it is about to pull 3 MB through it.
 *
 * So this window is its own thing and it deliberately touches neither the Wi-Fi
 * driver nor coex. It is not a second provisioning clock: it gates a beacon,
 * not a session, and it inherits none of the state the 180 s above guards. */

/* Open the window. Requires a user gesture - the panel is the only caller.
 * Silent no-op if the BLE service was never registered. */
void nest_wifi_prov_ble_start_ota_window(void);

/* Close it: the gesture behind it (取消) or the OTA-COMMIT restart. */
void nest_wifi_prov_ble_stop_ota_window(void);

bool nest_wifi_prov_ota_window_open(void);

/* True while a phone is actually holding the OTA/prov BLE link. Lets the panel
 * tell "waiting for the mini program to find this terminal" apart from "it is
 * already connected and about to drive the upgrade" - the two read very
 * differently to the person looking at the clock. Read-only. */
bool nest_wifi_prov_ota_client_connected(void);

/* The terminal's own identity as it is advertised on both channels, e.g.
 * "PAPILLON-NEST-A1B2C3". Read-only; empty until nest_wifi_prov_ble_register()
 * has run (it builds the string from the MAC).
 *
 * Exported rather than duplicated because the panel must show the same name
 * this one advertises - two independent MAC reads would sooner or later
 * produce two different names for one device, which is exactly the thing a user
 * staring at "which one is mine" cannot debug. This is a read-only query. */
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

/* Take the "a join was just started with this network name" edge, if one is
 * pending; false when there is none. Writes at most `out_size` bytes (NUL
 * included), so a short buffer yields a truncated name rather than an overflow.
 *
 * Why an edge and not a callback: this module is L0 and must not include any L3
 * header, so it cannot call the panel itself - it publishes the fact once and
 * leaves the acting to the layer that drives the poll (app_main, L4), which
 * hands it to nest_wifi_ui_adopt_pending_connect(). Same shape as
 * nest_radio_coex_take_provision_timeout(). */
bool nest_wifi_prov_take_pending_connect(char *ssid_out, size_t out_size);

/* Raise the same Wi-Fi-OTA request a 0x04 CTRL write raises: clear the previous
 * attempt's error code and byte counters, then let the poll create the download
 * task. Returns false if a download is already running (not an error).
 *
 * Exported for the bench-only autostart hook (CONFIG_PAPILLON_NEST_OTA_BENCH_
 * AUTOSTART). Anything else should use 0x04, and the hook deliberately calls
 * this rather than nest_ota_http_start() so that what gets measured on the
 * bench is the shipped flow - 0x04's preflight gate, stack size and errcode
 * semantics included - and not a shortcut that skips them. */
bool nest_wifi_prov_request_wifi_ota(void);

#ifdef __cplusplus
}
#endif
