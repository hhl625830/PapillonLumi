/* Host unit test for the T02-P0 L1 serializer:
 * nest_butterfly_effect_encode() in main/nest_papillon_protocol.c.
 *
 * Compile (pure C11, no ESP-IDF, no LVGL):
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
 *      scripts/test_nest_effect_encode.c main/nest_papillon_protocol.c \
 *      -o /tmp/t_encode
 *
 * The point of T02-P0 is that the wire format is testable without hardware, so
 * this test asserts the byte layout directly instead of observing a transport.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nest_papillon_protocol.h"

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

static void check_eq_int(long got, long want, const char *what)
{
    ++s_checks;
    if (got != want) {
        ++s_failures;
        printf("  FAIL: %s (got %ld, want %ld)\n", what, got, want);
    } else {
        printf("  ok  : %s = %ld\n", what, got);
    }
}

/* ---------------------------------------------------------------- builders */

static nest_butterfly_effect_t effect_simple(nest_papillon_command_id_t id)
{
    nest_butterfly_effect_t effect;
    memset(&effect, 0, sizeof(effect));
    effect.command_id = id;
    effect.payload_len = 0;
    return effect;
}

static nest_butterfly_effect_t effect_bytes(nest_papillon_command_id_t id,
                                            const uint8_t *bytes, size_t len)
{
    nest_butterfly_effect_t effect;
    memset(&effect, 0, sizeof(effect));
    effect.command_id = id;
    effect.payload_len = len;
    if (len > 0U) {
        memcpy(effect.payload, bytes, len);
    }
    return effect;
}

/* ------------------------------------------------------------------- tests */

static void test_command_only_command(void)
{
    printf("test_command_only_command\n");
    uint8_t out[16] = {0};
    const nest_butterfly_effect_t effect =
        effect_simple(NEST_PAPILLON_CMD_DEFAULT);

    const size_t len = nest_butterfly_effect_encode(&effect, out, sizeof(out));

    check_eq_int((long)len, 1, "DEFAULT encodes to 1 byte");
    check_eq_int((long)out[0], 0x09, "byte 0 is the command id 0x09");
    check_eq_int((long)out[1], 0, "no payload byte is written");
}

static void test_payload_layout(void)
{
    printf("test_payload_layout\n");
    uint8_t out[16] = {0};
    const uint8_t rgb[3] = {0x11, 0x22, 0x33};
    const nest_butterfly_effect_t effect =
        effect_bytes(NEST_PAPILLON_CMD_SET_COLOR, rgb, sizeof(rgb));

    const size_t len = nest_butterfly_effect_encode(&effect, out, sizeof(out));

    check_eq_int((long)len, 4, "SET_COLOR encodes to 4 bytes");
    check_eq_int((long)out[0], 0x05, "byte 0 = SET_COLOR (0x05)");
    check_eq_int((long)out[1], 0x11, "byte 1 = r");
    check_eq_int((long)out[2], 0x22, "byte 2 = g");
    check_eq_int((long)out[3], 0x33, "byte 3 = b");
}

static void test_rhythm_energy_is_one_byte(void)
{
    printf("test_rhythm_energy_is_one_byte\n");
    uint8_t out[16] = {0};
    const uint8_t energy[1] = {201};
    const nest_butterfly_effect_t effect =
        effect_bytes(NEST_PAPILLON_CMD_MUSIC_ENERGY, energy, sizeof(energy));

    const size_t len = nest_butterfly_effect_encode(&effect, out, sizeof(out));

    check_eq_int((long)len, 2, "MUSIC_ENERGY encodes to 2 bytes");
    check_eq_int((long)out[0], 0x1e, "byte 0 = MUSIC_ENERGY (0x1e)");
    check_eq_int((long)out[1], 201, "byte 1 = activity");
    /* T02-P0/V-34: nothing beyond the energy byte is ever serialized. */
    check_eq_int((long)out[2], 0, "no BPM / phase / section byte follows");
}

static void test_full_payload_width(void)
{
    printf("test_full_payload_width\n");
    uint8_t out[16] = {0};
    uint8_t payload[NEST_BUTTERFLY_EFFECT_PAYLOAD_MAX];
    for (size_t i = 0; i < sizeof(payload); ++i) {
        payload[i] = (uint8_t)(0xa0u + i);
    }
    const nest_butterfly_effect_t effect =
        effect_bytes(NEST_PAPILLON_CMD_WAVE, payload, sizeof(payload));

    const size_t len = nest_butterfly_effect_encode(&effect, out, sizeof(out));

    check_eq_int((long)len, (long)(NEST_BUTTERFLY_EFFECT_PAYLOAD_MAX + 1U),
                 "widest document encodes to PAYLOAD_MAX + 1 bytes");
    check_eq_int((long)out[0], 0x1f, "byte 0 = WAVE (0x1f)");
    bool payload_intact = true;
    for (size_t i = 0; i < sizeof(payload); ++i) {
        if (out[i + 1U] != payload[i]) {
            payload_intact = false;
        }
    }
    check(payload_intact, "all 8 payload bytes are copied verbatim");
}

static void test_capacity_boundary(void)
{
    printf("test_capacity_boundary\n");
    uint8_t out[16] = {0};
    const uint8_t rgb[3] = {1, 2, 3};
    const nest_butterfly_effect_t effect =
        effect_bytes(NEST_PAPILLON_CMD_SET_COLOR, rgb, sizeof(rgb));

    check_eq_int((long)nest_butterfly_effect_encode(&effect, out, 4), 4,
                 "cap == needed is accepted");
    check_eq_int((long)nest_butterfly_effect_encode(&effect, out, 3), 0,
                 "cap == needed - 1 is refused");
    check_eq_int((long)nest_butterfly_effect_encode(&effect, out, 1), 0,
                 "cap == 1 is refused for a 4-byte document");
    check_eq_int((long)nest_butterfly_effect_encode(&effect, out, 0), 0,
                 "cap == 0 is refused");

    const nest_butterfly_effect_t bare = effect_simple(NEST_PAPILLON_CMD_OFF);
    check_eq_int((long)nest_butterfly_effect_encode(&bare, out, 1), 1,
                 "a command-only document fits cap == 1");
    check_eq_int((long)nest_butterfly_effect_encode(&bare, out, 0), 0,
                 "a command-only document still needs cap >= 1");
}

static void test_refuses_to_touch_output_when_cap_short(void)
{
    printf("test_refuses_to_touch_output_when_cap_short\n");
    uint8_t out[8];
    memset(out, 0xee, sizeof(out));
    const uint8_t rgb[3] = {9, 9, 9};
    const nest_butterfly_effect_t effect =
        effect_bytes(NEST_PAPILLON_CMD_SET_COLOR, rgb, sizeof(rgb));

    const size_t len = nest_butterfly_effect_encode(&effect, out, 2);

    check_eq_int((long)len, 0, "short cap returns 0");
    bool untouched = true;
    for (size_t i = 0; i < sizeof(out); ++i) {
        if (out[i] != 0xee) {
            untouched = false;
        }
    }
    check(untouched, "output buffer is untouched when encoding is refused");
}

static void test_invalid_inputs(void)
{
    printf("test_invalid_inputs\n");
    uint8_t out[16] = {0};

    check_eq_int((long)nest_butterfly_effect_encode(NULL, out, sizeof(out)), 0,
                 "NULL effect is refused");
    check_eq_int((long)nest_butterfly_effect_encode(&(nest_butterfly_effect_t){
                     .command_id = NEST_PAPILLON_CMD_OFF,
                     .payload_len = 0},
                 NULL, sizeof(out)),
                 0, "NULL output is refused");

    /* payload_len beyond the bounded document is a malformed effect. */
    nest_butterfly_effect_t oversized;
    memset(&oversized, 0, sizeof(oversized));
    oversized.command_id = NEST_PAPILLON_CMD_SET_COLOR;
    oversized.payload_len = NEST_BUTTERFLY_EFFECT_PAYLOAD_MAX + 1U;
    check_eq_int((long)nest_butterfly_effect_encode(&oversized, out,
                                                    sizeof(out)),
                 0, "payload_len > PAYLOAD_MAX is refused");

    /* A command id outside one byte cannot be framed. */
    nest_butterfly_effect_t bad_id;
    memset(&bad_id, 0, sizeof(bad_id));
    bad_id.command_id = (nest_papillon_command_id_t)0x1ff;
    bad_id.payload_len = 0;
    check_eq_int((long)nest_butterfly_effect_encode(&bad_id, out, sizeof(out)),
                 0, "command_id > 0xff is refused");

    nest_butterfly_effect_t negative_id;
    memset(&negative_id, 0, sizeof(negative_id));
    negative_id.command_id = (nest_papillon_command_id_t)(-1);
    negative_id.payload_len = 0;
    check_eq_int(
        (long)nest_butterfly_effect_encode(&negative_id, out, sizeof(out)), 0,
        "negative command_id is refused");
}

static void test_matches_command_encoders(void)
{
    printf("test_matches_command_encoders\n");
    /* T02-P0 collapses every command into one document, so the document path
     * must agree with the pre-existing per-command encoders byte for byte. */
    uint8_t via_document[8] = {0};
    uint8_t via_command[8] = {0};

    const nest_butterfly_effect_t color =
        effect_bytes(NEST_PAPILLON_CMD_SET_COLOR,
                     (const uint8_t[]){0x40, 0x80, 0xc0}, 3);
    const size_t doc_len =
        nest_butterfly_effect_encode(&color, via_document, sizeof(via_document));
    const size_t cmd_len =
        nest_papillon_encode_color_command(0x40, 0x80, 0xc0, via_command,
                                           sizeof(via_command));

    check_eq_int((long)doc_len, (long)cmd_len,
                 "document and command encoders agree on length");
    check(memcmp(via_document, via_command, doc_len) == 0,
          "document and command encoders agree on bytes");

    const nest_butterfly_effect_t energy =
        effect_bytes(NEST_PAPILLON_CMD_MUSIC_ENERGY, (const uint8_t[]){77}, 1);
    const size_t energy_doc_len = nest_butterfly_effect_encode(
        &energy, via_document, sizeof(via_document));
    const size_t energy_cmd_len =
        nest_papillon_encode_music_energy(77, via_command, sizeof(via_command));

    check_eq_int((long)energy_doc_len, (long)energy_cmd_len,
                 "MUSIC_ENERGY lengths agree");
    check(memcmp(via_document, via_command, energy_doc_len) == 0,
          "MUSIC_ENERGY bytes agree");
}

int main(void)
{
    test_command_only_command();
    test_payload_layout();
    test_rhythm_energy_is_one_byte();
    test_full_payload_width();
    test_capacity_boundary();
    test_refuses_to_touch_output_when_cap_short();
    test_invalid_inputs();
    test_matches_command_encoders();

    printf("\n%d checks, %d failures\n", s_checks, s_failures);
    if (s_failures == 0) {
        printf("PASS\n");
        return 0;
    }
    printf("FAIL\n");
    return 1;
}
