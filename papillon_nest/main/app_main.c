#include <inttypes.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nest_ble_central.h"
#include "nest_device_store.h"
#include "nest_ui.h"

static const char *TAG = "papillon_nest";

void app_main(void)
{
    ESP_LOGI(TAG, "Papillon Nest V0 prototype start");

    nest_device_store_init();
    nest_ui_init();
    nest_ui_show_boot();

    ESP_ERROR_CHECK(nest_ble_central_init());

    while (true) {
        nest_ui_show_device_snapshot();
        esp_err_t ret = nest_ble_central_request_current_status();
        if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
            ESP_LOGW(TAG, "request current status failed: %s", esp_err_to_name(ret));
        }
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}
