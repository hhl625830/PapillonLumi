#include "papillon_ota.h"

#include <stdio.h>
#include <string.h>

#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "papillon_pm.h"
#include "papillon_flash_guard.h"
#include "psa/crypto.h"
#include "sdkconfig.h"

#if CONFIG_PAPILLON_OTA_TLS_BUNDLE
#include "esp_crt_bundle.h"
#endif

/* A Kconfig-gated macro needs an #ifndef fallback: an undefined macro inside
 * `#if !CONFIG_X` evaluates to 0, `!0` is true, and the feature would silently
 * compile itself out on a build where this Kconfig entry does not exist. */
#ifndef CONFIG_PAPILLON_OTA_VERIFY_SHA256
#define CONFIG_PAPILLON_OTA_VERIFY_SHA256 0
#endif

static const char *TAG = "papillon_ota";
static size_t s_ota_downloaded_bytes;
static size_t s_ota_last_logged_bytes;

#if CONFIG_PAPILLON_OTA_TLS_EMBEDDED_CA
/* main/certs/ca_cert.pem, embedded by CMakeLists.txt when
 * PAPILLON_OTA_TLS_EMBEDDED_CA is selected. */
extern const uint8_t ca_cert_pem_start[] asm("_binary_ca_cert_pem_start");
extern const uint8_t ca_cert_pem_end[] asm("_binary_ca_cert_pem_end");
#endif

/* ========================================================================
 * Integrity check against the release manifest
 *
 * esp_https_ota() validates what it downloads with the ESP-IDF image
 * checksum. That only proves the bytes form a well-formed image — it says
 * nothing about *which* image they are. The manifest's sha256 is the only
 * binding between "the server calls this version N" and "this is what we just
 * flashed", and until this existed nothing on the device compared it.
 *
 * Consequence that motivated it: with the firmware downloaded from a
 * fixed-name cloud object, an upload in flight (bin replaced, manifest still
 * the old one) hands a device an image that does not match the manifest it
 * was told about. Nothing fails — the wrong build just installs silently.
 *
 * This sits on the bricking path, so the policy is deliberately asymmetric:
 * every failure to *obtain* the expected digest degrades to "no verification"
 * and lets the update proceed; only a digest that was successfully obtained
 * and then did not match aborts. A flaky TLS handshake must not be able to
 * block firmware updates.
 * ====================================================================== */

#define OTA_SHA256_HEX_CHARS 64
#define OTA_SHA256_BYTES     32
#define OTA_MANIFEST_BUF     2048
#define OTA_MANIFEST_TIMEOUT_MS 10000

static bool     s_expect_digest_set;
static uint8_t  s_expect_digest[OTA_SHA256_BYTES];
static bool     s_digest_mismatch;
/* Streaming hash over the image bytes. PSA rather than mbedtls/sha256.h:
 * ESP-IDF v6 ships Mbed TLS 4.1, where the legacy one-shot/streaming SHA
 * headers were removed and the PSA Crypto API is the supported surface. */
static psa_hash_operation_t s_hash_op;

/* Collects the manifest JSON body. Kept as a file-static rather than passed
 * through event->user_data so the two HTTP handlers stay distinguishable by
 * signature alone. */
typedef struct {
    char   body[OTA_MANIFEST_BUF];
    size_t len;
    bool   truncated;
} manifest_buf_t;

static manifest_buf_t s_manifest_buf;

static esp_err_t manifest_http_event_handler(esp_http_client_event_t *event)
{
    if (!event || event->event_id != HTTP_EVENT_ON_DATA) {
        return ESP_OK;
    }
    if (!event->data || event->data_len <= 0) {
        return ESP_OK;
    }

    size_t room = sizeof(s_manifest_buf.body) - 1U - s_manifest_buf.len;
    size_t n = (size_t)event->data_len;
    if (n > room) {
        n = room;
        s_manifest_buf.truncated = true;
    }
    memcpy(s_manifest_buf.body + s_manifest_buf.len, event->data, n);
    s_manifest_buf.len += n;
    s_manifest_buf.body[s_manifest_buf.len] = '\0';
    return ESP_OK;
}

/* Pull one string field out of the cloud function's JSON reply.
 *
 * Hand-rolled rather than pulling in cJSON: the payload is produced by our
 * own function with a fixed shape, and only two flat string fields are
 * needed. The "no field found" path is what makes this safe — a malformed or
 * error reply simply leaves the digest unset, which disables verification
 * instead of failing the update. */
static bool extract_json_string(const char *body, const char *key, char *out, size_t out_len)
{
    char needle[32];
    int written = snprintf(needle, sizeof(needle), "\"%s\":\"", key);
    if (written <= 0 || (size_t)written >= sizeof(needle)) {
        return false;
    }

    const char *p = strstr(body, needle);
    if (!p) {
        return false;
    }
    p += strlen(needle);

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

static bool hex_to_bytes(const char *hex, uint8_t *out, size_t out_len)
{
    if (strlen(hex) != out_len * 2U) {
        return false;
    }
    for (size_t i = 0; i < out_len; i++) {
        unsigned int byte = 0;
        if (sscanf(hex + i * 2U, "%2x", &byte) != 1) {
            return false;
        }
        out[i] = (uint8_t)byte;
    }
    return true;
}

/* CONFIG_PAPILLON_OTA_URL points at the download endpoint
 * (…/getFirmwareUrl?download=1). The JSON endpoint is the same path with the
 * download flag dropped — the cloud function branches on exactly that. */
static void build_manifest_url(const char *ota_url, char *out, size_t out_len)
{
    const char *query = strchr(ota_url, '?');
    size_t base = query ? (size_t)(query - ota_url) : strlen(ota_url);
    if (base >= out_len) {
        base = out_len - 1U;
    }
    memcpy(out, ota_url, base);
    out[base] = '\0';
}

static esp_err_t http_get_body(const char *url, int timeout_ms)
{
    s_manifest_buf.len = 0;
    s_manifest_buf.truncated = false;
    s_manifest_buf.body[0] = '\0';

    esp_http_client_config_t config = {
        .url = url,
        .timeout_ms = timeout_ms,
        .buffer_size = 1024,
        .keep_alive_enable = false,
        .event_handler = manifest_http_event_handler,
#if CONFIG_PAPILLON_OTA_TLS_BUNDLE
        .crt_bundle_attach = esp_crt_bundle_attach,
#elif CONFIG_PAPILLON_OTA_TLS_EMBEDDED_CA
        .cert_pem = (const char *)ca_cert_pem_start,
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
    return ESP_OK;
}

/* Ask the release manifest what we are about to install.
 *
 * On success `fw_url` holds the temporary download URL (2 h TTL) and the
 * expected digest is armed. On any failure the digest stays disarmed and
 * `fw_url` stays empty, which makes the caller fall back to the configured
 * download URL with verification off. */
static void fetch_expected_manifest(const char *ota_url, char *fw_url, size_t fw_url_len)
{
    char manifest_url[256];
    build_manifest_url(ota_url, manifest_url, sizeof(manifest_url));

    ESP_LOGI(TAG, "fetching release manifest from %s", manifest_url);
    if (http_get_body(manifest_url, OTA_MANIFEST_TIMEOUT_MS) != ESP_OK) {
        ESP_LOGW(TAG, "manifest fetch failed — sha256 verification disabled for this update");
        return;
    }
    if (s_manifest_buf.truncated) {
        ESP_LOGW(TAG, "manifest truncated at %u B", (unsigned)sizeof(s_manifest_buf.body));
    }

    char sha_hex[OTA_SHA256_HEX_CHARS + 1];
    sha_hex[0] = '\0';
    if (!extract_json_string(s_manifest_buf.body, "sha256", sha_hex, sizeof(sha_hex))) {
        ESP_LOGW(TAG, "manifest carries no usable sha256 — verification disabled");
        return;
    }
    if (!hex_to_bytes(sha_hex, s_expect_digest, sizeof(s_expect_digest))) {
        ESP_LOGW(TAG, "manifest sha256 malformed (%u chars) — verification disabled",
                 (unsigned)strlen(sha_hex));
        return;
    }
    s_expect_digest_set = true;

    /* The manifest's own URL is authoritative: a 302 would also work, but
     * following it here keeps the download and the digest describing the same
     * object, and lets the size be cross-checked.
     *
     * memcpy with an explicit bound rather than strncpy: a source of exactly
     * fw_url_len-1 characters would leave the destination unterminated, which
     * is -Werror=stringop-truncation (and a genuine truncation bug). */
    char url[256];
    if (extract_json_string(s_manifest_buf.body, "url", url, sizeof(url))) {
        size_t url_len = strlen(url);
        if (url_len >= fw_url_len) {
            ESP_LOGW(TAG, "manifest url is %u chars, exceeds the %u-byte buffer — ignored",
                     (unsigned)url_len, (unsigned)fw_url_len);
        } else {
            memcpy(fw_url, url, url_len + 1U);
        }
    }

    ESP_LOGI(TAG, "manifest digest armed: %02x%02x%02x%02x… (download url %s)",
             s_expect_digest[0], s_expect_digest[1], s_expect_digest[2], s_expect_digest[3],
             fw_url[0] ? "from manifest" : "from config");
}

/* Hashes the image bytes as they stream past.
 *
 * HTTP_EVENT_ON_DATA is the only place the raw image is observable:
 * esp_https_ota() feeds each chunk straight into esp_ota_write() and never
 * exposes the buffer afterwards. ON_FINISH fires when the body is complete
 * but *before* esp_https_ota() calls esp_ota_end()/esp_ota_set_boot_partition(),
 * which is what makes the mismatch flag in papillon_ota_start() actionable —
 * the boot pointer has not been moved yet at that point. */
static esp_err_t ota_http_event_handler(esp_http_client_event_t *event)
{
    if (!event) {
        return ESP_OK;
    }

    switch (event->event_id) {
    case HTTP_EVENT_ON_CONNECTED:
        ESP_LOGI(TAG, "HTTP connected");
        break;
    case HTTP_EVENT_HEADERS_SENT:
        ESP_LOGI(TAG, "HTTP headers sent");
        break;
    case HTTP_EVENT_ON_HEADER:
        ESP_LOGI(TAG, "HTTP header: %s: %s", event->header_key ? event->header_key : "", event->header_value ? event->header_value : "");
        break;
    case HTTP_EVENT_ON_DATA:
        s_ota_downloaded_bytes += event->data_len > 0 ? (size_t)event->data_len : 0;
        if (s_expect_digest_set && event->data && event->data_len > 0) {
            psa_hash_update(&s_hash_op, (const uint8_t *)event->data, (size_t)event->data_len);
        }
        if (s_ota_downloaded_bytes - s_ota_last_logged_bytes >= 128 * 1024) {
            s_ota_last_logged_bytes = s_ota_downloaded_bytes;
            ESP_LOGI(TAG, "HTTP download progress: %lu B", (unsigned long)s_ota_downloaded_bytes);
        }
        break;
    case HTTP_EVENT_ON_FINISH: {
        if (s_expect_digest_set) {
            unsigned char digest[OTA_SHA256_BYTES];
            size_t digest_len = 0;
            psa_status_t pst = psa_hash_finish(&s_hash_op, digest, sizeof(digest), &digest_len);

            if (pst != PSA_SUCCESS || digest_len != OTA_SHA256_BYTES) {
                ESP_LOGW(TAG, "hash finalize failed (%d) — image NOT verified", (int)pst);
            } else if (memcmp(digest, s_expect_digest, OTA_SHA256_BYTES) != 0) {
                s_digest_mismatch = true;
                ESP_LOGE(TAG, "sha256 MISMATCH after %lu B — image is not the released one",
                         (unsigned long)s_ota_downloaded_bytes);
                ESP_LOGE(TAG, "  expected %02x%02x%02x%02x…  actual %02x%02x%02x%02x…",
                         s_expect_digest[0], s_expect_digest[1], s_expect_digest[2], s_expect_digest[3],
                         digest[0], digest[1], digest[2], digest[3]);
            } else {
                ESP_LOGI(TAG, "sha256 verified against manifest (%lu B)",
                         (unsigned long)s_ota_downloaded_bytes);
            }
        } else {
            ESP_LOGW(TAG, "sha256 not verified (no manifest digest), %lu B downloaded",
                     (unsigned long)s_ota_downloaded_bytes);
        }
        ESP_LOGI(TAG, "HTTP response finished: %lu B", (unsigned long)s_ota_downloaded_bytes);
        break;
    }
    case HTTP_EVENT_DISCONNECTED:
        ESP_LOGI(TAG, "HTTP disconnected");
        break;
    case HTTP_EVENT_ERROR:
        ESP_LOGE(TAG, "HTTP transport error");
        break;
    default:
        break;
    }
    return ESP_OK;
}

bool papillon_ota_configured(void)
{
    return CONFIG_PAPILLON_OTA_URL[0] != '\0';
}

/* Warn loudly when an unverified or plaintext transport is configured: those
 * combinations are fine on the bench and indefensible in the field. */
static void log_transport_policy(const char *url)
{
    bool plaintext = url[0] == 'h' && url[1] == 't' && url[2] == 't' && url[3] == 'p' && url[4] == ':';

#if CONFIG_PAPILLON_OTA_TLS_INSECURE
    ESP_LOGW(TAG, "OTA server certificate verification is DISABLED (build config)");
#else
    if (plaintext) {
        ESP_LOGW(TAG, "OTA URL is plaintext http:// — server identity cannot be verified");
    }
#endif
}

esp_err_t papillon_ota_start(const char *url)
{
    if (!url || url[0] == '\0') {
        ESP_LOGE(TAG, "OTA URL not configured, abort");
        return ESP_ERR_INVALID_ARG;
    }

    log_transport_policy(url);

    const esp_partition_t *running = esp_ota_get_running_partition();
    if (running) {
        ESP_LOGI(TAG, "running partition: %s @ 0x%lx", running->label, (unsigned long)running->address);
    }

    const esp_partition_t *update = esp_ota_get_next_update_partition(NULL);
    if (!update) {
        ESP_LOGE(TAG, "no free OTA slot — cannot update");
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "update target: %s @ 0x%lx (%lu B)", update->label, (unsigned long)update->address,
             (unsigned long)update->size);

    /* Hold the chip awake for the whole Wi-Fi + TLS + image write sequence.
     * Light sleep here would either stall the TCP state machine or corrupt
     * the OTA partition being written. */
    papillon_pm_ota_acquire();

    s_ota_downloaded_bytes = 0;
    s_ota_last_logged_bytes = 0;
    s_expect_digest_set = false;
    s_digest_mismatch = false;

    char download_url[256];
    download_url[0] = '\0';

#if CONFIG_PAPILLON_OTA_VERIFY_SHA256
    /* Runs before the flash guard is taken: it touches no flash, and holding
     * the guard across a second TLS handshake would stall the flash-writing
     * paths for no reason. */
    fetch_expected_manifest(url, download_url, sizeof(download_url));
#else
    ESP_LOGW(TAG, "sha256 verification compiled out (CONFIG_PAPILLON_OTA_VERIFY_SHA256=n)");
#endif

    const char *download_from = download_url[0] ? download_url : url;
    ESP_LOGI(TAG, "starting OTA download from %s", download_from);

    /* Arm the digest before the first byte arrives. psa_crypto_init() is
     * idempotent, and every failure here only disables verification. */
    if (s_expect_digest_set) {
        psa_status_t pst = psa_crypto_init();
        if (pst == PSA_SUCCESS) {
            /* Mbed TLS 4.x defines this as a compound literal ({ 0, { 0 } }),
             * which needs the explicit cast to be assignable in C. */
            s_hash_op = (psa_hash_operation_t)PSA_HASH_OPERATION_INIT;
            pst = psa_hash_setup(&s_hash_op, PSA_ALG_SHA_256);
        }
        if (pst != PSA_SUCCESS) {
            ESP_LOGW(TAG, "cannot start sha256 (%d) — verification disabled", (int)pst);
            s_expect_digest_set = false;
        }
    }

    esp_err_t flash_guard_ret = papillon_flash_guard_acquire(portMAX_DELAY);
    if (flash_guard_ret != ESP_OK) {
        papillon_pm_ota_release();
        return flash_guard_ret;
    }

    esp_http_client_config_t http_config = {
        .url = download_from,
        .timeout_ms = CONFIG_PAPILLON_OTA_HTTP_TIMEOUT_MS,
        .buffer_size = 4096,
        .keep_alive_enable = true,
        .event_handler = ota_http_event_handler,
#if CONFIG_PAPILLON_OTA_TLS_BUNDLE
        /* Verify the server against the bundled public CA set. Without this
         * (or a cert_pem) mbedtls runs with authmode = VERIFY_NONE and any
         * machine able to answer the DNS name can serve a replacement image. */
        .crt_bundle_attach = esp_crt_bundle_attach,
#elif CONFIG_PAPILLON_OTA_TLS_EMBEDDED_CA
        .cert_pem = (const char *)ca_cert_pem_start,
#endif
    };

    esp_https_ota_config_t ota_config = {
        .http_config = &http_config,
    };

    esp_err_t ret = esp_https_ota(&ota_config);

    if (ret == ESP_OK && s_digest_mismatch) {
        /* esp_https_ota() has already selected the new slot. Point the boot
         * partition back at what we are running so the mismatch costs one
         * wasted download rather than an install. The slot will be rewritten
         * by the next update attempt. */
        if (running) {
            esp_err_t revert = esp_ota_set_boot_partition(running);
            ESP_LOGE(TAG, "boot reverted to %s (%s)", running->label, esp_err_to_name(revert));
        } else {
            ESP_LOGE(TAG, "no running partition to revert to");
        }
        ret = ESP_ERR_INVALID_CRC;
    }

    if (s_expect_digest_set) {
        psa_hash_abort(&s_hash_op);
    }

    if (ret == ESP_OK) {
        papillon_flash_guard_release();
        ESP_LOGI(TAG, "OTA complete (%lu B free heap low-water mark), restarting into new firmware",
                 (unsigned long)esp_get_minimum_free_heap_size());
        esp_restart();
        /* esp_restart() is noreturn; this line is unreachable. */
        return ESP_OK;
    }

    if (ret == ESP_ERR_INVALID_CRC) {
        ESP_LOGE(TAG, "image did not match the release manifest, device not updated");
    } else if (ret == ESP_ERR_OTA_VALIDATE_FAILED) {
        ESP_LOGE(TAG, "image validation failed, device not updated");
    } else {
        ESP_LOGE(TAG, "OTA failed: %s (0x%x)", esp_err_to_name(ret), ret);
    }

    papillon_flash_guard_release();
    papillon_pm_ota_release();
    return ret;
}
