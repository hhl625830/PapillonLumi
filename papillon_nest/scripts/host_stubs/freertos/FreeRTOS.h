#pragma once

/* Host stub for FreeRTOS.h.
 *
 * Scope: only what nest_device_store.c actually uses - the portMUX spinlock
 * that guards the publish of a freshly filled device entry. Host tests are
 * single-threaded, so the critical section is a no-op; the TYPE and the macros
 * still have to exist and still take the lock argument so the shipped
 * translation unit compiles untouched.
 *
 * This is deliberately NOT a FreeRTOS emulation. Everything beyond portMUX is
 * absent on purpose, so a new FreeRTOS dependency in an L1/L2 module fails the
 * host build loudly instead of silently behaving differently than on target -
 * which is the whole point of compiling the shipped .c rather than a copy. */

#include <stdint.h>

typedef struct {
    volatile uint32_t owner;
    volatile uint32_t count;
} portMUX_TYPE;

#define portMUX_INITIALIZER_UNLOCKED \
    { .owner = 0xFFFFFFFFu, .count = 0u }

/* Single-threaded host: nothing to protect. The argument is still consumed so
 * the macro is drop-in compatible with the target build. */
#define portENTER_CRITICAL(mux) ((void)(mux))
#define portEXIT_CRITICAL(mux)  ((void)(mux))
