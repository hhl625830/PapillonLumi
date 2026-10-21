#include "nest_ota_http.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include "psa/crypto.h"
#include "sdkconfig.h"

#include "nest_ota.h"
/* Zero-dependency budget constants; see nest_dma_budget.h. */
#include "nest_dma_budget.h"

#if CONFIG_PAPILLON_NEST_OTA_TLS_BUNDLE
#include "esp_crt_bundle.h"
#endif

/* Kconfig-gated macros need an #ifndef fallback. An undefined macro inside
 * `#if CONFIG_X` evaluates to 0, so without this the TLS verification would
 * silently compile itself out on any build where the Kconfig entry is missing -
 * a security switch that fails open is worse than no switch. */
#ifndef CONFIG_PAPILLON_NEST_OTA_MANIFEST_URL
#define CONFIG_PAPILLON_NEST_OTA_MANIFEST_URL ""
#endif
#ifndef CONFIG_PAPILLON_NEST_OTA_HTTP_TIMEOUT_MS
#define CONFIG_PAPILLON_NEST_OTA_HTTP_TIMEOUT_MS 30000
#endif
#ifndef CONFIG_PAPILLON_NEST_OTA_TLS_BUNDLE
#define CONFIG_PAPILLON_NEST_OTA_TLS_BUNDLE 0
#endif
#ifndef CONFIG_PAPILLON_NEST_OTA_TLS_INSECURE
#define CONFIG_PAPILLON_NEST_OTA_TLS_INSECURE 0
#endif

#if !CONFIG_PAPILLON_NEST_OTA_TLS_BUNDLE && !CONFIG_PAPILLON_NEST_OTA_TLS_INSECURE
#error "No OTA TLS mode selected: enable PAPILLON_NEST_OTA_TLS_BUNDLE (or _INSECURE on the bench)."
#endif

static const char *TAG = "nest_ota_http";

/* ---------------------------------------------------------------- constants */

/* The manifest is one flat JSON object; ~300 B with a base64 signature, ~400 B
 * with a pretty-printed hex one. Kept as a file-static (.bss, internal DRAM)
 * rather than on the task stack: the download task is 10 KB and the TLS
 * handshake needs most of it. */
#define NEST_OTA_HTTP_MANIFEST_BUF 2048

/* Manifest URL (build-time) plus one relative filename. 512 B is plenty for a
 * CDN path and keeps the buffer out of the "is this a stack array?" argument. */
#define NEST_OTA_HTTP_URL_MAX 512
#define NEST_OTA_HTTP_IMAGE_MAX 128

#define NEST_OTA_HTTP_SHA256_BYTES 32
#define NEST_OTA_HTTP_SHA256_HEX (NEST_OTA_HTTP_SHA256_BYTES * 2U)

/* A DER-encoded ECDSA P-256 signature is 70-72 B. 80 accepts a longer r/s
 * encoding, and the verifier is the actual gate. */
#define NEST_OTA_HTTP_SIG_MAX 80

/* Hard floor for a TLS handshake, checked by the CALLER before it creates the
 * download task - not here. See NEST_PROV_OTA_HTTP_MIN_LARGEST_BLOCK in
 * nest_wifi_prov.c: the worker's stack comes out of the block this would
 * measure, so by the time this function runs the number is already stale.
 *
 * The logging below is kept on purpose: with PSRAM carrying the TLS buffers
 * (CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC) these three figures are what tells us
 * whether the caller's thresholds are right.
 */

#define NEST_OTA_HTTP_PROGRESS_STEP (128U * 1024U)

/* Publishing step for the phone's progress bar (0x04 path). A BLE notify costs a
 * connection event and 2.84 MB arrives in thousands of chunks, so the counters
 * go out at most once per 256 KB - or once per 2 percentage points, whichever
 * comes first, so the last few percent cannot crawl in 256 KB increments on a
 * link that has gone slow. */
#define NEST_OTA_HTTP_PUBLISH_STEP (256U * 1024U)
#define NEST_OTA_HTTP_PUBLISH_PCT 2

/* How long the verified image waits before esp_restart(), so the REBOOT phase
 * and the "done" screen have a connection interval to actually leave the device.
 *
 * Without it the sequence the user sees is a percentage, then a black screen -
 * the phone is told nothing about a reboot it is about to lose the connection
 * to, and it reads exactly like a crash. 400 ms is two to four connection
 * intervals at the MTU this link negotiates, and it costs nothing: the image is
 * already verified and the boot pointer already moved, so nothing can be lost
 * by waiting. */
#define NEST_OTA_HTTP_REBOOT_GRACE_MS 400

/* ------------------------------------------------------------- module state */

static struct {
    char body[NEST_OTA_HTTP_MANIFEST_BUF]; /* 2048 B, .bss / internal DRAM */
    size_t len;
    bool truncated;
} s_manifest;

/* Rolling SHA-256 over the image bytes. PSA rather than mbedtls/sha256.h:
 * ESP-IDF v6 ships Mbed TLS 4.1, where the legacy streaming SHA headers are
 * gone and the PSA Crypto API is the supported surface. */
static psa_hash_operation_t s_hash_op;

static size_t s_downloaded_bytes;
static size_t s_last_log_bytes;
static bool s_hash_failed;

/* Progress publishing (0x04 path). s_publish_total is the manifest's declared
 * size - the denominator the phone should use. 0 means "unknown", in which case
 * only the byte counter is published and no percentage is implied. */
static uint32_t s_publish_total;
static size_t s_last_publish_bytes;
static uint8_t s_last_publish_pct;

/* ------------------------------------------------------------------ helpers */

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static bool hex_to_bytes(const char *hex, uint8_t *out, size_t out_len)
{
    if (!hex || strlen(hex) != out_len * 2U) {
        return false;
    }
    for (size_t i = 0; i < out_len; i++) {
        int hi = hex_val(hex[i * 2U]);
        int lo = hex_val(hex[i * 2U + 1U]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

/* Locate `"key"` : and return a pointer to the first byte of its value.
 *
 * Hand-rolled instead of cJSON, same call the butterfly made: the payload has a
 * fixed, flat shape written by our own release pipeline and only five scalar
 * fields are needed, so a JSON component would be a new dependency (AGENTS §10
 * rule 8) bought for nothing. Whitespace around the colon is tolerated because
 * scripts/sign_ota.py pretty-prints (json.dumps(indent=2)).
 *
 * Returns NULL when the key or the colon is missing - every caller turns that
 * into "this manifest is unusable", never into "skip the check". */
static const char *json_value(const char *body, const char *key)
{
    char needle[32];
    int written = snprintf(needle, sizeof(needle), "\"%s\"", key);
    if (written <= 0 || (size_t)written >= sizeof(needle)) {
        return NULL;
    }

    const char *p = strstr(body, needle);
    if (!p) {
        return NULL;
    }
    p += (size_t)written;

    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        p++;
    }
    if (*p != ':') {
        return NULL;
    }
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        p++;
    }
    return p;
}

static bool json_string(const char *body, const char *key, char *out, size_t out_len)
{
    const char *p = json_value(body, key);
    if (!p || *p != '"') {
        return false;
    }
    p++;

    const char *end = strchr(p, '"');
    if (!end) {
        return false;
    }
    size_t n = (size_t)(end - p);
    if (n == 0 || n >= out_len) {
        return false;
    }
    memcpy(out, p, n);
    out[n] = '\0';
    return true;
}

static bool json_uint(const char *body, const char *key, size_t *out)
{
    const char *p = json_value(body, key);
    if (!p || *p < '0' || *p > '9') {
        return false;
    }
    *out = (size_t)strtoul(p, NULL, 10);
    return true;
}

/* Accept both encodings on purpose: the M3-3 manifest in the tech doc specifies
 * base64, while scripts/sign_ota.py (unchanged - it is shared with the BLE
 * path) emits hex. DER always starts with 0x30 (SEQUENCE), which is what tells
 * a hex string from a base64 one without guessing from the alphabet (a
 * 96-character all-hex base64 string is legal, so length/charset alone is not
 * decisive). */
static bool decode_signature(const char *text, uint8_t *out, size_t cap, size_t *len_out)
{
    size_t n = strlen(text);

    if (n >= 2U && (n % 2U) == 0U && (n / 2U) <= cap) {
        bool all_hex = true;
        for (size_t i = 0; i < n; i++) {
            if (hex_val(text[i]) < 0) {
                all_hex = false;
                break;
            }
        }
        size_t bytes = n / 2U;
        if (all_hex && bytes <= NEST_OTA_HTTP_SIG_MAX && hex_to_bytes(text, out, bytes) &&
            out[0] == 0x30) {
            *len_out = bytes;
            return true;
        }
    }

    size_t decoded = 0;
    if (mbedtls_base64_decode(out, cap, &decoded, (const unsigned char *)text, n) != 0) {
        return false;
    }
    if (decoded < 8U || decoded > cap || out[0] != 0x30) {
        return false;
    }
    *len_out = decoded;
    return true;
}

/* A relative `image` is resolved against the manifest's own directory, falling
 * back to an absolute URL if the pipeline ever puts one there. */
static bool build_image_url(const char *manifest_url, const char *image, char *out, size_t cap)
{
    if (!manifest_url || !image || !out || cap == 0U) {
        return false;
    }

    if (strncmp(image, "https://", 8) == 0 || strncmp(image, "http://", 7) == 0) {
        size_t n = strlen(image);
        if (n >= cap) {
            return false;
        }
        memcpy(out, image, n + 1U);
        return true;
    }

    const char *slash = strrchr(manifest_url, '/');
    if (!slash) {
        return false;
    }
    size_t base = (size_t)(slash - manifest_url) + 1U; /* keep the '/' */
    size_t image_len = strlen(image);
    if (base + image_len >= cap) {
        return false;
    }
    memcpy(out, manifest_url, base);
    memcpy(out + base, image, image_len + 1U);
    return true;
}

/* Point the boot partition back at what is still running.
 *
 * esp_https_ota() has already written otadata by the time it returns OK, so an
 * image the manifest disowns is only harmless if the pointer is moved back
 * before the next reset. The rejected slot is not erased here - the next
 * attempt's esp_ota_begin() overwrites it - which keeps a failed update to one
 * wasted download instead of a half-erased partition. */
static void revert_boot_partition(const esp_partition_t *running)
{
    if (!running) {
        ESP_LOGE(TAG, "no running partition to revert to");
        return;
    }
    esp_err_t err = esp_ota_set_boot_partition(running);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "revert to %s FAILED: %s", running->label, esp_err_to_name(err));
    } else {
        ESP_LOGE(TAG, "boot pointer reverted to %s", running->label);
    }
}

/* ------------------------------------------------------------ manifest GET */

static esp_err_t manifest_http_event_handler(esp_http_client_event_t *event)
{
    if (!event || event->event_id != HTTP_EVENT_ON_DATA || !event->data || event->data_len <= 0) {
        return ESP_OK;
    }

    size_t room = sizeof(s_manifest.body) - 1U - s_manifest.len;
    size_t n = (size_t)event->data_len;
    if (n > room) {
        n = room;
        s_manifest.truncated = true;
    }
    memcpy(s_manifest.body + s_manifest.len, event->data, n);
    s_manifest.len += n;
    s_manifest.body[s_manifest.len] = '\0';
    return ESP_OK;
}

static esp_err_t manifest_fetch(const char *url)
{
    s_manifest.len = 0;
    s_manifest.truncated = false;
    s_manifest.body[0] = '\0';

    esp_http_client_config_t config = {
        .url = url,
        .timeout_ms = CONFIG_PAPILLON_NEST_OTA_HTTP_TIMEOUT_MS,
        .buffer_size = 1024,
        .keep_alive_enable = false,
        .event_handler = manifest_http_event_handler,
#if CONFIG_PAPILLON_NEST_OTA_TLS_BUNDLE
        /* Verify the server against the bundled public CA set. Without this (or
         * a pinned cert) mbedtls runs with authmode = VERIFY_NONE and anything
         * able to answer the DNS name can serve a replacement manifest. */
        .crt_bundle_attach = esp_crt_bundle_attach,
#endif
    };

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t ret = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (ret != ESP_OK) {
        return ret;
    }
    if (status != 200) {
        ESP_LOGW(TAG, "manifest request returned HTTP %d", status);
        return ESP_ERR_INVALID_RESPONSE;
    }
    /* A truncated manifest is refused, not truncated-and-parsed: every field we
     * would read past the cut is exactly the one that decides whether the image
     * is acceptable. */
    if (s_manifest.truncated) {
        ESP_LOGE(TAG, "manifest larger than %u B - refusing it", (unsigned)sizeof(s_manifest.body));
        return ESP_ERR_INVALID_SIZE;
    }
    return ESP_OK;
}

/* Pull the five fields out of the fetched manifest. Every failure is hard:
 * unlike the butterfly (whose manifest is a best-effort digest hint), here the
 * manifest *is* the trust anchor, so "could not parse" must never degrade into
 * "update anyway". */
static esp_err_t manifest_read(char *version, size_t version_len, char *image, size_t image_len,
                               uint8_t sha_out[NEST_OTA_HTTP_SHA256_BYTES], uint8_t *sig_out,
                               size_t sig_cap, size_t *sig_len_out, size_t *size_out)
{
    ESP_LOGI(TAG, "fetching manifest from %s", CONFIG_PAPILLON_NEST_OTA_MANIFEST_URL);
    esp_err_t err = manifest_fetch(CONFIG_PAPILLON_NEST_OTA_MANIFEST_URL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "manifest fetch failed: %s", esp_err_to_name(err));
        return err;
    }

    if (!json_string(s_manifest.body, "version", version, version_len)) {
        ESP_LOGE(TAG, "manifest has no usable \"version\"");
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (!json_string(s_manifest.body, "image", image, image_len)) {
        ESP_LOGE(TAG, "manifest has no usable \"image\"");
        return ESP_ERR_INVALID_RESPONSE;
    }

    char sha_hex[NEST_OTA_HTTP_SHA256_HEX + 1U];
    if (!json_string(s_manifest.body, "sha256", sha_hex, sizeof(sha_hex))) {
        ESP_LOGE(TAG, "manifest has no usable \"sha256\"");
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (!hex_to_bytes(sha_hex, sha_out, NEST_OTA_HTTP_SHA256_BYTES)) {
        ESP_LOGE(TAG, "manifest sha256 malformed (%u chars)", (unsigned)strlen(sha_hex));
        return ESP_ERR_INVALID_RESPONSE;
    }

    /* hex DER is 144 chars, base64 is 96 - 2 bytes per output byte covers both. */
    char sig_text[NEST_OTA_HTTP_SIG_MAX * 2U + 1U];
    if (!json_string(s_manifest.body, "sig", sig_text, sizeof(sig_text))) {
        ESP_LOGE(TAG, "manifest has no usable \"sig\"");
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (!decode_signature(sig_text, sig_out, sig_cap, sig_len_out)) {
        ESP_LOGE(TAG, "manifest sig is neither hex nor base64 DER (%u chars)",
                 (unsigned)strlen(sig_text));
        return ESP_ERR_INVALID_RESPONSE;
    }

    /* M3-3 names it `size`; scripts/sign_ota.py emits `total_size`. Absent is a
     * warning rather than an error because the digest already pins the bytes -
     * the size is a second, cheaper opinion, not a security boundary. */
    if (!json_uint(s_manifest.body, "size", size_out) &&
        !json_uint(s_manifest.body, "total_size", size_out)) {
        ESP_LOGW(TAG, "manifest carries no image size - cross-check disabled");
        *size_out = 0;
    }

    ESP_LOGI(TAG, "manifest: version=%s image=%s size=%u sig=%u B", version, image,
             (unsigned)*size_out, (unsigned)*sig_len_out);
    return ESP_OK;
}

/* --------------------------------------------------------------- download */

/* Hand the byte counters to nest_ota (which owns the status packet) when enough
 * has changed to be worth a BLE connection event.
 *
 * What is NOT written here: s_state. On this path the state byte stays IDLE on
 * purpose - see nest_ota_set_progress() - so the phone must key its phases off
 * `error` plus its own deadline, not off a state this flow never drives. */
static void publish_progress(void)
{
    uint32_t total = s_publish_total;
    uint8_t pct = 0;
    if (total > 0) {
        uint32_t p = (uint32_t)((s_downloaded_bytes * 100U) / total);
        pct = (uint8_t)(p > 100U ? 100U : p);
    }

    bool by_bytes = (s_downloaded_bytes - s_last_publish_bytes) >= NEST_OTA_HTTP_PUBLISH_STEP;
    bool by_pct = (int)pct - (int)s_last_publish_pct >= NEST_OTA_HTTP_PUBLISH_PCT;
    if (!by_bytes && !by_pct) {
        return;
    }
    s_last_publish_bytes = s_downloaded_bytes;
    s_last_publish_pct = pct;
    nest_ota_set_progress((uint32_t)s_downloaded_bytes, total);
}

/* Publish the counters unconditionally.
 *
 * The throttle above is the right thing during the download and the wrong thing
 * at the end of it: its step is 256 KB / 2%, so the last few chunks of a 2.8 MB
 * image almost never reach a new step and the final sample is never sent. The
 * percentage the phone is left looking at is then not "where the download is"
 * but "where the last published step happened to be" - a number that stops
 * moving while the device has already gone on to verify and flash. Called once
 * after esp_https_ota() returns (success or failure) so the last byte count is
 * always the true one. */
static void publish_progress_final(void)
{
    uint32_t total = s_publish_total;
    nest_ota_set_progress((uint32_t)s_downloaded_bytes, total);
    s_last_publish_bytes = s_downloaded_bytes;
    if (total > 0) {
        uint32_t p = (uint32_t)((s_downloaded_bytes * 100U) / total);
        s_last_publish_pct = (uint8_t)(p > 100U ? 100U : p);
    }
}

/* Hashes the image bytes as they stream past.
 *
 * HTTP_EVENT_ON_DATA is the only place the raw image is observable:
 * esp_https_ota() feeds each chunk straight into esp_ota_write() and never
 * exposes the buffer afterwards.
 *
 * There is deliberately NO work in HTTP_EVENT_ON_FINISH. In ESP-IDF v6.0.2
 * esp_https_ota_perform() reads the body with esp_http_client_read(), which
 * dispatches ON_DATA per chunk but never dispatches ON_FINISH (that only fires
 * from the esp_http_client_perform() path) - so a digest finalized there would
 * never be finalized at all. The finalize therefore happens after
 * esp_https_ota() returns, which also means it runs after esp_ota_end() and
 * before the caller restarts, exactly where the boot pointer can still be
 * reverted. */
static esp_err_t ota_http_event_handler(esp_http_client_event_t *event)
{
    if (!event) {
        return ESP_OK;
    }

    switch (event->event_id) {
    case HTTP_EVENT_ON_CONNECTED:
        ESP_LOGI(TAG, "http connected");
        break;
    case HTTP_EVENT_ON_DATA:
        if (event->data && event->data_len > 0) {
            psa_status_t pst =
                psa_hash_update(&s_hash_op, (const uint8_t *)event->data, (size_t)event->data_len);
            if (pst != PSA_SUCCESS) {
                /* Remembered, not fatal here: the handler cannot fail the
                 * download, but a hash that stopped updating must never be
                 * allowed to "pass" the comparison below. */
                s_hash_failed = true;
                ESP_LOGE(TAG, "sha256 update failed (%d) - image will be rejected", (int)pst);
            }
            s_downloaded_bytes += (size_t)event->data_len;
            if (s_downloaded_bytes - s_last_log_bytes >= NEST_OTA_HTTP_PROGRESS_STEP) {
                s_last_log_bytes = s_downloaded_bytes;
                ESP_LOGI(TAG, "downloaded %u B", (unsigned)s_downloaded_bytes);
            }
            publish_progress();
        }
        break;
    case HTTP_EVENT_ERROR:
        ESP_LOGE(TAG, "http transport error");
        break;
    case HTTP_EVENT_DISCONNECTED:
        ESP_LOGI(TAG, "http disconnected");
        break;
    default:
        break;
    }
    return ESP_OK;
}

/* --------------------------------------------------------------- public API */

bool nest_ota_http_configured(void)
{
    return CONFIG_PAPILLON_NEST_OTA_MANIFEST_URL[0] != '\0';
}

esp_err_t nest_ota_http_start(void)
{
    if (!nest_ota_http_configured()) {
        ESP_LOGE(TAG, "no manifest URL compiled in - Wi-Fi OTA is disabled");
        return ESP_ERR_INVALID_STATE;
    }

    /* Announced before the first byte of work, and before every refusal below.
     * The phase is what makes a failed attempt visible at all: the byte counters
     * never move on a manifest that would not parse, so without this the device
     * looks idle while it is rejecting an upgrade. */
    nest_ota_set_phase(NEST_OTA_PHASE_DOWNLOAD);

    /* Free the numbers before touching anything. The contiguity pre-check has
     * already happened in the caller (before this task's stack was carved out);
     * what these three lines add is the state *after* the stack and the http
     * client exist, which is what the thresholds get validated against. */
    size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    size_t free_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    ESP_LOGI(TAG, "heap before download: internal free=%u B, largest internal block=%u B, psram free=%u B",
             (unsigned)free_internal, (unsigned)largest,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    /* LCD flush headroom, same rule the BLE direct-push path enforces in
     * nest_ota_begin() - this path does not go through it (esp_https_ota owns the
     * write side here), so the guard has to be repeated or Wi-Fi OTA would be
     * the one way left to start a download with no bounce-buffer headroom.
     * A failed bounce allocation is a dropped frame, i.e. a torn screen for the
     * whole download; refusing is the better failure. See nest_dma_budget.h.
     *
     * Note MALLOC_CAP_DMA: the plain MALLOC_CAP_INTERNAL number logged above is
     * not the pool a flush allocates from and can read much higher. */
    const size_t lcd_budget = NEST_LCD_FLUSH_DMA_BUDGET_BYTES;
    const size_t lcd_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (lcd_largest < lcd_budget) {
        ESP_LOGE(TAG, "refused: LCD flush needs %u B contiguous internal DMA, largest is %u B",
                 (unsigned)lcd_budget, (unsigned)lcd_largest);
        nest_ota_set_errcode(NEST_OTA_ERRCODE_LCD_DMA);
        return NEST_OTA_ERR_LCD_DMA;
    }
    if (lcd_largest < lcd_budget + NEST_LCD_FLUSH_DMA_MARGIN_BYTES) {
        ESP_LOGW(TAG, "tight headroom: LCD flush budget %u B, largest internal DMA block %u B "
                      "(wanted >= %u B)", (unsigned)lcd_budget, (unsigned)lcd_largest,
                 (unsigned)(lcd_budget + NEST_LCD_FLUSH_DMA_MARGIN_BYTES));
    }

    ESP_LOGI(TAG, "LCD flush headroom: largest internal DMA block %u B (budget %u B)",
             (unsigned)lcd_largest, (unsigned)lcd_budget);

    char version[32] = { 0 };
    char image[NEST_OTA_HTTP_IMAGE_MAX] = { 0 };
    uint8_t expected_sha[NEST_OTA_HTTP_SHA256_BYTES] = { 0 };
    uint8_t sig[NEST_OTA_HTTP_SIG_MAX] = { 0 };
    size_t sig_len = 0;
    size_t expected_size = 0;

    esp_err_t err = manifest_read(version, sizeof(version), image, sizeof(image), expected_sha, sig,
                                  sizeof(sig), &sig_len, &expected_size);
    if (err != ESP_OK) {
        return err;
    }

    /* Soft anti-rollback, same predicate the BLE path uses so both transports
     * agree on what "newer" means (nest_ota.c owns the semver comparison). */
    if (!nest_ota_version_acceptable(version)) {
        ESP_LOGE(TAG, "manifest version %s is not newer than the running one - refused", version);
        return NEST_OTA_ERR_ROLLBACK;
    }

    /* Signature first, download second.
     *
     * The signature covers the manifest's sha256, not the image, so it can be
     * checked before a single image byte is fetched: a forged or corrupted
     * manifest then costs one 300-byte request instead of a 3 MB download. The
     * rolling digest afterwards is compared against a digest that is already
     * known to be ours. Together they mean a compromised host or DNS cannot
     * install anything - it can only serve bytes that hash to the released
     * image. */
    if (!nest_ota_verify_signature(expected_sha, sig, sig_len)) {
        ESP_LOGE(TAG, "manifest signature rejected (sig_len=%u)", (unsigned)sig_len);
        return NEST_OTA_ERR_SIG;
    }

    const esp_partition_t *running = esp_ota_get_running_partition();
    if (running) {
        ESP_LOGI(TAG, "running partition: %s @ 0x%lx", running->label, (unsigned long)running->address);
    }

    const esp_partition_t *update = esp_ota_get_next_update_partition(NULL);
    if (!update) {
        ESP_LOGE(TAG, "no free OTA slot - cannot update");
        return ESP_ERR_NOT_FOUND;
    }
    if (expected_size != 0U && expected_size > update->size) {
        ESP_LOGE(TAG, "image %u B exceeds the %u B slot", (unsigned)expected_size,
                 (unsigned)update->size);
        return NEST_OTA_ERR_TOO_BIG;
    }
    ESP_LOGI(TAG, "update target: %s @ 0x%lx (%u B)", update->label,
             (unsigned long)update->address, (unsigned)update->size);

    char url[NEST_OTA_HTTP_URL_MAX];
    if (!build_image_url(CONFIG_PAPILLON_NEST_OTA_MANIFEST_URL, image, url, sizeof(url))) {
        ESP_LOGE(TAG, "cannot resolve image \"%s\" against the manifest URL", image);
        return ESP_ERR_INVALID_ARG;
    }
    ESP_LOGI(TAG, "downloading %s", url);

    /* Arm the digest before the first byte arrives. psa_crypto_init() is
     * idempotent. Any failure here is fatal, NOT a "carry on unverified" case
     * like the butterfly's optional digest: with a required signature the
     * digest is the only thing binding the bytes to it. */
    s_downloaded_bytes = 0;
    s_last_log_bytes = 0;
    s_hash_failed = false;
    /* Throttle state for this attempt only. The published counters in nest_ota
     * are reset by the trigger (nest_wifi_prov_request_wifi_ota) and never by
     * the end of a run: the last packet of a failed attempt must still show how
     * far it got. */
    s_publish_total = (uint32_t)expected_size;
    s_last_publish_bytes = 0;
    s_last_publish_pct = 0;

    psa_status_t pst = psa_crypto_init();
    if (pst == PSA_SUCCESS) {
        /* Mbed TLS 4.x defines this as a compound literal ({ 0, { 0 } }), which
         * needs the explicit cast to be assignable in C. */
        s_hash_op = (psa_hash_operation_t)PSA_HASH_OPERATION_INIT;
        pst = psa_hash_setup(&s_hash_op, PSA_ALG_SHA_256);
    }
    if (pst != PSA_SUCCESS) {
        ESP_LOGE(TAG, "cannot start sha256 (%d) - refusing to download", (int)pst);
        return ESP_FAIL;
    }

    esp_http_client_config_t http_config = {
        .url = url,
        .timeout_ms = CONFIG_PAPILLON_NEST_OTA_HTTP_TIMEOUT_MS,
        .buffer_size = 4096,
        .keep_alive_enable = true,
        .event_handler = ota_http_event_handler,
#if CONFIG_PAPILLON_NEST_OTA_TLS_BUNDLE
        .crt_bundle_attach = esp_crt_bundle_attach,
#endif
    };

    esp_https_ota_config_t ota_config = {
        .http_config = &http_config,
    };

    esp_err_t ret = esp_https_ota(&ota_config);

    /* The bytes have stopped arriving; everything from here is digest, flash and
     * reboot, none of which moves a byte counter. Publish the true final count
     * and name the phase, so a phone watching the percentage sees it complete
     * and then sees WHAT the device is busy with instead of a frozen number. */
    publish_progress_final();
    nest_ota_set_phase(NEST_OTA_PHASE_VERIFY);

    /* Turn the 6 KB stack estimate in nest_wifi_prov.c into a measurement
     * (StackType_t is 1 byte on xtensa, so this is bytes). Only the current
     * task's water mark is observable, and this is the only point where the
     * download task still exists - a successful update reboots. */
    ESP_LOGI(TAG, "download task stack: %u B still free at the water mark",
             (unsigned)uxTaskGetStackHighWaterMark(NULL));

    uint8_t actual_sha[NEST_OTA_HTTP_SHA256_BYTES] = { 0 };
    size_t actual_len = 0;
    pst = psa_hash_finish(&s_hash_op, actual_sha, sizeof(actual_sha), &actual_len);

    if (ret != ESP_OK) {
        /* esp_https_ota() aborts its own handle on failure and only moves the
         * boot pointer on success, so nothing has to be undone here. */
        ESP_LOGE(TAG, "download failed after %u B: %s (0x%x), boot pointer untouched",
                 (unsigned)s_downloaded_bytes, esp_err_to_name(ret), ret);
        return ret;
    }

    bool digest_ok = !s_hash_failed && pst == PSA_SUCCESS && actual_len == sizeof(expected_sha) &&
                     memcmp(actual_sha, expected_sha, sizeof(expected_sha)) == 0;
    bool size_ok = expected_size == 0U || s_downloaded_bytes == expected_size;

    if (!digest_ok || !size_ok) {
        ESP_LOGE(TAG, "image rejected after %u B: digest %s, size %s (%u/%u)",
                 (unsigned)s_downloaded_bytes, digest_ok ? "ok" : "MISMATCH",
                 size_ok ? "ok" : "MISMATCH", (unsigned)s_downloaded_bytes, (unsigned)expected_size);
        if (digest_ok) {
            ESP_LOGE(TAG, "  expected sha256 %02x%02x%02x%02x...", expected_sha[0], expected_sha[1],
                     expected_sha[2], expected_sha[3]);
        } else if (pst == PSA_SUCCESS && actual_len == sizeof(actual_sha)) {
            ESP_LOGE(TAG, "  expected %02x%02x%02x%02x... actual %02x%02x%02x%02x...",
                     expected_sha[0], expected_sha[1], expected_sha[2], expected_sha[3],
                     actual_sha[0], actual_sha[1], actual_sha[2], actual_sha[3]);
        }
        revert_boot_partition(running);
        return ESP_ERR_INVALID_CRC;
    }

    ESP_LOGI(TAG, "image verified: %u B, sha256 %02x%02x%02x%02x..., signature ok",
             (unsigned)s_downloaded_bytes, actual_sha[0], actual_sha[1], actual_sha[2], actual_sha[3]);

    /* esp_https_ota() closes its own handle and sets the boot pointer before it
     * returns, so COMMIT here reports a fact rather than starting a step. It is
     * still worth reporting separately from VERIFY: those are the two places an
     * upgrade can fail after the bytes are in, and a phone that can tell them
     * apart can say which one went wrong. */
    nest_ota_set_phase(NEST_OTA_PHASE_COMMIT);

    /* Deliberately NOT esp_ota_mark_app_valid_cancel_rollback(): the new image
     * marks itself valid after its own first-boot self-test, otherwise a new
     * image that panics would be committed rather than rolled back. */
    ESP_LOGI(TAG, "restarting into the new firmware (min free heap %u B)",
             (unsigned)esp_get_minimum_free_heap_size());

    nest_ota_set_phase(NEST_OTA_PHASE_REBOOT);
    vTaskDelay(pdMS_TO_TICKS(NEST_OTA_HTTP_REBOOT_GRACE_MS));
    esp_restart();

    /* esp_restart() does not return; this keeps the compiler happy. */
    return ESP_OK;
}
