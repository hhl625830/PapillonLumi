#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "nest_touch.h"

#ifdef __cplusplus
extern "C" {
#endif

/* T08-C · the provisioning PANEL - explicitly not an overlay.
 *
 * What existed here before: a 360x360 opaque full-screen panel carrying an AP
 * scan list, a soft keyboard and a password field. It is gone, for two reasons
 * that are independent of each other:
 *
 *   1. manual §19.2 H5-a: no full-screen mask, the dial and the breathing keep
 *      running and SWIPE is disabled only while provisioning is actually open.
 *      A `LV_OPA_COVER` 360x360 rectangle satisfies none of that.
 *   2. product ruling D2: nothing is typed on the terminal any more. A keyboard
 *      on a 360 px round panel is the product telling itself it is a phone.
 *
 * What it is now: a 248x100 rounded panel in the lower part of the dial, whose
 * background fades from fully transparent at the top to alpha 245 at the bottom
 * so the dial reads as "dimmed" rather than "covered". The Wi-Fi icon at
 * (180, 85) with a 28 px hit radius is deliberately outside it - the panel owns
 * the bottom third, the icon owns the top.
 *
 * There is exactly ONE provisioning entry: "小程序配网", over BLE. The
 * SoftAP / wifi_prov_mgr "手机配网" channel was removed on 2026-10-16, so BLE
 * being unusable is now reported as unavailable rather than silently routed to
 * a second channel. The wording still rules out technical terms entirely - see
 * the copy table in docs/PLAN/P3_provisioning_requirements_2026-10-11.md §1.5.
 *
 * Zero input, four states, no timers of its own beyond the 300 ms UI poll:
 * unprovisioned gives the entry, provisioning-in-progress gives waiting + cancel,
 * connected gives status + forget, and provisioned-but-offline gives the last
 * network + forget unless the coex unlock rule sends the icon back here as an
 * unprovisioned entry.
 */

bool nest_wifi_ui_is_open(void);

/* Raise the panel. Opens whatever state the facts support: with no credentials
 * stored it offers the entry, with a live association it offers management.
 *
 * Note what it does NOT do: nothing here starts a radio. D6 says nothing may be
 * advertised until the user picked a route, so opening the panel is not entering
 * provisioning - picking the button is. */
void nest_wifi_ui_open(void);

/* Take the panel down. Every provisioning teardown route funnels through here
 * (success, cancel, a channel that turned out to be unusable) which is what
 * keeps a single exit path honest - every previous close site had grown its own
 * idea of "finished".
 *
 * Called from outside this file on purpose: the decision that a session ended is
 * made where the session's facts are observed (app_main), not by whoever happens
 * to be holding the touch event. */
void nest_wifi_ui_close(void);

bool nest_wifi_ui_touch(const nest_touch_event_t *event);

/* The 180 s expiry reached the panel.
 *
 * The panel stays UP and swaps to "还没连上。要再试一次吗？" - it must not
 * vanish, because silently disappearing is the one outcome a user cannot
 * interpret, and H5-b forbids leaving the icon amber. This is the only panel
 * state that arrives from a clock rather than from a touch or a driver event. */
void nest_wifi_ui_show_timeout_result(void);

/* The mini program wrote credentials over BLE and nest_wifi_connect() was called
 * for them: track that join with the panel's own polling so the user sees the
 * outcome on the screen.
 *
 * Why this exists instead of closing the panel: closing it drops provisioning
 * mode, which stops the advertisement, which is exactly the retry the user needs
 * when the password was wrong. This stays live so the BLE channel continues to
 * have its entry point when that batch lands. */
void nest_wifi_ui_adopt_pending_connect(const char *ssid);

#ifdef __cplusplus
}
#endif
