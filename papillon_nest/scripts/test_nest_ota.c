/* Host unit test for the OTA DATA wire-framing (the riskiest pure logic).
 *
 * Compiles the SAME translation-unit fragment that ships: nest_ota_framing.h is
 * included by both main/nest_ota.c and this test, so a pass here is evidence
 * about the production framing code, not a copy of it. Build + run via
 * scripts/run_host_tests.sh (row "ota"), or directly:
 *
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I main \
 *      scripts/test_nest_ota.c -o /tmp/test_nest_ota && /tmp/test_nest_ota
 *
 * Coverage: DATA chunk reassembly for (a) sequential, (b) out-of-order,
 * (c) duplicate chunk, (d) truncated final chunk, plus (e) the
 * offset+len>total bounds rejection. See tech doc §11 / task M2. */

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nest_ota_framing.h"

static int g_failures = 0;

#define CHECK(cond, msg)                                                      \
    do {                                                                       \
        if (!(cond)) {                                                         \
            printf("  FAIL: %s\n", msg);                                       \
            g_failures++;                                                      \
        }                                                                      \
    } while (0)

/* Build a chunk buffer [offset:u32][len:u16][payload...] of `len` bytes taken
 * from `src` at `offset`. `actual_payload` lets a test send fewer payload bytes
 * than `len` declares (the truncated case). */
static size_t make_chunk(uint8_t *out, uint32_t offset, uint16_t len,
                         const uint8_t *src, size_t actual_payload)
{
    out[0] = (uint8_t)(offset & 0xFF);
    out[1] = (uint8_t)((offset >> 8) & 0xFF);
    out[2] = (uint8_t)((offset >> 16) & 0xFF);
    out[3] = (uint8_t)((offset >> 24) & 0xFF);
    out[4] = (uint8_t)(len & 0xFF);
    out[5] = (uint8_t)((len >> 8) & 0xFF);
    if (src && actual_payload) {
        memcpy(out + NEST_OTA_FRAME_HDR, src + offset, actual_payload);
    }
    return NEST_OTA_FRAME_HDR + actual_payload;
}

/* Reassemble a list of chunks into `buf` (size `total`, pre-filled with 0xFF).
 * Returns 0 if every chunk parses + is in bounds and memcpy'd, -1 otherwise. */
static int reassemble(uint8_t *buf, uint32_t total,
                      uint8_t chunks[][NEST_OTA_FRAME_HDR + 256], size_t *lens,
                      int n)
{
    for (int i = 0; i < n; i++) {
        uint32_t off;
        uint16_t len;
        const uint8_t *payload;
        if (nest_ota_parse_chunk(chunks[i], lens[i], &off, &len, &payload) != 0) {
            return -1;
        }
        if (nest_ota_bounds_ok(off, len, total) != 0) {
            return -1;
        }
        memcpy(buf + off, payload, len);
    }
    return 0;
}

static int buffers_equal(const uint8_t *a, const uint8_t *b, size_t n)
{
    return memcmp(a, b, n) == 0;
}

int main(void)
{
    printf("[test_nest_ota] framing reassembly\n");

    const uint32_t TOTAL = 1000;
    uint8_t original[TOTAL];
    for (uint32_t i = 0; i < TOTAL; i++) {
        original[i] = (uint8_t)(i & 0xFF);
    }

    const int CHUNK = 100; /* 10 sequential chunks */

    /* (a) sequential */
    {
        uint8_t buf[TOTAL];
        memset(buf, 0xFF, sizeof(buf));
        uint8_t chunks[12][NEST_OTA_FRAME_HDR + 256];
        size_t lens[12];
        int n = 0;
        for (uint32_t o = 0; o < TOTAL; o += CHUNK) {
            lens[n] = make_chunk(chunks[n], o, CHUNK, original, CHUNK);
            n++;
        }
        int rc = reassemble(buf, TOTAL, chunks, lens, n);
        CHECK(rc == 0, "(a) sequential reassemble parses all chunks");
        CHECK(buffers_equal(buf, original, TOTAL), "(a) sequential result matches original");
    }

    /* (b) out-of-order */
    {
        uint8_t buf[TOTAL];
        memset(buf, 0xFF, sizeof(buf));
        uint8_t chunks[12][NEST_OTA_FRAME_HDR + 256];
        size_t lens[12];
        int order[] = {9, 3, 0, 7, 1, 5, 2, 8, 4, 6}; /* shuffle */
        int n = 0;
        for (int k = 0; k < 10; k++) {
            uint32_t o = (uint32_t)(order[k] * CHUNK);
            lens[n] = make_chunk(chunks[n], o, CHUNK, original, CHUNK);
            n++;
        }
        int rc = reassemble(buf, TOTAL, chunks, lens, n);
        CHECK(rc == 0, "(b) out-of-order reassemble parses all chunks");
        CHECK(buffers_equal(buf, original, TOTAL), "(b) out-of-order result matches original");
    }

    /* (c) duplicate chunk */
    {
        uint8_t buf[TOTAL];
        memset(buf, 0xFF, sizeof(buf));
        uint8_t chunks[14][NEST_OTA_FRAME_HDR + 256];
        size_t lens[14];
        int n = 0;
        for (uint32_t o = 0; o < TOTAL; o += CHUNK) {
            lens[n] = make_chunk(chunks[n], o, CHUNK, original, CHUNK);
            n++;
        }
        /* Re-send chunk index 2 (offset 200) again - should be a harmless no-op. */
        lens[n] = make_chunk(chunks[n], 200, CHUNK, original, CHUNK);
        n++;
        int rc = reassemble(buf, TOTAL, chunks, lens, n);
        CHECK(rc == 0, "(c) duplicate chunk reassemble parses");
        CHECK(buffers_equal(buf, original, TOTAL), "(c) duplicate result matches original");
    }

    /* (d) truncated final chunk: declare len=100 but only send 40 payload bytes.
     * The parser must REJECT it (buffer shorter than header+len). */
    {
        uint8_t buf[TOTAL];
        memset(buf, 0xFF, sizeof(buf));
        uint8_t chunks[12][NEST_OTA_FRAME_HDR + 256];
        size_t lens[12];
        int n = 0;
        for (uint32_t o = 0; o < TOTAL - CHUNK; o += CHUNK) {
            lens[n] = make_chunk(chunks[n], o, CHUNK, original, CHUNK);
            n++;
        }
        /* Declared last chunk claims CHUNK bytes but only 40 arrive. */
        lens[n] = make_chunk(chunks[n], TOTAL - CHUNK, CHUNK, original, 40);
        n++;
        int rc = reassemble(buf, TOTAL, chunks, lens, n);
        CHECK(rc == -1, "(d) truncated chunk is rejected by parser");
    }

    /* (e) bounds rejection: offset+len > total must be rejected. */
    {
        CHECK(nest_ota_bounds_ok(0, 1000, 1000) == 0, "(e) exact-fit in bounds");
        CHECK(nest_ota_bounds_ok(900, 200, 1000) == -1, "(e) offset+len>total rejected");
        CHECK(nest_ota_bounds_ok(0, 1001, 1000) == -1, "(e) len>total rejected");
        CHECK(nest_ota_bounds_ok(500, 600, 1000) == -1, "(e) overflowing range rejected");
        CHECK(nest_ota_bounds_ok(999, 1, 1000) == 0, "(e) last byte in bounds");
    }

    /* (f) parse correctness sanity */
    {
        uint8_t c[NEST_OTA_FRAME_HDR + 4];
        size_t l = make_chunk(c, 0x0A0B0C0D, 4, original, 4);
        uint32_t off;
        uint16_t len;
        const uint8_t *p;
        int rc = nest_ota_parse_chunk(c, l, &off, &len, &p);
        CHECK(rc == 0, "(f) parse ok");
        CHECK(off == 0x0A0B0C0D, "(f) offset decoded little-endian");
        CHECK(len == 4, "(f) len decoded little-endian");
        CHECK(p == c + NEST_OTA_FRAME_HDR, "(f) payload pointer correct");
    }

    if (g_failures == 0) {
        printf("ALL FRAMING TESTS PASSED\n");
        return 0;
    }
    printf("%d FRAMING TEST(S) FAILED\n", g_failures);
    return 1;
}
