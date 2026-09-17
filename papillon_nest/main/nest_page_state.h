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

/* Fully committed transition, i.e. 1.000. Kept here so the app layer can cap
 * the gesture progress it reports without inventing its own scale. */
#define NEST_PAGE_PROGRESS_PERMILLE_FULL 1000

/* Hand-off record between the gesture owner (app layer) and the page manager.
 *
 * Manual §10.3 requires a transition to carry progress / velocity /
 * interruption / reverse so it can be driven, cut short and reversed by the
 * finger. Batch B records all four. The transition itself is still committed
 * instantly (see nest_page_manager.c), so nothing here changes the paging
 * behaviour yet - the fields exist so the animation engine can consume them
 * without another migration.
 *
 * Ownership: `from` / `to` are filled by the page manager. The app layer only
 * fills the four gesture fields and leaves `from` / `to` untouched. */
typedef struct {
    nest_page_t from;
    nest_page_t to;
    int16_t     progress_permille;   /* -1000..1000 */
    int16_t     velocity_px_s;
    bool        interrupted;
    bool        reversed;
} transition_context_t;

#ifdef __cplusplus
}
#endif
