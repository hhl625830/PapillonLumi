#include <inttypes.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nest_ble_central.h"
#include "nest_device_store.h"
#include "nest_touch.h"
#include "nest_ui.h"

static const char *TAG = "papillon_nest";

#define NEST_MAIN_LOOP_PERIOD_MS 50
#define NEST_STATUS_REFRESH_PERIOD_MS 5000
#define NEST_BRIGHTNESS_STEP 24

static uint8_t clamp_brightness_step(uint8_t current, int16_t delta)
{
    int16_t next = (int16_t)current + delta;
    if (next < 8) {
        return 8;
    }
    if (next > 255) {
        return 255;
    }
    return (uint8_t)next;
}

static void request_status_if_ready(void)
{
    esp_err_t ret = nest_ble_central_request_current_status();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "request current status failed: %s", esp_err_to_name(ret));
    }
}

static void handle_touch_event(const nest_touch_event_t *event)
{
    if (!event || event->type == NEST_TOUCH_EVENT_NONE) {
        return;
    }

    nest_device_t *current = nest_device_store_current();

    switch (event->type) {
    case NEST_TOUCH_EVENT_SWIPE_LEFT:
        if (nest_device_store_select_next(1)) {
            ESP_LOGI(TAG, "selected next butterfly");
            nest_ui_show_device_snapshot();
            request_status_if_ready();
        }
        break;

    case NEST_TOUCH_EVENT_SWIPE_RIGHT:
        if (nest_device_store_select_next(-1)) {
            ESP_LOGI(TAG, "selected previous butterfly");
            nest_ui_show_device_snapshot();
            request_status_if_ready();
        }
        break;

    case NEST_TOUCH_EVENT_SWIPE_UP:
    case NEST_TOUCH_EVENT_SWIPE_DOWN: {
        if (!current || !current->has_status) {
            break;
        }
        uint8_t brightness =
            clamp_brightness_step(current->status.brightness,
                                  event->type == NEST_TOUCH_EVENT_SWIPE_UP ? NEST_BRIGHTNESS_STEP :
                                                                               -NEST_BRIGHTNESS_STEP);
        ESP_LOGI(TAG, "set current brightness %u", brightness);
        if (nest_ble_central_set_current_brightness(brightness) == ESP_OK) {
            request_status_if_ready();
        }
        break;
    }

    case NEST_TOUCH_EVENT_SINGLE_CLICK:
    case NEST_TOUCH_EVENT_DOUBLE_CLICK:
    case NEST_TOUCH_EVENT_LONG_PRESS:
        request_status_if_ready();
        nest_ui_show_device_snapshot();
        break;

    default:
        break;
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "Papillon Nest V0 prototype start");

    nest_device_store_init();
    nest_ui_init();
    nest_ui_show_boot();

    ESP_ERROR_CHECK(nest_ble_central_init());
    esp_err_t touch_ret = nest_touch_init();
    if (touch_ret != ESP_OK) {
        ESP_LOGW(TAG, "touch init failed: %s; UI remains display-only", esp_err_to_name(touch_ret));
    }

    int64_t last_status_refresh_ms = 0;
    while (true) {
        nest_touch_event_t event;
        if (nest_touch_poll(&event)) {
            handle_touch_event(&event);
        }

        int64_t now_ms = esp_timer_get_time() / 1000;
        if (now_ms - last_status_refresh_ms >= NEST_STATUS_REFRESH_PERIOD_MS) {
            nest_ui_show_device_snapshot();
            request_status_if_ready();
            last_status_refresh_ms = now_ms;
        }

        vTaskDelay(pdMS_TO_TICKS(NEST_MAIN_LOOP_PERIOD_MS));
    }
}
