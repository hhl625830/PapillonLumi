/* Host unit test for the radio coexistence state machine (T07 / T03A §3).
 * Pure C11: ESP-IDF is scripts/host_stubs and nest_wifi / nest_time are stubbed
 * right here, so the test compiles the shipped main/nest_radio_coex.c and not a
 * copy of it.
 *
 * The disconnect-failure injection (g_disconnect_fail) is the point of the
 * exercise: V-60 requires that a failing esp_wifi_disconnect() still lets the
 * device enter MUSIC/RHYTHM.
 *
 * The NVS bodies at the bottom are what makes the credential-unlock counter
 * observable: it must survive a re-init, because counting failures only in RAM
 * would make the fix require three reboots to take effect.
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I scripts/host_stubs -I main \
 *      scripts/test_nest_radio_coex.c main/nest_radio_coex.c -o /tmp/t_coex
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nest_radio_coex.h"
#include "nest_time.h"
#include "nest_wifi.h"
#include "esp_wifi.h"
#include "nvs.h"

/* ------------------------------------------------------- nest_wifi / nest_time
 * Stubs. Every knob is a plain variable the tests flip, including the one the
 * firmware cannot control: whether esp_wifi_disconnect() answers ESP_OK. */

static bool g_has_credentials;
static bool g_connected;
static bool g_associates = true;   /* false: association never completes     */
static bool g_time_synced;
static uint32_t g_sync_generation;   /* bumped by set_time_synced()          */
static bool g_disconnect_fail;
static int  g_disconnect_calls;
static int  g_connect_saved_calls;
static bool g_wifi_started = true;   /* L0 driver state the source of truth  */
static bool g_wifi_suspend_fail;
static nest_wifi_state_t g_state = NEST_WIFI_STATE_IDLE;

bool nest_wifi_has_saved_credentials(void)
{
    return g_has_credentials;
}

bool nest_wifi_is_connected(void)
{
    return g_connected;
}

nest_wifi_state_t nest_wifi_get_state(void)
{
    return g_state;
}

/* The module counts the *edges* of this state machine, so tests move it the way
 * the firmware does: CONNECTING -> FAILED / CONNECTED, nothing else. */
static void set_wifi_state(nest_wifi_state_t state)
{
    g_state = state;
    g_connected = state == NEST_WIFI_STATE_CONNECTED;
}

esp_err_t nest_wifi_disconnect(void)
{
    ++g_disconnect_calls;
    if (g_disconnect_fail) {
        return ESP_FAIL;
    }
    g_connected = false;
    return ESP_OK;
}

esp_err_t nest_wifi_connect_saved(void)
{
    ++g_connect_saved_calls;
    if (!g_has_credentials) {
        return ESP_FAIL;
    }
    g_connected = g_associates;
    return ESP_OK;
}

/* The two calls the coexistence policy routes through L0 (suspend -> stop,
 * resume -> start). They forward to the esp_wifi.h stub so the counter that the
 * assertions below read is the one this file links against. */
esp_err_t nest_wifi_suspend(void)
{
    if (!g_wifi_started) {
        return ESP_OK;
    }
    const esp_err_t ret = esp_wifi_stop();
    if (ret == ESP_OK) {
        g_wifi_started = false;
    }
    return ret;
}

esp_err_t nest_wifi_resume(void)
{
    if (g_wifi_started) {
        return ESP_OK;
    }
    if (g_wifi_suspend_fail) {
        return ESP_FAIL;
    }
    const esp_err_t ret = esp_wifi_start();
    if (ret == ESP_OK) {
        g_wifi_started = true;
    }
    return ret;
}

bool nest_wifi_is_suspended(void)
{
    return !g_wifi_started;
}

bool nest_time_is_synced(void)
{
    return g_time_synced;
}

/* A window decides success by comparing this against the generation it opened
 * with, so "an SNTP answer arrived" has to move it - flipping g_time_synced
 * alone would leave every later window looking like a no-op success. */
uint32_t nest_time_sync_generation(void)
{
    return g_sync_generation;
}

static void set_time_synced(void)
{
    g_time_synced = true;
    ++g_sync_generation;
}

/* ------------------------------------------------------------------ fake NVS
 * One u8 slot whose lifetime is the whole process - that is the point: the
 * unlock counter has to survive an init() or the "reboot and try again" path
 * the firmware was relying on stays broken. Implemented here rather than in
 * scripts/host_stubs so that no other suite links against it; only the
 * declarations live in scripts/host_stubs/nvs.h. */

static bool    g_nvs_present;      /* the key has been written at least once */
static uint8_t g_nvs_value;
static int     g_nvs_open_calls;
static int     g_nvs_commit_calls;
static bool    g_nvs_open_fail;    /* NVS unavailable: degrade, never hang   */
static bool    g_nvs_commit_fail;

static void nvs_clear(void)
{
    g_nvs_present = false;
    g_nvs_value = 0;
    g_nvs_open_calls = 0;
    g_nvs_commit_calls = 0;
    g_nvs_open_fail = false;
    g_nvs_commit_fail = false;
}

esp_err_t nvs_open(const char *namespace_name, nvs_open_mode_t open_mode, nvs_handle_t *out_handle)
{
    (void)namespace_name;
    (void)open_mode;
    ++g_nvs_open_calls;
    if (g_nvs_open_fail || !out_handle) {
        return ESP_ERR_INVALID_STATE;
    }
    *out_handle = 1;
    return ESP_OK;
}

esp_err_t nvs_get_u8(nvs_handle_t handle, const char *key, uint8_t *out_value)
{
    (void)handle;
    if (!key || !out_value || strcmp(key, "assoc_fail") != 0 || !g_nvs_present) {
        return ESP_ERR_INVALID_ARG; /* target: ESP_ERR_NVS_NOT_FOUND - the
                                     * module only tests against ESP_OK */
    }
    *out_value = g_nvs_value;
    return ESP_OK;
}

esp_err_t nvs_set_u8(nvs_handle_t handle, const char *key, uint8_t value)
{
    (void)handle;
    if (!key || strcmp(key, "assoc_fail") != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    g_nvs_value = value;
    g_nvs_present = true;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    (void)handle;
    ++g_nvs_commit_calls;
    return g_nvs_commit_fail ? ESP_FAIL : ESP_OK;
}

void nvs_close(nvs_handle_t handle)
{
    (void)handle;
}

/* ------------------------------------------------------------------- harness */

static int s_checks;
static int s_failures;

static void check(bool condition, const char *what)
{
    ++s_checks;
    if (!condition) {
        ++s_failures;
        printf("  FAIL: %s\n", what);
    } else {
        printf("  ok  : %s\n", what);
    }
}

static void check_eq(long got, long want, const char *what)
{
    ++s_checks;
    if (got != want) {
        ++s_failures;
        printf("  FAIL: %s (got %ld, want %ld)\n", what, got, want);
    } else {
        printf("  ok  : %s = %ld\n", what, got);
    }
}

#define MINUTE_MS 60000UL
#define HOUR_MS   (60UL * MINUTE_MS)

/* Mirrors NEST_COEX_DISCONNECT_FAIL_MAX in main/nest_radio_coex.c, which is
 * private to the module - the test asserts the observable behaviour (stop
 * retrying after three) rather than reading the constant. */
#define NEST_DISCONNECT_TRIES 3

/* Mirrors NEST_COEX_ASSOC_FAIL_UNLOCK, same reasoning. */
#define NEST_UNLOCK_STREAK 3

/* Ticks in fixed steps until the state machine reaches `want`. Returns the
 * elapsed ms, or UINT32_MAX when it never does (so a stuck machine reads as a
 * failure instead of a hang). */
static uint32_t tick_until(nest_coex_state_t want, uint32_t step_ms, uint32_t max_ms)
{
    uint32_t elapsed = 0;
    while (elapsed < max_ms) {
        nest_radio_coex_tick(step_ms);
        elapsed += step_ms;
        if (nest_radio_coex_state() == want) {
            return elapsed;
        }
    }
    return UINT32_MAX;
}

static void reset(bool credentials)
{
    nvs_clear();
    g_has_credentials = credentials;
    g_connected = false;
    g_state = NEST_WIFI_STATE_IDLE;
    g_associates = true;
    g_time_synced = false;
    g_disconnect_fail = false;
    g_disconnect_calls = 0;
    g_connect_saved_calls = 0;
    g_wifi_started = true;
    g_wifi_suspend_fail = false;
    g_wifi_stop_calls = 0;
    g_wifi_start_calls = 0;
    (void)nest_radio_coex_init();
}

/* A whole join attempt as the firmware sees it: CONNECTING, then the verdict.
 * The module counts edges, so a failure must be a *transition* - parking in
 * FAILED and ticking must count once, not once per tick. */
static void run_join(bool success)
{
    set_wifi_state(NEST_WIFI_STATE_CONNECTING);
    nest_radio_coex_tick(100);
    set_wifi_state(success ? NEST_WIFI_STATE_CONNECTED : NEST_WIFI_STATE_FAILED);
    nest_radio_coex_tick(100);
}

/* --------------------------------------------------------------------- tests */

static void test_boot_without_credentials_is_disabled(void)
{
    printf("test_boot_without_credentials_is_disabled\n");
    reset(false);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_DISABLED, "no NVS credentials -> DISABLED");
    check(!nest_radio_coex_has_credentials(), "has_credentials() is NVS, false here");
    check_eq((long)g_connect_saved_calls, 0, "no association attempted");
    check_eq((long)nest_radio_coex_on_icon_tap(), (long)NEST_COEX_TAP_START_PROVISIONING,
             "tap with no credentials -> START_PROVISIONING");
}

static void test_boot_with_credentials_opens_a_sync_window(void)
{
    printf("test_boot_with_credentials_opens_a_sync_window\n");
    reset(true);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_SYNC, "never synced counts as overdue -> SYNC");
    check_eq((long)g_connect_saved_calls, 1, "connect_saved() called once");

    set_time_synced();
    nest_radio_coex_tick(10);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_IDLE, "SNTP success -> IDLE");
    check(!nest_radio_coex_sync_overdue(), "window closed, not overdue");
    check_eq((long)nest_radio_coex_last_sync_age_ms(), 0, "age resets on success");
    check_eq((long)g_disconnect_calls, 1, "association dropped after sync");

    /* 24 h later the next window opens on its own. */
    const uint32_t until = tick_until(NEST_COEX_SYNC, HOUR_MS, 30UL * HOUR_MS);
    check_eq((long)until, (long)(24UL * HOUR_MS), "next window after 24 h");
    check_eq((long)g_connect_saved_calls, 2, "second association started");
}

static void test_assoc_timeout_and_backoff_ladder(void)
{
    printf("test_assoc_timeout_and_backoff_ladder\n");
    reset(true);
    g_associates = false;   /* association never completes */
    g_connected = false;    /* ... and the boot attempt above did not set it */

    /* Just short of the 15 s budget: still trying. */
    nest_radio_coex_tick(14000);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_SYNC, "14 s: still in SYNC");
    nest_radio_coex_tick(2000);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_IDLE, "16 s: association timed out -> IDLE");
    check(!nest_radio_coex_sync_overdue(), "a failed window goes to backoff, not straight back to SYNC");

    /* 30 min, 60 min, 120 min, 240 min, then the 6 h ceiling twice. */
    static const uint32_t expected[6] = {
        30UL * MINUTE_MS, 60UL * MINUTE_MS, 120UL * MINUTE_MS,
        240UL * MINUTE_MS, 6UL * HOUR_MS, 6UL * HOUR_MS,
    };
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); ++i) {
        char what[64];
        snprintf(what, sizeof(what), "backoff %zu -> %lu min", i + 1,
                 (unsigned long)(expected[i] / MINUTE_MS));
        const uint32_t until = tick_until(NEST_COEX_SYNC, MINUTE_MS, 8UL * HOUR_MS);
        check_eq((long)until, (long)expected[i], what);
        /* Let this window time out again so the next backoff is computed. */
        nest_radio_coex_tick(16000);
        check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_IDLE, "window failed again");
    }
}

static void test_enter_audio_disconnects_and_exit_never_reconnects(void)
{
    printf("test_enter_audio_disconnects_and_exit_never_reconnects\n");
    reset(true);
    set_time_synced();
    nest_radio_coex_tick(10);   /* close the boot window -> IDLE */
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_IDLE, "IDLE before audio");
    const int connects_before = g_connect_saved_calls;
    const int disconnects_before = g_disconnect_calls;

    nest_radio_coex_set_audio(NEST_COEX_AUDIO_MUSIC, BUTTERFLY_GROUP_MODE_DUET);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_AUDIO, "MUSIC -> AUDIO");
    check_eq((long)g_disconnect_calls, (long)(disconnects_before + 1), "association dropped on entry");
    check(!g_connected, "not associated while in the audio scope");

    /* V-57: leaving the audio scope must not assert a reconnect. */
    nest_radio_coex_set_audio(NEST_COEX_AUDIO_OFF, BUTTERFLY_GROUP_MODE_DUET);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_IDLE, "audio off -> IDLE");
    check_eq((long)g_connect_saved_calls, (long)connects_before, "no reconnect on exit");
}

static void test_disconnect_failure_never_blocks_audio(void)
{
    printf("test_disconnect_failure_never_blocks_audio\n");
    reset(true);
    set_time_synced();
    nest_radio_coex_tick(10);
    g_disconnect_fail = true;

    /* V-60: three failing disconnects still reach AUDIO every time. */
    for (int i = 1; i <= NEST_DISCONNECT_TRIES; ++i) {
        nest_radio_coex_set_audio(NEST_COEX_AUDIO_MUSIC, BUTTERFLY_GROUP_MODE_SOLO);
        check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_AUDIO, "AUDIO despite disconnect failure");
        nest_radio_coex_set_audio(NEST_COEX_AUDIO_OFF, BUTTERFLY_GROUP_MODE_SOLO);
    }
    check_eq((long)g_disconnect_calls, (long)(NEST_DISCONNECT_TRIES + 1),
             "every entry attempted a disconnect (1 boot sync + 3 entries)");

    /* After the ceiling the module stops poking a driver that keeps failing. */
    const int after = g_disconnect_calls;
    nest_radio_coex_set_audio(NEST_COEX_AUDIO_RHYTHM, BUTTERFLY_GROUP_MODE_SOLO);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_AUDIO, "still enters RHYTHM");
    check_eq((long)g_disconnect_calls, (long)after, "no further disconnect attempts");
}

static void test_audio_suspends_the_sync_window(void)
{
    printf("test_audio_suspends_the_sync_window\n");
    reset(true);
    set_time_synced();
    nest_radio_coex_tick(10);
    nest_radio_coex_set_audio(NEST_COEX_AUDIO_RHYTHM, BUTTERFLY_GROUP_MODE_SWARM);

    /* 24 h inside the audio scope: the window is deferred, not run. */
    for (uint32_t t = 0; t < 25UL * HOUR_MS; t += HOUR_MS) {
        nest_radio_coex_tick(HOUR_MS);
    }
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_AUDIO, "never leaves AUDIO on its own");

    /* §4.3: the one exception - a deferred window is made up for on exit. */
    nest_radio_coex_set_audio(NEST_COEX_AUDIO_OFF, BUTTERFLY_GROUP_MODE_SWARM);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_SYNC, "deferred window runs on exit");
}

static void test_provisioning_outranks_audio(void)
{
    printf("test_provisioning_outranks_audio\n");
    reset(true);
    set_time_synced();
    nest_radio_coex_tick(10);

    check_eq((long)nest_radio_coex_enter_provisioning(), (long)ESP_OK, "enter provisioning");
    /* §4.2: dropping the channel mid-session would lose credentials the phone
     * has already collected (BLE is the only channel since 2026-10-16), so the
     * audio push is ignored. */
    nest_radio_coex_set_audio(NEST_COEX_AUDIO_MUSIC, BUTTERFLY_GROUP_MODE_SOLO);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_PROVISIONING, "set_audio ignored while provisioning");

    nest_radio_coex_exit_provisioning(true);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_SYNC, "successful provisioning gets a sync ride-along");

    /* T18 第 37 条: a session nobody finishes must not pin the radio. */
    nest_radio_coex_tick(10);
    (void)nest_radio_coex_enter_provisioning();
    nest_radio_coex_tick(179000);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_PROVISIONING, "179 s: still provisioning");
    nest_radio_coex_tick(2000);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_IDLE, "181 s: provisioning timed out -> IDLE");
}

/* --------------------------------------- single-owner provisioning window (T08-C)
 *
 * The defect this covers: there were two independent 180 s clocks. This module
 * declared the session over while main/nest_wifi_prov.c still had its own
 * clock running (or vice versa), and the prov side additionally reset its own
 * start time on every disconnect and every failed join, so the "180 s" window
 * could be renewed indefinitely from the outside. The observable consequence
 * was the one the user hit: a panel that still says "connecting" while the
 * advertisement has already been switched off by the other clock.
 *
 * What has to be true now: this module counts the time, publishes ONE edge,
 * and that edge fires once per session - never spontaneously, twice, or stale.
 */

static void provisioning_to_timeout(void)
{
    (void)nest_radio_coex_enter_provisioning();
    nest_radio_coex_tick(179000);
    nest_radio_coex_tick(2000);
}

static void test_provision_timeout_edge_fires_once(void)
{
    printf("test_provision_timeout_edge_fires_once\n");
    reset(true);
    set_time_synced();
    nest_radio_coex_tick(10);

    (void)nest_radio_coex_enter_provisioning();
    nest_radio_coex_tick(179000);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_PROVISIONING, "179 s: window still open");
    check(!nest_radio_coex_take_provision_timeout(), "179 s: no edge yet");

    nest_radio_coex_tick(2000);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_IDLE, "181 s: session left the radio");
    check(nest_radio_coex_take_provision_timeout(), "181 s: the edge is published exactly once");
    check(!nest_radio_coex_take_provision_timeout(), "and consuming it clears it");

    /* A stale edge would close the next session instantly. */
    provisioning_to_timeout();
    check(nest_radio_coex_take_provision_timeout(), "a second session publishes a second edge");
    check(!nest_radio_coex_take_provision_timeout(), "still exactly once");
}

static void test_provision_timeout_edge_is_cleared_by_a_new_session(void)
{
    printf("test_provision_timeout_edge_is_cleared_by_a_new_session\n");
    reset(true);
    set_time_synced();
    nest_radio_coex_tick(10);

    /* "再试一次": a new session must start from a full window, not inherit the
     * previous one's elapsed time. This is the regression the repeated-enter
     * reset in enter_provisioning() protects. */
    provisioning_to_timeout();
    check(nest_radio_coex_take_provision_timeout(), "first session timed out");

    (void)nest_radio_coex_enter_provisioning();
    nest_radio_coex_tick(179000);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_PROVISIONING, "retry gets a full window");
    check(!nest_radio_coex_take_provision_timeout(), "no leftover edge from the previous session");
}

static void test_provision_timeout_edge_does_not_fire_on_a_clean_exit(void)
{
    printf("test_provision_timeout_edge_does_not_fire_on_a_clean_exit\n");
    reset(true);
    set_time_synced();
    nest_radio_coex_tick(10);

    /* Success and user-cancel are both exits, but neither is a timeout: only
     * the clock may publish the edge, otherwise every exit would look expired
     * to whatever owns the panel. */
    (void)nest_radio_coex_enter_provisioning();
    nest_radio_coex_tick(10000);
    nest_radio_coex_exit_provisioning(false);
    check(!nest_radio_coex_take_provision_timeout(), "a cancelled session publishes no edge");

    (void)nest_radio_coex_enter_provisioning();
    nest_radio_coex_tick(10000);
    nest_radio_coex_exit_provisioning(true);
    check(!nest_radio_coex_take_provision_timeout(), "a successful session publishes no edge");
}

static void test_provision_remaining_ms_counts_down(void)
{
    printf("test_provision_remaining_ms_counts_down\n");
    reset(true);
    set_time_synced();
    nest_radio_coex_tick(10);

    check_eq((long)nest_radio_coex_provision_remaining_ms(), 0, "no session -> nothing left");

    (void)nest_radio_coex_enter_provisioning();
    check_eq((long)nest_radio_coex_provision_remaining_ms(), 180000, "a fresh window is 180 s");
    nest_radio_coex_tick(1000);
    check_eq((long)nest_radio_coex_provision_remaining_ms(), 179000, "and it counts down");

    /* No soft cock: nothing here extends the window. A second tick of the same
     * size takes another second off, it does not reset anything - this is what
     * used to happen on every failed join and every client disconnect. */
    nest_radio_coex_tick(1000);
    check_eq((long)nest_radio_coex_provision_remaining_ms(), 178000, "nothing renews the window");

    provisioning_to_timeout();
    check_eq((long)nest_radio_coex_provision_remaining_ms(), 0, "expired and left -> nothing left");
}

static void test_icon_tap_is_decided_in_one_place(void)
{
    printf("test_icon_tap_is_decided_in_one_place\n");
    /* 1. no credentials -> provisioning, whatever else is going on. */
    reset(false);
    check_eq((long)nest_radio_coex_on_icon_tap(), (long)NEST_COEX_TAP_START_PROVISIONING,
             "no credentials -> START_PROVISIONING");

    /* 2. credentials, not in the audio scope -> one sync window. */
    reset(true);
    set_time_synced();
    nest_radio_coex_tick(10);
    check_eq((long)nest_radio_coex_on_icon_tap(), (long)NEST_COEX_TAP_TRY_RECONNECT,
             "credentials + idle -> TRY_RECONNECT");
    check_eq((long)nest_radio_coex_request_sync_window(), (long)ESP_OK, "request_sync_window accepted");
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_SYNC, "tap opened a window");

    /* 3. associated -> nothing to do. */
    set_time_synced();
    nest_radio_coex_tick(10);
    g_connected = true;
    check_eq((long)nest_radio_coex_on_icon_tap(), (long)NEST_COEX_TAP_SHOW_STATUS, "connected -> SHOW_STATUS");
    g_connected = false;

    /* 4. credentials + audio scope: H7-M6 has not passed, so no window. */
    nest_radio_coex_set_audio(NEST_COEX_AUDIO_MUSIC, BUTTERFLY_GROUP_MODE_SOLO);
#if NEST_COEX_AUDIO_TAP_PROV_ALLOWED
    check_eq((long)nest_radio_coex_on_icon_tap(), (long)NEST_COEX_TAP_TRY_RECONNECT, "audio + gate open");
#else
    check_eq((long)nest_radio_coex_on_icon_tap(), (long)NEST_COEX_TAP_SHOW_STATUS,
             "audio + gate closed -> SHOW_STATUS");
    check_eq((long)nest_radio_coex_request_sync_window(), (long)ESP_ERR_INVALID_STATE,
             "audio scope defers instead of stealing the radio");
#endif
}

/* ------------------------------------------------- W3 restore semantics (T23 §1)
 *
 * The defect this covers: "切个屏就又得联网". Two opposite failure shapes were
 * both live at once. Restoring nothing made a page change cost a full
 * reconnect; restoring everything (the pre-W3 code) turned every 24 h NTP
 * window into a permanent association, which is the always-on service §12.5 A7
 * rules out.
 *
 * What has to be true now: the test is WHERE THE ASSOCIATION CAME FROM. One the
 * user provisioned is borrowed and given back - by a sync window and by the
 * audio scope alike. One a routine window dialled is dropped when the window
 * closes and is never restored.
 */

/* Boot window + a user-tap window: both routine, so neither may survive audio. */
static void test_routine_link_is_not_restored_after_audio(void)
{
    printf("test_routine_link_is_not_restored_after_audio\n");
    reset(true);
    set_time_synced();
    nest_radio_coex_tick(10);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_IDLE, "boot window closed -> IDLE");
    check(!g_connected, "the boot window dropped its own association");

    /* A tap opens a window (TRY_RECONNECT): that is still the machine dialling,
     * not the user naming a network, so it does not become restorable. */
    check_eq((long)nest_radio_coex_request_sync_window(), (long)ESP_OK, "tap opened a window");
    set_time_synced();
    nest_radio_coex_tick(10);
    check(!g_connected, "the routine window dropped its own association too");

    const int connects = g_connect_saved_calls;
    nest_radio_coex_set_audio(NEST_COEX_AUDIO_MUSIC, BUTTERFLY_GROUP_MODE_DUET);
    nest_radio_coex_set_audio(NEST_COEX_AUDIO_OFF, BUTTERFLY_GROUP_MODE_DUET);
    check_eq((long)g_connect_saved_calls, (long)connects, "no restore: nothing the user made was lost");
}

/* A provisioning session: the association is the user's from here on. */
static void test_provisioned_link_survives_windows_and_audio(void)
{
    printf("test_provisioned_link_survives_windows_and_audio\n");
    reset(true);
    set_time_synced();
    nest_radio_coex_tick(10);

    (void)nest_radio_coex_enter_provisioning();
    nest_radio_coex_tick(10);
    nest_radio_coex_exit_provisioning(true);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_SYNC, "provisioning gets a sync ride-along");

    set_time_synced();
    nest_radio_coex_tick(10);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_IDLE, "ride-along closed");
    check(g_connected, "W3: the provisioned association is NOT dropped when the clock is read");

    /* 24 h later the routine window borrows it - and gives it back. This is the
     * case the pre-W3 code got backwards in the other direction: it had no way
     * to tell this window from the one it just dialled itself. */
    const uint32_t until = tick_until(NEST_COEX_SYNC, HOUR_MS, 30UL * HOUR_MS);
    check_eq((long)until, (long)(24UL * HOUR_MS), "the 24 h window still opens");
    set_time_synced();
    nest_radio_coex_tick(10);
    check(g_connected, "the routine window borrowed the link and handed it back");

    /* ... and the audio scope hands it back too, twice - the second page change
     * is the one a "clear the flag on entry" implementation would break. */
    for (int i = 1; i <= 2; ++i) {
        const int connects = g_connect_saved_calls;
        nest_radio_coex_set_audio(NEST_COEX_AUDIO_MUSIC, BUTTERFLY_GROUP_MODE_DUET);
        check(!g_connected, "audio scope took the association away");
        nest_radio_coex_set_audio(NEST_COEX_AUDIO_OFF, BUTTERFLY_GROUP_MODE_DUET);
        char what[64];
        snprintf(what, sizeof(what), "exit %d restored it", i);
        check_eq((long)g_connect_saved_calls, (long)(connects + 1), what);
        check(g_connected, "network is up again after leaving MUSIC");
    }
}

/* P4: the mini program's second run never opens a session. */
static void test_credentials_written_outside_a_session_mark_the_link(void)
{
    printf("test_credentials_written_outside_a_session_mark_the_link\n");
    reset(true);
    set_time_synced();
    nest_radio_coex_tick(10);
    check(!g_connected, "boot window dropped its association");

    /* GATT write -> nest_wifi_connect(): no PROVISIONING state, so
     * exit_provisioning(true) - the normal marker - is never reached. */
    check(nest_radio_coex_state() != NEST_COEX_PROVISIONING, "no session is open");
    nest_radio_coex_note_credentials_written();
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_SYNC, "the write opened a sync window");

    set_time_synced();
    nest_radio_coex_tick(10);
    check(g_connected, "the association the phone produced is kept");

    const int connects = g_connect_saved_calls;
    nest_radio_coex_set_audio(NEST_COEX_AUDIO_RHYTHM, BUTTERFLY_GROUP_MODE_SWARM);
    check(!g_connected, "audio scope took it away");
    nest_radio_coex_set_audio(NEST_COEX_AUDIO_OFF, BUTTERFLY_GROUP_MODE_SWARM);
    check_eq((long)g_connect_saved_calls, (long)(connects + 1), "and it came back on exit");
}

/* Lifetime: the flag dies with the credential, not with the association. */
static void test_link_cleared_by_forget_and_by_the_unlock_streak(void)
{
    printf("test_link_cleared_by_forget_and_by_the_unlock_streak\n");
    reset(true);
    nest_radio_coex_note_credentials_written();
    set_time_synced();
    nest_radio_coex_tick(10);
    check(g_connected, "provisioned link is up");

    /* Forget: nothing left to restore to, and no association to call the user's. */
    g_has_credentials = false;
    g_connected = false;
    (void)tick_until(NEST_COEX_DISABLED, HOUR_MS, 30UL * HOUR_MS);
    check_eq((long)nest_radio_coex_state(), (long)NEST_COEX_DISABLED, "forget -> DISABLED");

    g_has_credentials = true;
    check_eq((long)nest_radio_coex_request_sync_window(), (long)ESP_OK, "a window opens again");
    set_time_synced();
    nest_radio_coex_tick(10);
    check(!g_connected, "and it drops its own association again - the link was cleared");

    /* Same verdict from the other direction: three failed joins declare the
     * credential unusable, so there is nothing left for a restore to promise. */
    reset(true);
    nest_radio_coex_note_credentials_written();
    set_time_synced();
    nest_radio_coex_tick(10);
    check(g_connected, "provisioned link is up again");

    g_associates = false;
    set_wifi_state(NEST_WIFI_STATE_IDLE);
    for (int i = 0; i < NEST_UNLOCK_STREAK; ++i) {
        run_join(false);
    }
    check(!nest_radio_coex_credentials_locked(), "the credential is declared unusable");

    g_associates = true;
    const int disconnects = g_disconnect_calls;
    (void)nest_radio_coex_request_sync_window();
    set_time_synced();
    nest_radio_coex_tick(10);
    check_eq((long)g_disconnect_calls, (long)(disconnects + 1), "a routine window drops it: link cleared");
}

/* ------------------------------------------------- credential unlock (T08-A A1)
 *
 * The defect this covers: nest_wifi_connect() writes NVS before it dials, so
 * "credentials exist" became true the first time anyone typed anything - wrong
 * password included - which closed the provisioning entry for good. */

static void test_assoc_fail_streak_unlocks_provisioning(void)
{
    printf("test_assoc_fail_streak_unlocks_provisioning\n");
    reset(true);
    g_associates = false;
    set_wifi_state(NEST_WIFI_STATE_IDLE);

    check(nest_radio_coex_credentials_locked(), "no failure yet -> credentials authoritative");
    check_eq((long)nest_radio_coex_on_icon_tap(), (long)NEST_COEX_TAP_TRY_RECONNECT,
             "credentials + no failure -> TRY_RECONNECT");

    for (int i = 1; i < NEST_UNLOCK_STREAK; ++i) {
        run_join(false);
        char what[64];
        snprintf(what, sizeof(what), "failure %d/%d is still short of the unlock", i, NEST_UNLOCK_STREAK);
        check(nest_radio_coex_credentials_locked(), what);
        check_eq((long)nest_radio_coex_on_icon_tap(), (long)NEST_COEX_TAP_TRY_RECONNECT, what);
    }

    run_join(false);
    check(!nest_radio_coex_credentials_locked(), "third failure unlocks the credentials");
    check_eq((long)nest_radio_coex_on_icon_tap(), (long)NEST_COEX_TAP_START_PROVISIONING,
             "streak reached -> START_PROVISIONING");
    /* One failure too many must not wrap around into "locked" again. */
    run_join(false);
    check(!nest_radio_coex_credentials_locked(), "still unlocked after a fourth failure");

    run_join(true);
    check(nest_radio_coex_credentials_locked(), "a successful join re-locks the credentials");
    check_eq((long)nest_radio_coex_on_icon_tap(), (long)NEST_COEX_TAP_SHOW_STATUS, "associated -> SHOW_STATUS");
}

static void test_unlock_streak_survives_a_reboot(void)
{
    printf("test_unlock_streak_survives_a_reboot\n");
    reset(true);
    g_associates = false;
    set_wifi_state(NEST_WIFI_STATE_IDLE);

    for (int i = 0; i < NEST_UNLOCK_STREAK; ++i) {
        run_join(false);
    }
    check(g_nvs_present, "the streak was written through to NVS");
    check_eq((long)g_nvs_value, (long)NEST_UNLOCK_STREAK, "persisted value is the streak itself");

    /* Re-init without wiping the flash - the same thing a power cycle does.
     * three failures per boot would need three boots, which is no better than
     * having no escape at all. */
    g_has_credentials = true;
    set_wifi_state(NEST_WIFI_STATE_IDLE);
    (void)nest_radio_coex_init();
    check(!nest_radio_coex_credentials_locked(), "still unlocked after a reboot");
    check_eq((long)nest_radio_coex_on_icon_tap(), (long)NEST_COEX_TAP_START_PROVISIONING,
             "reboot with three failed joins -> START_PROVISIONING");

    run_join(true);
    check_eq((long)g_nvs_value, 0, "a successful join zeroes the persisted counter");

    g_associates = true;
    set_wifi_state(NEST_WIFI_STATE_CONNECTED);
    (void)nest_radio_coex_init();
    check(nest_radio_coex_credentials_locked(), "and the zero survives the next reboot");
    check_eq((long)nest_radio_coex_on_icon_tap(), (long)NEST_COEX_TAP_SHOW_STATUS, "associated -> SHOW_STATUS");
}

static void test_credentials_locked_cases(void)
{
    printf("test_credentials_locked_cases\n");
    reset(false);
    check(!nest_radio_coex_credentials_locked(), "no credentials -> nothing is locked");

    /* NVS unavailable is a degraded, not a broken, mode: count in RAM and keep
     * the unlock working rather than re-locking the user out of the setup flow. */
    reset(true);
    g_associates = false;
    g_nvs_open_fail = true;
    set_wifi_state(NEST_WIFI_STATE_IDLE);
    for (int i = 0; i < NEST_UNLOCK_STREAK; ++i) {
        run_join(false);
    }
    check(!nest_radio_coex_credentials_locked(), "unlock still counts when NVS is unavailable");
    check_eq((long)nest_radio_coex_on_icon_tap(), (long)NEST_COEX_TAP_START_PROVISIONING,
             "a dead NVS must not re-lock the credentials");
    g_nvs_open_fail = false;
}

/* ----------------------------------------------------------------- SOLO/ESP-NOW
 *
 * The fix for "Wi-Fi is stopped on entering audio but never started again": the
 * stop() lives in L0 (nest_wifi_suspend) and is owed a matched start()
 * (nest_wifi_resume) on every path out of the audio scope. These tests watch the
 * driver stop/start counters the esp_wifi.h stub exposes:
 *   - SOLO  : stop exactly once, start once on exit
 *   - DUET  : never stop, never start (radio must stay up for ESP-NOW)
 *   - SWARM : never stop, never start
 *   - SOLO->DUET mid-scope : the driver comes back the moment the group grows
 *     past SOLO, without waiting for the page to close (ESP-NOW would be silent
 *     otherwise). */

static void test_solo_stops_wifi_and_exit_restarts_it(void)
{
    printf("test_solo_stops_wifi_and_exit_restarts_it\n");
    reset(true);
    set_time_synced();
    nest_radio_coex_tick(10);   /* close the boot window -> IDLE */
    check_eq((long)g_wifi_stop_calls, 0, "no stop before audio");
    check_eq((long)g_wifi_start_calls, 0, "no start before audio");

    nest_radio_coex_set_audio(NEST_COEX_AUDIO_RHYTHM, BUTTERFLY_GROUP_MODE_SOLO);
    check_eq((long)g_wifi_stop_calls, 1, "SOLO audio stops Wi-Fi once");
    check_eq((long)g_wifi_start_calls, 0, "SOLO audio does not start it again yet");

    nest_radio_coex_set_audio(NEST_COEX_AUDIO_OFF, BUTTERFLY_GROUP_MODE_SOLO);
    check_eq((long)g_wifi_start_calls, 1, "leaving SOLO audio restarts Wi-Fi");
    check_eq((long)g_wifi_stop_calls, 1, "still exactly one stop");
}

static void test_duet_and_swarm_never_stop_wifi(void)
{
    printf("test_duet_and_swarm_never_stop_wifi\n");
    reset(true);
    set_time_synced();
    nest_radio_coex_tick(10);

    nest_radio_coex_set_audio(NEST_COEX_AUDIO_RHYTHM, BUTTERFLY_GROUP_MODE_DUET);
    check_eq((long)g_wifi_stop_calls, 0, "DUET audio never stops Wi-Fi");
    nest_radio_coex_set_audio(NEST_COEX_AUDIO_OFF, BUTTERFLY_GROUP_MODE_DUET);
    check_eq((long)g_wifi_start_calls, 0, "DUET exit does not start Wi-Fi");

    nest_radio_coex_set_audio(NEST_COEX_AUDIO_MUSIC, BUTTERFLY_GROUP_MODE_SWARM);
    check_eq((long)g_wifi_stop_calls, 0, "SWARM audio never stops Wi-Fi");
    nest_radio_coex_set_audio(NEST_COEX_AUDIO_OFF, BUTTERFLY_GROUP_MODE_SWARM);
    check_eq((long)g_wifi_start_calls, 0, "SWARM exit does not start Wi-Fi");
}

static void test_solo_to_duet_mid_scope_restarts_wifi(void)
{
    printf("test_solo_to_duet_mid_scope_restarts_wifi\n");
    reset(true);
    set_time_synced();
    nest_radio_coex_tick(10);

    nest_radio_coex_set_audio(NEST_COEX_AUDIO_RHYTHM, BUTTERFLY_GROUP_MODE_SOLO);
    check_eq((long)g_wifi_stop_calls, 1, "SOLO stopped Wi-Fi");
    /* A second butterfly joins while we are still in the audio scope. */
    nest_radio_coex_set_audio(NEST_COEX_AUDIO_RHYTHM, BUTTERFLY_GROUP_MODE_DUET);
    check_eq((long)g_wifi_start_calls, 1, "SOLO->DUET restarts Wi-Fi so ESP-NOW is alive");
    check_eq((long)g_wifi_stop_calls, 1, "still only one stop");

    nest_radio_coex_set_audio(NEST_COEX_AUDIO_OFF, BUTTERFLY_GROUP_MODE_DUET);
    check_eq((long)g_wifi_start_calls, 1, "exit does not start it a second time");
}

static void test_state_names_cover_every_value(void)
{
    printf("test_state_names_cover_every_value\n");
    check_eq((long)(nest_radio_coex_state_name(NEST_COEX_IDLE)[0]), (long)'I', "IDLE");
    check_eq((long)(nest_radio_coex_state_name(NEST_COEX_SYNC)[0]), (long)'S', "SYNC");
    check_eq((long)(nest_radio_coex_state_name(NEST_COEX_PROVISIONING)[0]), (long)'P', "PROVISIONING");
    check_eq((long)(nest_radio_coex_state_name(NEST_COEX_AUDIO)[0]), (long)'A', "AUDIO");
    check_eq((long)(nest_radio_coex_state_name(NEST_COEX_DISABLED)[0]), (long)'D', "DISABLED");
    check_eq((long)(nest_radio_coex_state_name((nest_coex_state_t)99)[0]), (long)'U', "out of range -> UNKNOWN");
}

int main(void)
{
    test_boot_without_credentials_is_disabled();
    test_boot_with_credentials_opens_a_sync_window();
    test_assoc_timeout_and_backoff_ladder();
    test_enter_audio_disconnects_and_exit_never_reconnects();
    test_disconnect_failure_never_blocks_audio();
    test_audio_suspends_the_sync_window();
    test_provisioning_outranks_audio();
    test_provision_timeout_edge_fires_once();
    test_provision_timeout_edge_is_cleared_by_a_new_session();
    test_provision_timeout_edge_does_not_fire_on_a_clean_exit();
    test_provision_remaining_ms_counts_down();
    test_icon_tap_is_decided_in_one_place();
    test_routine_link_is_not_restored_after_audio();
    test_provisioned_link_survives_windows_and_audio();
    test_credentials_written_outside_a_session_mark_the_link();
    test_link_cleared_by_forget_and_by_the_unlock_streak();
    test_assoc_fail_streak_unlocks_provisioning();
    test_unlock_streak_survives_a_reboot();
    test_credentials_locked_cases();
    test_solo_stops_wifi_and_exit_restarts_it();
    test_duet_and_swarm_never_stop_wifi();
    test_solo_to_duet_mid_scope_restarts_wifi();
    test_state_names_cover_every_value();

    printf("%d checks / %d fail\n", s_checks, s_failures);
    return s_failures == 0 ? 0 : 1;
}
