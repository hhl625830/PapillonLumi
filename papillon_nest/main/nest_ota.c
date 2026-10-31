#include "nest_ota.h"

#include <string.h>

#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mbedtls/md.h"
#include "mbedtls/pk.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "nest_ota_framing.h"
#include "nest_ota_pubkey.h"

/* Zero-dependency budget constants (must stay free of LVGL - see nest_ota.h R2). */
#include "esp_heap_caps.h"
#include "nest_dma_budget.h"

static const char *TAG = "nest_ota";

/* NVS namespace + keys for a resumable session. Only the *parameters* are
 * persisted; the received bytes live in the ota_1 partition itself and the
 * streaming position is lost on reboot, so a resume is always a fresh START that
 * re-esp_ota_begin()s and overwrites the stale partition (see nest_ota_begin). */
#define NEST_OTA_NVS_NS "nest_ota"
#define NEST_OTA_NVS_TOTAL "total"
#define NEST_OTA_NVS_SHA "sha256"
#define NEST_OTA_NVS_SIG "sig"
#define NEST_OTA_NVS_SIGLEN "sig_len"
#define NEST_OTA_NVS_VER "version"

#define NEST_OTA_VER_MAX 31
#define NEST_OTA_READ_CHUNK 4096u

/* Receive watchdog: how long RECEIVING may go without a single chunk before the
 * transfer is declared dead.
 *
 * 30 s is three orders of magnitude more than the gap between chunks even on the
 * slowest measured WeChat link (3 KB/s of 244-byte payloads is ~12 chunks per
 * second), so it cannot fire on a merely slow transfer. What it has to cover is
 * a phone that went to the background or walked out of range: those have no
 * upper bound of their own, and before this the device waited for them forever.
 * It is deliberately shorter than the 180 s provisioning window so the timeout
 * is reported while the user is still standing there. */
#define NEST_OTA_RECV_TIMEOUT_MS 30000

/* How often nest_ota_tick() actually inspects the watchdog. The app loop that
 * calls it runs at NEST_MAIN_LOOP_PERIOD_MS; the deadline is 30 s, so there is
 * nothing to gain from checking it 200x more often than that. */
#define NEST_OTA_TICK_PERIOD_MS 500

/* --------------------------------------------------------------- module state */

static SemaphoreHandle_t s_lock;
static bool s_inited;
static nest_ota_state_t s_state = NEST_OTA_IDLE;
static esp_ota_handle_t s_handle = 0;
static const esp_partition_t *s_part;
static uint32_t s_total;
static uint32_t s_received;          /* max byte written, for progress only */
/* Chunk counter for the periodic headroom sample in nest_ota_write(). */
static uint32_t s_write_chunks;
static uint8_t s_sha256[32];
static uint8_t *s_sig;
static size_t s_sig_len;
static char s_version[NEST_OTA_VER_MAX + 1];
static uint8_t s_last_err = NEST_OTA_ERRCODE_NONE;
/* Bumped by nest_ota_set_progress() and by every phase change; see the header
 * for why the Wi-Fi path may write the byte counters but not s_state. */
static uint32_t s_progress_seq;
static nest_ota_phase_t s_phase = NEST_OTA_PHASE_IDLE;
/* Last time a chunk landed (BLE direct-push only). See nest_ota_tick(). */
static int64_t s_last_chunk_us;
static int64_t s_last_tick_us;

/* ------------------------------------------------------------- small helpers */

static void set_err(uint8_t code)
{
    s_last_err = code;
}

static void lock(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

static void unlock(void)
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

/* Parse "major.minor.patch" (semver) into three ints. Returns true on success. */
static bool parse_version(const char *s, int *maj, int *min, int *pat)
{
    if (!s || !*s) {
        return false;
    }
    int m1 = 0, m2 = 0, m3 = 0;
    /* Manual parse: accept up to three dot-separated non-negative integers. */
    const char *p = s;
    int *cur = &m1;
    int val = 0;
    bool have = false;
    int fields = 0;
    while (*p) {
        if (*p >= '0' && *p <= '9') {
            val = val * 10 + (*p - '0');
            have = true;
        } else if (*p == '.') {
            if (!have) {
                return false;
            }
            *cur = val;
            val = 0;
            have = false;
            fields++;
            if (fields == 1) {
                cur = &m2;
            } else if (fields == 2) {
                cur = &m3;
            } else {
                return false; /* more than 3 fields */
            }
        } else {
            return false; /* junk */
        }
        p++;
    }
    if (!have) {
        return false;
    }
    *cur = val;
    fields++;
    if (fields < 3) {
        /* Pad missing trailing fields with 0 (e.g. "1.0" => 1.0.0). */
        if (fields == 1) {
            m2 = 0;
            m3 = 0;
        } else {
            m3 = 0;
        }
    }
    *maj = m1;
    *min = m2;
    *pat = m3;
    return true;
}

/* Soft anti-rollback: reject if `incoming` < current PROJECT_VER. Returns true
 * if `incoming` is acceptable (>= current). */
static bool version_acceptable(const char *incoming)
{
    int i_maj = 0, i_min = 0, i_pat = 0;
    if (!parse_version(incoming, &i_maj, &i_min, &i_pat)) {
        ESP_LOGW(TAG, "incoming version unparseable: '%s'", incoming ? incoming : "(null)");
        return false;
    }
    const esp_app_desc_t *desc = esp_app_get_description();
    int c_maj = 0, c_min = 0, c_pat = 0;
    if (!desc || !parse_version(desc->version, &c_maj, &c_min, &c_pat)) {
        ESP_LOGW(TAG, "current version unparseable, allowing upgrade");
        return true;
    }
    ESP_LOGI(TAG, "anti-rollback: incoming %d.%d.%d vs current %d.%d.%d",
             i_maj, i_min, i_pat, c_maj, c_min, c_pat);
    if (i_maj != c_maj) {
        return i_maj > c_maj;
    }
    if (i_min != c_min) {
        return i_min > c_min;
    }
    return i_pat >= c_pat;
}

/* ----------------------------------------------------------- crypto (mbedtls) */

bool nest_ota_verify_signature(const uint8_t sha256[32], const uint8_t *sig, size_t sig_len)
{
    if (!sha256 || !sig || sig_len == 0) {
        return false;
    }
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);

    /* sizeof includes the trailing NUL; mbedtls tolerates it for PEM. */
    int rc = mbedtls_pk_parse_public_key(&pk, (const unsigned char *)kOtaPubKeyPem,
                                        sizeof(kOtaPubKeyPem));
    if (rc != 0) {
        ESP_LOGE(TAG, "parse public key failed: -0x%04x", (unsigned)-rc);
        mbedtls_pk_free(&pk);
        return false;
    }

    rc = mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, sha256, 32, sig, sig_len);
    mbedtls_pk_free(&pk);
    if (rc != 0) {
        ESP_LOGE(TAG, "signature verify failed: -0x%04x", (unsigned)-rc);
        return false;
    }
    return true;
}

/* --------------------------------------------------------------- NVS session */

static void nvs_persist_session(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NEST_OTA_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nvs_open failed: %s", esp_err_to_name(err));
        return;
    }
    nvs_set_u32(h, NEST_OTA_NVS_TOTAL, s_total);
    nvs_set_blob(h, NEST_OTA_NVS_SHA, s_sha256, sizeof(s_sha256));
    if (s_sig && s_sig_len) {
        nvs_set_blob(h, NEST_OTA_NVS_SIG, s_sig, s_sig_len);
    }
    nvs_set_u32(h, NEST_OTA_NVS_SIGLEN, (uint32_t)s_sig_len);
    nvs_set_str(h, NEST_OTA_NVS_VER, s_version);
    err = nvs_commit(h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nvs_commit failed: %s", esp_err_to_name(err));
    }
    nvs_close(h);
}

static void nvs_clear_session(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NEST_OTA_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return;
    }
    nvs_erase_key(h, NEST_OTA_NVS_TOTAL);
    nvs_erase_key(h, NEST_OTA_NVS_SHA);
    nvs_erase_key(h, NEST_OTA_NVS_SIG);
    nvs_erase_key(h, NEST_OTA_NVS_SIGLEN);
    nvs_erase_key(h, NEST_OTA_NVS_VER);
    nvs_commit(h);
    nvs_close(h);
}

/* --------------------------------------------------------------- public API */

esp_err_t nest_ota_init(void)
{
    if (s_inited) {
        return ESP_OK;
    }
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) {
        return ESP_ERR_NO_MEM;
    }
    s_inited = true;

    /* Surface a stale session left by a dropped connection. It is intentionally
     * NOT restored here: esp_ota handles cannot survive a reboot, so the only
     * safe resume is for the phone to re-issue START (which re-esp_ota_begin()s
     * and overwrites the partition). We just warn so the log shows the state. */
    nvs_handle_t h;
    if (nvs_open(NEST_OTA_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        uint32_t total = 0;
        if (nvs_get_u32(h, NEST_OTA_NVS_TOTAL, &total) == ESP_OK && total != 0) {
            ESP_LOGW(TAG, "incomplete OTA session in NVS (total=%u) - phone must re-issue START",
                     (unsigned)total);
        }
        nvs_close(h);
    }
    ESP_LOGI(TAG, "ota module ready");
    return ESP_OK;
}

esp_err_t nest_ota_begin(uint32_t total_size, const char *version,
                         const uint8_t sha256[32], const uint8_t *sig, size_t sig_len)
{
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!sha256 || !sig || sig_len == 0 || !version) {
        return ESP_ERR_INVALID_ARG;
    }

    lock();

    /* If a previous transfer was abandoned mid-flight, release its handle first
     * so esp_ota_begin() below is not contending with a stale staging area. */
    if (s_handle != 0) {
        esp_ota_abort(s_handle);
        s_handle = 0;
    }

    /* (a) size fits the update partition. */
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (!part) {
        unlock();
        set_err(NEST_OTA_ERRCODE_OTA);
        ESP_LOGE(TAG, "no update partition");
        return NEST_OTA_ERR_OTA;
    }
    if (total_size == 0 || total_size > part->size) {
        unlock();
        set_err(NEST_OTA_ERRCODE_TOO_BIG);
        ESP_LOGE(TAG, "image size %u exceeds ota partition %u", (unsigned)total_size,
                 (unsigned)part->size);
        return NEST_OTA_ERR_TOO_BIG;
    }

    /* (b) soft anti-rollback. */
    if (!version_acceptable(version)) {
        unlock();
        set_err(NEST_OTA_ERRCODE_ROLLBACK);
        ESP_LOGE(TAG, "rollback rejected: version '%s'", version);
        return NEST_OTA_ERR_ROLLBACK;
    }

    /* (c) signature over the declared SHA-256. */
    if (!nest_ota_verify_signature(sha256, sig, sig_len)) {
        unlock();
        set_err(NEST_OTA_ERRCODE_SIG);
        ESP_LOGE(TAG, "signature rejected");
        return NEST_OTA_ERR_SIG;
    }

    /* (d) LCD flush headroom, checked BEFORE esp_ota_begin() allocates anything.
     *
     * Each LCD flush borrows one contiguous internal-DMA bounce buffer; when
     * that allocation fails the frame is silently dropped and the screen tears
     * (see nest_dma_budget.h). A download only pushes internal DRAM further
     * down, so starting one with no headroom left trades a working OTA for a
     * visibly broken screen for the whole transfer. Refuse instead: the image
     * is untouched, the phone can retry.
     *
     * Steady state on this board is ~11776 B, well above budget+margin, so a
     * healthy device never sees this. */
    const size_t lcd_budget = NEST_LCD_FLUSH_DMA_BUDGET_BYTES;
    const size_t lcd_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (lcd_largest < lcd_budget) {
        unlock();
        set_err(NEST_OTA_ERRCODE_LCD_DMA);
        ESP_LOGE(TAG, "refused: LCD flush needs %u B contiguous internal DMA, largest is %u B",
                 (unsigned)lcd_budget, (unsigned)lcd_largest);
        return NEST_OTA_ERR_LCD_DMA;
    }
    if (lcd_largest < lcd_budget + NEST_LCD_FLUSH_DMA_MARGIN_BYTES) {
        ESP_LOGW(TAG, "tight headroom: LCD flush budget %u B, largest internal DMA block %u B "
                      "(wanted >= %u B) - screen may drop frames during the download",
                 (unsigned)lcd_budget, (unsigned)lcd_largest,
                 (unsigned)(lcd_budget + NEST_LCD_FLUSH_DMA_MARGIN_BYTES));
    }

    esp_err_t err = esp_ota_begin(part, total_size, &s_handle);
    if (err != ESP_OK) {
        s_handle = 0;
        unlock();
        set_err(NEST_OTA_ERRCODE_OTA);
        ESP_LOGE(TAG, "esp_ota_begin failed: %s", esp_err_to_name(err));
        return NEST_OTA_ERR_OTA;
    }

    /* Stash session state. */
    s_part = part;
    s_total = total_size;
    s_received = 0;
    memcpy(s_sha256, sha256, sizeof(s_sha256));

    if (s_sig) {
        free(s_sig);
        s_sig = NULL;
    }
    s_sig = malloc(sig_len);
    if (s_sig) {
        memcpy(s_sig, sig, sig_len);
        s_sig_len = sig_len;
    } else {
        s_sig_len = 0;
    }

    size_t vlen = strlen(version);
    if (vlen > NEST_OTA_VER_MAX) {
        vlen = NEST_OTA_VER_MAX;
    }
    memcpy(s_version, version, vlen);
    s_version[vlen] = '\0';

    s_state = NEST_OTA_RECEIVING;
    s_phase = NEST_OTA_PHASE_DOWNLOAD;
    s_last_chunk_us = esp_timer_get_time();
    set_err(NEST_OTA_ERRCODE_NONE);
    nvs_persist_session();

    unlock();
    ESP_LOGI(TAG, "OTA begin: total=%u version=%s sig_len=%u part=%s",
             (unsigned)total_size, s_version, (unsigned)sig_len, part->label);
    return ESP_OK;
}

esp_err_t nest_ota_write(uint32_t offset, const uint8_t *data, size_t len)
{
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!data || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    lock();

    if (s_state != NEST_OTA_RECEIVING || s_handle == 0) {
        unlock();
        set_err(NEST_OTA_ERRCODE_STATE);
        return NEST_OTA_ERR_STATE;
    }

    /* Bounds: offset+len must lie within [0, total). */
    if (nest_ota_bounds_ok(offset, (uint16_t)len, s_total) != 0) {
        unlock();
        set_err(NEST_OTA_ERRCODE_BOUNDS);
        ESP_LOGW(TAG, "chunk out of bounds: off=%u len=%u total=%u", (unsigned)offset,
                 (unsigned)len, (unsigned)s_total);
        return NEST_OTA_ERR_BOUNDS;
    }

    /* `esp_ota_write` is the sequential 3-arg API; the offset-aware variant is
     * esp_ota_write_with_offset(handle, data, size, offset), which is what lets
     * chunks arrive out of order / resume from a byte offset. Flash encryption
     * is off in this build, so non-16-byte-aligned writes are legal. */
    esp_err_t err = esp_ota_write_with_offset(s_handle, data, len, offset);
    if (err != ESP_OK) {
        s_state = NEST_OTA_FAILED;
        set_err(NEST_OTA_ERRCODE_OTA);
        unlock();
        ESP_LOGE(TAG, "esp_ota_write failed: %s", esp_err_to_name(err));
        return NEST_OTA_ERR_OTA;
    }

    uint32_t end = offset + (uint32_t)len;
    if (end > s_received) {
        s_received = end;
    }
    /* The watchdog's "still alive" evidence. Deliberately stamped after the
     * write succeeded: a chunk that was rejected (bounds / state) must not
     * extend the deadline, or a phone sending garbage forever would keep the
     * session alive indefinitely. */
    s_last_chunk_us = esp_timer_get_time();

    /* Periodic headroom sample (every 64 chunks). This is the hot path and
     * walking the heap's free list is not free, so it is deliberately coarse.
     * Its job is to leave evidence: if a download really does starve the LCD
     * after the begin-time guard passed, this is what proves the guard alone
     * was not enough and the transfer has to be throttled instead. */
    if ((s_write_chunks++ & 0x3F) == 0) {
        const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
        if (largest < NEST_LCD_FLUSH_DMA_BUDGET_BYTES) {
            ESP_LOGW(TAG, "LCD flush budget exhausted mid-download: largest internal DMA "
                          "block %u B < %u B", (unsigned)largest,
                     (unsigned)NEST_LCD_FLUSH_DMA_BUDGET_BYTES);
        }
    }

    unlock();
    return ESP_OK;
}

esp_err_t nest_ota_commit(void)
{
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }

    lock();
    if (s_state != NEST_OTA_RECEIVING || s_handle == 0) {
        unlock();
        set_err(NEST_OTA_ERRCODE_STATE);
        return NEST_OTA_ERR_STATE;
    }
    s_state = NEST_OTA_VERIFYING;
    /* Phase first: the byte counter cannot advance any more, so from here on the
     * phase is the only thing that still says what the device is doing. */
    s_phase = NEST_OTA_PHASE_VERIFY;
    s_progress_seq++;
    unlock();

    /* (1) whole image must have arrived. */
    if (s_received != s_total) {
        lock();
        s_state = NEST_OTA_FAILED;
        set_err(NEST_OTA_ERRCODE_BOUNDS);
        unlock();
        ESP_LOGE(TAG, "commit: incomplete (%u/%u)", (unsigned)s_received, (unsigned)s_total);
        nvs_clear_session();
        return NEST_OTA_ERR_BOUNDS;
    }

    /* (2) recompute SHA-256 over the received partition bytes, in order (this
     * is correct for out-of-order writes, unlike a streaming hash fed in arrival
     * order). A gap (never-written byte) reads as 0xFF and fails the compare. */
    /* TF-PSA-Crypto (mbedTLS 4.x) removed the public mbedtls_sha256_* API; the
     * streaming digest is the mbedtls_md layer bound to MBEDTLS_MD_SHA256. */
    const mbedtls_md_info_t *md_info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    int md_rc = md_info ? mbedtls_md_setup(&ctx, md_info, 0) : -1;
    if (md_rc == 0) {
        md_rc = mbedtls_md_starts(&ctx);
    }

    uint8_t buf[NEST_OTA_READ_CHUNK];
    uint32_t off = 0;
    esp_err_t err = ESP_OK;
    while (md_rc == 0 && off < s_total) {
        size_t to_read = (s_total - off < NEST_OTA_READ_CHUNK) ? (size_t)(s_total - off)
                                                              : (size_t)NEST_OTA_READ_CHUNK;
        err = esp_partition_read(s_part, off, buf, to_read);
        if (err != ESP_OK) {
            break;
        }
        md_rc = mbedtls_md_update(&ctx, buf, to_read);
        off += to_read;
    }
    uint8_t calc[32];
    if (md_rc == 0 && err == ESP_OK) {
        md_rc = mbedtls_md_finish(&ctx, calc);
    }
    mbedtls_md_free(&ctx);
    if (md_rc != 0 && err == ESP_OK) {
        /* Fold a hash-engine failure into the generic OTA error path. */
        err = ESP_FAIL;
    }

    if (err != ESP_OK) {
        lock();
        s_state = NEST_OTA_FAILED;
        set_err(NEST_OTA_ERRCODE_OTA);
        unlock();
        ESP_LOGE(TAG, "partition read failed: %s", esp_err_to_name(err));
        nvs_clear_session();
        return NEST_OTA_ERR_OTA;
    }

    if (memcmp(calc, s_sha256, sizeof(calc)) != 0) {
        lock();
        s_state = NEST_OTA_FAILED;
        set_err(NEST_OTA_ERRCODE_HASH);
        unlock();
        ESP_LOGE(TAG, "SHA-256 mismatch - image corrupt or tampered");
        nvs_clear_session();
        return NEST_OTA_ERR_HASH;
    }

    /* (3) close the staging handle and mark the partition bootable (writes
     * otadata). The actual reboot is the caller's responsibility (it happens on
     * the app task after the COMMITTED notify is sent). */
    err = esp_ota_end(s_handle);
    if (err != ESP_OK) {
        lock();
        s_state = NEST_OTA_FAILED;
        set_err(NEST_OTA_ERRCODE_OTA);
        unlock();
        ESP_LOGE(TAG, "esp_ota_end failed: %s", esp_err_to_name(err));
        nvs_clear_session();
        return NEST_OTA_ERR_OTA;
    }

    err = esp_ota_set_boot_partition(s_part);
    if (err != ESP_OK) {
        lock();
        s_state = NEST_OTA_FAILED;
        set_err(NEST_OTA_ERRCODE_OTA);
        unlock();
        ESP_LOGE(TAG, "esp_ota_set_boot_partition failed: %s", esp_err_to_name(err));
        nvs_clear_session();
        return NEST_OTA_ERR_OTA;
    }

    lock();
    /* Inside the lock with the rest of the state: s_handle is the one field
     * nest_ota_begin() reads before deciding to esp_ota_abort() a stale
     * transfer, so clearing it outside lets a begin() that already loaded the
     * old value abort a handle this commit just closed. */
    s_handle = 0;
    s_state = NEST_OTA_COMMITTED;
    s_phase = NEST_OTA_PHASE_COMMIT;
    s_progress_seq++;
    set_err(NEST_OTA_ERRCODE_NONE);
    unlock();

    nvs_clear_session();
    ESP_LOGI(TAG, "OTA committed - boot partition set to %s, awaiting restart", s_part->label);
    return ESP_OK;
}

/* Release the staging handle and drop the session, WITHOUT setting the error
 * byte. Caller holds the lock.
 *
 * The error byte is the caller's to decide because that is what distinguishes
 * the two ways a transfer ends here: nest_ota_abort() is the phone asking for
 * it (no error), while the watchdog in nest_ota_tick() is the device giving up
 * on a peer that stopped sending (NEST_OTA_ERRCODE_TIMEOUT). Sharing the
 * teardown and leaving the verdict to the caller is what keeps those two from
 * drifting apart. */
static void release_session_locked(void)
{
    if (s_handle != 0) {
        esp_ota_abort(s_handle);
        s_handle = 0;
    }
    if (s_sig) {
        free(s_sig);
        s_sig = NULL;
    }
    s_sig_len = 0;
    s_total = 0;
    s_received = 0;
    s_state = NEST_OTA_ABORTED;
    s_phase = NEST_OTA_PHASE_IDLE;
    s_last_chunk_us = 0;
    /* The target version goes with the session: nest_ota_target_version() feeds
     * the screen label and the BLE info characteristic, and a cleared session
     * that still named a version would keep an upgrade on screen that is no
     * longer happening. */
    s_version[0] = '\0';
}

esp_err_t nest_ota_abort(void)
{
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
    lock();
    release_session_locked();
    set_err(NEST_OTA_ERRCODE_NONE);
    s_progress_seq++;
    unlock();

    nvs_clear_session();
    ESP_LOGI(TAG, "OTA aborted");
    return ESP_OK;
}

esp_err_t nest_ota_get_progress(uint8_t *state_out, uint8_t *progress_pct_out,
                                uint32_t *received_out, uint32_t *total_out)
{
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
    lock();
    if (state_out) {
        *state_out = (uint8_t)s_state;
    }
    if (progress_pct_out) {
        uint8_t pct = 0;
        if (s_total > 0 && s_received >= s_total) {
            pct = 100;
        } else if (s_total > 0) {
            pct = (uint8_t)((s_received * 100u) / s_total);
        }
        *progress_pct_out = pct;
    }
    if (received_out) {
        *received_out = s_received;
    }
    if (total_out) {
        *total_out = s_total;
    }
    unlock();
    return ESP_OK;
}

uint8_t nest_ota_last_errcode(void)
{
    uint8_t e;
    lock();
    e = s_last_err;
    unlock();
    return e;
}

void nest_ota_set_errcode(uint8_t code)
{
    lock();
    set_err(code);
    unlock();
}

void nest_ota_set_progress(uint32_t received, uint32_t total)
{
    lock();
    /* Only the counters. s_state stays whatever the BLE push flow left it at,
     * which on this path is IDLE: no state transition is implied by progress,
     * and writing s_state here would change the conditions that the verified
     * begin/write/commit path checks. */
    s_received = received;
    s_total = total;
    s_progress_seq++;
    unlock();
}

uint32_t nest_ota_progress_seq(void)
{
    uint32_t seq;
    lock();
    seq = s_progress_seq;
    unlock();
    return seq;
}

void nest_ota_set_phase(nest_ota_phase_t phase)
{
    lock();
    if (s_phase != phase) {
        s_phase = phase;
        /* Same edge the byte counters use: the poll turns this into a notify, so
         * a phase change reaches the phone over the channel that already exists
         * instead of needing a second one. */
        s_progress_seq++;
        ESP_LOGI(TAG, "phase -> %d", (int)phase);
    }
    unlock();
}

nest_ota_phase_t nest_ota_phase(void)
{
    nest_ota_phase_t p;
    lock();
    p = s_phase;
    unlock();
    return p;
}

const char *nest_ota_target_version(void)
{
    /* Read-only snapshot of a NUL-terminated buffer that is only ever replaced
     * wholesale under the lock, so returning the pointer is safe. */
    lock();
    const char *v = s_version;
    unlock();
    return v;
}

void nest_ota_tick(void)
{
    if (!s_inited) {
        return;
    }

    const int64_t now_us = esp_timer_get_time();

    lock();

    /* Throttle: the caller is the 5 ms app loop, the deadline is 30 s. */
    if (s_last_tick_us != 0 && (now_us - s_last_tick_us) < (int64_t)NEST_OTA_TICK_PERIOD_MS * 1000) {
        unlock();
        return;
    }
    s_last_tick_us = now_us;

    if (s_state != NEST_OTA_RECEIVING || s_last_chunk_us == 0) {
        unlock();
        return;
    }

    const int64_t idle_ms = (now_us - s_last_chunk_us) / 1000;
    if (idle_ms < (int64_t)NEST_OTA_RECV_TIMEOUT_MS) {
        unlock();
        return;
    }

    ESP_LOGW(TAG, "receive watchdog fired: %lld ms without a chunk (limit %u ms) at %u/%u B",
             (long long)idle_ms, (unsigned)NEST_OTA_RECV_TIMEOUT_MS, (unsigned)s_received,
             (unsigned)s_total);
    release_session_locked();
    set_err(NEST_OTA_ERRCODE_TIMEOUT);
    s_progress_seq++;
    unlock();

    /* Same NVS effect as nest_ota_abort(): a session nothing is driving must not
     * survive to be reported as "incomplete" on the next boot. */
    nvs_clear_session();
}

bool nest_ota_version_acceptable(const char *incoming)
{
    return version_acceptable(incoming);
}
