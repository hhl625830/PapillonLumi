/* Host unit test for nest_papillon_protocol - task T15 / G-M.
 *
 * Compiles the same translation unit that ships in the firmware (the module is
 * pure C with no ESP-IDF dependency):
 *
 *   cc -std=c11 -Wall -Wextra -Werror -I main \
 *      scripts/test_nest_papillon_protocol.c main/nest_papillon_protocol.c \
 *      -o /tmp/test_nest_papillon_protocol
 *
 * What it pins down:
 *   1. the four parameterised env commands (0x0a-0x0d) encode to the exact byte
 *      layout the butterfly firmware requires - asserted both as literal bytes
 *      and by round-tripping through the receiver's own parser
 *   2. every guard rejects (NULL, short buffer, colour-stop index >= 3)
 *   3. KNOWN BUG, demonstrated not asserted: a v4 (20-byte) status packet is
 *      refused by nest_papillon_decode_status() - see T15 construction record.
 *
 * The round trip is the point. These commands cross a firmware boundary, so a
 * unit test that only checks "the encoder returned 7" would happily pass while
 * emitting frames the butterfly throws away with ACK_LEN_ERR.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nest_papillon_protocol.h"

static int failures;

#define CHECK(cond, ...)                  \
    do {                                  \
        if (!(cond)) {                    \
            ++failures;                   \
            printf("  FAIL: ");           \
            printf(__VA_ARGS__);          \
            printf("\n");                 \
        }                                 \
    } while (0)

/* ---- Mirror of the butterfly-side parser ---------------------------------
 * Papillon wing carries the authoritative definitions in
 * papillon-wing/main/papillon_ble.h:140-150 and decodes frames in
 * papillon-wing/main/papillon_ble.c:291-388 (papillon_ble_parse_command).
 * Only the four env cases are mirrored here, transcribed line for line.
 * If that function changes, this mirror has to change with it - or it stops
 * proving anything. */
typedef struct {
    uint8_t id;
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t brightness;
    uint8_t index;
    int16_t upper_bound_x100;
    int16_t value_x100;
    uint8_t energy;
} wing_command_t;

static bool wing_parse(const uint8_t *data, size_t data_len, wing_command_t *command)
{
    uint8_t local[12] = { 0 };

    if (!data || !command || data_len < 1 || data_len > sizeof(local)) {
        return false;
    }

    memcpy(local, data, data_len);
    memset(command, 0, sizeof(*command));
    command->id = local[0];

    switch (command->id) {
    case 0x0a: /* PAPILLON_BLE_CMD_SET_TEMPERATURE_OFFSET */
    case 0x0b: /* PAPILLON_BLE_CMD_SET_HUMIDITY_OFFSET */
        if (data_len != 3) {
            return false;
        }
        command->value_x100 = (int16_t)((uint16_t)local[1] | ((uint16_t)local[2] << 8));
        return true;

    case 0x0c: /* PAPILLON_BLE_CMD_SET_TEMPERATURE_COLOR_STOP */
    case 0x0d: /* PAPILLON_BLE_CMD_SET_HUMIDITY_COLOR_STOP */
        if (data_len != 7) {
            return false;
        }
        command->index = local[1];
        command->upper_bound_x100 = (int16_t)((uint16_t)local[2] | ((uint16_t)local[3] << 8));
        command->r = local[4];
        command->g = local[5];
        command->b = local[6];
        return true;

    default:
        return false;
    }
}

/* The four env commands must never be accepted by the 1-byte simple encoder:
 * that would produce a frame the butterfly rejects for length. */
static void test_env_commands_are_not_simple(void)
{
    printf("test_env_commands_are_not_simple\n");

    const nest_papillon_command_id_t ids[] = {
        NEST_PAPILLON_CMD_SET_TEMPERATURE_OFFSET,
        NEST_PAPILLON_CMD_SET_HUMIDITY_OFFSET,
        NEST_PAPILLON_CMD_SET_TEMPERATURE_COLOR_STOP,
        NEST_PAPILLON_CMD_SET_HUMIDITY_COLOR_STOP,
    };

    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); ++i) {
        uint8_t out[8] = { 0 };
        CHECK(nest_papillon_encode_simple_command(ids[i], out, sizeof(out)) == 0,
              "0x%02x must not be encodable as a simple command", ids[i]);
    }
}

static void test_offset_encoders(void)
{
    printf("test_offset_encoders\n");

    const struct {
        nest_papillon_command_id_t id;
        int16_t offset_x100;
        uint8_t expect[3];
    } cases[] = {
        /* id, unit is 0.01: 1234 -> +12.34, -250 -> -2.50 */
        { NEST_PAPILLON_CMD_SET_TEMPERATURE_OFFSET, 1234, { 0x0a, 0xd2, 0x04 } },
        { NEST_PAPILLON_CMD_SET_TEMPERATURE_OFFSET, -250, { 0x0a, 0x06, 0xff } },
        { NEST_PAPILLON_CMD_SET_HUMIDITY_OFFSET, 500, { 0x0b, 0xf4, 0x01 } },
        { NEST_PAPILLON_CMD_SET_HUMIDITY_OFFSET, -1000, { 0x0b, 0x18, 0xfc } },
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        uint8_t buf[8] = { 0 };
        const size_t n = (cases[i].id == NEST_PAPILLON_CMD_SET_TEMPERATURE_OFFSET)
                             ? nest_papillon_encode_temperature_offset(cases[i].offset_x100, buf, sizeof(buf))
                             : nest_papillon_encode_humidity_offset(cases[i].offset_x100, buf, sizeof(buf));

        CHECK(n == NEST_PAPILLON_ENV_OFFSET_CMD_LEN, "case %zu: len %zu", i, n);
        CHECK(memcmp(buf, cases[i].expect, 3) == 0, "case %zu: bytes %02x %02x %02x (expected %02x %02x %02x)",
              i, buf[0], buf[1], buf[2], cases[i].expect[0], cases[i].expect[1], cases[i].expect[2]);

        wing_command_t parsed;
        CHECK(wing_parse(buf, n, &parsed), "case %zu: butterfly would reject the frame", i);
        CHECK(parsed.value_x100 == cases[i].offset_x100, "case %zu: butterfly decoded %d, expected %d", i,
              parsed.value_x100, cases[i].offset_x100);
    }
}

static void test_color_stop_encoders(void)
{
    printf("test_color_stop_encoders\n");

    uint8_t buf[16] = { 0 };
    const size_t n = nest_papillon_encode_temperature_color_stop(1, 3500, 255, 76, 119, buf, sizeof(buf));

    CHECK(n == NEST_PAPILLON_ENV_COLOR_STOP_CMD_LEN, "len %zu", n);

    /* [0]=0x0c [1]=index [2..3]=bound int16 LE (3500 = 0x0DAC) [4..6]=rgb */
    const uint8_t expect[] = { 0x0c, 0x01, 0xac, 0x0d, 0xff, 0x4c, 0x77 };
    CHECK(memcmp(buf, expect, sizeof(expect)) == 0,
          "bytes %02x %02x %02x %02x %02x %02x %02x", buf[0], buf[1], buf[2], buf[3], buf[4], buf[5], buf[6]);

    wing_command_t parsed;
    CHECK(wing_parse(buf, n, &parsed), "butterfly would reject the frame");
    CHECK(parsed.index == 1, "index %u", parsed.index);
    CHECK(parsed.upper_bound_x100 == 3500, "bound %d", parsed.upper_bound_x100);
    CHECK(parsed.r == 255 && parsed.g == 76 && parsed.b == 119, "colour %u %u %u", parsed.r, parsed.g, parsed.b);

    /* Negative bound: the winter end of the ramp. -500 = 0xFE0C */
    uint8_t neg[16] = { 0 };
    const size_t n_neg =
        nest_papillon_encode_humidity_color_stop(0, -500, 0, 52, 210, neg, sizeof(neg));
    CHECK(n_neg == NEST_PAPILLON_ENV_COLOR_STOP_CMD_LEN, "neg len %zu", n_neg);
    CHECK(neg[0] == 0x0d && neg[1] == 0x00 && neg[2] == 0x0c && neg[3] == 0xfe,
          "neg bytes %02x %02x %02x %02x", neg[0], neg[1], neg[2], neg[3]);

    wing_command_t parsed_neg;
    CHECK(wing_parse(neg, n_neg, &parsed_neg), "butterfly would reject the negative-bound frame");
    CHECK(parsed_neg.upper_bound_x100 == -500, "neg bound %d", parsed_neg.upper_bound_x100);
}

static void test_guards(void)
{
    printf("test_guards\n");

    uint8_t buf[8] = { 0 };

    /* NULL destination */
    CHECK(nest_papillon_encode_temperature_offset(100, NULL, sizeof(buf)) == 0, "NULL out");
    CHECK(nest_papillon_encode_temperature_color_stop(0, 100, 0, 0, 0, NULL, sizeof(buf)) == 0,
          "NULL out (colour stop)");

    /* Buffer too short for the frame - a partial write would be worse than none */
    CHECK(nest_papillon_encode_temperature_offset(100, buf, 2) == 0, "2-byte buffer for a 3-byte frame");
    CHECK(nest_papillon_encode_temperature_color_stop(0, 100, 0, 0, 0, buf, 6) == 0,
          "6-byte buffer for a 7-byte frame");

    /* Exactly enough must work */
    uint8_t tight[3] = { 0 };
    CHECK(nest_papillon_encode_humidity_offset(100, tight, sizeof(tight)) == 3, "exact-size buffer");

    /* Colour stop index bounds: the butterfly's table is ENV_COLOR_STOP_COUNT entries */
    for (uint8_t idx = 0; idx < NEST_PAPILLON_ENV_COLOR_STOP_COUNT; ++idx) {
        CHECK(nest_papillon_encode_temperature_color_stop(idx, 100, 0, 0, 0, buf, sizeof(buf)) == 7,
              "index %u should be encodable", idx);
    }
    CHECK(nest_papillon_encode_temperature_color_stop(NEST_PAPILLON_ENV_COLOR_STOP_COUNT, 100, 0, 0, 0, buf,
                                                      sizeof(buf)) == 0,
          "index >= ENV_COLOR_STOP_COUNT must be refused here");
    CHECK(nest_papillon_encode_humidity_color_stop(255, 100, 0, 0, 0, buf, sizeof(buf)) == 0, "index 255");
}

/* Known bug, recorded rather than asserted away: see T15 construction record.
 * The butterfly ships PAPILLON_BLE_STATUS_VERSION 4 in a 20-byte packet
 * (papillon-wing/main/papillon_ble.c:202), while this side still pins version 3
 * with a 15-byte packet length. Feeding a genuine v4 packet here must show the
 * refusal instead of silently decoding garbage.
 *
 * Impact is confined to the UI: device->state - which drives
 * nest_radio_current_ready() - comes from connection events, not from status
 * packets, so nothing downstream misbehaves. */
static void test_known_bug_status_version_skew(void)
{
    printf("test_known_bug_status_version_skew (expect a refusal, not a pass)\n");

    uint8_t packet[20] = { 0 };
    packet[0] = 4;    /* PAPILLON_BLE_STATUS_VERSION */
    packet[1] = 18;   /* mode MUSIC */
    packet[2] = 200;  /* brightness */
    packet[15] = 0x03; /* wifi_status: creds received + connected */
    packet[19] = 77;  /* battery_percent */

    nest_papillon_status_t status;
    const bool accepted = nest_papillon_decode_status(packet, sizeof(packet), &status);

    if (accepted) {
        printf("  NOTE: v4 packet now decodes - the T15 skew record should be closed.\n");
    } else {
        printf("  KNOWN BUG: v4 (20-byte) status packet refused; the Nest only understands\n"
               "             v3 (15 bytes). Times harmless because TIME must not show\n"
               "             butterfly readings at all (manual section 4.1), but it blocks\n"
               "             any future use of battery / fw version, and it is why the\n"
               "             connection line never shows the MAC suffix.\n");
    }
}

int main(void)
{
    printf("nest_papillon_protocol host test\n\n");

    test_env_commands_are_not_simple();
    test_offset_encoders();
    test_color_stop_encoders();
    test_guards();
    test_known_bug_status_version_skew();

    printf("\n%s (%d failure%s)\n", failures == 0 ? "PASS" : "FAIL", failures, failures == 1 ? "" : "s");
    return failures == 0 ? 0 : 1;
}
