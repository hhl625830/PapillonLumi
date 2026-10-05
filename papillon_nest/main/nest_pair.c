#include "nest_pair.h"

#include <stddef.h>
#include <string.h>

/* At most 9 * 36 bytes. Static storage keeps the main task's 3584-byte stack
 * untouched and gives the pairing domain one clear owner. */
static nest_pair_slot_t s_slots[CONFIG_PAPILLON_NEST_MAX_DEVICES];

static bool same_mac(const uint8_t lhs[NEST_PAIR_MAC_LEN],
                     const uint8_t rhs[NEST_PAIR_MAC_LEN])
{
    return memcmp(lhs, rhs, NEST_PAIR_MAC_LEN) == 0;
}

static void copy_name(char destination[NEST_PAIR_NAME_LEN], const char *name)
{
    memset(destination, 0, NEST_PAIR_NAME_LEN);
    if (name == NULL) {
        return;
    }

    size_t length = strlen(name);
    if (length >= NEST_PAIR_NAME_LEN) {
        length = NEST_PAIR_NAME_LEN - 1U;
    }
    memcpy(destination, name, length);
}

static bool state_is_connected(nest_pair_state_t state)
{
    return state == NEST_PAIR_STATE_CONNECTING ||
           state == NEST_PAIR_STATE_CONNECTED ||
           state == NEST_PAIR_STATE_READY;
}

void nest_pair_init(void)
{
    memset(s_slots, 0, sizeof(s_slots));
    for (uint8_t slot = 0; slot < CONFIG_PAPILLON_NEST_MAX_DEVICES; ++slot) {
        s_slots[slot].slot_number = (uint8_t)(slot + 1U);
        s_slots[slot].state = NEST_PAIR_STATE_EMPTY;
    }
}

int8_t nest_pair_claim(const uint8_t mac[NEST_PAIR_MAC_LEN], const char *name)
{
    if (mac == NULL) {
        return NEST_PAIR_SLOT_INVALID;
    }

    for (uint8_t slot = 0; slot < CONFIG_PAPILLON_NEST_MAX_DEVICES; ++slot) {
        if (s_slots[slot].state != NEST_PAIR_STATE_EMPTY &&
            same_mac(s_slots[slot].mac, mac)) {
            if (name != NULL && name[0] != '\0') {
                copy_name(s_slots[slot].name, name);
            }
            return (int8_t)slot;
        }
    }

    for (uint8_t slot = 0; slot < CONFIG_PAPILLON_NEST_MAX_DEVICES; ++slot) {
        if (s_slots[slot].state == NEST_PAIR_STATE_EMPTY) {
            nest_pair_slot_t *entry = &s_slots[slot];
            memset(entry, 0, sizeof(*entry));
            entry->slot_number = (uint8_t)(slot + 1U);
            memcpy(entry->mac, mac, NEST_PAIR_MAC_LEN);
            copy_name(entry->name, name);
            entry->state = NEST_PAIR_STATE_DISCOVERED;
            return (int8_t)slot;
        }
    }

    return NEST_PAIR_SLOT_INVALID;
}

void nest_pair_release(uint8_t slot)
{
    if (slot >= CONFIG_PAPILLON_NEST_MAX_DEVICES) {
        return;
    }

    memset(&s_slots[slot], 0, sizeof(s_slots[slot]));
    s_slots[slot].slot_number = (uint8_t)(slot + 1U);
    s_slots[slot].state = NEST_PAIR_STATE_EMPTY;
}

bool nest_pair_set_state(uint8_t slot, nest_pair_state_t state)
{
    if (slot >= CONFIG_PAPILLON_NEST_MAX_DEVICES ||
        s_slots[slot].state == NEST_PAIR_STATE_EMPTY ||
        state <= NEST_PAIR_STATE_EMPTY || state > NEST_PAIR_STATE_DISCONNECTED) {
        return false;
    }

    s_slots[slot].state = state;
    return true;
}

bool nest_pair_get_slot(uint8_t slot, nest_pair_slot_t *out)
{
    if (out == NULL || slot >= CONFIG_PAPILLON_NEST_MAX_DEVICES ||
        s_slots[slot].state == NEST_PAIR_STATE_EMPTY) {
        return false;
    }

    *out = s_slots[slot];
    return true;
}

uint8_t nest_pair_ready_count(void)
{
    uint8_t count = 0;
    for (uint8_t slot = 0; slot < CONFIG_PAPILLON_NEST_MAX_DEVICES; ++slot) {
        if (s_slots[slot].state == NEST_PAIR_STATE_READY) {
            ++count;
        }
    }
    return count;
}

uint8_t nest_pair_connection_count(void)
{
    uint8_t count = 0;
    for (uint8_t slot = 0; slot < CONFIG_PAPILLON_NEST_MAX_DEVICES; ++slot) {
        if (state_is_connected(s_slots[slot].state)) {
            ++count;
        }
    }
    return count;
}

uint8_t nest_pair_slot_number(uint8_t slot)
{
    if (slot >= CONFIG_PAPILLON_NEST_MAX_DEVICES) {
        return 0;
    }
    return (uint8_t)(slot + 1U);
}

butterfly_group_mode_t nest_pair_group_mode(void)
{
    const uint8_t count = nest_pair_connection_count();
    if (count >= 3U) {
        return BUTTERFLY_GROUP_MODE_SWARM;
    }
    if (count == 2U) {
        return BUTTERFLY_GROUP_MODE_DUET;
    }
    return BUTTERFLY_GROUP_MODE_SOLO;
}
