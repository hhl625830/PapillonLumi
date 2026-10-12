#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "nest_response.h"   /* L1: butterfly_group_mode_t (downward only) */

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Radio coexistence policy (T18 第 69 条 / T03A).
 *
 * Wi-Fi on this product exists for one thing: NTP time sync. It is not a
 * always-on service. BLE (butterfly) + audio must survive; Wi-Fi must yield.
 *
 * Layer: L2 SERVICE. Calls down into nest_wifi (L0) and nest_time (L0).
 * It must NOT include any L3/L4 header: the audio-scope intent is PUSHED in
 * by the upper layer (rule R5), never pulled.
 */

typedef enum {
    NEST_COEX_IDLE = 0,        /* no Wi-Fi need, not associated            */
    NEST_COEX_SYNC,            /* time-sync window: associating -> SNTP    */
    /* Provisioning session, bounded by NEST_COEX_PROVISION_TIMEOUT_MS.
     *
     * Channel-agnostic: whether the session is the BLE GATT service
     * (9f7d0010) or the SoftAP / wifi_prov_mgr "手机配网" path is decided by
     * whoever opened it. enter_provisioning() deliberately takes no channel
     * argument - the policy here only cares that SOME channel is holding the
     * radio for at most one window, which is what lets the mini program and the
     * phone channel share one timeout, one audio-precedence rule and one sync
     * ride-along instead of each growing its own (P1 §4 P0 / T08-C). */
    NEST_COEX_PROVISIONING,
    NEST_COEX_AUDIO,           /* MUSIC/RHYTHM: association forbidden     */
    NEST_COEX_DISABLED,        /* no credentials, or nest_wifi_init failed */
} nest_coex_state_t;

typedef enum {
    NEST_COEX_AUDIO_OFF = 0,
    NEST_COEX_AUDIO_MUSIC,
    NEST_COEX_AUDIO_RHYTHM,
} nest_coex_audio_mode_t;

/* After nest_wifi_init() and nest_time_init(). Non-fatal on failure. */
esp_err_t nest_radio_coex_init(void);

/* Driven by the main loop, not its own task (see nest_saver precedent).
 * dt_ms is the loop delta; all internal timing is derived from it. */
void nest_radio_coex_tick(uint32_t dt_ms);

/* PUSHED by L4 on page commit. This is the only way the audio scope is
 * communicated - the module never reads page state itself.
 *
 * group_mode rides in on the same push (裁定 O2 选项 a): it decides whether
 * this scope may esp_wifi_stop() (SOLO) or must keep the radio up for ESP-NOW
 * (DUET/SWARM). Deliberately NOT queried from nest_radio - that would create
 * an L2 -> L2 lateral dependency the layering rules do not have. */
void nest_radio_coex_set_audio(nest_coex_audio_mode_t mode,
                               butterfly_group_mode_t group_mode);

/* Open a sync window immediately (provisioning success, user action). */
esp_err_t nest_radio_coex_request_sync_window(void);

/* Provisioning is a bounded session (180 s) and outranks audio power saving.
 *
 * enter_provisioning() is the single collector of "a provisioning session is
 * running": whoever starts a channel calls it on the way in and
 * exit_provisioning() on the way out. Leaving it uncoupled is what turned this
 * state into dead code - without a caller the timeout, the audio precedence
 * rule and the sync ride-along never ran (P1 §4 P0).
 *
 * Started from a *channel*, not from a tap: D6 says nothing may be advertised
 * until the user has picked a route, so opening the panel alone must not reach
 * here - picking the button does. */
esp_err_t nest_radio_coex_enter_provisioning(void);
void     nest_radio_coex_exit_provisioning(bool success);

/* Credentials were stored and dialled WITHOUT a provisioning session being open
 * - the shape the mini program's second run uses (GATT write -> nest_wifi_connect()).
 *
 * W3: this is what makes that association count as the user's, so a routine
 * sync window will not drop it and leaving MUSIC/RHYTHM will restore it. Also
 * opens one sync window, deferred if the audio scope currently holds the radio.
 *
 * Must be called by whoever writes the credential, not by whoever renders the
 * result: only the writer knows a network was actually named. */
void nest_radio_coex_note_credentials_written(void);

/* ---- the 180 s provisioning window: this module is its ONLY owner ----
 *
 * There used to be a second, independent 180 s in main/nest_wifi_prov.c
 * (NEST_PROV_ADV_TIMEOUT_MS, latching s_adv_stop) and the two drifted apart in
 * both directions: this module declared the session over while the panel still
 * ate every touch, and the advertisement was switched off by a third path the
 * screen never heard about. The user saw "connecting" next to a dead radio.
 *
 * One clock, one edge. take_provision_timeout() publishes the expiry exactly
 * once and nothing else in the firmware may count provisioning time. Asking
 * for the edge - rather than each layer watching the clock - is what keeps the
 * three teardown steps (close the channel, flip the panel to its result state,
 * leave the provisioning state) in ONE place, executed together.
 *
 * Why an edge and not a callback: this module must not include any L3/L4
 * header (no nest_wifi_ui.h, no nest_wifi_prov.h, no nest_wifi_prov_softap.h),
 * so it cannot call into those layers. It only announces that its clock ran
 * out and leaves the acting to whoever owns those objects. */
bool nest_radio_coex_take_provision_timeout(void);

/* Milliseconds left on the provisioning window, 0 when it is not running.
 * Diagnostic and host-test facing; never use it to decide teardown. */
uint32_t nest_radio_coex_provision_remaining_ms(void);

/* Queries. */
nest_coex_state_t nest_radio_coex_state(void);
const char *nest_radio_coex_state_name(nest_coex_state_t state);

/* ---- TIME Wi-Fi icon: what to render, and what a tap does ----
 *
 * User ruling (T18 第 72 条): an icon that is provisioned but currently
 * unassociated renders as UNCONNECTED - honest about the association state.
 * That collides with the frozen §4.1 rule "tap while unconnected starts
 * provisioning", so the tap behaviour is forked here instead of being left
 * to whichever UI code happens to handle the touch.
 */

typedef enum {
    NEST_COEX_TAP_SHOW_STATUS = 0,      /* render state only, do nothing       */
    NEST_COEX_TAP_START_PROVISIONING,   /* no credentials in NVS               */
    NEST_COEX_TAP_TRY_RECONNECT,        /* has credentials, not in audio scope  */
} nest_coex_tap_action_t;

/* Single decision point for a Wi-Fi icon tap. L3 calls this and executes the
 * verdict; it must not re-derive the rule from Wi-Fi state itself. */
nest_coex_tap_action_t nest_radio_coex_on_icon_tap(void);

bool nest_radio_coex_has_credentials(void);   /* NVS only - never the
                                               * compile-time constants in
                                               * main/wifi_config_local.h */

/* True while the stored credentials are treated as authoritative, i.e. while a
 * Wi-Fi icon tap offers a reconnect instead of reopening provisioning. Flips to
 * false once NEST_COEX_ASSOC_FAIL_UNLOCK associations in a row have failed -
 * see nest_radio_coex_on_icon_tap(). Counter lives in NVS, so it survives a
 * reboot and its value is observable for tests and for any UI that has to
 * explain why a tap behaves differently than it did yesterday. */
bool nest_radio_coex_credentials_locked(void);

bool nest_radio_coex_sync_overdue(void);
uint32_t nest_radio_coex_last_sync_age_ms(void);

#ifdef __cplusplus
}
#endif
