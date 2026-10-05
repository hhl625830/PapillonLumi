#include "nest_radio.h"

#include <string.h>

#include "esp_log.h"
#include "nest_ble_central.h"
#include "nest_device_store.h"
#include "nest_espnow.h"

static const char *TAG = "nest_radio";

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

/* How many butterflies are actually connected, expressed as the response
 * contract's group mode. Callers that are not a world (the light controls in
 * the UI) need a mode to pass to nest_radio_send_effect(); nest_pair is not
 * wired into the scan path yet (C21), so the device store remains the source. */
butterfly_group_mode_t nest_radio_group_mode(void)
{
    const uint8_t connected = nest_device_store_connection_count();
    if (connected >= 3u) {
        return BUTTERFLY_GROUP_MODE_SWARM;
    }
    if (connected == 2u) {
        return BUTTERFLY_GROUP_MODE_DUET;
    }
    return BUTTERFLY_GROUP_MODE_SOLO;
}

static const char *group_mode_name(butterfly_group_mode_t mode)
{
    switch (mode) {
    case BUTTERFLY_GROUP_MODE_SOLO:
        return "SOLO";
    case BUTTERFLY_GROUP_MODE_DUET:
        return "DUET";
    case BUTTERFLY_GROUP_MODE_SWARM:
        return "SWARM";
    default:
        return "INVALID";
    }
}

/* Routing below is deliberately binary: SOLO over BLE, "everything else" over
 * ESP-NOW. That else is exactly why the mode has to be validated first -
 * without this guard a caller passing garbage silently pushes bytes onto the
 * broadcast transport instead of getting an error back. Spelled as a switch,
 * not a range compare: gcc/clang fold comparisons against enum bounds and
 * -Wtype-limits under -Werror turns the fold into a build failure. */
static bool group_mode_is_valid(butterfly_group_mode_t mode)
{
    switch (mode) {
    case BUTTERFLY_GROUP_MODE_SOLO:
    case BUTTERFLY_GROUP_MODE_DUET:
    case BUTTERFLY_GROUP_MODE_SWARM:
        return true;
    default:
        return false;
    }
}

esp_err_t nest_radio_send_effect(const nest_butterfly_effect_t *effect,
                                 butterfly_group_mode_t mode)
{
    uint8_t command[NEST_BUTTERFLY_EFFECT_PAYLOAD_MAX + 1U] = {0};

    if (!group_mode_is_valid(mode)) {
        ESP_LOGW(TAG, "effect rejected: group mode %d is not routable", (int)mode);
        return ESP_ERR_INVALID_ARG;
    }

    /* T02-P0: serialization is an L1 pure function; the radio only routes the
     * resulting bytes and never inspects command semantics. */
    const size_t command_len =
        nest_butterfly_effect_encode(effect, command, sizeof(command));
    if (command_len == 0U) {
        return ESP_ERR_INVALID_ARG;
    }

    /* Routing is binary on purpose: SOLO is one butterfly over BLE, everything
     * else is a group over ESP-NOW. DUET and SWARM are the same transport with
     * the same payload shape, so the radio never reads the count semantics.
     * A channel that is not ready returns ESP_ERR_INVALID_STATE without
     * touching any state - the caller decides whether to retry. */
    esp_err_t ret;
    const char *transport;
    if (mode == BUTTERFLY_GROUP_MODE_SOLO) {
        if (!nest_radio_current_ready()) {
            return ESP_ERR_INVALID_STATE;
        }
        transport = "BLE";
        ret = nest_ble_central_send_current_command(command, command_len);
    } else {
        if (!nest_radio_broadcast_ready()) {
            return ESP_ERR_INVALID_STATE;
        }
        transport = "ESP-NOW";
        /* Continuous energy bypasses the 18x110 ms burst: a 2 s delay would
         * decouple the visual from the music. */
        const bool continuous =
            effect->command_id == NEST_PAPILLON_CMD_MUSIC_ENERGY;
        ret = nest_espnow_send_command(command, command_len, continuous);
    }

    if (ret == ESP_OK) {
        if (effect->command_id == NEST_PAPILLON_CMD_MUSIC_ENERGY) {
            ESP_LOGD(TAG, "effect cmd=0x%02x mode=%s via=%s",
                     (unsigned)effect->command_id, group_mode_name(mode), transport);
        } else {
            ESP_LOGI(TAG, "effect cmd=0x%02x mode=%s via=%s",
                     (unsigned)effect->command_id, group_mode_name(mode), transport);
        }
    }
    return ret;
}
