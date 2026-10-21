#pragma once

/* The OTA PANEL - the terminal's own screen during a firmware upgrade.
 *
 * Why this exists: until now an upgrade was invisible on the device. The whole
 * flow lived in a BLE status packet, so a user standing in front of the clock
 * saw a dial and nothing else while 2.8 MB was fetched, verified and flashed -
 * and if it failed, the only trace was a number on a phone that had already
 * stopped being looked at.
 *
 * Same shape as the provisioning panel (nest_wifi_ui): NOT a full-screen mask.
 * manual §19.2 H5-a keeps the dial and the breathing running and forbids a
 * 360x360 cover; this is a 248x100 rounded sheet in the lower part of the dial
 * with a vertical alpha gradient, identical geometry to the panel it sits next
 * to so the two read as one family.
 *
 * Zero input: there is nothing to tap during an upgrade, and offering a cancel
 * button here would be offering a button whose effect the user cannot predict.
 * The panel appears when a transfer starts and leaves when the outcome has been
 * on screen long enough to read.
 *
 * The module is driven by nest_ota's own facts (phase / error / target version).
 * It never starts, aborts or commits anything - L0 owns all of that. */

#ifdef __cplusplus
extern "C" {
#endif

/* Called from the main loop. Internally throttled to 300 ms, the same cadence
 * the provisioning panel uses, because an upgrade lasts tens of seconds and the
 * screen has nothing to gain from repainting at the 5 ms loop rate.
 *
 * One function is the whole API on purpose: the panel decides for itself
 * whether there is anything to show, so no caller has to track OTA state to
 * open and close it, and no caller can leave it stranded on screen. */
void nest_ota_ui_tick(void);

#ifdef __cplusplus
}
#endif
