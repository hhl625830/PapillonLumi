#pragma once

/* T08-C · "手机配网" channel - the phone connects to a hotspot the terminal
 * opens and hands over the home network from there.
 *
 * Deliberately its own translation unit and NOT folded into nest_wifi_prov.c:
 * that file is the BLE / mini-program channel, which the next batch has to pick
 * up again (it currently cannot even start its advertisement because nothing
 * calls nest_wifi_prov_set_mode(true) after this batch - see the batch report).
 * Keeping the two apart means that work touches one file, not a mixture.
 *
 * Layer: L2 SERVICE built on the network_provisioning component's manager.
 *
 * On ESP-IDF v6.0.2 this is `network_prov_mgr`, not `wifi_prov_mgr`: the
 * in-tree `wifi_provisioning` component was REMOVED in v6.0 and published to
 * the component registry as espressif/network_provisioning with the Wi-Fi half
 * renamed network_prov_* (migration guide release-6.x/6.0/provisioning.rst).
 * Same implementation, new names - nothing here pins v5 API.
 *
 * What is owned here and what is not:
 *   - owned: the hotspot's lifetime, and getting the received credentials into
 *     NEST_WIFI's own NVS namespace so nest_wifi_has_saved_credentials(),
 *     nest_wifi_forget() and the coex unlock counter keep working;
 *   - NOT owned: the 180 s window. That clock is nest_radio_coex's and it has
 *     exactly one consumer, which calls nest_wifi_prov_softap_stop() here. No
 *     timing lives in this file.
 */

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Whether this channel can be offered at all right now.
 *
 * False after a genuine attempt to open it failed (typically out of internal
 * DRAM). The panel is required to say so instead of showing a button that does
 * nothing, and it is NOT allowed to silently offer another channel instead -
 * that decision is the user's, not the firmware's. */
bool nest_wifi_prov_softap_available(void);

/* The hotspot name the user has to look for in the phone's Wi-Fi list, e.g.
 * "PAPILLON-NEST-A1B2C3". Never NULL; "" before the name is known.
 *
 * This is the one place the screen shows a machine string, and it is shown
 * because without it the task cannot be completed at all (manual §19.2 H5-a's
 * "no technical words" rules SSID *jargon* out; a name to look for is not
 * jargon). */
const char *nest_wifi_prov_softap_name(void);

/* Open the hotspot. Precondition: nest_wifi_init() has run - the manager drives
 * the same radio, it does not bring one up. Idempotent while running.
 *
 * `nest_radio_coex_enter_provisioning()` is NOT called from here. Whether a
 * bounded radio session exists is the policy module's business, and starting it
 * from inside a channel constructor is how the two halves lost track of each
 * other before. The caller rings both bells. */
esp_err_t nest_wifi_prov_softap_start(void);

/* Close the hotspot and hand its internal DRAM back.
 *
 * Called on every exit path - join succeeded, user cancelled, and the single
 * 180 s expiry - so the radio is never left claiming memory the butterfly stack
 * needs. Safe to call when nothing is running. */
void nest_wifi_prov_softap_stop(void);

bool nest_wifi_prov_softap_running(void);

/* Drain this channel on the app task, like nest_wifi_prov_poll() does for BLE.
 *
 * The split exists for the same reason it does there: credentials arrive on the
 * manager's own task, and writing NVS + reconfiguring Wi-Fi from inside that
 * task would stall the very link the phone is talking on. The handler copies
 * and flags; this applies. */
void nest_wifi_prov_softap_poll(void);

#ifdef __cplusplus
}
#endif
