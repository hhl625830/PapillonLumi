/* Host unit test for the cross-world response contract (L1 DOMAIN, header-only).
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
 *      scripts/test_nest_response.c -o /tmp/t_response
 *
 * butterfly_response_t is the only thing the world layer (L3) hands to
 * nest_effect (L2); nest_effect then decides solo/duet/swarm routing and
 * throttling from it. So the defaults a producer gets from
 * butterfly_response_init() are behaviour, not boilerplate: if "unset" ever
 * stopped meaning SOLO + RELEASE, every world would silently start addressing
 * a group or latching a state it never asked for. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nest_response.h"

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

/* ------------------------------------------------------------------- tests */

static void test_init_zeroes_everything_else(void)
{
    printf("test_init_zeroes_everything_else\n");
    butterfly_response_t r;
    /* Dirty the whole object first: a test that starts from zeroed memory would
     * pass even if init() forgot to clear most fields. */
    memset(&r, 0x5A, sizeof(r));

    butterfly_response_init(&r, BUTTERFLY_RESPONSE_SOURCE_MUSIC);

    check_eq((long)r.source, (long)BUTTERFLY_RESPONSE_SOURCE_MUSIC, "source is the one field init sets");
    check_eq((long)r.duration_ms, 0L, "duration cleared");
    check_eq((long)r.transition_ms, 0L, "transition cleared");
    check_eq((long)r.breath_period_ms, 0L, "breath period cleared");
    check_eq((long)r.breath_amplitude, 0L, "breath amplitude cleared");
    check_eq((long)r.wing_spread, 0L, "wing spread cleared");
    check_eq((long)r.body_core, 0L, "body core cleared");
    check_eq((long)r.edge_light, 0L, "edge light cleared");
    check_eq((long)r.color_temperature, 0L, "colour temperature cleared");
    check_eq((long)r.clarity, 0L, "clarity cleared");
    check_eq((long)r.density, 0L, "density cleared");
    check_eq((long)r.activity, 0L, "activity cleared");
    check_eq((long)r.stillness, 0L, "stillness cleared");
    check_eq((long)r.flow_direction, 0L, "flow direction cleared");
    check_eq((long)r.group_sync, 0L, "group sync cleared");
    check_eq((long)r.warmth, 0L, "warmth cleared");
    check_eq((long)r.moisture, 0L, "moisture cleared");
    check_eq((long)r.growth, 0L, "growth cleared");
}

static void test_init_defaults_are_solo_and_release(void)
{
    printf("test_init_defaults_are_solo_and_release\n");
    butterfly_response_t r;
    memset(&r, 0xFF, sizeof(r));
    butterfly_response_init(&r, BUTTERFLY_RESPONSE_SOURCE_TIME);

    check_eq((long)r.group_mode, (long)BUTTERFLY_GROUP_MODE_SOLO, "unset group mode defaults to SOLO");
    check_eq((long)r.duration_ms, (long)BUTTERFLY_RESPONSE_DURATION_RELEASE_MS,
             "unset duration is the RELEASE sentinel");
    check_eq((long)BUTTERFLY_RESPONSE_DURATION_RELEASE_MS, 0L, "RELEASE is spelled as 0 ms");
}

static void test_init_is_null_safe(void)
{
    printf("test_init_is_null_safe\n");
    /* init() documents a NULL guard; the UI passes pointers it does not own, so
     * this has to stay safe rather than dereference. */
    butterfly_response_init(NULL, BUTTERFLY_RESPONSE_SOURCE_NATURE);
    check(true, "init(NULL) returns without faulting");
}

static void test_source_names(void)
{
    printf("test_source_names\n");
    check(strcmp(butterfly_response_source_name(BUTTERFLY_RESPONSE_SOURCE_TIME), "TIME") == 0, "TIME");
    check(strcmp(butterfly_response_source_name(BUTTERFLY_RESPONSE_SOURCE_COSMOS), "COSMOS") == 0, "COSMOS");
    check(strcmp(butterfly_response_source_name(BUTTERFLY_RESPONSE_SOURCE_NATURE), "NATURE") == 0, "NATURE");
    check(strcmp(butterfly_response_source_name(BUTTERFLY_RESPONSE_SOURCE_MUSIC), "MUSIC") == 0, "MUSIC");
    check(strcmp(butterfly_response_source_name(BUTTERFLY_RESPONSE_SOURCE_RHYTHM), "RHYTHM") == 0, "RHYTHM");
    /* An out-of-range value must not fall through to a bogus string. */
    check(strcmp(butterfly_response_source_name((butterfly_response_source_t)99), "UNKNOWN") == 0,
          "an unknown source prints UNKNOWN");
}

static void test_group_mode_and_signed_fields(void)
{
    printf("test_group_mode_and_signed_fields\n");
    check_eq((long)BUTTERFLY_GROUP_MODE_SOLO, 0L, "SOLO is 0");
    check(BUTTERFLY_GROUP_MODE_SWARM > BUTTERFLY_GROUP_MODE_DUET, "SWARM is the largest group");

    butterfly_response_t r;
    butterfly_response_init(&r, BUTTERFLY_RESPONSE_SOURCE_RHYTHM);
    /* flow_direction is documented as -127..127, so it must be signed. */
    r.flow_direction = -127;
    check_eq((long)r.flow_direction, -127L, "flow_direction holds -127 (signed)");
    r.flow_direction = 127;
    check_eq((long)r.flow_direction, 127L, "flow_direction holds +127");
    check_eq((long)sizeof(r.flow_direction), 1L, "flow_direction is one byte");
}

int main(void)
{
    test_init_zeroes_everything_else();
    test_init_defaults_are_solo_and_release();
    test_init_is_null_safe();
    test_source_names();
    test_group_mode_and_signed_fields();

    printf("response: %d checks, %d failures\n", s_checks, s_failures);
    return s_failures == 0 ? 0 : 1;
}
