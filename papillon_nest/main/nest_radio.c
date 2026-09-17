#include "nest_radio.h"

#include "nest_ble_central.h"
#include "nest_device_store.h"
#include "nest_espnow.h"

bool nest_radio_broadcast_ready(void)
{
    return nest_espnow_is_ready();
}

bool nest_radio_current_ready(void)
{
    const nest_device_t *device = nest_device_store_current();
    return device != NULL && device->state == NEST_DEVICE_STATE_READY;
}

esp_err_t nest_radio_request_current_status(void)
{
    return nest_ble_central_request_current_status();
}

esp_err_t nest_radio_send_current_simple(nest_papillon_command_id_t id)
{
    if (nest_espnow_is_ready()) {
        (void)nest_espnow_send_simple(id);
    }
    return nest_ble_central_send_current_simple(id);
}

esp_err_t nest_radio_send_current_brightness(uint8_t brightness)
{
    if (nest_espnow_is_ready()) {
        (void)nest_espnow_send_brightness(brightness);
    }
    return nest_ble_central_set_current_brightness(brightness);
}

esp_err_t nest_radio_send_current_color(uint8_t r, uint8_t g, uint8_t b)
{
    if (nest_espnow_is_ready()) {
        (void)nest_espnow_send_color(r, g, b);
    }
    return nest_ble_central_set_current_color(r, g, b);
}

esp_err_t nest_radio_broadcast_simple(nest_papillon_command_id_t id)
{
    return nest_espnow_send_simple(id);
}

esp_err_t nest_radio_broadcast_music_energy(uint8_t energy)
{
    return nest_espnow_send_music_energy(energy);
}
