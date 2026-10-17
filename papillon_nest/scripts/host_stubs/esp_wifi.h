#pragma once

/* Host shim for the two Wi-Fi driver calls the coexistence policy now routes
 * through nest_wifi.c (suspend -> esp_wifi_stop, resume -> esp_wifi_start).
 *
 * The firmware never calls esp_wifi_stop()/start() directly from L2 any more
 * (AGENTS.md R4: one owner moves the radio), so on the target these resolve to
 * the IDF header of the same name. On the host there is no IDF, and the
 * coexistence state machine only needs to know *how many times* the driver was
 * stopped and restarted - that is exactly what the assertion in
 * scripts/test_nest_radio_coex.c checks (SOLO stops once, DUET/SWARM never,
 * and leaving the audio scope starts it again).
 *
 * One TU includes this file (test_nest_radio_coex.c) and that TU is the only
 * one, so static linkage here is safe; the counters it exposes
 * (g_wifi_stop_calls / g_wifi_start_calls) are the observable surface. */

#include "esp_err.h"

static int g_wifi_stop_calls;
static int g_wifi_start_calls;

static inline esp_err_t esp_wifi_stop(void)
{
    ++g_wifi_stop_calls;
    return ESP_OK;
}

static inline esp_err_t esp_wifi_start(void)
{
    ++g_wifi_start_calls;
    return ESP_OK;
}
