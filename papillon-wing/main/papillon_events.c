/* Papillon event bus implementation. */

#include "papillon_events.h"

#include "esp_event.h"
#include "esp_netif.h"

ESP_EVENT_DEFINE_BASE(PAPILLON_EVENT_BASE);

esp_err_t papillon_events_init(void)
{
    /* Initialize the shared network stack once during application startup.
     * The event loop is also owned by this module so Wi-Fi/OTA can rely on it. */
    esp_err_t ret = esp_netif_init();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        return ret;
    }

    /* Create the default loop if it does not yet exist. */
    ret = esp_event_loop_create_default();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        return ret;
    }
    return ESP_OK;
}