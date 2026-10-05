#include "nest_rhythm_layout.h"

#include <math.h>

/* Product manual §8.5.2, rows 01 through 09. Keep this order stable: the
 * array index is the zero-based pairing slot and the table row is its identity. */
static const nest_rhythm_point_t s_points[NEST_RHYTHM_LAYOUT_SLOT_COUNT] = {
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

const nest_rhythm_point_t *nest_rhythm_layout_points(size_t *count)
{
    if (count != NULL) {
        *count = NEST_RHYTHM_LAYOUT_SLOT_COUNT;
    }
    return s_points;
}

bool nest_rhythm_layout_get(uint8_t slot, nest_rhythm_point_t *out)
{
    if (out == NULL || slot >= NEST_RHYTHM_LAYOUT_SLOT_COUNT) {
        return false;
    }
    *out = s_points[slot];
    return true;
}

bool nest_rhythm_layout_selfcheck(void)
{
    const double half_diagonal =
        sqrt(2.0) * ((double)NEST_RHYTHM_LAYOUT_BUTTERFLY_SIZE_PX / 2.0);

    for (size_t index = 0; index < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++index) {
        const double dx = (double)s_points[index].x -
                          (double)NEST_RHYTHM_LAYOUT_CENTER_X_PX;
        const double dy = (double)s_points[index].y -
                          (double)NEST_RHYTHM_LAYOUT_CENTER_Y_PX;
        const double farthest_corner = sqrt(dx * dx + dy * dy) + half_diagonal;
        if (farthest_corner > (double)NEST_RHYTHM_LAYOUT_SAFE_RADIUS_PX) {
            return false;
        }

        for (size_t other = index + 1U;
             other < NEST_RHYTHM_LAYOUT_SLOT_COUNT; ++other) {
            const double pair_dx = (double)s_points[index].x -
                                   (double)s_points[other].x;
            const double pair_dy = (double)s_points[index].y -
                                   (double)s_points[other].y;
            const double distance = sqrt(pair_dx * pair_dx + pair_dy * pair_dy);
            if (distance < (double)NEST_RHYTHM_LAYOUT_MIN_SPACING_PX) {
                return false;
            }
        }
    }

    return true;
}
