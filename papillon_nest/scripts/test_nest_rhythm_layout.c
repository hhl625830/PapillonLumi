/* Host unit test for the frozen RHYTHM §8.5.2 roost geometry.
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
 *      scripts/test_nest_rhythm_layout.c main/nest_rhythm_layout.c -lm \
 *      -o /tmp/t_layout
 */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "nest_rhythm_layout.h"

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

static const nest_rhythm_point_t k_expected[NEST_RHYTHM_LAYOUT_SLOT_COUNT] = {
    {277, 261},
    {200, 319},
    {124, 305},
    {54, 244},
    {69, 153},
    {98, 80},
    {189, 40},
    {278, 79},
    {318, 145},
};

static void test_frozen_coordinates(void)
{
    printf("test_frozen_coordinates\n");
    size_t count = 0;
    const nest_rhythm_point_t *points = nest_rhythm_layout_points(&count);
    CHECK(points != NULL, "coordinate table is NULL");
    CHECK(count == NEST_RHYTHM_LAYOUT_SLOT_COUNT,
          "table count is %zu, want %u", count,
          (unsigned)NEST_RHYTHM_LAYOUT_SLOT_COUNT);

    for (uint8_t slot = 0; slot < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++slot) {
        nest_rhythm_point_t point = {0, 0};
        CHECK(nest_rhythm_layout_get(slot, &point),
              "slot %02u is unreadable", (unsigned)(slot + 1U));
        CHECK(point.x == k_expected[slot].x,
              "slot %02u x=%d, want %d", (unsigned)(slot + 1U),
              point.x, k_expected[slot].x);
        CHECK(point.y == k_expected[slot].y,
              "slot %02u y=%d, want %d", (unsigned)(slot + 1U),
              point.y, k_expected[slot].y);
    }

    nest_rhythm_point_t unused;
    CHECK(!nest_rhythm_layout_get(NEST_RHYTHM_LAYOUT_SLOT_COUNT, &unused),
          "out-of-range slot was readable");
    CHECK(!nest_rhythm_layout_get(0, NULL), "NULL output was accepted");
}

static void test_pairwise_spacing(void)
{
    printf("test_pairwise_spacing\n");
    size_t count = 0;
    const nest_rhythm_point_t *points = nest_rhythm_layout_points(&count);
    double minimum = 10000.0;

    for (size_t first = 0; first < count; ++first) {
        for (size_t second = first + 1U; second < count; ++second) {
            const double dx = (double)points[first].x - (double)points[second].x;
            const double dy = (double)points[first].y - (double)points[second].y;
            const double distance = sqrt(dx * dx + dy * dy);
            if (distance < minimum) {
                minimum = distance;
            }
            CHECK(distance >= (double)NEST_RHYTHM_LAYOUT_MIN_SPACING_PX,
                  "slots %02zu/%02zu are %.3f px apart", first + 1U,
                  second + 1U, distance);
        }
    }

    CHECK(fabs(minimum - 77.175126) < 0.001,
          "minimum spacing is %.6f px, want 77.175126", minimum);
    printf("  measured minimum spacing %.3f px\n", minimum);
}

static void test_safe_circle(void)
{
    printf("test_safe_circle\n");
    size_t count = 0;
    const nest_rhythm_point_t *points = nest_rhythm_layout_points(&count);
    const double half_diagonal =
        sqrt(2.0) * ((double)NEST_RHYTHM_LAYOUT_BUTTERFLY_SIZE_PX / 2.0);
    double maximum_corner = 0.0;

    for (size_t slot = 0; slot < count; ++slot) {
        const double dx = (double)points[slot].x -
                          (double)NEST_RHYTHM_LAYOUT_CENTER_X_PX;
        const double dy = (double)points[slot].y -
                          (double)NEST_RHYTHM_LAYOUT_CENTER_Y_PX;
        const double corner = sqrt(dx * dx + dy * dy) + half_diagonal;
        if (corner > maximum_corner) {
            maximum_corner = corner;
        }
        CHECK(corner <= (double)NEST_RHYTHM_LAYOUT_SAFE_RADIUS_PX,
              "slot %02zu farthest corner %.3f exceeds safe radius %d",
              slot + 1U, corner, NEST_RHYTHM_LAYOUT_SAFE_RADIUS_PX);
    }

    CHECK(maximum_corner >= 164.9 && maximum_corner <= 165.1,
          "maximum corner radius %.3f is outside the frozen geometry",
          maximum_corner);
    CHECK(nest_rhythm_layout_selfcheck(), "module selfcheck returned FAIL");
    printf("  measured farthest corner %.3f px\n", maximum_corner);
}

int main(void)
{
    printf("nest_rhythm_layout host test (manual SS8.5.2)\n\n");
    test_frozen_coordinates();
    test_pairwise_spacing();
    test_safe_circle();

    printf("\n%d checks, %d failures\n", s_checks, s_failures);
    if (s_failures == 0) {
        printf("PASS\n");
        return EXIT_SUCCESS;
    }
    printf("FAIL\n");
    return EXIT_FAILURE;
}
