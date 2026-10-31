#include "nest_device_store.h"

#include <stdio.h>
#include <string.h>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

static nest_device_t s_devices[CONFIG_PAPILLON_NEST_MAX_DEVICES];
static uint8_t s_current_slot;
static bool s_current_slot_valid;

/* Guards only the publish write of a freshly built entry (in_use = true).
 * A full store lock is the planned mid-term fix for general concurrency, but
 * for now we keep the critical section tiny: fill every field first, then flip
 * in_use under the lock so a reader on the other core can never observe a
 * half-written entry (in_use true but addr still zero -> a zero-address
 * connect or a false match). */
static portMUX_TYPE s_publish_lock = portMUX_INITIALIZER_UNLOCKED;

static bool same_addr(const nest_device_addr_t *a, const nest_device_addr_t *b)
{
    return a && b && a->type == b->type && memcmp(a->bytes, b->bytes, sizeof(a->bytes)) == 0;
}

static void set_mac_suffix(nest_device_t *device)
{
    snprintf(device->mac_suffix, sizeof(device->mac_suffix), "%02X%02X%02X", device->addr.bytes[2],
             device->addr.bytes[1], device->addr.bytes[0]);
}

void nest_device_store_init(void)
{
    memset(s_devices, 0, sizeof(s_devices));
    for (uint8_t i = 0; i < CONFIG_PAPILLON_NEST_MAX_DEVICES; ++i) {
        s_devices[i].slot = i;
        s_devices[i].conn_handle = NEST_DEVICE_CONN_HANDLE_NONE;
    }
    s_current_slot = 0;
    s_current_slot_valid = false;
}

nest_device_t *nest_device_store_find_by_addr(const nest_device_addr_t *addr)
{
    for (uint8_t i = 0; i < CONFIG_PAPILLON_NEST_MAX_DEVICES; ++i) {
        if (s_devices[i].in_use && same_addr(&s_devices[i].addr, addr)) {
            return &s_devices[i];
        }
    }
    return NULL;
}

nest_device_t *nest_device_store_find_by_conn(uint16_t conn_handle)
{
    for (uint8_t i = 0; i < CONFIG_PAPILLON_NEST_MAX_DEVICES; ++i) {
        if (s_devices[i].in_use && s_devices[i].conn_handle == conn_handle) {
            return &s_devices[i];
        }
    }
    return NULL;
}

const nest_device_t *nest_device_store_get_slot(uint8_t slot)
{
    if (slot >= CONFIG_PAPILLON_NEST_MAX_DEVICES || !s_devices[slot].in_use) {
        return NULL;
    }
    return &s_devices[slot];
}

nest_device_t *nest_device_store_upsert(const nest_device_addr_t *addr, const char *name, int8_t rssi)
{
    if (!addr) {
        return NULL;
    }

    nest_device_t *device = nest_device_store_find_by_addr(addr);
    if (!device) {
        for (uint8_t i = 0; i < CONFIG_PAPILLON_NEST_MAX_DEVICES; ++i) {
            if (!s_devices[i].in_use) {
                device = &s_devices[i];
                memset(device, 0, sizeof(*device));
                device->slot = i;
                device->conn_handle = NEST_DEVICE_CONN_HANDLE_NONE;
                device->addr = *addr;
                device->state = NEST_DEVICE_STATE_DISCOVERED;
                set_mac_suffix(device);
                /* Name is finalized here too, so a reader (LVGL timer / app
                 * task) can never see in_use true with an empty or stale name.
                 * Provided name wins; otherwise derive from the MAC suffix. */
                if (name && name[0]) {
                    snprintf(device->name, sizeof(device->name), "%s", name);
                } else {
                    /* Copy the suffix to a local first: GCC's -Wrestrict
                     * cannot prove device->name and device->mac_suffix are
                     * disjoint when both are members reached through a pointer
                     * into s_devices, so feeding mac_suffix straight into the
                     * %s would trip -Werror=restrict. */
                    char suffix[sizeof(device->mac_suffix)];
                    memcpy(suffix, device->mac_suffix, sizeof(suffix));
                    snprintf(device->name, sizeof(device->name), "PAPILLON-%s", suffix);
                }
                /* Fill every field, THEN publish. The in_use flip is the only
                 * thing under the lock; the critical section also acts as the
                 * store/store barrier so the field writes are globally visible
                 * before in_use becomes true on the other core. */
                portENTER_CRITICAL(&s_publish_lock);
                device->in_use = true;
                portEXIT_CRITICAL(&s_publish_lock);
                break;
            }
        }
    }

    if (!device) {
        return NULL;
    }

    /* Only rewrite the name when it actually changed.
     *
     * This is the one field a reader can tear on: it is up to 20-odd bytes
     * written by the BLE host task on every scan report while the LVGL task
     * reads the same buffer to draw it, so an unconditional snprintf here
     * leaves a window in which a redraw can copy half of the old name and half
     * of the new one - the "device name occasionally shows garbage" symptom.
     * The store has no read-side lock (callers get a pointer and read fields
     * directly), so the fix that fits the shape of this module is to stop
     * writing when there is nothing to change: a scan that reports the name it
     * already reported now writes nothing at all. */
    if (name && name[0] && strncmp(device->name, name, sizeof(device->name)) != 0) {
        snprintf(device->name, sizeof(device->name), "%s", name);
    } else if (device->name[0] == '\0') {
        char suffix[sizeof(device->mac_suffix)];
        memcpy(suffix, device->mac_suffix, sizeof(suffix));
        snprintf(device->name, sizeof(device->name), "PAPILLON-%s", suffix);
    }

    device->rssi = rssi;
    device->last_seen_ms = esp_timer_get_time() / 1000;
    if (device->state == NEST_DEVICE_STATE_EMPTY || device->state == NEST_DEVICE_STATE_DISCONNECTED) {
        device->state = NEST_DEVICE_STATE_DISCOVERED;
    }
    if (!s_current_slot_valid) {
        s_current_slot = device->slot;
        s_current_slot_valid = true;
    }

    return device;
}

nest_device_t *nest_device_store_first_discovered(void)
{
    for (uint8_t i = 0; i < CONFIG_PAPILLON_NEST_MAX_DEVICES; ++i) {
        if (s_devices[i].in_use && s_devices[i].state == NEST_DEVICE_STATE_DISCOVERED) {
            return &s_devices[i];
        }
    }
    return NULL;
}

nest_device_t *nest_device_store_current(void)
{
    if (s_current_slot_valid && s_current_slot < CONFIG_PAPILLON_NEST_MAX_DEVICES && s_devices[s_current_slot].in_use) {
        return &s_devices[s_current_slot];
    }

    for (uint8_t i = 0; i < CONFIG_PAPILLON_NEST_MAX_DEVICES; ++i) {
        if (s_devices[i].in_use) {
            s_current_slot = i;
            s_current_slot_valid = true;
            return &s_devices[i];
        }
    }

    s_current_slot_valid = false;
    return NULL;
}

uint8_t nest_device_store_connection_count(void)
{
    uint8_t count = 0;

    for (uint8_t i = 0; i < CONFIG_PAPILLON_NEST_MAX_DEVICES; ++i) {
        if (!s_devices[i].in_use) {
            continue;
        }

        switch (s_devices[i].state) {
        case NEST_DEVICE_STATE_CONNECTING:
        case NEST_DEVICE_STATE_CONNECTED:
        case NEST_DEVICE_STATE_READY:
            ++count;
            break;

        default:
            break;
        }
    }

    return count;
}

void nest_device_store_set_current(uint8_t slot)
{
    if (slot < CONFIG_PAPILLON_NEST_MAX_DEVICES && s_devices[slot].in_use) {
        s_current_slot = slot;
        s_current_slot_valid = true;
    }
}

bool nest_device_store_select_next(int8_t direction)
{
    if (direction == 0) {
        return false;
    }

    uint8_t current_slot = 0;
    const nest_device_t *current = nest_device_store_current();
    if (current) {
        current_slot = current->slot;
    }

    for (uint8_t offset = 1; offset <= CONFIG_PAPILLON_NEST_MAX_DEVICES; ++offset) {
        int16_t signed_slot = (int16_t)current_slot + (direction > 0 ? offset : -offset);
        while (signed_slot < 0) {
            signed_slot += CONFIG_PAPILLON_NEST_MAX_DEVICES;
        }
        uint8_t slot = (uint8_t)(signed_slot % CONFIG_PAPILLON_NEST_MAX_DEVICES);
        if (s_devices[slot].in_use) {
            s_current_slot = slot;
            s_current_slot_valid = true;
            return slot != current_slot;
        }
    }

    return false;
}

void nest_device_store_mark_connecting(const nest_device_addr_t *addr)
{
    nest_device_t *device = nest_device_store_find_by_addr(addr);
    if (device) {
        device->state = NEST_DEVICE_STATE_CONNECTING;
    }
}

void nest_device_store_mark_connected(uint16_t conn_handle, const nest_device_addr_t *addr)
{
    nest_device_t *device = nest_device_store_find_by_addr(addr);
    if (device) {
        device->conn_handle = conn_handle;
        device->state = NEST_DEVICE_STATE_CONNECTED;
    }
}

void nest_device_store_mark_ready(uint16_t conn_handle, uint16_t status_val_handle, uint16_t command_val_handle,
                                 uint16_t status_ccc_handle)
{
    nest_device_t *device = nest_device_store_find_by_conn(conn_handle);
    if (!device) {
        return;
    }

    device->status_val_handle = status_val_handle;
    device->command_val_handle = command_val_handle;
    device->status_ccc_handle = status_ccc_handle;
    device->state = NEST_DEVICE_STATE_READY;
}

void nest_device_store_mark_disconnected(uint16_t conn_handle)
{
    nest_device_t *device = nest_device_store_find_by_conn(conn_handle);
    if (!device) {
        return;
    }

    device->state = NEST_DEVICE_STATE_DISCONNECTED;
    device->conn_handle = NEST_DEVICE_CONN_HANDLE_NONE;
    device->status_def_handle = 0;
    device->status_val_handle = 0;
    device->command_def_handle = 0;
    device->command_val_handle = 0;
    device->status_ccc_handle = 0;
    device->service_end_handle = 0;
}

void nest_device_store_update_status(uint16_t conn_handle, const nest_papillon_status_t *status)
{
    nest_device_t *device = nest_device_store_find_by_conn(conn_handle);
    if (!device || !status) {
        return;
    }

    device->status = *status;
    device->has_status = true;
    device->last_status_ms = esp_timer_get_time() / 1000;
}

void nest_device_store_for_each(void (*visitor)(const nest_device_t *device, void *ctx), void *ctx)
{
    if (!visitor) {
        return;
    }

    for (uint8_t i = 0; i < CONFIG_PAPILLON_NEST_MAX_DEVICES; ++i) {
        if (s_devices[i].in_use) {
            visitor(&s_devices[i], ctx);
        }
    }
}
