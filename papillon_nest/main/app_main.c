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

#define NEST_MAIN_LOOP_PERIOD_MS 20
#define NEST_STATUS_REFRESH_PERIOD_MS 5000
#define NEST_TOUCH_TAP_MAX_PX 22
#define NEST_TOUCH_LONG_PRESS_MS 700

static bool s_brightness_dragging;
static bool s_swipe_active;

static uint16_t abs_diff_u16(uint16_t a, uint16_t b)
{
    return a > b ? a - b : b - a;
}

static void request_status_if_ready(void)
{
    esp_err_t ret = nest_ble_central_request_current_status();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "request current status failed: %s", esp_err_to_name(ret));
    }
}

static bool is_tap_release(const nest_touch_event_t *event)
{
    return event && event->duration_ms < NEST_TOUCH_LONG_PRESS_MS &&
           abs_diff_u16(event->x, event->start_x) <= NEST_TOUCH_TAP_MAX_PX &&
           abs_diff_u16(event->y, event->start_y) <= NEST_TOUCH_TAP_MAX_PX;
}

static void send_current_effect(const nest_ui_light_effect_t *effect)
{
    if (!effect) {
        return;
    }

    esp_err_t ret = nest_ble_central_send_current_simple(effect->command_id);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "set current effect mode=%u command=0x%02x", effect->mode, effect->command_id);
        request_status_if_ready();
    } else if (ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "set current effect failed: %s", esp_err_to_name(ret));
    }
}

static void send_current_color(const nest_ui_light_color_t *color)
{
    if (!color) {
        return;
    }

    esp_err_t ret = nest_ble_central_set_current_color(color->r, color->g, color->b);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "set current color #%02x%02x%02x", color->r, color->g, color->b);
        request_status_if_ready();
    } else if (ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "set current color failed: %s", esp_err_to_name(ret));
    }
}

static void send_current_brightness(uint8_t brightness)
{
    esp_err_t ret = nest_ble_central_set_current_brightness(brightness);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "set current brightness %u", brightness);
        request_status_if_ready();
    } else if (ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "set current brightness failed: %s", esp_err_to_name(ret));
    }
}

static void handle_touch_event(const nest_touch_event_t *event)
{
    if (!event || event->type == NEST_TOUCH_EVENT_NONE) {
        return;
    }

    switch (event->type) {
    case NEST_TOUCH_EVENT_DOWN: {
        uint8_t index = 0;
        if (nest_ui_control_at(event->x, event->y, &index) == NEST_UI_CONTROL_BRIGHTNESS) {
            uint8_t brightness = nest_ui_brightness_from_point(event->x, event->y);
            s_brightness_dragging = true;
            nest_ui_set_light_brightness(brightness);
        }
        break;
    }

    case NEST_TOUCH_EVENT_MOVE:
        if (s_brightness_dragging) {
            uint8_t brightness = nest_ui_brightness_from_point(event->x, event->y);
            nest_ui_set_light_brightness(brightness);
        }
        break;

    case NEST_TOUCH_EVENT_UP: {
        if (s_swipe_active) {
            s_swipe_active = false;
            s_brightness_dragging = false;
            break;
        }

        if (s_brightness_dragging) {
            s_brightness_dragging = false;
            send_current_brightness(nest_ui_get_light_brightness());
            break;
        }

        if ((nest_ui_get_page() == NEST_UI_PAGE_EFFECT || nest_ui_get_page() == NEST_UI_PAGE_COLOR) &&
            is_tap_release(event)) {
            uint8_t index = 0;
            nest_ui_control_t control = nest_ui_control_at(event->x, event->y, &index);
            if (control == NEST_UI_CONTROL_EFFECT) {
                send_current_effect(nest_ui_select_light_effect(index));
            } else if (control == NEST_UI_CONTROL_COLOR) {
                send_current_color(nest_ui_select_light_color(index));
            } else {
                request_status_if_ready();
                nest_ui_show_device_snapshot();
            }
        } else if (nest_ui_get_page() == NEST_UI_PAGE_ENV && is_tap_release(event)) {
            request_status_if_ready();
            nest_ui_show_device_snapshot();
        }
        break;
    }

    case NEST_TOUCH_EVENT_SWIPE_LEFT:
        if (!s_brightness_dragging) {
            s_swipe_active = true;
            nest_ui_next_page(1);
        }
        break;

    case NEST_TOUCH_EVENT_SWIPE_RIGHT:
        if (!s_brightness_dragging) {
            s_swipe_active = true;
            nest_ui_next_page(-1);
        }
        break;

    case NEST_TOUCH_EVENT_SWIPE_UP:
        if (!s_brightness_dragging && nest_ui_get_page() == NEST_UI_PAGE_EFFECT) {
            s_swipe_active = true;
            send_current_effect(nest_ui_select_next_light_effect(1));
        }
        break;

    case NEST_TOUCH_EVENT_SWIPE_DOWN:
        if (!s_brightness_dragging && nest_ui_get_page() == NEST_UI_PAGE_EFFECT) {
            s_swipe_active = true;
            send_current_effect(nest_ui_select_next_light_effect(-1));
        }
        break;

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
            (void)nest_ble_central_start_scan();
            request_status_if_ready();
            last_status_refresh_ms = now_ms;
        }

        vTaskDelay(pdMS_TO_TICKS(NEST_MAIN_LOOP_PERIOD_MS));
    }
}
