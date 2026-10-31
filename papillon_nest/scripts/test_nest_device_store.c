/* Host unit test for the butterfly device store (L1 DOMAIN).
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I scripts/host_stubs -I main \
 *      scripts/test_nest_device_store.c main/nest_device_store.c -o /tmp/t_devstore
 *
 * Why this suite exists: this store is what answers "is a butterfly online?",
 * and both BLE scan duty (W2) and effect routing key off that answer. A store
 * bug therefore changes radio behaviour and power draw - not just a list on
 * screen - so the invariants behind those decisions are pinned here rather than
 * left to be rediscovered on the bench.
 *
 * The two that matter most:
 *   - re-discovering an already-connected butterfly must NOT knock it back to
 *     DISCOVERED (it would look offline once a second);
 *   - a full store must reject, never silently evict (an eviction would drop a
 *     live butterfly out from under the radio).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nest_device_store.h"

/* ------------------------------------------------------------- host stubs --- */
/* Controllable clock: last_seen_ms / last_status_ms then become assertions
 * instead of depending on wall time. */
static int64_t s_now_us = 1000000;

int64_t esp_timer_get_time(void)
{
    return s_now_us;
}

/* --------------------------------------------------------------- harness --- */
static int s_checks;
static int s_failures;

static void check(bool condition, const char *what)
{
    ++s_checks;
    if (!condition) {
        ++s_failures;
        printf("  FAIL: %s\n", what);
    } else {
        printf("  ok  : %s\n", what);
    }
}

static void check_eq(long got, long want, const char *what)
{
    ++s_checks;
    if (got != want) {
        ++s_failures;
        printf("  FAIL: %s (got %ld, want %ld)\n", what, got, want);
    } else {
        printf("  ok  : %s = %ld\n", what, got);
    }
}

static nest_device_addr_t make_addr(uint8_t base, uint8_t type)
{
    nest_device_addr_t a;
    memset(&a, 0, sizeof(a));
    a.type = type;
    for (uint8_t i = 0; i < NEST_DEVICE_ADDR_LEN; ++i) {
        a.bytes[i] = (uint8_t)(base + i);
    }
    return a;
}

/* ------------------------------------------------------------------ tests --- */

static void test_init_is_empty(void)
{
    printf("test_init_is_empty\n");
    nest_device_store_init();
    for (uint8_t i = 0; i < (uint8_t)CONFIG_PAPILLON_NEST_MAX_DEVICES; ++i) {
        check(nest_device_store_get_slot(i) == NULL, "no device in any slot after init");
    }
    check(nest_device_store_get_slot((uint8_t)CONFIG_PAPILLON_NEST_MAX_DEVICES) == NULL,
          "get_slot() rejects an out-of-range slot");
    check_eq((long)nest_device_store_connection_count(), 0L, "nothing online after init");
    check(nest_device_store_current() == NULL, "no current device after init");
}

static void test_upsert_creates_then_dedupes(void)
{
    printf("test_upsert_creates_then_dedupes\n");
    nest_device_store_init();

    const nest_device_addr_t a = make_addr(0x11, 0);
    nest_device_t *d = nest_device_store_upsert(&a, NULL, -60);
    check(d != NULL, "upsert returns a device");
    if (!d) {
        return;
    }
    check(d->in_use, "the entry is published (in_use)");
    check_eq((long)d->state, (long)NEST_DEVICE_STATE_DISCOVERED, "a new device is DISCOVERED");
    check_eq((long)d->rssi, -60L, "rssi stored");
    check_eq((long)d->slot, 0L, "the first device takes slot 0");
    check_eq((long)d->conn_handle, (long)NEST_DEVICE_CONN_HANDLE_NONE, "no conn handle until connected");
    /* mac_suffix is bytes[2],[1],[0] - reversed, and only the last three. */
    check(strcmp(d->mac_suffix, "131211") == 0, "mac_suffix is bytes[2],[1],[0] reversed");
    check(strcmp(d->name, "PAPILLON-131211") == 0, "name derived from the MAC suffix when none supplied");

    nest_device_t *again = nest_device_store_upsert(&a, "Wing-A", -40);
    check(again == d, "upsert of a known address returns the SAME device");
    check_eq((long)d->rssi, -40L, "rssi refreshed on re-discovery");
    check(strcmp(d->name, "Wing-A") == 0, "a supplied name wins on re-discovery");
    check(nest_device_store_find_by_addr(&a) == d, "find_by_addr resolves the device");

    check(nest_device_store_upsert(NULL, NULL, 0) == NULL, "upsert(NULL addr) is rejected");
}

static void test_addr_type_is_part_of_identity(void)
{
    printf("test_addr_type_is_part_of_identity\n");
    nest_device_store_init();
    const nest_device_addr_t a0 = make_addr(0x11, 0);
    const nest_device_addr_t a1 = make_addr(0x11, 1); /* same bytes, other type */
    nest_device_t *d0 = nest_device_store_upsert(&a0, NULL, -50);
    nest_device_t *d1 = nest_device_store_upsert(&a1, NULL, -50);
    check(d0 != NULL && d1 != NULL, "both upserts succeed");
    check(d0 != d1, "same bytes under a different addr type are two devices");
}

static void test_capacity_rejects_without_evicting(void)
{
    printf("test_capacity_rejects_without_evicting\n");
    nest_device_store_init();
    nest_device_t *first = NULL;
    for (uint8_t i = 0; i < (uint8_t)CONFIG_PAPILLON_NEST_MAX_DEVICES; ++i) {
        nest_device_addr_t a = make_addr((uint8_t)(0x20 + i * 8), 0);
        nest_device_t *d = nest_device_store_upsert(&a, NULL, -50);
        if (i == 0) {
            first = d;
        }
        check(d != NULL, "slot filled");
    }
    const nest_device_addr_t extra = make_addr(0x90, 0);
    check(nest_device_store_upsert(&extra, NULL, -50) == NULL,
          "a full store rejects a new address (no silent eviction)");
    check(first != NULL && first->in_use, "the oldest entry survives a full store");
}

static void test_connection_count_semantics(void)
{
    printf("test_connection_count_semantics\n");
    nest_device_store_init();
    const nest_device_addr_t a = make_addr(0x31, 0);
    nest_device_t *d = nest_device_store_upsert(&a, NULL, -55);

    check_eq((long)nest_device_store_connection_count(), 0L, "DISCOVERED is not online");

    nest_device_store_mark_connecting(&a);
    check_eq((long)nest_device_store_connection_count(), 1L, "CONNECTING counts as online");

    nest_device_store_mark_connected(0x0024, &a);
    check_eq((long)d->state, (long)NEST_DEVICE_STATE_CONNECTED, "state is CONNECTED");
    check(nest_device_store_find_by_conn(0x0024) == d, "find_by_conn resolves");
    check_eq((long)nest_device_store_connection_count(), 1L, "CONNECTED counts as online");

    nest_device_store_mark_ready(0x0024, 0x10, 0x12, 0x14);
    check_eq((long)d->state, (long)NEST_DEVICE_STATE_READY, "state is READY");
    check_eq((long)d->status_val_handle, 0x10L, "status val handle stored");
    check_eq((long)d->command_val_handle, 0x12L, "command val handle stored");
    check_eq((long)d->status_ccc_handle, 0x14L, "status CCC handle stored");
    check_eq((long)nest_device_store_connection_count(), 1L, "READY counts as online");

    nest_device_store_mark_disconnected(0x0024);
    check_eq((long)nest_device_store_connection_count(), 0L, "DISCONNECTED drops out of the count");
    check_eq((long)d->conn_handle, (long)NEST_DEVICE_CONN_HANDLE_NONE, "conn handle reset to NONE");
    check_eq((long)d->status_val_handle, 0L, "GATT handles cleared on disconnect");
    check_eq((long)d->command_val_handle, 0L, "command handle cleared on disconnect");
    check(nest_device_store_find_by_conn(0x0024) == NULL, "the stale conn handle no longer resolves");
    check_eq((long)d->state, (long)NEST_DEVICE_STATE_DISCONNECTED, "state is DISCONNECTED");
}

static void test_upsert_does_not_downgrade_a_live_device(void)
{
    printf("test_upsert_does_not_downgrade_a_live_device\n");
    nest_device_store_init();
    const nest_device_addr_t a = make_addr(0x41, 0);
    nest_device_t *d = nest_device_store_upsert(&a, NULL, -50);
    nest_device_store_mark_connected(0x0031, &a);
    nest_device_store_mark_ready(0x0031, 0x20, 0x22, 0x24);

    /* A connected butterfly keeps advertising, so the scan will see it again
     * and upsert it with a fresh RSSI. That must not knock it back to
     * DISCOVERED: the effect router and the scan duty would both see the
     * butterfly drop offline once a second. */
    nest_device_store_upsert(&a, NULL, -44);

    check_eq((long)d->state, (long)NEST_DEVICE_STATE_READY, "a READY device stays READY on re-discovery");
    check_eq((long)d->conn_handle, 0x0031L, "the conn handle survives re-discovery");
    check_eq((long)d->rssi, -44L, "rssi is still refreshed on re-discovery");
    check_eq((long)nest_device_store_connection_count(), 1L, "still counted online");
}

static void test_unknown_handles_are_no_ops(void)
{
    printf("test_unknown_handles_are_no_ops\n");
    nest_device_store_init();
    const nest_device_addr_t a = make_addr(0x51, 0);
    (void)nest_device_store_upsert(&a, NULL, -50);
    /* A handle that belongs to no device must not corrupt a slot. */
    nest_device_store_mark_ready(0x9999, 0x10, 0x12, 0x14);
    nest_device_store_mark_disconnected(0x9999);
    check_eq((long)nest_device_store_connection_count(), 0L, "unknown handles change nothing");
    check(nest_device_store_find_by_conn(0x9999) == NULL, "an unknown handle resolves to nothing");
}

static void test_current_and_select_next(void)
{
    printf("test_current_and_select_next\n");
    nest_device_store_init();
    nest_device_addr_t a0 = make_addr(0x50, 0);
    nest_device_addr_t a1 = make_addr(0x58, 0);
    nest_device_addr_t a2 = make_addr(0x60, 0);
    (void)nest_device_store_upsert(&a0, NULL, -50);
    (void)nest_device_store_upsert(&a1, NULL, -50);
    (void)nest_device_store_upsert(&a2, NULL, -50);

    nest_device_t *cur = nest_device_store_current();
    check(cur != NULL && cur->slot == 0, "current defaults to the first slot");

    check(!nest_device_store_select_next(0), "select_next(0) is a no-op and reports false");
    check(nest_device_store_select_next(1), "select_next(+1) moves");
    check_eq((long)nest_device_store_current()->slot, 1L, "current is now slot 1");
    check(nest_device_store_select_next(-1), "select_next(-1) moves back");
    check_eq((long)nest_device_store_current()->slot, 0L, "current is back at slot 0");

    nest_device_store_set_current(2);
    check_eq((long)nest_device_store_current()->slot, 2L, "set_current selects slot 2");
    check(nest_device_store_select_next(1), "select_next wraps past the last slot");
    check_eq((long)nest_device_store_current()->slot, 0L, "wrapped around to slot 0");

    /* With a single device every candidate is the current one, so there is
     * nothing to move to - and it must say so rather than report success. */
    nest_device_store_init();
    (void)nest_device_store_upsert(&a0, NULL, -50);
    check(!nest_device_store_select_next(1), "select_next with one device reports no change");
}

static void test_update_status(void)
{
    printf("test_update_status\n");
    nest_device_store_init();
    const nest_device_addr_t a = make_addr(0x71, 0);
    nest_device_t *d = nest_device_store_upsert(&a, NULL, -50);
    nest_device_store_mark_connected(0x0041, &a);

    check(!d->has_status, "no status before one arrives");

    nest_papillon_status_t st;
    memset(&st, 0xAB, sizeof(st));
    s_now_us = 5000000; /* 5000 ms */
    nest_device_store_update_status(0x0041, &st);
    check(d->has_status, "status recorded");
    check(memcmp(&d->status, &st, sizeof(st)) == 0, "the status payload is stored verbatim");
    check_eq((long)d->last_status_ms, 5000L, "last_status_ms comes from the stub clock");

    /* A NULL payload or an unknown handle must leave the timestamp alone. */
    s_now_us = 9000000;
    nest_device_store_update_status(0x0041, NULL);
    nest_device_store_update_status(0x9999, &st);
    check_eq((long)d->last_status_ms, 5000L, "an invalid update does not bump the timestamp");
}

static void count_visitor(const nest_device_t *device, void *ctx)
{
    (void)device;
    ++*(int *)ctx;
}

static void test_for_each_visits_only_in_use(void)
{
    printf("test_for_each_visits_only_in_use\n");
    nest_device_store_init();
    nest_device_addr_t a0 = make_addr(0x80, 0);
    nest_device_addr_t a1 = make_addr(0x88, 0);
    (void)nest_device_store_upsert(&a0, NULL, -50);
    (void)nest_device_store_upsert(&a1, NULL, -50);

    int seen = 0;
    nest_device_store_for_each(count_visitor, &seen);
    check_eq((long)seen, 2L, "for_each visits exactly the in-use slots");

    nest_device_store_for_each(NULL, &seen);
    check_eq((long)seen, 2L, "for_each(NULL visitor) is a no-op");
}

int main(void)
{
    test_init_is_empty();
    test_upsert_creates_then_dedupes();
    test_addr_type_is_part_of_identity();
    test_capacity_rejects_without_evicting();
    test_connection_count_semantics();
    test_upsert_does_not_downgrade_a_live_device();
    test_unknown_handles_are_no_ops();
    test_current_and_select_next();
    test_update_status();
    test_for_each_visits_only_in_use();

    printf("device_store: %d checks, %d failures\n", s_checks, s_failures);
    return s_failures == 0 ? 0 : 1;
}
