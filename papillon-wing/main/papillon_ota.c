#include "papillon_ota.h"

#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "sdkconfig.h"

static const char *TAG = "papillon_ota";

bool papillon_ota_configured(void)
{
    return CONFIG_PAPILLON_OTA_URL[0] != '\0';
}

esp_err_t papillon_ota_start(const char *url)
{
    if (!url || url[0] == '\0') {
        ESP_LOGE(TAG, "OTA URL not configured, abort");
        return ESP_ERR_INVALID_ARG;
    }

    const esp_partition_t *running = esp_ota_get_running_partition();
    if (running) {
        ESP_LOGI(TAG, "running partition: %s @ 0x%lx", running->label, (unsigned long)running->address);
    }

    ESP_LOGI(TAG, "starting OTA download from %s", url);

    /* cert_pem is left NULL: the TLS link is still encrypted, but the server
     * identity is not verified (mbedtls authmode = VERIFY_NONE). This is the
     * development default; for production embed the CA and set cert_pem. */
    esp_http_client_config_t http_config = {
        .url = url,
        .timeout_ms = CONFIG_PAPILLON_OTA_HTTP_TIMEOUT_MS,
        .buffer_size = 4096,
        .keep_alive_enable = true,
    };

    esp_https_ota_config_t ota_config = {
        .http_config = &http_config,
    };

    esp_err_t ret = esp_https_ota(&ota_config);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "OTA complete, restarting into new firmware");
        esp_restart();
        /* esp_restart() is noreturn; this line is unreachable. */
        return ESP_OK;
    }

    if (ret == ESP_ERR_OTA_VALIDATE_FAILED) {
        ESP_LOGE(TAG, "image validation failed, device not updated");
    } else {
        ESP_LOGE(TAG, "OTA failed: %s (0x%x)", esp_err_to_name(ret), ret);
    }
    return ret;
}
