#pragma once

/*
 * H7 board-level measurement probe (added 2026-10-17, QA).
 *
 * A diagnostic, not a feature. It exists because the two numbers the radio
 * coexistence policy was designed around have never been measured on this
 * board, only inferred:
 *
 *   - "esp_wifi_disconnect() frees 0 bytes"  (H7-M1, T03A §6.2: expected,
 *     marked [待实测])
 *   - "esp_wifi_stop() reclaims ~50 KB"      (H7-M2, same source, same mark)
 *
 * With CONFIG_PAPILLON_NEST_RADIO_COEX_TEST=n (the default) the whole module
 * compiles away, exactly like nest_mic_probe. Nothing here is reachable from
 * the UI.
 *
 * WHAT THIS PROBE DELIBERATELY DOES NOT DO
 * ----------------------------------------
 * It prints raw deltas and does not print PASS / FAIL.
 *
 * The thresholds in docs/PLAN/H7_实测判据表_2026-10-11.md are derived from
 * anchor B = 16 KB, which came from CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16384.
 * That knob is 1024 on this board (sdkconfig:2482, sdkconfig.defaults:112 -
 * changed 2026-10-12), so anchor B and every threshold derived from it (H7
 * :41-42, :181, :284-285, :290-292, :398, :406-407) are under re-derivation.
 * Baking a pass/fail line into firmware here would ship a verdict computed
 * from an anchor that no longer exists. Read the numbers off the log and
 * compare them against whatever thresholds are current.
 *
 * WHY IT MAY CALL esp_wifi_* DIRECTLY
 * -----------------------------------
 * nest_wifi.h exposes only as far as disconnect/scan/connect_saved; stop() and
 * start() are not surfaced, and they must not be added to the product surface
 * just to serve a measurement (H7 §2 says the same). This file is a diagnostic
 * in the same licensed class as nest_mic_probe and includes esp_wifi.h for
 * that reason only. It takes no ownership of the radio: it stops what it
 * started and leaves the association as it found it.
 *
 * TODO(AGENTS.md §3.3): this diagnostic's esp_wifi.h access is a new exception
 * and should be registered in the §3.3 exceptions table.
 */

/*
 * H7-M1: how much internal DRAM does esp_wifi_disconnect() actually release?
 *
 * Requires saved credentials and a reachable AP; if the association does not
 * come up within the bounded wait it prints H7 M1 associated=0 and returns
 * without a delta, because a delta taken without an association is meaningless
 * (H7 §1 "数据不合格怎么办").
 *
 * Blocking for up to ~30 s. app_main only, after nest_wifi_init() has run.
 * Not reentrant, not thread-safe.
 */
void nest_h7_probe_m1(void);

/*
 * H7-M2: how much does esp_wifi_stop() reclaim, and does five stop/start
 * cycles leak?
 *
 * This is the burst form: one call performs all five cycles and prints the
 * per-cycle stopped-free series, so a monotonic decline (fragmentation leak)
 * is visible in a single run. A single-cycle version cannot answer the leak
 * question at all, which is why H7 §2 asks for five.
 *
 * Kills ESP-NOW while stopped (main/nest_espnow.c:86 depends on the Wi-Fi
 * radio being started) - expected, not a bug. Does not call
 * nest_wifi_disconnect() at any point: on a stopped driver that call is
 * meaningless and H7 §2 warns against mixing the two.
 *
 * Blocking for ~2-3 minutes. app_main only.
 */
void nest_h7_probe_m2_burst(void);
