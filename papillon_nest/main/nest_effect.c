#include "nest_effect.h"

#include "esp_err.h"
#include "esp_log.h"

#include "nest_radio.h"

static const char *TAG = "nest_effect";

static void request_status_after_current_send(void)
{
    esp_err_t ret = nest_radio_request_current_status();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "request current status failed: %s", esp_err_to_name(ret));
    }
}

bool nest_effect_group_ready(void)
{
    return nest_radio_group_ready();
}

esp_err_t nest_effect_apply_simple(nest_papillon_command_id_t id)
{
    esp_err_t ret = nest_radio_send_current_simple(id);
    if (ret == ESP_OK) {
        request_status_after_current_send();
    }
    return ret;
}

esp_err_t nest_effect_apply_brightness(uint8_t brightness)
{
    esp_err_t ret = nest_radio_send_current_brightness(brightness);
    if (ret == ESP_OK) {
        request_status_after_current_send();
    }
    return ret;
}

esp_err_t nest_effect_apply_color(uint8_t r, uint8_t g, uint8_t b)
{
    esp_err_t ret = nest_radio_send_current_color(r, g, b);
    if (ret == ESP_OK) {
        request_status_after_current_send();
    }
    return ret;
}

esp_err_t nest_effect_apply_music_active(bool active)
{
    return nest_radio_broadcast_simple(active ? NEST_PAPILLON_CMD_MUSIC_MODE : NEST_PAPILLON_CMD_DEFAULT);
}

esp_err_t nest_effect_apply_music_energy(uint8_t energy)
{
    return nest_radio_broadcast_music_energy(energy);
}
