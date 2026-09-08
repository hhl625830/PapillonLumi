#include "papillon_ota.h"

#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "papillon_pm.h"
#include "papillon_flash_guard.h"
#include "sdkconfig.h"

#if CONFIG_PAPILLON_OTA_TLS_BUNDLE
#include "esp_crt_bundle.h"
#endif

static const char *TAG = "papillon_ota";
static size_t s_ota_downloaded_bytes;
static size_t s_ota_last_logged_bytes;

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
        if (s_ota_downloaded_bytes - s_ota_last_logged_bytes >= 128 * 1024) {
            s_ota_last_logged_bytes = s_ota_downloaded_bytes;
            ESP_LOGI(TAG, "HTTP download progress: %lu B", (unsigned long)s_ota_downloaded_bytes);
        }
        break;
    case HTTP_EVENT_ON_FINISH:
        ESP_LOGI(TAG, "HTTP response finished: %lu B", (unsigned long)s_ota_downloaded_bytes);
        break;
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

#if CONFIG_PAPILLON_OTA_TLS_EMBEDDED_CA
/* main/certs/ca_cert.pem, embedded by CMakeLists.txt when
 * PAPILLON_OTA_TLS_EMBEDDED_CA is selected. */
extern const uint8_t ca_cert_pem_start[] asm("_binary_ca_cert_pem_start");
extern const uint8_t ca_cert_pem_end[] asm("_binary_ca_cert_pem_end");
#endif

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

    ESP_LOGI(TAG, "starting OTA download from %s", url);
    s_ota_downloaded_bytes = 0;
    s_ota_last_logged_bytes = 0;

    /* Hold the chip awake for the whole Wi-Fi + TLS + image write sequence.
     * Light sleep here would either stall the TCP state machine or corrupt
     * the OTA partition being written. */
    papillon_pm_ota_acquire();

    esp_err_t flash_guard_ret = papillon_flash_guard_acquire(portMAX_DELAY);
    if (flash_guard_ret != ESP_OK) {
        papillon_pm_ota_release();
        return flash_guard_ret;
    }

    esp_http_client_config_t http_config = {
        .url = url,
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
    if (ret == ESP_OK) {
        papillon_flash_guard_release();
        ESP_LOGI(TAG, "OTA complete (%lu B free heap low-water mark), restarting into new firmware",
                 (unsigned long)esp_get_minimum_free_heap_size());
        esp_restart();
        /* esp_restart() is noreturn; this line is unreachable. */
        return ESP_OK;
    }

    if (ret == ESP_ERR_OTA_VALIDATE_FAILED) {
        ESP_LOGE(TAG, "image validation failed, device not updated");
    } else {
        ESP_LOGE(TAG, "OTA failed: %s (0x%x)", esp_err_to_name(ret), ret);
    }

    papillon_flash_guard_release();
    papillon_pm_ota_release();
    return ret;
}
