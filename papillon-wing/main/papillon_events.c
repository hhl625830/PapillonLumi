/* Papillon event bus implementation. */

#include "papillon_events.h"

#include "esp_event.h"
#include "esp_netif.h"

ESP_EVENT_DEFINE_BASE(PAPILLON_EVENT_BASE);

esp_err_t papillon_events_init(void)
{
    /* esp_event requires the netif layer to be initialized first. Both
     * calls are idempotent — papillon_espnow_init() may have already run
     * them, in which case we get ESP_ERR_INVALID_STATE and continue. */
    esp_err_t ret = esp_netif_init();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        return ret;
    }

    /* Create the default event loop if it does not yet exist. The same
     * ESP_ERR_INVALID_STATE handling lets papillon_espnow_init() do its
     * own create-default-loop without conflict. */
    ret = esp_event_loop_create_default();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        return ret;
    }
    return ESP_OK;
}