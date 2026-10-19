/* Host contract test for the T1 seven-field transition context AND for the T2-T6
 * transition clock in nest_transition.c (V-15/V-16/V-17).
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
 *      scripts/test_nest_transition.c main/nest_page_manager.c \
 *      main/nest_transition.c -o /tmp/t_trans
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "nest_page_manager.h"
#include "nest_transition.h"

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

static void test_enum_domains(void)
{
    printf("test_enum_domains\n");
    CHECK(NEST_TRANSITION_PHASE_IDLE == 0, "IDLE must be zero");
    CHECK(NEST_TRANSITION_PHASE_DRAGGING == 1, "DRAGGING must be one");
    CHECK(NEST_TRANSITION_PHASE_SETTLING == 2, "SETTLING must be two");
    CHECK(NEST_TRANSITION_PHASE_COMMITTED == 3, "COMMITTED must be three");
    CHECK(NEST_TRANSITION_PHASE_CANCELLED == 4, "CANCELLED must be four");
    CHECK(NEST_TRANSITION_DIR_LEFT == -1, "LEFT must be -1");
    CHECK(NEST_TRANSITION_DIR_NONE == 0, "NONE must be zero");
    CHECK(NEST_TRANSITION_DIR_RIGHT == 1, "RIGHT must be one");
    CHECK(NEST_PAGE_PROGRESS_PERMILLE_FULL == 1000,
          "full progress must be 1000 permille");
    CHECK(NEST_TRANSITION_REVERSE_BOUNDARY_PERMILLE == 500,
          "reverse boundary must be 500 permille");
}

static void test_field_layout(void)
{
    printf("test_field_layout\n");
    CHECK(offsetof(transition_context_t, from_page) == 0U,
          "from_page offset is %zu, want 0",
          offsetof(transition_context_t, from_page));
    CHECK(offsetof(transition_context_t, to_page) == 4U,
          "to_page offset is %zu, want 4",
          offsetof(transition_context_t, to_page));
    CHECK(offsetof(transition_context_t, direction) == 8U,
          "direction offset is %zu, want 8",
          offsetof(transition_context_t, direction));
    CHECK(offsetof(transition_context_t, progress_permille) == 12U,
          "progress offset is %zu, want 12",
          offsetof(transition_context_t, progress_permille));
    CHECK(sizeof(((transition_context_t *)0)->progress_permille) == sizeof(int16_t),
          "progress is not int16_t-sized");
    CHECK(offsetof(transition_context_t, velocity_px_s) == 16U,
          "velocity offset is %zu, want 16",
          offsetof(transition_context_t, velocity_px_s));
    CHECK(sizeof(((transition_context_t *)0)->velocity_px_s) == sizeof(int32_t),
          "velocity is not int32_t-sized");
    CHECK(offsetof(transition_context_t, phase) == 20U,
          "phase offset is %zu, want 20",
          offsetof(transition_context_t, phase));
    CHECK(offsetof(transition_context_t, interruptible) == 24U,
          "interruptible offset is %zu, want 24",
          offsetof(transition_context_t, interruptible));
    CHECK(sizeof(transition_context_t) == 28U,
          "transition_context_t size is %zu, want 28",
          sizeof(transition_context_t));
}

static void test_manager_populates_contract(void)
{
    printf("test_manager_populates_contract\n");
    nest_page_manager_init();
    const transition_context_t *context = nest_page_manager_context();
    CHECK(context != NULL, "manager context is NULL");
    CHECK(context->from_page == NEST_PAGE_TIME, "initial from page is %d",
          (int)context->from_page);
    CHECK(context->to_page == NEST_PAGE_TIME, "initial to page is %d",
          (int)context->to_page);
    CHECK(context->direction == NEST_TRANSITION_DIR_NONE,
          "initial direction is %d", (int)context->direction);
    CHECK(context->progress_permille == 0,
          "initial progress is %d", context->progress_permille);
    CHECK(context->velocity_px_s == 0, "initial velocity is %ld",
          (long)context->velocity_px_s);
    CHECK(context->phase == NEST_TRANSITION_PHASE_IDLE,
          "initial phase is %d", (int)context->phase);
    CHECK(!context->interruptible, "initial context is interruptible");

    transition_context_t gesture = {
        .from_page = NEST_PAGE_TIME,
        .to_page = NEST_PAGE_COSMOS,
        .direction = NEST_TRANSITION_DIR_LEFT,
        .progress_permille = -750,
        .velocity_px_s = -72000,
        .phase = NEST_TRANSITION_PHASE_SETTLING,
        .interruptible = true,
    };
    CHECK(nest_page_manager_request_next_ex(1, &gesture),
          "forward request was rejected");
    context = nest_page_manager_context();
    CHECK(context->from_page == NEST_PAGE_TIME, "committed from page is %d",
          (int)context->from_page);
    CHECK(context->to_page == NEST_PAGE_COSMOS, "committed to page is %d",
          (int)context->to_page);
    CHECK(context->direction == NEST_TRANSITION_DIR_LEFT,
          "committed direction is %d", (int)context->direction);
    CHECK(context->progress_permille == -750,
          "committed progress is %d", context->progress_permille);
    CHECK(context->velocity_px_s == -72000,
          "32-bit velocity was truncated to %ld", (long)context->velocity_px_s);
    CHECK(context->phase == NEST_TRANSITION_PHASE_COMMITTED,
          "committed phase is %d", (int)context->phase);
    CHECK(context->interruptible, "interruptible flag was lost");
}


/* ------------------------------------------------- T2-T6 transition clock -- */

static void test_transition_duration_and_phase(void)
{
    printf("test_transition_duration_and_phase\n");
    nest_transition_init();
    CHECK(!nest_transition_active(), "idle after init");
    CHECK(!nest_transition_input_locked(), "idle does not lock input");

    nest_transition_begin(NEST_PAGE_TIME, NEST_PAGE_COSMOS, NEST_TRANSITION_DIR_LEFT);
    CHECK(nest_transition_active(), "begin() starts the clock");
    CHECK(nest_transition_context()->phase == NEST_TRANSITION_PHASE_SETTLING,
          "T1: a committed switch enters SETTLING");
    CHECK(nest_transition_input_locked(), "T4: SETTLING locks input");

    /* T2: 260 ms total. */
    CHECK(nest_transition_tick(130), "still running at 130 ms");
    const int16_t mid = nest_transition_progress_permille();
    CHECK(mid > 500, "ease-out is past the half way point at 130 ms (%d)", mid);
    CHECK(!nest_transition_tick(130), "finished at 260 ms");
    CHECK(nest_transition_progress_permille() == 1000, "progress saturates at 1000");
    CHECK(nest_transition_context()->phase == NEST_TRANSITION_PHASE_COMMITTED,
          "T1: COMMITTED after the clock ends");

    /* T4: the 80 ms that follow still swallow input. */
    CHECK(nest_transition_input_locked(), "T4: 80 ms cooldown still locks input");
    CHECK(!nest_transition_tick(40), "cooldown is not a transition");
    CHECK(nest_transition_input_locked(), "still locked at 40 ms of cooldown");
    (void)nest_transition_tick(40);
    CHECK(!nest_transition_input_locked(), "input released after 80 ms");
}

static void test_transition_crossfade_weights(void)
{
    printf("test_transition_crossfade_weights\n");
    nest_transition_init();
    nest_transition_begin(NEST_PAGE_NATURE, NEST_PAGE_MUSIC, NEST_TRANSITION_DIR_LEFT);

    /* T5: out-going fades out, in-coming fades in, and they never both sit at
     * full strength. */
    uint32_t steps = 0;
    while (nest_transition_active() && steps < 100u) {
        (void)nest_transition_tick(20);
        ++steps;
        const uint32_t from = nest_transition_weight(NEST_PAGE_NATURE);
        const uint32_t to = nest_transition_weight(NEST_PAGE_MUSIC);
        const uint32_t other = nest_transition_weight(NEST_PAGE_RHYTHM);
        CHECK(other == 0, "a world that is not part of the switch stays silent");
        CHECK(from <= 1000 && to <= 1000, "weights stay within 0..1000");
    }
    CHECK(nest_transition_weight(NEST_PAGE_NATURE) == 0, "out-going ends at 0");
    CHECK(nest_transition_weight(NEST_PAGE_MUSIC) == 1000, "in-coming ends at 1000");
    CHECK(steps == 13u, "260 ms at 20 ms steps is 13 ticks (%u)", steps);
}

static void test_transition_reverse_boundary(void)
{
    printf("test_transition_reverse_boundary\n");

    /* T3's window is the first half of the run, counted on *elapsed* time.
     * ease-out is front-loaded and crosses half its travel 54 ms in, and
     * nest_gesture only emits a step on release - a boundary drawn on eased
     * progress would leave a window no reverse gesture could arrive inside. */
    nest_transition_init();
    nest_transition_begin(NEST_PAGE_MUSIC, NEST_PAGE_RHYTHM, NEST_TRANSITION_DIR_LEFT);
    (void)nest_transition_tick(NEST_TRANSITION_DURATION_MS / 2); /* right on the mark */

    CHECK(!nest_transition_reverse(),
          "T3: at the half-way mark the switch has committed and cannot be cancelled");
    CHECK(nest_transition_context()->from_page == NEST_PAGE_MUSIC,
          "a refused cancel moves nothing");
    CHECK(nest_transition_context()->to_page == NEST_PAGE_RHYTHM, "target is unchanged");

    while (nest_transition_active()) {
        (void)nest_transition_tick(20);
    }
    CHECK(nest_transition_context()->phase == NEST_TRANSITION_PHASE_COMMITTED,
          "the switch ran to completion");
    CHECK(nest_transition_weight(NEST_PAGE_RHYTHM) == 1000, "arrived at RHYTHM");

    /* Inside the window the cancel is accepted, and it unwinds rather than
     * restarting the run in the other direction. */
    nest_transition_init();
    nest_transition_begin(NEST_PAGE_MUSIC, NEST_PAGE_RHYTHM, NEST_TRANSITION_DIR_LEFT);
    (void)nest_transition_tick(40);

    const uint16_t weight_before = nest_transition_weight(NEST_PAGE_MUSIC);
    const int16_t offset_before = nest_transition_offset_x(NEST_PAGE_MUSIC);
    const uint8_t opacity_before = nest_transition_opacity(NEST_PAGE_MUSIC);

    CHECK(nest_transition_reverse(), "T3: accepted inside the window");
    CHECK(nest_transition_context()->from_page == NEST_PAGE_MUSIC,
          "T3: the cancel does not swap origin and target");
    CHECK(nest_transition_context()->to_page == NEST_PAGE_RHYTHM,
          "the target keeps its role");
    CHECK(nest_transition_context()->phase == NEST_TRANSITION_PHASE_CANCELLED,
          "T3: the cancel is recorded as CANCELLED");

    /* Continuity is the whole point of unwinding: the frame after the cancel has
     * to look like the frame before it. Swapping the roles, or mirroring the
     * elapsed value, jumps both animated values to the far end of the curve. */
    CHECK(nest_transition_weight(NEST_PAGE_MUSIC) == weight_before,
          "T3: weight is continuous across the cancel (%u -> %u)", weight_before,
          nest_transition_weight(NEST_PAGE_MUSIC));
    CHECK(nest_transition_offset_x(NEST_PAGE_MUSIC) == offset_before,
          "offset is continuous across the cancel (%d -> %d)", offset_before,
          nest_transition_offset_x(NEST_PAGE_MUSIC));
    CHECK(nest_transition_opacity(NEST_PAGE_MUSIC) == opacity_before,
          "opacity is continuous across the cancel (%u -> %u)", opacity_before,
          nest_transition_opacity(NEST_PAGE_MUSIC));

    (void)nest_transition_tick(1);
    CHECK(nest_transition_weight(NEST_PAGE_MUSIC) > weight_before,
          "the rewind moves towards the origin page");

    /* Unwinding an unwind would only re-run the switch being undone. */
    CHECK(!nest_transition_reverse(), "T3: no reverse while the rewind runs");

    uint32_t steps = 0;
    while (nest_transition_active() && steps < 100u) {
        (void)nest_transition_tick(20);
        ++steps;
    }
    CHECK(steps == 2u, "the rewind takes as long as the run it undoes (%u ticks)", steps);
    CHECK(nest_transition_weight(NEST_PAGE_MUSIC) == 1000, "cancelled back to MUSIC");
    CHECK(nest_transition_weight(NEST_PAGE_RHYTHM) == 0, "RHYTHM goes silent again");
    CHECK(nest_transition_input_locked(), "a cancel earns the same 80 ms cooldown");

    /* A finished transition cannot be reversed any more. */
    CHECK(!nest_transition_reverse(), "no reverse after the clock ended");
}

static void test_manager_cancel(void)
{
    printf("test_manager_cancel\n");

    /* The page manager owns world switching, so cancelling has to go through it:
     * app_main only reports the gesture. With the clock now armed outside the
     * platform guard this drives the real path, not a hand-built one. */
    nest_transition_init();
    nest_page_manager_init();
    CHECK(nest_page_manager_request_next_ex(1, NULL), "step forward was rejected");
    CHECK(nest_page_manager_get_page() == NEST_PAGE_COSMOS, "now on COSMOS (%d)",
          (int)nest_page_manager_get_page());
    CHECK(nest_transition_active(), "the step armed the clock");

    (void)nest_transition_tick(40);
    CHECK(nest_page_manager_reverse(), "T3: the manager cancels the switch");
    CHECK(nest_page_manager_get_page() == NEST_PAGE_TIME,
          "T3: the app reports the origin page again (%d)",
          (int)nest_page_manager_get_page());
    CHECK(nest_page_manager_context()->phase == NEST_TRANSITION_PHASE_CANCELLED,
          "T3: the manager's own record says CANCELLED");

    while (nest_transition_active()) {
        (void)nest_transition_tick(20);
    }
    CHECK(nest_page_manager_get_page() == NEST_PAGE_TIME, "still on TIME after the rewind");
    CHECK(nest_transition_weight(NEST_PAGE_TIME) == 1000, "TIME is the resting page");

    /* Past the window there is nothing to cancel, and the page must not move. */
    CHECK(!nest_page_manager_reverse(), "no cancel when nothing is running");
    CHECK(nest_page_manager_get_page() == NEST_PAGE_TIME, "a refused cancel moves nothing");
}

static void test_transition_visual(void)
{
    printf("test_transition_visual\n");
    nest_transition_init();
    nest_transition_begin(NEST_PAGE_TIME, NEST_PAGE_NATURE, NEST_TRANSITION_DIR_RIGHT);

    /* T6: both pages stay opaque; the outgoing and incoming pages only change
     * position. Keeping the incoming page opaque avoids blending two scenes
     * into the transient ghost reported during real page changes. */
    const int16_t entry_offset_start = nest_transition_offset_x(NEST_PAGE_NATURE);
    CHECK(entry_offset_start == -(int16_t)NEST_TRANSITION_SLIDE_PX,
          "a rightward step enters from the left, one screen away (%d)",
          entry_offset_start);
    CHECK(nest_transition_opacity(NEST_PAGE_NATURE) == 255, "entering page starts fully opaque");
    CHECK(nest_transition_opacity(NEST_PAGE_TIME) == 255, "leaving page starts opaque");

    /* Both pages stay opaque in the middle too; only their position changes.
     * The two of them together still cover the panel exactly. */
    (void)nest_transition_tick(80);
    const int16_t exit_offset = nest_transition_offset_x(NEST_PAGE_TIME);
    const int16_t entry_offset = nest_transition_offset_x(NEST_PAGE_NATURE);
    CHECK(exit_offset > 0 && exit_offset < (int16_t)NEST_TRANSITION_SLIDE_PX,
          "leaving page is sliding out to the right (%d)", exit_offset);
    CHECK(exit_offset - entry_offset == (int16_t)NEST_TRANSITION_SLIDE_PX,
          "the two pages stay edge to edge - no seam for the background (%d / %d)",
          exit_offset, entry_offset);
    CHECK(nest_transition_opacity(NEST_PAGE_TIME) == 255, "leaving page stays opaque through the transition");
    CHECK(nest_transition_opacity(NEST_PAGE_NATURE) == 255, "entering page stays opaque at 80 ms");

    uint32_t guard = 0;
    while (nest_transition_active() && guard < 100u) {
        (void)nest_transition_tick(20);
        ++guard;
    }
    CHECK(nest_transition_offset_x(NEST_PAGE_NATURE) == 0,
          "entering page lands at rest on x=0");
    CHECK(nest_transition_opacity(NEST_PAGE_NATURE) == 255, "entering page ends opaque");
    /* The clock has stopped, so this is the idle state naming its owner: the
     * leaving page is hidden and reset to opaque by
     * nest_ui_apply_transition()'s trailing frame. */
    CHECK(nest_transition_opacity(NEST_PAGE_TIME) == 0, "once the clock stops only the arriving page owns the frame");

    /* A second run, sampled near the end, verifies opacity remains stable for
     * the full transition duration. */
    nest_transition_init();
    nest_transition_begin(NEST_PAGE_TIME, NEST_PAGE_NATURE, NEST_TRANSITION_DIR_RIGHT);
    (void)nest_transition_tick(240);
    CHECK(nest_transition_active(), "still running at 240 ms");
    CHECK(nest_transition_opacity(NEST_PAGE_TIME) == 255, "leaving page stays opaque at 240 ms");
    CHECK(nest_transition_opacity(NEST_PAGE_NATURE) == 255, "entering page stays opaque at 240 ms");
}

int main(void)
{
    printf("nest_transition host test (manual T1 contract + T2-T6 clock)\n\n");
    test_enum_domains();
    test_field_layout();
    test_manager_populates_contract();
    test_transition_duration_and_phase();
    test_transition_crossfade_weights();
    test_transition_reverse_boundary();
    test_manager_cancel();
    test_transition_visual();

    printf("\n%d checks, %d failures\n", s_checks, s_failures);
    if (s_failures == 0) {
        printf("PASS\n");
        return EXIT_SUCCESS;
    }
    printf("FAIL\n");
    return EXIT_FAILURE;
}
