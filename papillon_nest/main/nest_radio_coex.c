/* Radio coexistence policy - the executable form of
 * docs/PLAN/T03A_radio_coex_policy_2026-10-05.md §3.
 *
 * No task of its own: the state machine is ticked by the main loop, exactly
 * like main/nest_saver.c, which is the precedent this module copies. One tick
 * per main-loop iteration (5 ms nominal) is far below the coarsest timing here
 * (1 s-scale timeouts), so a task would buy nothing and cost a stack
 * high-water-mark re-qualification (AGENTS.md §6.1).
 *
 * All state below is private static: the header exposes queries only.
 */

#include "nest_radio_coex.h"

#include "esp_log.h"
#include "nest_time.h"
#include "nest_wifi.h"
#include "nvs.h"

/* ------------------------------------------------------------------ timing */

#define NEST_COEX_SYNC_PERIOD_MS        (24UL * 60 * 60 * 1000) /* 24 h  */
#define NEST_COEX_SYNC_RETRY_MS         (30UL * 60 * 1000)      /* 30 min*/
#define NEST_COEX_SYNC_BACKOFF_MAX_MS   (6UL * 60 * 60 * 1000)  /* 6 h   */
#define NEST_COEX_ASSOC_TIMEOUT_MS      (15UL * 1000)           /* 15 s  */
/* 30 s, not 10: the window starts the moment the association reports up, which
 * on a cold boot is also the moment DNS has no cache yet. Measured on the
 * 2026-10-11 board: got IP at t+5943 ms and the old 10 s window expired at
 * t+17120 ms with "SNTP timed out", then backed off 30 min - so a cold boot
 * could go most of an hour showing --:-- . pool.ntp.org needs a DNS round trip
 * before the first NTP exchange, and 10 s does not reliably cover both. */
#define NEST_COEX_SNTP_TIMEOUT_MS       (30UL * 1000)           /* 30 s  */
#define NEST_COEX_SYNC_FAIL_STREAK_MAX  3
#define NEST_COEX_DISCONNECT_FAIL_MAX   3

/* Number of *consecutive* failed joins after which stored credentials stop
 * counting as authoritative and a Wi-Fi icon tap reopens provisioning. Three:
 * low enough that correcting a mistyped password never needs a reboot, high
 * enough that one flaky association - an AP that was rebooting, a scan window
 * that stole the radio - does not drop the user into the setup flow. */
#define NEST_COEX_ASSOC_FAIL_UNLOCK 3

/* Persistence for that counter, in a namespace of its own. Deliberately NOT
 * nest_wifi's credential namespace:
 * - NEST_WIFI_NVS_NAMESPACE is a file-local macro in nest_wifi.c; publishing it
 *   would widen the L0 header and hand every module write access to the
 *   credentials;
 * - nest_wifi_forget() erases only ssid/pass, so the two keys keep different
 *   lifetimes instead of being invalidated behind each other's back. */
#define NEST_COEX_NVS_NAMESPACE  "nestcoex"
#define NEST_COEX_NVS_KEY_ASSOC_FAIL "assoc_fail"

/* T18 第 37 条 / T08-C: a provisioning session that nobody finishes must not
 * keep the radio claimed forever - whichever channel is open would stay up and
 * no other policy (audio precedence, sync windows) would run again. Not in the
 * T03A constant block because that block lists the sync-window figures only;
 * same place, same rules.
 *
 * This is the ONLY provisioning clock in the firmware. The former second clock
 * in main/nest_wifi_prov.c (NEST_PROV_ADV_TIMEOUT_MS) and, worse, its habit of
 * resetting its own start time on every client disconnect and every failed
 * join, let the window be renewed indefinitely: it read like 180 s and behaved
 * like "as long as somebody keeps poking it". Both are gone - see
 * take_provision_timeout() and main/nest_wifi_prov.c's window notes. */
#define NEST_COEX_PROVISION_TIMEOUT_MS  (180UL * 1000)          /* 180 s */

/* ---- two gates, both deliberately 0 in v1 ----
 *
 * NEST_COEX_WIFI_STOP_ALLOWED
 *   ==== stop/start MUST STAY PAIRED. ====
 *   Any change that removes or short-circuits a nest_wifi_resume() brings back
 *   "once you have visited an audio page, provisioning and time sync are dead
 *   until the next reboot". That is not a theoretical regression: the driver
 *   stays down, provisioning reports success but never associates, the 24 h NTP
 *   window never fires again, and ESP-NOW stays silent. Every path that leaves
 *   the audio scope (leave_to_idle / enter_sync / request_sync_window) owes a
 *   resume; a stop without one is a bug, not a saving.
 *
 *   esp_wifi_stop() is the only call that actually gives the ~56 KB back
 *   (esp_wifi_disconnect() returns 0 bytes - the buffers are allocated in
 *   esp_wifi_init/start, T03A §6.2), but it also kills ESP-NOW, which depends
 *   on the Wi-Fi radio being started (main/nest_espnow.c:86).
 *
 *   Unlocked for SOLO. The SOLO scope never opens ESP-NOW - it is unicast BLE
 *   only (wing firmware, no multicast) - so stop() has no radio victim there,
 *   and the ~56 KB it returns is exactly what the RHYTHM microphone task needs
 *   to be created (nest_mic.c:2560-byte stack + DMA buffers). Without it the
 *   mic capture task fails with ESP_ERR_NO_MEM while Wi-Fi is associated. The
 *   enter_audio() path already gates the stop() on group_mode == SOLO, so
 *   DUET/SWARM are unaffected and the H7-M2 measurement for those scopes
 *   remains pending behind this same macro.
 *
 * NEST_COEX_AUDIO_TAP_PROV_ALLOWED
 *   Unlock only after H7-M6 (T03A §6.4: AUDIO + PROVISIONING at the same time
 *   for 5 minutes without a reset or audio stutter). Until then a tap on the
 *   Wi-Fi icon while in MUSIC/RHYTHM only shows status - it must not open a
 *   sync window and must not start provisioning, because the vendor explicitly
 *   warns about audio + Wi-Fi at once (T03A §4.2 / 裁定 O4).
 */
/* Kept at 1 by product ruling - do NOT flip it back to 0 to "fix" a Wi-Fi
 * problem. The stop is legal; what was missing was its counterpart. See the
 * pairing note above. */
#define NEST_COEX_WIFI_STOP_ALLOWED     1
#define NEST_COEX_AUDIO_TAP_PROV_ALLOWED 0

static const char *TAG = "nest_radio_coex";

typedef enum {
    NEST_COEX_PHASE_ASSOC = 0,  /* waiting for the AP association            */
    NEST_COEX_PHASE_SNTP,       /* associated, waiting for the SNTP answer   */
} nest_coex_sync_phase_t;

static nest_coex_state_t s_state = NEST_COEX_DISABLED;
static nest_coex_audio_mode_t s_audio_mode = NEST_COEX_AUDIO_OFF;
static butterfly_group_mode_t s_group_mode = BUTTERFLY_GROUP_MODE_SOLO;
static nest_coex_sync_phase_t s_phase = NEST_COEX_PHASE_ASSOC;

static uint32_t s_now_ms;             /* monotonic, accumulated from dt_ms   */
static uint32_t s_last_sync_ms;
static bool s_synced_once;
static uint32_t s_sync_due_in_ms;     /* 0 == the window is open / overdue   */
static uint32_t s_phase_elapsed_ms;
static uint32_t s_provision_elapsed_ms;
/* Latched when s_provision_elapsed_ms runs out. It survives the state change
 * exit_provisioning() performs on the same tick, so the single consumer still
 * sees the edge afterwards - clearing it inside exit_provisioning() would drop
 * the teardown on the floor whenever the timeout branch was the caller. */
static bool s_provision_timeout_pending;

static uint8_t s_sync_fail_streak;
static uint8_t s_disconnect_failures;
static bool s_skip_disconnect;
static bool s_sync_deferred;          /* a window expired while in AUDIO     */
static bool s_ready;

/* Where the association currently up (or the one being dialled) CAME FROM.
 *
 * W3 (T23 §1): an association is kept across a sync window and restored after
 * the audio scope only when it is the one the user produced by provisioning.
 * A routine 24 h window dials, takes the time and lets go - restoring that one
 * would turn "Wi-Fi exists for NTP" (§12.5 A7) into an always-on service.
 *
 * Lifetime, and it is the whole point - the flag describes THIS association,
 * not a permanent preference:
 *   set    - provisioning wrote credentials that were accepted (exit(true), or
 *            note_credentials_written() for a channel that writes straight to
 *            NVS without opening a session);
 *   cleared - reboot, forget, or the credential being declared unusable
 *            (NEST_COEX_ASSOC_FAIL_UNLOCK failed joins in a row).
 *
 * Deliberately NOT cleared when the audio scope suspends the association: what
 * it hands back on exit is the same association, so the second and third page
 * change behave like the first. Clearing it there - the tempting one-liner -
 * makes "it worked once" the actual behaviour.
 */
static bool s_link_from_provisioning;

/* Whether we were associated when the audio scope took the radio away, so that
 * leaving that scope can restore what it found instead of guessing. */
static bool s_attached_before_audio;

/* Sync generation as it stood when the current window opened. Compared against
 * nest_time_sync_generation() to decide whether THIS window set the clock.
 *
 * "Has the clock ever been set" is not the question: after the first success it
 * is true forever, so every later window closed as "sync ok" on the tick it
 * opened - even when the association had just failed and no NTP packet was ever
 * exchanged. Measured 2026-10-12 (auth -> init at t+94369 ms, still
 * "sync ok, next window in 24 h" at t+94385 ms). */
static uint32_t s_sync_gen_baseline;

/* Consecutive failed joins (persisted) and the Wi-Fi state edge it is counted
 * from. See track_association_edges(). */
static uint8_t s_assoc_fail_streak;
static nest_wifi_state_t s_last_wifi_state = NEST_WIFI_STATE_DISABLED;

/* ------------------------------------------------------------ assoc failures */

/* nest_wifi_connect() writes NVS *before* it dials, so "credentials exist" is
 * true from the moment anyone - phone or keyboard - first typed anything, right
 * or wrong. Counting consecutive failures is therefore the only signal that the
 * stored credential is unusable rather than merely unused.
 *
 * Without a persisted count, three failed joins means three reboots before the
 * provisioning entry reopens, which is indistinguishable from having no escape
 * at all: a mistyped password could brick the terminal (P1 §4 P0). */
static uint8_t load_assoc_fail_streak(void)
{
    nvs_handle_t handle;
    if (nvs_open(NEST_COEX_NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        /* Debug level on purpose: on a fresh device the namespace does not
         * exist yet, which is the normal case and not worth a line of output. */
        ESP_LOGD(TAG, "nvs: no unlock counter yet, starting at 0");
        return 0;
    }

    uint8_t value = 0;
    if (nvs_get_u8(handle, NEST_COEX_NVS_KEY_ASSOC_FAIL, &value) != ESP_OK) {
        value = 0;
    }
    nvs_close(handle);
    return value;
}

static void store_assoc_fail_streak(uint8_t value)
{
    nvs_handle_t handle;
    if (nvs_open(NEST_COEX_NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        ESP_LOGW(TAG, "nvs open failed; unlock counter is volatile this boot");
        return;
    }

    /* A failed write downgrades the counter to per-boot memory, which is exactly
     * the state this fix is here to avoid - but it must never abort the counting
     * itself, so it is reported and moved on from. */
    esp_err_t ret = nvs_set_u8(handle, NEST_COEX_NVS_KEY_ASSOC_FAIL, value);
    if (ret == ESP_OK) {
        ret = nvs_commit(handle);
    }
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "nvs commit failed (%d); unlock counter is volatile this boot", ret);
    }
    nvs_close(handle);
}

/* Edge-triggered: one counted failure per join attempt, not one per tick spent
 * in FAILED (nest_wifi parks there until something dials again). */
static void track_association_edges(void)
{
    const nest_wifi_state_t state = nest_wifi_get_state();
    if (state == s_last_wifi_state) {
        return;
    }
    s_last_wifi_state = state;

    if (state == NEST_WIFI_STATE_FAILED) {
        if (s_assoc_fail_streak < UINT8_MAX) {
            s_assoc_fail_streak++;
        }
        store_assoc_fail_streak(s_assoc_fail_streak);
        ESP_LOGW(TAG, "association failed (unlock streak %u/%u)", (unsigned)s_assoc_fail_streak,
                 (unsigned)NEST_COEX_ASSOC_FAIL_UNLOCK);
        /* The streak reaching the unlock threshold is the verdict that the
         * stored credential cannot produce an association at all. Whatever the
         * provisioned link was, it is gone - keeping the flag would let the
         * exit path promise a restore that cannot succeed. */
        if (s_assoc_fail_streak >= NEST_COEX_ASSOC_FAIL_UNLOCK) {
            s_link_from_provisioning = false;
        }
    } else if (state == NEST_WIFI_STATE_CONNECTED && s_assoc_fail_streak != 0U) {
        s_assoc_fail_streak = 0;
        store_assoc_fail_streak(0);
        ESP_LOGI(TAG, "association ok, unlock streak cleared");
    }
}

/* ------------------------------------------------------------------ helpers */

static void dec_countdown(uint32_t *value, uint32_t dt_ms)
{
    *value = (*value > dt_ms) ? (*value - dt_ms) : 0U;
}

/* First retry after 30 min, doubling each further failure, capped at 6 h
 * (T03A §5.3). streak is 1-based here. */
static uint32_t backoff_for_streak(uint8_t streak)
{
    uint32_t backoff = NEST_COEX_SYNC_RETRY_MS;
    for (uint8_t i = 1; i < streak; ++i) {
        if (backoff >= NEST_COEX_SYNC_BACKOFF_MAX_MS / 2U) {
            return NEST_COEX_SYNC_BACKOFF_MAX_MS;
        }
        backoff *= 2U;
    }
    return backoff > NEST_COEX_SYNC_BACKOFF_MAX_MS ? NEST_COEX_SYNC_BACKOFF_MAX_MS : backoff;
}

static void close_sync_window(bool success)
{
    /* Success or not, the window is over: normally drop the association so the
     * radio is quiet again. A failure here is not a sync failure - it only means
     * the driver was already idle.
     *
     * The exception is the association the user produced by provisioning: the
     * window only borrowed it to read the clock, so it goes back rather than
     * being torn down (W3). Keeping it costs nothing extra - the ~56 KB is
     * already spent by esp_wifi_init/start and disconnect() returns 0 bytes -
     * while dropping it is what made the icon grey again after every window. */
    if (!s_link_from_provisioning) {
        (void)nest_wifi_disconnect();
    }

    if (success) {
        s_last_sync_ms = s_now_ms;
        s_synced_once = true;
        s_sync_fail_streak = 0;
        s_sync_due_in_ms = NEST_COEX_SYNC_PERIOD_MS;
        ESP_LOGI(TAG, "sync ok, next window in %u h", (unsigned)(NEST_COEX_SYNC_PERIOD_MS / 3600000UL));
    } else {
        if (s_sync_fail_streak < 255U) {
            s_sync_fail_streak++;
        }
        s_sync_due_in_ms = backoff_for_streak(s_sync_fail_streak);
        ESP_LOGW(TAG, "sync failed (streak %u), retry in %u min", (unsigned)s_sync_fail_streak,
                 (unsigned)(s_sync_due_in_ms / 60000UL));
    }
    s_sync_deferred = false;
    s_phase = NEST_COEX_PHASE_ASSOC;
    s_phase_elapsed_ms = 0;
}

/* Pay back the stop() that enter_audio() took out.
 *
 * Called from every path that can leave the audio scope, and idempotent: while
 * the driver is up it does nothing, so the three call sites may overlap without
 * double-counting. A failure is logged and left as-is - Wi-Fi is a degradable
 * peripheral (AGENTS.md §6.3), so a driver that refuses to come back must not
 * take the UI down with it; the next path out tries again. */
static void resume_wifi_if_suspended(void)
{
    if (!nest_wifi_is_suspended()) {
        return;
    }
    const esp_err_t ret = nest_wifi_resume();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "wifi resume failed (%d); radio stays down", ret);
    }
}

/* The group mode decides whether the radio may be stopped at all, so a scope
 * that has grown past SOLO has to give it back immediately: DUET/SWARM carry
 * their effects over ESP-NOW, which is silent while the driver is stopped
 * (main/nest_espnow.c:86). Waiting for the page to be left would leave the
 * group dead for as long as the user stays on it. */
static void apply_group_mode(butterfly_group_mode_t group_mode)
{
    s_group_mode = group_mode;
    if (group_mode != BUTTERFLY_GROUP_MODE_SOLO) {
        resume_wifi_if_suspended();
    }
}

static esp_err_t enter_sync(void)
{
    /* One of the three ways out of the audio scope: the radio has to be up
     * before anything dials (see resume_wifi_if_suspended). */
    resume_wifi_if_suspended();
    s_state = NEST_COEX_SYNC;
    s_phase = NEST_COEX_PHASE_ASSOC;
    s_phase_elapsed_ms = 0;
    s_sync_deferred = false;
    s_sync_gen_baseline = nest_time_sync_generation();
    ESP_LOGI(TAG, "state -> SYNC");
    /* Already associated - either this is a keep-attached session that never
     * let go, or the driver reconnected on its own. Re-dialling would tear the
     * association down and rebuild it for nothing, so go straight to waiting
     * for the clock. */
    if (nest_wifi_is_connected()) {
        s_phase = NEST_COEX_PHASE_SNTP;
        return ESP_OK;
    }
    /* connect_saved() is the L0 call that lifts the reconnect suppression
     * nest_wifi_disconnect() installed; calling esp_wifi_connect() directly
     * would leave the driver refusing to associate. */
    return nest_wifi_connect_saved();
}

static void leave_to_idle(void)
{
    /* The audio scope is over, so the driver it stopped comes back. Restoring
     * the *association* is a separate question - T03A §4.3: leaving the audio
     * scope never asserts a reconnect. Whether a window is due is decided by
     * the IDLE branch of the tick. But the driver itself must not stay down:
     * a stopped radio is what makes provisioning and NTP die until a reboot. */
    resume_wifi_if_suspended();
    s_state = nest_radio_coex_has_credentials() ? NEST_COEX_IDLE : NEST_COEX_DISABLED;
}

static void enter_audio(nest_coex_audio_mode_t mode, butterfly_group_mode_t group_mode)
{
    /* Remember what the audio scope is about to take away. Read BEFORE the
     * disconnect: afterwards there is nothing left to observe, and "was it up?"
     * is exactly the question the exit path has to answer.
     *
     * W3: only a provisioned association is worth restoring. "Connected" alone
     * would also be true for a routine 24 h window that happens to be open at
     * the moment the user walks into MUSIC, and restoring that one is the
     * always-on behaviour §12.5 A7 ruled out. */
    s_attached_before_audio = nest_wifi_is_connected() && s_link_from_provisioning;

    /* §5.3: a failed disconnect must never block MUSIC/RHYTHM. Count it, log
     * it, and after NEST_COEX_DISCONNECT_FAIL_MAX in a row stop trying so a
     * permanently unhappy driver does not get poked on every page change. */
    if (s_state != NEST_COEX_DISABLED && !s_skip_disconnect) {
        const esp_err_t ret = nest_wifi_disconnect();
        if (ret != ESP_OK) {
            if (s_disconnect_failures < 255U) {
                s_disconnect_failures++;
            }
            ESP_LOGW(TAG, "wifi disconnect failed (%d); entering audio anyway", ret);
            if (s_disconnect_failures >= NEST_COEX_DISCONNECT_FAIL_MAX) {
                s_skip_disconnect = true;
                ESP_LOGW(TAG, "disconnect gave up after %u failures", (unsigned)s_disconnect_failures);
            }
        } else {
            s_disconnect_failures = 0;
        }
    }

#if NEST_COEX_WIFI_STOP_ALLOWED
    /* SOLO only: DUET/SWARM need the radio up for ESP-NOW (T03A §6.3).
     *
     * nest_wifi_suspend(), never esp_wifi_stop() directly: L0 owns the driver
     * and is the only place that can keep "is it started" honest, and the
     * counterpart (nest_wifi_resume(), owed by every exit path above) is
     * defined in terms of it. Same spirit as R4's single owner - one module
     * moves the radio, everybody else asks. */
    if (group_mode == BUTTERFLY_GROUP_MODE_SOLO) {
        const esp_err_t ret = nest_wifi_suspend();
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "wifi suspend failed (%d)", ret);
        }
    }
#endif

    s_audio_mode = mode;
    apply_group_mode(group_mode);
    s_state = NEST_COEX_AUDIO;
    ESP_LOGI(TAG, "state -> AUDIO (%s)", mode == NEST_COEX_AUDIO_MUSIC ? "music" : "rhythm");
}

/* --------------------------------------------------------------- public API */

esp_err_t nest_radio_coex_init(void)
{
    s_state = NEST_COEX_DISABLED;
    s_audio_mode = NEST_COEX_AUDIO_OFF;
    s_group_mode = BUTTERFLY_GROUP_MODE_SOLO;
    s_phase = NEST_COEX_PHASE_ASSOC;
    s_now_ms = 0;
    s_last_sync_ms = 0;
    s_synced_once = false;
    s_sync_due_in_ms = 0;
    s_phase_elapsed_ms = 0;
    s_provision_elapsed_ms = 0;
    s_provision_timeout_pending = false;
    s_sync_fail_streak = 0;
    s_disconnect_failures = 0;
    s_skip_disconnect = false;
    s_sync_deferred = false;
    /* A boot uses the "dial, take the time, let go" shape (§12.5 A7); only a
     * provisioning that succeeds on this run produces a keepable association.
     * Deliberately not restored from NVS: "the user once typed a password" is
     * not a reason to hold the radio up after every reboot. */
    s_link_from_provisioning = false;
    s_attached_before_audio = false;
    s_sync_gen_baseline = nest_time_sync_generation();
    s_ready = true;

    /* Seeded from the live state, not from DISABLED: whatever nest_wifi already
     * figured out during init (usually CONNECTING) must not be read as an edge. */
    s_last_wifi_state = nest_wifi_get_state();
    s_assoc_fail_streak = load_assoc_fail_streak();
    if (s_assoc_fail_streak != 0U) {
        ESP_LOGW(TAG, "booting with %u failed join(s) on record", (unsigned)s_assoc_fail_streak);
    }

    if (!nest_wifi_has_saved_credentials()) {
        ESP_LOGI(TAG, "state -> DISABLED (no credentials)");
        return ESP_OK;
    }

    /* BOOT -> SYNC (T03A §3.2): never synced counts as overdue.
     *
     * The dial's result is not init's result. A window that cannot associate is
     * a sync failure and the ordinary timeout / backoff ladder handles it; this
     * module is ready either way. Propagating the error made app_main print
     * "radio coex init failed ... Wi-Fi stays unmanaged" on a boot where the
     * policy was in fact running (measured 2026-10-12). */
    s_state = NEST_COEX_IDLE;
    (void)enter_sync();
    return ESP_OK;
}

void nest_radio_coex_tick(uint32_t dt_ms)
{
    if (!s_ready) {
        return;
    }
    s_now_ms += dt_ms;

    /* Counted from every state: a failed join has to be noticed whether it was
     * a sync window, a user reconnect or a provisioning attempt that dialled a
     * password that turned out to be wrong. */
    track_association_edges();

    switch (s_state) {
    case NEST_COEX_IDLE:
        if (s_sync_due_in_ms > 0U) {
            dec_countdown(&s_sync_due_in_ms, dt_ms);
            if (s_sync_due_in_ms > 0U) {
                break;
            }
            /* Fall through: the window opened on this very tick. */
        }
        if (!nest_radio_coex_has_credentials()) {
            /* Forgotten: there is nothing left to keep attached to, and the
             * association it produced is not coming back. */
            s_link_from_provisioning = false;
            s_state = NEST_COEX_DISABLED;
            ESP_LOGI(TAG, "state -> DISABLED (credentials gone)");
            break;
        }
        (void)enter_sync();
        break;

    case NEST_COEX_SYNC:
        s_phase_elapsed_ms += dt_ms;
        /* Did THIS window set the clock? Not "is the clock set" - see
         * s_sync_gen_baseline. Comparing generations is what keeps a window
         * that never reached an NTP server from being booked as a success. */
        if (nest_time_sync_generation() != s_sync_gen_baseline) {
            close_sync_window(true);
            s_state = NEST_COEX_IDLE;
            ESP_LOGI(TAG, "state -> IDLE");
            break;
        }
        if (s_phase == NEST_COEX_PHASE_ASSOC) {
            if (nest_wifi_is_connected()) {
                s_phase = NEST_COEX_PHASE_SNTP;
                s_phase_elapsed_ms = 0;
            } else if (s_phase_elapsed_ms >= NEST_COEX_ASSOC_TIMEOUT_MS) {
                ESP_LOGW(TAG, "association timed out");
                close_sync_window(false);
                s_state = NEST_COEX_IDLE;
            }
            break;
        }
        if (s_phase_elapsed_ms >= NEST_COEX_SNTP_TIMEOUT_MS) {
            ESP_LOGW(TAG, "SNTP timed out");
            close_sync_window(false);
            s_state = NEST_COEX_IDLE;
        }
        break;

    case NEST_COEX_AUDIO:
        /* A window that expires here is suspended, not run: the radio belongs
         * to the audio scope until set_audio(OFF) comes back. */
        if (s_sync_due_in_ms > 0U) {
            dec_countdown(&s_sync_due_in_ms, dt_ms);
            if (s_sync_due_in_ms == 0U) {
                s_sync_deferred = true;
                ESP_LOGI(TAG, "sync window deferred (audio scope)");
            }
        }
        break;

    case NEST_COEX_PROVISIONING:
        s_provision_elapsed_ms += dt_ms;
        if (s_provision_elapsed_ms >= NEST_COEX_PROVISION_TIMEOUT_MS) {
            ESP_LOGW(TAG, "provisioning timed out (%u s)", (unsigned)(NEST_COEX_PROVISION_TIMEOUT_MS / 1000UL));
            /* Publish the edge *before* leaving the state: this tick is also
             * the transition, and the consumer reads the flag on its next
             * iteration - after the state has already changed. */
            s_provision_timeout_pending = true;
            nest_radio_coex_exit_provisioning(false);
        }
        break;

    case NEST_COEX_DISABLED:
    default:
        /* Nothing to associate to; the icon tap is the only way out. */
        break;
    }
}

void nest_radio_coex_set_audio(nest_coex_audio_mode_t mode,
                               butterfly_group_mode_t group_mode)
{
    if (!s_ready) {
        return;
    }

    if (mode == NEST_COEX_AUDIO_OFF) {
        if (s_state == NEST_COEX_AUDIO) {
            s_audio_mode = NEST_COEX_AUDIO_OFF;
            /* Snapshot before leave_to_idle(): the audio scope is over, so the
             * "what was it before" question can never be asked again. */
            const bool restore = s_attached_before_audio;
            s_attached_before_audio = false;
            leave_to_idle();
            ESP_LOGI(TAG, "state -> %s (audio off, restore=%d)",
                     s_state == NEST_COEX_IDLE ? "IDLE" : "DISABLED", (int)restore);
            /* A window that expired while we were in audio is made up for now
             * (§4.3) - that one needs the clock, so it goes through SYNC. */
            if (s_sync_deferred && s_state == NEST_COEX_IDLE && s_sync_due_in_ms == 0U) {
                (void)enter_sync();
            } else if (restore && s_state == NEST_COEX_IDLE && !nest_wifi_is_connected()) {
                /* Plain restore: the network was up before MUSIC took the radio,
                 * so put it back. No sync window here - the time was already
                 * taken, and enter_sync() would immediately close a window it
                 * had no work for.
                 *
                 * s_link_from_provisioning is left set on purpose: what comes
                 * back is the same association, so the next page change restores
                 * it too. */
                ESP_LOGI(TAG, "restoring the association the audio scope suspended");
                (void)nest_wifi_connect_saved();
            } else if (restore) {
                ESP_LOGI(TAG, "not restoring: the association came from a routine sync window");
            }
        } else {
            s_audio_mode = NEST_COEX_AUDIO_OFF;
        }
        return;
    }

    if (s_state == NEST_COEX_AUDIO && s_audio_mode == mode) {
        /* Same scope pushed again: only the group mode can have changed - and
         * that change matters. A scope entered as SOLO stopped the driver; the
         * moment a second butterfly joins, this scope needs ESP-NOW and the
         * radio has to come back now, not when the page is finally left. */
        apply_group_mode(group_mode);
        return;
    }

    /* §4.2: provisioning outranks audio power saving. Tearing the BLE
     * advertising window down mid-session would strand a mini program that has
     * already collected the credentials from the user. */
    if (s_state == NEST_COEX_PROVISIONING) {
        ESP_LOGW(TAG, "set_audio ignored: provisioning in progress");
        return;
    }

    enter_audio(mode, group_mode);
}

esp_err_t nest_radio_coex_request_sync_window(void)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!nest_radio_coex_has_credentials()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_state == NEST_COEX_PROVISIONING) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_state == NEST_COEX_AUDIO) {
        /* Defer rather than steal the radio back from the audio scope. */
        s_sync_deferred = true;
        s_sync_due_in_ms = 0U;
        ESP_LOGI(TAG, "sync window requested during audio -> deferred");
        return ESP_ERR_INVALID_STATE;
    }
    /* A request that reaches here is not running inside the audio scope (that
     * case deferred above), so the driver the audio scope stopped comes back
     * here too. Third of the three exit paths; idempotent with enter_sync(). */
    resume_wifi_if_suspended();
    if (s_state == NEST_COEX_DISABLED) {
        s_state = NEST_COEX_IDLE;
    }
    return enter_sync();
}

esp_err_t nest_radio_coex_enter_provisioning(void)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_state == NEST_COEX_PROVISIONING) {
        return ESP_OK;
    }
    /* A repeated enter is not a no-op even though the state is unchanged: it
     * restarts the window. "再试一次" after a timeout has to reach here, and so
     * does a channel that was started twice in a row without an exit in
     * between - otherwise the second session inherits the first one's elapsed
     * time and dies immediately. */
    s_state = NEST_COEX_PROVISIONING;
    s_provision_elapsed_ms = 0;
    s_provision_timeout_pending = false;
    ESP_LOGI(TAG, "state -> PROVISIONING");
    return ESP_OK;
}

/* P4: the mini program's second provisioning run writes the credential straight
 * over GATT and calls nest_wifi_connect() - it never opens a PROVISIONING
 * session, so exit_provisioning(true) is never reached and nothing marked the
 * association as the user's. Without this the network came up and was then
 * dropped like a routine sync window: the visible symptom was "配网成功，切个屏
 * 又没了", which is the complaint W3 exists to remove.
 *
 * Idempotent and channel-agnostic: safe to call whether or not a session is
 * open (a session's own exit(true) already covers the flag), and the sync
 * window it opens is the ordinary one - deferred if the audio scope holds the
 * radio. */
void nest_radio_coex_note_credentials_written(void)
{
    if (!s_ready) {
        return;
    }
    s_link_from_provisioning = true;
    ESP_LOGI(TAG, "credentials written outside a session -> association is the user's");
    (void)nest_radio_coex_request_sync_window();
}

void nest_radio_coex_exit_provisioning(bool success)
{
    if (!s_ready || s_state != NEST_COEX_PROVISIONING) {
        return;
    }
    s_provision_elapsed_ms = 0;
    if (success && nest_radio_coex_has_credentials()) {
        /* §3.2: a successful provisioning gets one sync ride-along - and this
         * ride-along keeps the association. The user just typed this network's
         * password; letting go of it the moment the clock is set reads as a
         * failure, and it is what forced a full reconnect on every page change. */
        s_link_from_provisioning = true;
        (void)enter_sync();
        return;
    }
    s_state = nest_radio_coex_has_credentials() ? NEST_COEX_IDLE : NEST_COEX_DISABLED;
    ESP_LOGI(TAG, "state -> %s (provisioning ended, success=%d)",
             s_state == NEST_COEX_IDLE ? "IDLE" : "DISABLED", (int)success);
}

bool nest_radio_coex_take_provision_timeout(void)
{
    if (!s_provision_timeout_pending) {
        return false;
    }
    s_provision_timeout_pending = false;
    return true;
}

uint32_t nest_radio_coex_provision_remaining_ms(void)
{
    if (s_state != NEST_COEX_PROVISIONING) {
        return 0U;
    }
    return s_provision_elapsed_ms >= NEST_COEX_PROVISION_TIMEOUT_MS
               ? 0U
               : (uint32_t)(NEST_COEX_PROVISION_TIMEOUT_MS - s_provision_elapsed_ms);
}

nest_coex_state_t nest_radio_coex_state(void)
{
    return s_state;
}

const char *nest_radio_coex_state_name(nest_coex_state_t state)
{
    switch (state) {
    case NEST_COEX_IDLE:
        return "IDLE";
    case NEST_COEX_SYNC:
        return "SYNC";
    case NEST_COEX_PROVISIONING:
        return "PROVISIONING";
    case NEST_COEX_AUDIO:
        return "AUDIO";
    case NEST_COEX_DISABLED:
        return "DISABLED";
    default:
        return "UNKNOWN";
    }
}

nest_coex_tap_action_t nest_radio_coex_on_icon_tap(void)
{
    /* The one place the §4.1 conflict is resolved (T18 第 72 条): an icon that
     * is provisioned but unassociated LOOKS unconnected, and the frozen rule
     * says "tap while unconnected starts provisioning" - which would re-run the
     * whole flow over credentials the device already has.
     *
     * The verdict is always NVS-based; main/wifi_config_local.h's compile-time
     * constants are never consulted (O5, and T06 deletes them). */
    if (!nest_radio_coex_has_credentials()) {
        return NEST_COEX_TAP_START_PROVISIONING;
    }

    /* NEST_COEX_ASSOC_FAIL_UNLOCK joins in a row never produced an association:
     * the stored credential is unusable (mistyped password, or an AP that has
     * changed its key since). Offer the way to fix it instead of yet another
     * reconnect that cannot win - without this the credential recorded by
     * nest_wifi_connect() before it dials closes the provisioning entry for
     * good (P1 §4 P0). */
    if (s_assoc_fail_streak >= NEST_COEX_ASSOC_FAIL_UNLOCK) {
        ESP_LOGW(TAG, "coex: credentials unlocked after %u failed joins", (unsigned)s_assoc_fail_streak);
        return NEST_COEX_TAP_START_PROVISIONING;
    }

    if (nest_wifi_is_connected()) {
        return NEST_COEX_TAP_SHOW_STATUS;
    }
    if (s_state == NEST_COEX_AUDIO) {
#if NEST_COEX_AUDIO_TAP_PROV_ALLOWED
        /* H7-M6 has passed (裁定 O4): audio + Wi-Fi at the same time is
         * survivable on this board. */
        return nest_radio_coex_has_credentials() ? NEST_COEX_TAP_TRY_RECONNECT
                                                 : NEST_COEX_TAP_START_PROVISIONING;
#else
        return NEST_COEX_TAP_SHOW_STATUS;
#endif
    }
    return NEST_COEX_TAP_TRY_RECONNECT;
}

bool nest_radio_coex_has_credentials(void)
{
    return nest_wifi_has_saved_credentials();
}

bool nest_radio_coex_credentials_locked(void)
{
    return nest_radio_coex_has_credentials() && s_assoc_fail_streak < NEST_COEX_ASSOC_FAIL_UNLOCK;
}

bool nest_radio_coex_sync_overdue(void)
{
    return s_sync_due_in_ms == 0U;
}

uint32_t nest_radio_coex_last_sync_age_ms(void)
{
    if (!s_synced_once) {
        /* No sync has ever succeeded: the age is not 0, it is "longer than any
         * window", which is what makes BOOT -> SYNC fire. */
        return UINT32_MAX;
    }
    return s_now_ms - s_last_sync_ms;
}
