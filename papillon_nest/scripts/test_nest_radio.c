/* Host routing test for nest_radio_send_effect() and nest_radio_group_mode().
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I scripts/host_stubs -I main \
 *      scripts/test_nest_radio.c main/nest_radio.c \
 *      main/nest_papillon_protocol.c -o /tmp/t_radio
 *
 * Why nest_papillon_protocol.c joined the line: since T02-P0 the radio no
 * longer assembles frames itself, it calls the L1 pure function
 * nest_butterfly_effect_encode(). Linking the real encoder instead of stubbing
 * it means this test also proves the radio emits the *shipped* wire format,
 * not a second hand-rolled copy of it. The L0 side stays stubbed.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nest_ble_central.h"
#include "nest_device_store.h"
#include "nest_espnow.h"
#include "nest_radio.h"

static int s_checks;
static int s_failures;
static bool s_espnow_ready;
static bool s_device_present;
static nest_device_t s_device;
static uint8_t s_connection_count;
static uint8_t s_last_command[NEST_BUTTERFLY_EFFECT_PAYLOAD_MAX + 1U];
static size_t s_last_command_len;
static int s_ble_sends;
static int s_espnow_sends;
static bool s_last_continuous;

#define CHECK(condition, ...)                 \
    do {                                      \
        ++s_checks;                           \
        if (!(condition)) {                   \
            ++s_failures;                     \
            printf("  FAIL: ");               \
            printf(__VA_ARGS__);              \
            printf("\n");                     \
        }                                     \
    } while (0)

nest_device_t *nest_device_store_current(void)
{
    return s_device_present ? &s_device : NULL;
}

bool nest_espnow_is_ready(void)
{
    return s_espnow_ready;
}

/* Counted connections are how nest_radio decides the default group mode while
 * nest_pair is still not wired into the scan path (C21). The stub lets the
 * mode mapping be asserted without a BLE stack. */
uint8_t nest_device_store_connection_count(void)
{
    return s_connection_count;
}

esp_err_t nest_ble_central_request_current_status(void)
{
    return ESP_OK;
}

esp_err_t nest_ble_central_send_current_command(const uint8_t *command,
                                                size_t command_len)
{
    ++s_ble_sends;
    s_last_command_len = command_len;
    memcpy(s_last_command, command, command_len);
    return ESP_OK;
}

esp_err_t nest_ble_central_send_current_simple(nest_papillon_command_id_t id)
{
    (void)id;
    return ESP_OK;
}

/* Group traffic: "all" is N unicast writes because BLE has no group address.
 * The host has no GATT, so this counts the call the radio makes and accepts
 * every frame - the routing decision is what this suite asserts, not the
 * transport. Added 2026-10-14: nest_radio.c gained a DUET/SWARM BLE path and
 * the symbol was missing here, which made the whole suite fail to link. */
esp_err_t nest_ble_central_send_all_command(const uint8_t *command,
                                            size_t command_len)
{
    ++s_ble_sends;
    s_last_command_len = command_len;
    if (command_len > sizeof(s_last_command)) {
        command_len = sizeof(s_last_command);
    }
    memcpy(s_last_command, command, command_len);
    return ESP_OK;
}

esp_err_t nest_ble_central_set_current_brightness(uint8_t brightness)
{
    (void)brightness;
    return ESP_OK;
}

esp_err_t nest_ble_central_set_current_color(uint8_t r, uint8_t g, uint8_t b)
{
    (void)r;
    (void)g;
    (void)b;
    return ESP_OK;
}

esp_err_t nest_espnow_send_command(const uint8_t *command, size_t command_len,
                                   bool continuous)
{
    ++s_espnow_sends;
    s_last_command_len = command_len;
    memcpy(s_last_command, command, command_len);
    s_last_continuous = continuous;
    return ESP_OK;
}

esp_err_t nest_espnow_send_simple(nest_papillon_command_id_t id)
{
    (void)id;
    return ESP_OK;
}

esp_err_t nest_espnow_send_brightness(uint8_t brightness)
{
    (void)brightness;
    return ESP_OK;
}

esp_err_t nest_espnow_send_color(uint8_t r, uint8_t g, uint8_t b)
{
    (void)r;
    (void)g;
    (void)b;
    return ESP_OK;
}

esp_err_t nest_espnow_send_music_energy(uint8_t energy)
{
    (void)energy;
    return ESP_OK;
}

static void reset_transport(void)
{
    s_espnow_ready = false;
    s_device_present = false;
    s_connection_count = 0;
    memset(&s_device, 0, sizeof(s_device));
    memset(s_last_command, 0, sizeof(s_last_command));
    s_last_command_len = 0;
    s_ble_sends = 0;
    s_espnow_sends = 0;
    s_last_continuous = false;
}

static void test_solo_uses_ready_ble(void)
{
    printf("test_solo_uses_ready_ble\n");
    reset_transport();
    const nest_butterfly_effect_t effect = {
        .command_id = NEST_PAPILLON_CMD_MUSIC_ENERGY,
        .payload = {77},
        .payload_len = 1,
        .priority = 0,
    };

    CHECK(nest_radio_send_effect(&effect, BUTTERFLY_GROUP_MODE_SOLO) ==
              ESP_ERR_INVALID_STATE,
          "SOLO sent without a READY device");
    CHECK(s_ble_sends == 0, "unready SOLO called BLE");

    s_device_present = true;
    s_device.state = NEST_DEVICE_STATE_CONNECTED;
    CHECK(nest_radio_send_effect(&effect, BUTTERFLY_GROUP_MODE_SOLO) ==
              ESP_ERR_INVALID_STATE,
          "CONNECTED (not READY) device accepted an effect");

    s_device.state = NEST_DEVICE_STATE_READY;
    CHECK(nest_radio_send_effect(&effect, BUTTERFLY_GROUP_MODE_SOLO) == ESP_OK,
          "READY SOLO effect failed");
    CHECK(s_ble_sends == 1, "READY SOLO emitted %d BLE sends", s_ble_sends);
    CHECK(s_espnow_sends == 0, "SOLO incorrectly used ESP-NOW");
    CHECK(s_last_command_len == 2U, "SOLO command length is %zu",
          s_last_command_len);
    CHECK(s_last_command[0] == NEST_PAPILLON_CMD_MUSIC_ENERGY &&
              s_last_command[1] == 77U,
          "SOLO command bytes are %02x %02x", s_last_command[0],
          s_last_command[1]);
}

/* Group traffic used to be asserted as ESP-NOW. It is not any more, and the
 * reason is a measurement rather than a preference: the wing firmware ships
 * papillon_espnow.c but never calls papillon_espnow_init(), so no peer is
 * listening on ESP-NOW and a DUET/SWARM frame sent there is silent loss - a
 * room of three butterflies stayed still while the log showed a healthy beat.
 * nest_radio.c now routes DUET and SWARM over BLE("all") - N unicast writes,
 * because BLE has no group address.
 *
 * Updated 2026-10-14: this suite still asserted the old routing and had been
 * red since the change. ESP-NOW stays in the tree for a wing build that
 * actually enables it; nothing here asserts it is used. */
static void test_groups_use_ble_unicast_all(void)
{
    printf("test_groups_use_ble_unicast_all\n");
    reset_transport();
    const nest_butterfly_effect_t energy = {
        .command_id = NEST_PAPILLON_CMD_MUSIC_ENERGY,
        .payload = {123},
        .payload_len = 1,
        .priority = 0,
    };

    /* Group routing must not depend on ESP-NOW being up: that dependency is
     * exactly what turned a three-butterfly room into a silent one. */
    s_espnow_ready = false;
    CHECK(nest_radio_send_effect(&energy, BUTTERFLY_GROUP_MODE_DUET) == ESP_OK,
          "DUET effect failed while ESP-NOW was unavailable");
    CHECK(s_ble_sends == 1, "DUET emitted %d BLE sends, want 1",
          s_ble_sends);
    CHECK(s_espnow_sends == 0, "DUET used ESP-NOW instead of BLE");
    CHECK(s_last_command_len == 2U &&
              s_last_command[0] == NEST_PAPILLON_CMD_MUSIC_ENERGY &&
              s_last_command[1] == 123U,
          "DUET command serialization is wrong");

    const nest_butterfly_effect_t mode = {
        .command_id = NEST_PAPILLON_CMD_MUSIC_MODE,
        .payload = {0},
        .payload_len = 0,
        .priority = 0,
    };
    CHECK(nest_radio_send_effect(&mode, BUTTERFLY_GROUP_MODE_SWARM) == ESP_OK,
          "SWARM mode effect failed");
    CHECK(s_ble_sends == 2, "SWARM did not use BLE");
    CHECK(s_espnow_sends == 0, "SWARM used ESP-NOW instead of BLE");
    CHECK(s_last_command_len == 1U &&
              s_last_command[0] == NEST_PAPILLON_CMD_MUSIC_MODE,
          "SWARM command serialization is wrong");
}

/* manual §15: the connected-count to group-mode mapping decides which
 * transport a world's response leaves on, so it has to be exact at every
 * boundary - including 0 (nothing paired yet) and the 9-device ceiling of
 * CONFIG_PAPILLON_NEST_MAX_DEVICES. */
static void test_group_mode_from_connection_count(void)
{
    printf("test_group_mode_from_connection_count\n");
    reset_transport();

    s_connection_count = 0;
    CHECK(nest_radio_group_mode() == BUTTERFLY_GROUP_MODE_SOLO,
          "0 connected is not SOLO");
    s_connection_count = 1;
    CHECK(nest_radio_group_mode() == BUTTERFLY_GROUP_MODE_SOLO,
          "1 connected is not SOLO");
    s_connection_count = 2;
    CHECK(nest_radio_group_mode() == BUTTERFLY_GROUP_MODE_DUET,
          "2 connected is not DUET");
    s_connection_count = 3;
    CHECK(nest_radio_group_mode() == BUTTERFLY_GROUP_MODE_SWARM,
          "3 connected is not SWARM");
    s_connection_count = 9;
    CHECK(nest_radio_group_mode() == BUTTERFLY_GROUP_MODE_SWARM,
          "9 connected (slot ceiling) is not SWARM");
    s_connection_count = 255;
    CHECK(nest_radio_group_mode() == BUTTERFLY_GROUP_MODE_SWARM,
          "255 connected (u8 wrap risk) is not SWARM");
}

static void test_argument_guards(void)
{
    printf("test_argument_guards\n");
    reset_transport();
    nest_butterfly_effect_t effect = {
        .command_id = NEST_PAPILLON_CMD_DEFAULT,
        .payload = {0},
        .payload_len = 0,
        .priority = 0,
    };
    CHECK(nest_radio_send_effect(NULL, BUTTERFLY_GROUP_MODE_SOLO) ==
              ESP_ERR_INVALID_ARG,
          "NULL effect was accepted");
    effect.payload_len = NEST_BUTTERFLY_EFFECT_PAYLOAD_MAX + 1U;
    CHECK(nest_radio_send_effect(&effect, BUTTERFLY_GROUP_MODE_SOLO) ==
              ESP_ERR_INVALID_ARG,
          "oversized payload was accepted");
    effect.payload_len = 0;
    CHECK(nest_radio_send_effect(&effect, (butterfly_group_mode_t)99) ==
              ESP_ERR_INVALID_ARG,
          "invalid group mode was accepted");
}

int main(void)
{
    printf("nest_radio host test (manual SS8.4/SS15)\n\n");
    test_solo_uses_ready_ble();
    test_groups_use_ble_unicast_all();
    test_group_mode_from_connection_count();
    test_argument_guards();

    printf("\n%d checks, %d failures\n", s_checks, s_failures);
    if (s_failures == 0) {
        printf("PASS\n");
        return EXIT_SUCCESS;
    }
    printf("FAIL\n");
    return EXIT_FAILURE;
}
