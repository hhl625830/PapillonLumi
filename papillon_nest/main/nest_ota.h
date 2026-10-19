#pragma once

/* L0 OTA transport/HAL module. This is the SOLE owner of every esp_ota_* call
 * on the nest (R4 / tech doc §9). It is pure C, depends only on ESP-IDF HAL,
 * mbedtls and NVS - it must NOT include or call any LVGL / nest_ui / nest_world
 * symbol (R2), and it must never perform NVS / partition side-effects while
 * holding the LVGL lock (R6). All flows are driven by nest_wifi_prov (also L0),
 * which forwards BLE GATT commands here and runs the final esp_restart() on the
 * app task.
 *
 * See docs/PLAN/OTA_固件空中升级_技术开发方案_2026-10-17.md §4/§5 (M2). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NEST_OTA_IDLE = 0,
    NEST_OTA_RECEIVING,
    NEST_OTA_VERIFYING,
    NEST_OTA_COMMITTED,
    NEST_OTA_FAILED,
    NEST_OTA_ABORTED,
} nest_ota_state_t;

/* Error codes reported in the FIRMWARE_CTRL status packet's `error` byte and
 * returned (mapped) from the begin/commit paths. These are the user error range
 * 0x7000..0x7FFF so they do not collide with ESP-IDF codes. */
typedef enum {
    NEST_OTA_ERRCODE_NONE = 0,
    NEST_OTA_ERRCODE_TOO_BIG = 1,   /* image exceeds ota_1 partition size   */
    NEST_OTA_ERRCODE_ROLLBACK = 2,  /* version < current (soft anti-rollback)*/
    NEST_OTA_ERRCODE_SIG = 3,       /* ECDSA signature verification failed  */
    NEST_OTA_ERRCODE_BOUNDS = 4,    /* chunk offset+len > total             */
    NEST_OTA_ERRCODE_STATE = 5,     /* command issued in wrong state        */
    NEST_OTA_ERRCODE_HASH = 6,      /* recomputed SHA-256 != declared       */
    NEST_OTA_ERRCODE_OTA = 7,       /* esp_ota_begin/end/set_boot failed    */
    NEST_OTA_ERRCODE_NVS = 8,       /* NVS session persist failed           */
    /* Wi-Fi-URL path (M3). Separate codes because the phone's next move differs:
     * 9 means "this firmware cannot pull", 10 and 12 are worth retrying but
     * with *different advice*, 11 is not retryable. 10 and 12 were one code
     * until the two remedies below turned out to be disjoint - "go provision"
     * and "reboot and try again" cannot share one string. */
    NEST_OTA_ERRCODE_HTTP_DISABLED = 9,     /* no manifest URL compiled in     */
    NEST_OTA_ERRCODE_HTTP_UNAVAILABLE = 10, /* not associated to Wi-Fi         */
    NEST_OTA_ERRCODE_HTTP_FAILED = 11,      /* fetch / verify / flash failed   */
    NEST_OTA_ERRCODE_HTTP_NO_MEM = 12,      /* internal RAM too fragmented     */
    /* A 0x15 write was refused because the provisioning window is closed. The
     * rejection happens before the command byte is even read, so this answers
     * "why did THIS one not start" - which is exactly why it overwrites a
     * 9/11/12 left by an earlier attempt. That is deliberate: the phone cannot
     * see ATT error codes (WeChat only surfaces its own), so without this byte
     * it cannot tell "window closed" from "the last run failed". */
    NEST_OTA_ERRCODE_WRITE_REJECTED = 13,
    /* Refused before flashing a single byte because internal DMA headroom was
     * already below what one LCD flush needs (see nest_dma_budget.h). Starting
     * anyway would drop frames / tear the screen for the whole download, which
     * is a worse outcome than a refused OTA. Not caused by the image itself, so
     * it IS worth retrying - the remedy is "free memory and retry", not "fetch a
     * different image". */
    NEST_OTA_ERRCODE_LCD_DMA = 14,
} nest_ota_errcode_t;

/* User error codes (esp_err_t). */
#define NEST_OTA_ERR_TOO_BIG    ((esp_err_t)0x7001)
#define NEST_OTA_ERR_ROLLBACK   ((esp_err_t)0x7002)
#define NEST_OTA_ERR_SIG        ((esp_err_t)0x7003)
#define NEST_OTA_ERR_BOUNDS     ((esp_err_t)0x7004)
#define NEST_OTA_ERR_STATE      ((esp_err_t)0x7005)
#define NEST_OTA_ERR_HASH       ((esp_err_t)0x7006)
#define NEST_OTA_ERR_OTA        ((esp_err_t)0x7007)
#define NEST_OTA_ERR_NVS        ((esp_err_t)0x7008)
#define NEST_OTA_ERR_LCD_DMA    ((esp_err_t)0x700E)

/* One-time init: create the module lock and check for a stale in-progress
 * session left in NVS by a previous dropped connection (it is NOT auto-restored
 * - the phone must re-issue START; see nest_ota_begin). Safe to call twice. */
esp_err_t nest_ota_init(void);

/* Begin a transfer. Validates (a) total_size fits ota_1, (b) soft
 * anti-rollback (version >= PROJECT_VER), (c) ECDSA-P256 signature over
 * `sha256` with the embedded public key, then esp_ota_begin(). Persists the
 * session params to NVS so a dropped connection can be re-issued. Returns
 * ESP_OK, or one of NEST_OTA_ERR_* on rejection. */
esp_err_t nest_ota_begin(uint32_t total_size, const char *version,
                         const uint8_t sha256[32], const uint8_t *sig, size_t sig_len);

/* Write `len` payload bytes at absolute `offset` into the update partition.
 * Supports out-of-order and resume (offset is explicit). Bounds-checked against
 * the declared total. Returns ESP_OK or NEST_OTA_ERR_BOUNDS / NEST_OTA_ERR_STATE
 * / NEST_OTA_ERR_OTA. */
esp_err_t nest_ota_write(uint32_t offset, const uint8_t *data, size_t len);

/* Finalize: ensure the whole image arrived, recompute SHA-256 over the received
 * partition bytes (out-of-order safe) and compare to the declared hash, then
 * esp_ota_end() and esp_ota_set_boot_partition() (writes otadata). On success
 * the caller is expected to restart. Returns ESP_OK or NEST_OTA_ERR_*; state
 * becomes COMMITTED / FAILED. */
esp_err_t nest_ota_commit(void);

/* Abandon the current transfer: esp_ota_abort(handle), clear NVS progress,
 * reset to IDLE. */
esp_err_t nest_ota_abort(void);

/* Snapshot for the FIRMWARE_CTRL status packet / READ. Any pointer may be NULL.
 * progress_pct is 0..100. */
esp_err_t nest_ota_get_progress(uint8_t *state_out, uint8_t *progress_pct_out,
                                uint32_t *received_out, uint32_t *total_out);

/* Most recent error code (for the status packet `error` byte). */
uint8_t nest_ota_last_errcode(void);

/* Publish an error code for the status packet from a path that does not own the
 * session state machine (the Wi-Fi-URL transport reports here instead of
 * inventing a second status channel). */
void nest_ota_set_errcode(uint8_t code);

/* Publish download byte counters from the Wi-Fi-URL path (M3).
 *
 * This is deliberately the ONLY thing that path may write: s_state belongs to
 * the BLE direct-push flow, whose transitions were board-verified, and a second
 * writer would silently change the conditions begin/write/commit rely on. So on
 * the 0x04 path the status packet's `state` byte stays NEST_OTA_IDLE(0) and the
 * phone keys off the `error` byte only - `progress%` / `received` / `total` are
 * the one field group it can trust.
 *
 * Not part of the state machine. Do not drive phase transitions from it. */
void nest_ota_set_progress(uint32_t received, uint32_t total);

/* Monotonic counter bumped by every nest_ota_set_progress() call. The poll uses
 * it as the "there is a new sample to send" edge, so the transport module never
 * has to reach into the BLE layer to raise a notify flag. */
uint32_t nest_ota_progress_seq(void);

/* Soft anti-rollback predicate: true when `incoming` is >= the running
 * PROJECT_VER. Exposed so the Wi-Fi-URL path (nest_ota_http) rejects downgrades
 * with the exact same semver rule as nest_ota_begin() instead of a second
 * implementation that could drift. */
bool nest_ota_version_acceptable(const char *incoming);

/* Verify an ECDSA-P256 signature over a 32-byte SHA-256 digest using the
 * embedded public key. Returns true iff the signature is valid. Exposed so the
 * host unit test can exercise the exact production crypto path. */
bool nest_ota_verify_signature(const uint8_t sha256[32], const uint8_t *sig, size_t sig_len);

#ifdef __cplusplus
}
#endif
