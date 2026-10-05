#pragma once

/* L1 DOMAIN: page/world identity and the gesture transition context.
 *
 * This header is allowed to depend on nothing but the C standard library.
 * No LVGL, no HAL, no NimBLE, no ESP-IDF headers - that is what keeps the
 * world list reusable by the page manager (L4), the UI (L3) and any future
 * world module without dragging the display stack along.
 *
 * Source of truth: product manual (FROZEN) §2.1 - five worlds plus the boot
 * sequence. BOOT is not a world, so it has no slot here.
 */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NEST_PAGE_TIME = 0,
    NEST_PAGE_COSMOS,
    NEST_PAGE_NATURE,
    NEST_PAGE_MUSIC,
    NEST_PAGE_RHYTHM,
    NEST_PAGE_COUNT,
} nest_page_t;

typedef enum {
    NEST_TRANSITION_PHASE_IDLE = 0,
    NEST_TRANSITION_PHASE_DRAGGING,
    NEST_TRANSITION_PHASE_SETTLING,
    NEST_TRANSITION_PHASE_COMMITTED,
    NEST_TRANSITION_PHASE_CANCELLED,
} nest_transition_phase_t;

typedef enum {
    NEST_TRANSITION_DIR_LEFT  = -1,
    NEST_TRANSITION_DIR_NONE  = 0,
    NEST_TRANSITION_DIR_RIGHT = 1,
} nest_transition_direction_t;

typedef struct {
    nest_page_t from_page;
    nest_page_t to_page;
    nest_transition_direction_t direction;
    int16_t progress_permille;   /* -1000..1000；符号跟随 direction */
    int32_t velocity_px_s;       /* 带符号 px/s。原实现用 int16_t，慢速大位移会溢出 */
    nest_transition_phase_t phase;
    bool interruptible;
} transition_context_t;

#define NEST_PAGE_PROGRESS_PERMILLE_FULL 1000
#define NEST_TRANSITION_REVERSE_BOUNDARY_PERMILLE 500

#ifdef __cplusplus
}
#endif
