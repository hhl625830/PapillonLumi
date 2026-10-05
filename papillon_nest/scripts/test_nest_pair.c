/* Host unit test for the §16 Butterfly pairing-slot contract.
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
 *      scripts/test_nest_pair.c main/nest_pair.c -o /tmp/t_pair
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nest_pair.h"

static int s_failures;
static int s_checks;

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

static void make_mac(uint8_t ordinal, uint8_t out[NEST_PAIR_MAC_LEN])
{
    const uint8_t value[NEST_PAIR_MAC_LEN] = {
        0x50, 0x4e, 0x10, 0x20, 0x30, ordinal,
    };
    memcpy(out, value, sizeof(value));
}

static void test_claim_reuses_mac(void)
{
    printf("test_claim_reuses_mac\n");
    nest_pair_init();

    uint8_t mac[NEST_PAIR_MAC_LEN];
    make_mac(1, mac);
    const int8_t first = nest_pair_claim(mac, "PAPILLON-01");
    CHECK(first == 0, "first claim returned %d, want slot 0", (int)first);
    CHECK(nest_pair_slot_number((uint8_t)first) == 1U,
          "slot 0 must be product number 01");

    nest_pair_slot_t snapshot;
    CHECK(nest_pair_get_slot(0, &snapshot), "claimed slot must be readable");
    CHECK(snapshot.state == NEST_PAIR_STATE_DISCOVERED,
          "claim state is %d, want DISCOVERED", (int)snapshot.state);
    CHECK(memcmp(snapshot.mac, mac, NEST_PAIR_MAC_LEN) == 0,
          "claimed MAC changed");
    CHECK(strcmp(snapshot.name, "PAPILLON-01") == 0,
          "claimed name is '%s'", snapshot.name);

    CHECK(nest_pair_set_state(0, NEST_PAIR_STATE_READY),
          "claimed slot must accept READY");
    const int8_t repeated = nest_pair_claim(mac, "RENAMED");
    CHECK(repeated == first, "repeated MAC moved from %d to %d",
          (int)first, (int)repeated);
    CHECK(nest_pair_get_slot(0, &snapshot), "reused slot must remain readable");
    CHECK(snapshot.state == NEST_PAIR_STATE_READY,
          "re-claim reset state to %d", (int)snapshot.state);
    CHECK(strcmp(snapshot.name, "RENAMED") == 0,
          "re-claim did not refresh name: '%s'", snapshot.name);
    CHECK(nest_pair_ready_count() == 1U, "ready count is %u, want 1",
          nest_pair_ready_count());
}

static void test_full_table_rejects_tenth(void)
{
    printf("test_full_table_rejects_tenth\n");
    nest_pair_init();

    for (uint8_t ordinal = 1; ordinal <= CONFIG_PAPILLON_NEST_MAX_DEVICES;
         ++ordinal) {
        uint8_t mac[NEST_PAIR_MAC_LEN];
        make_mac(ordinal, mac);
        const int8_t claimed = nest_pair_claim(mac, NULL);
        CHECK(claimed == (int8_t)(ordinal - 1U),
              "MAC %u claimed slot %d", ordinal, (int)claimed);
        CHECK(nest_pair_slot_number((uint8_t)claimed) == ordinal,
              "slot %d maps to %u, want %u", (int)claimed,
              nest_pair_slot_number((uint8_t)claimed), ordinal);
    }

    uint8_t tenth[NEST_PAIR_MAC_LEN];
    make_mac(10, tenth);
    CHECK(nest_pair_claim(tenth, "PAPILLON-10") == NEST_PAIR_SLOT_INVALID,
          "full 01-09 table accepted a tenth MAC");

    uint8_t existing[NEST_PAIR_MAC_LEN];
    make_mac(4, existing);
    CHECK(nest_pair_claim(existing, NULL) == 3,
          "full table must still return the original slot for a repeated MAC");
}

static void test_release_returns_slot_to_empty(void)
{
    printf("test_release_returns_slot_to_empty\n");
    nest_pair_init();

    uint8_t first_mac[NEST_PAIR_MAC_LEN];
    uint8_t second_mac[NEST_PAIR_MAC_LEN];
    make_mac(1, first_mac);
    make_mac(2, second_mac);
    CHECK(nest_pair_claim(first_mac, "FIRST") == 0, "first claim failed");
    CHECK(nest_pair_set_state(0, NEST_PAIR_STATE_READY), "READY transition failed");
    CHECK(nest_pair_connection_count() == 1U, "connection count must be 1");

    nest_pair_release(0);
    nest_pair_slot_t snapshot;
    CHECK(!nest_pair_get_slot(0, &snapshot), "released slot is not EMPTY");
    CHECK(nest_pair_ready_count() == 0U, "release left a READY slot");
    CHECK(nest_pair_connection_count() == 0U, "release left a connection");
    CHECK(nest_pair_slot_number(0) == 1U, "released identity 01 was lost");
    CHECK(nest_pair_claim(second_mac, "SECOND") == 0,
          "new MAC did not reuse the lowest EMPTY slot");

    nest_pair_release(CONFIG_PAPILLON_NEST_MAX_DEVICES);
    CHECK(nest_pair_get_slot(0, &snapshot),
          "out-of-range release changed a valid slot");
}

static void test_connection_count_maps_group_mode(void)
{
    printf("test_connection_count_maps_group_mode\n");
    nest_pair_init();
    CHECK(nest_pair_connection_count() == 0U, "initial count is not zero");
    CHECK(nest_pair_group_mode() == BUTTERFLY_GROUP_MODE_SOLO,
          "zero connections must use the safe SOLO mode");

    for (uint8_t ordinal = 1; ordinal <= 4; ++ordinal) {
        uint8_t mac[NEST_PAIR_MAC_LEN];
        make_mac(ordinal, mac);
        const int8_t slot = nest_pair_claim(mac, NULL);
        CHECK(slot >= 0, "claim %u failed", ordinal);
        CHECK(nest_pair_set_state((uint8_t)slot, NEST_PAIR_STATE_READY),
              "READY transition %u failed", ordinal);
        CHECK(nest_pair_connection_count() == ordinal,
              "connection count %u, want %u", nest_pair_connection_count(), ordinal);

        const butterfly_group_mode_t expected =
            ordinal == 1U ? BUTTERFLY_GROUP_MODE_SOLO
                          : (ordinal == 2U ? BUTTERFLY_GROUP_MODE_DUET
                                          : BUTTERFLY_GROUP_MODE_SWARM);
        CHECK(nest_pair_group_mode() == expected,
              "count %u mapped to mode %d, want %d", ordinal,
              (int)nest_pair_group_mode(), (int)expected);
    }

    CHECK(nest_pair_ready_count() == 4U, "ready count is %u, want 4",
          nest_pair_ready_count());
    CHECK(nest_pair_set_state(0, NEST_PAIR_STATE_DISCONNECTED),
          "READY -> DISCONNECTED failed");
    CHECK(nest_pair_connection_count() == 3U,
          "DISCONNECTED slot remained in connection count");
    CHECK(nest_pair_ready_count() == 3U,
          "DISCONNECTED slot remained in ready count");
    CHECK(nest_pair_group_mode() == BUTTERFLY_GROUP_MODE_SWARM,
          "three connections must remain SWARM");

    CHECK(nest_pair_set_state(1, NEST_PAIR_STATE_DISCOVERED),
          "READY -> DISCOVERED failed");
    CHECK(nest_pair_connection_count() == 2U,
          "DISCOVERED slot remained in connection count");
    CHECK(nest_pair_group_mode() == BUTTERFLY_GROUP_MODE_DUET,
          "two connections must map to DUET");
}

static void test_invalid_inputs(void)
{
    printf("test_invalid_inputs\n");
    nest_pair_init();
    nest_pair_slot_t snapshot;
    CHECK(nest_pair_claim(NULL, NULL) == NEST_PAIR_SLOT_INVALID,
          "NULL MAC was accepted");
    CHECK(!nest_pair_get_slot(0, NULL), "NULL output was accepted");
    CHECK(!nest_pair_get_slot(CONFIG_PAPILLON_NEST_MAX_DEVICES, &snapshot),
          "out-of-range slot was readable");
    CHECK(!nest_pair_set_state(0, NEST_PAIR_STATE_READY),
          "EMPTY slot accepted a state transition");
    CHECK(nest_pair_slot_number(CONFIG_PAPILLON_NEST_MAX_DEVICES) == 0U,
          "out-of-range slot received a product number");
}

int main(void)
{
    printf("nest_pair host test (manual SS16 slots 01-09)\n\n");
    test_claim_reuses_mac();
    test_full_table_rejects_tenth();
    test_release_returns_slot_to_empty();
    test_connection_count_maps_group_mode();
    test_invalid_inputs();

    printf("\n%d checks, %d failures\n", s_checks, s_failures);
    if (s_failures == 0) {
        printf("PASS\n");
        return EXIT_SUCCESS;
    }
    printf("FAIL\n");
    return EXIT_FAILURE;
}
