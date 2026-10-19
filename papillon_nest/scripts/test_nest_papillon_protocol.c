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
 * papillon_wing/main/papillon_ble.h:140-150 and decodes frames in
 * papillon_wing/main/papillon_ble.c:291-388 (papillon_ble_parse_command).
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

/* The T15 skew record is CLOSED (2026-10-19).
 *
 * It used to be: the butterfly ships PAPILLON_BLE_STATUS_VERSION 4 in a 20-byte
 * packet (papillon_wing/main/papillon_ble.c:202) while this side pinned version
 * 3 / 15 bytes, so every notification from a v4 peer was refused and logged as
 * "unparsable notify - peer protocol revision mismatch". v4 is v3 with five
 * bytes appended, so the fix is to accept both and read the tail when present.
 *
 * These cases now assert decoding rather than merely reporting it. */
static void test_status_packet_revisions(void)
{
    /* --- v4: the packet a current butterfly actually sends --- */
    uint8_t v4[20] = { 0 };
    v4[0] = 4;        /* PAPILLON_BLE_STATUS_VERSION */
    v4[1] = 18;       /* mode MUSIC */
    v4[2] = 200;      /* brightness */
    v4[3] = 0x11;     /* current_led_a */
    v4[4] = 0x22;     /* current_led_b */
    v4[5] = 0x34; v4[6] = 0x12;   /* temperature_c_x100 = 0x1234 */
    v4[7] = 0x78; v4[8] = 0x56;   /* humidity_percent_x100 = 0x5678 */
    v4[9] = 0x01;     /* flags */
    v4[10] = 0xfe; v4[11] = 0xff; /* temperature_offset_x100 = -2 */
    v4[12] = 0x02; v4[13] = 0x00; /* humidity_offset_x100 = 2 */
    v4[14] = 0x05;    /* env_alert_flags */
    v4[15] = 0x03;    /* wifi_status: creds received + connected */
    v4[16] = 1;       /* fw_major */
    v4[17] = 4;       /* fw_minor */
    v4[18] = 2;       /* fw_patch */
    v4[19] = 77;      /* battery_percent */

    nest_papillon_status_t s4;
    memset(&s4, 0xaa, sizeof(s4));
    CHECK(nest_papillon_decode_status(v4, sizeof(v4), &s4), "v4 (20-byte) status must decode");
    CHECK(s4.version == 4, "v4 version byte");
    CHECK(s4.mode == 18, "v4 mode");
    CHECK(s4.brightness == 200, "v4 brightness");
    CHECK(s4.temperature_c_x100 == 0x1234, "v4 temperature");
    CHECK(s4.humidity_percent_x100 == 0x5678, "v4 humidity");
    CHECK(s4.temperature_offset_x100 == -2, "v4 temperature offset is signed");
    CHECK(s4.humidity_offset_x100 == 2, "v4 humidity offset");
    CHECK(s4.env_alert_flags == 0x05, "v4 env alert flags");
    /* The tail - the whole point of the fix. */
    CHECK(s4.has_extended, "v4 must report the extended tail as present");
    CHECK(s4.wifi_status == 0x03, "v4 wifi_status");
    CHECK(s4.fw_major == 1 && s4.fw_minor == 4 && s4.fw_patch == 2, "v4 firmware semver");
    CHECK(s4.battery_percent == 77, "v4 battery_percent");

    /* --- v3: an older peer must still work, and must NOT claim the tail --- */
    uint8_t v3[15] = { 0 };
    v3[0] = 3;
    v3[1] = 9;        /* mode DEFAULT */
    v3[2] = 128;
    v3[14] = 0x02;

    nest_papillon_status_t s3;
    memset(&s3, 0xaa, sizeof(s3));
    CHECK(nest_papillon_decode_status(v3, sizeof(v3), &s3), "v3 (15-byte) status must still decode");
    CHECK(s3.mode == 9 && s3.brightness == 128, "v3 shared prefix");
    CHECK(s3.env_alert_flags == 0x02, "v3 env alert flags");
    CHECK(!s3.has_extended, "v3 must NOT report an extended tail");
    CHECK(s3.battery_percent == 0, "v3 battery stays zero");

    /* --- refusals that must stay refusals --- */
    uint8_t short_v4[19] = { 0 };
    short_v4[0] = 4;
    CHECK(!nest_papillon_decode_status(short_v4, sizeof(short_v4), &s4),
          "a truncated v4 (19 bytes) must be refused");

    uint8_t unknown[20] = { 0 };
    unknown[0] = 99;
    CHECK(!nest_papillon_decode_status(unknown, sizeof(unknown), &s4),
          "an unknown status version must be refused regardless of length");

    uint8_t short_v3[14] = { 0 };
    short_v3[0] = 3;
    CHECK(!nest_papillon_decode_status(short_v3, sizeof(short_v3), &s3),
          "a truncated v3 (14 bytes) must be refused");

    CHECK(!nest_papillon_decode_status(NULL, 20, &s4), "NULL data refused");
    CHECK(!nest_papillon_decode_status(v4, 20, NULL), "NULL out param refused");
}

/* The 14-byte ACK, literally as captured off a real butterfly
 * (PAPILLON-4319A6, 2026-10-19) on the status subscription:
 *     07 00 06 00 04 12 ff ff ff 3c 04 6e 0a 1f
 * i.e. CMD_REQUEST_STATUS acknowledged OK after 6 ms, carrying a v4 status
 * snapshot: mode 18 (MUSIC), brightness 255, 10.84 degC, 26.70 %RH, flags 0x1f.
 *
 * Before this was decodable, every one of these was logged as
 * "unparsable notify - peer protocol revision mismatch" and the butterfly's
 * readings never reached the UI. */
static void test_ack_packet_status_snapshot(void)
{
    const uint8_t ack[14] = { 0x07, 0x00, 0x06, 0x00, 0x04, 0x12, 0xff,
                              0xff, 0xff, 0x3c, 0x04, 0x6e, 0x0a, 0x1f };

    nest_papillon_status_t s;
    memset(&s, 0xaa, sizeof(s));
    CHECK(nest_papillon_decode_status(ack, sizeof(ack), &s), "14-byte ACK must decode");

    /* ACK envelope */
    CHECK(s.from_ack, "must be flagged as coming from an ACK");
    CHECK(s.ack_command_id == 0x07, "ack command id (REQUEST_STATUS)");
    CHECK(s.ack_status == 0x00, "ack status (OK)");
    CHECK(s.ack_latency_ms == 6, "ack latency");

    /* Embedded snapshot, offset by NEST_PAPILLON_ACK_STATUS_OFFSET */
    CHECK(s.version == 4, "embedded snapshot version");
    CHECK(s.mode == 18, "embedded mode");
    CHECK(s.brightness == 255, "embedded brightness");
    CHECK(s.current_led_a == 0xff && s.current_led_b == 0xff, "embedded LED currents");
    CHECK(s.temperature_c_x100 == 1084, "embedded temperature 10.84 degC");
    CHECK(s.humidity_percent_x100 == 2670, "embedded humidity 26.70 percent RH");
    CHECK(s.flags == 0x1f, "embedded flags");

    /* Fields the ACK does not carry must stay zero and stay marked absent -
     * a caller has to be able to tell "not sent" from "zero reading". */
    CHECK(!s.has_extended, "ACK must not claim the v4 tail");
    CHECK(s.temperature_offset_x100 == 0 && s.humidity_offset_x100 == 0, "ACK carries no offsets");
    CHECK(s.env_alert_flags == 0, "ACK carries no env alerts");
    CHECK(s.battery_percent == 0, "ACK carries no battery");

    /* A command id that collides with a status version must still decode as an
     * ACK: 0x04 is both CMD_RAINBOW and STATUS_VERSION_V4, and a 14-byte packet
     * cannot satisfy the 20-byte v4 length. */
    uint8_t ack_rainbow[14] = { 0x04, 0x00, 0x01, 0x00, 0x04, 0x09, 0x80,
                                0x10, 0x20, 0xd0, 0x07, 0x2c, 0x01, 0x00 };
    nest_papillon_status_t s2;
    memset(&s2, 0xaa, sizeof(s2));
    CHECK(nest_papillon_decode_status(ack_rainbow, sizeof(ack_rainbow), &s2),
          "ACK whose command id equals a status version must still decode");
    CHECK(s2.from_ack && s2.ack_command_id == 0x04, "decoded as ACK, not as a v4 status packet");
    CHECK(s2.mode == 9 && s2.brightness == 0x80, "colliding-id ACK fields");

    /* An unknown version in the ACK slot is still a refusal. */
    uint8_t ack_bad[14] = { 0x07, 0x00, 0x06, 0x00, 0x63, 0x12, 0xff,
                            0xff, 0xff, 0x3c, 0x04, 0x6e, 0x0a, 0x1f };
    CHECK(!nest_papillon_decode_status(ack_bad, sizeof(ack_bad), &s2),
          "ACK with an unknown snapshot version must be refused");

    /* Too short to be either shape. */
    uint8_t tiny[13] = { 0x07, 0x00, 0x06, 0x00, 0x04, 0x12, 0xff,
                         0xff, 0xff, 0x3c, 0x04, 0x6e, 0x0a };
    CHECK(!nest_papillon_decode_status(tiny, sizeof(tiny), &s2), "13-byte ACK refused");
}

int main(void)
{
    printf("nest_papillon_protocol host test\n\n");

    test_env_commands_are_not_simple();
    test_offset_encoders();
    test_color_stop_encoders();
    test_guards();
    test_status_packet_revisions();
    test_ack_packet_status_snapshot();

    printf("\n%s (%d failure%s)\n", failures == 0 ? "PASS" : "FAIL", failures, failures == 1 ? "" : "s");
    return failures == 0 ? 0 : 1;
}
