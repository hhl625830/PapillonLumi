#pragma once

/* Pure OTA wire-framing helpers. No ESP-IDF / OS / HAL headers here on purpose:
 * this header is included by both the on-target translation unit (nest_ota.c)
 * and the host unit test (scripts/test_nest_ota.c) so the SAME framing code is
 * exercised on the bench and on the chip. Keep it dependency-free.
 *
 * FIRMWARE_DATA chunk layout (little-endian):
 *   [offset: uint32][len: uint16][payload: len bytes]
 * The header is always 6 bytes; payload length is bounded only by the ATT MTU,
 * so a chunk may carry anywhere from 0 to (MTU - 6) payload bytes. */

#include <stdint.h>
#include <stddef.h>

#define NEST_OTA_FRAME_HDR 6u

/* Parse a DATA chunk buffer into its parts. Returns 0 on success (a well-formed
 * 6-byte header with `len` payload bytes present), -1 if the buffer is too short
 * for the header or does not contain the declared `len` payload bytes. On
 * success the caller must not dereference `payload_out` past `len_out` bytes. */
static inline int nest_ota_parse_chunk(const uint8_t *buf, size_t buf_len,
                                       uint32_t *offset_out, uint16_t *len_out,
                                       const uint8_t **payload_out)
{
    if (buf_len < NEST_OTA_FRAME_HDR || buf == NULL) {
        return -1;
    }
    uint32_t off = (uint32_t)buf[0]
                 | ((uint32_t)buf[1] << 8)
                 | ((uint32_t)buf[2] << 16)
                 | ((uint32_t)buf[3] << 24);
    uint16_t len = (uint16_t)buf[4] | ((uint16_t)buf[5] << 8);

    if (buf_len - NEST_OTA_FRAME_HDR < (size_t)len) {
        return -1;
    }
    if (offset_out) {
        *offset_out = off;
    }
    if (len_out) {
        *len_out = len;
    }
    if (payload_out) {
        *payload_out = buf + NEST_OTA_FRAME_HDR;
    }
    return 0;
}

/* Bounds check for a write at [offset, offset+len) against a known total size.
 * Returns 0 if the range fits entirely within [0, total), -1 otherwise. This is
 * the guard against the "offset+len > total" rejection case. */
static inline int nest_ota_bounds_ok(uint32_t offset, uint16_t len, uint32_t total)
{
    /* offset+len must not wrap and must not exceed total. */
    if ((uint32_t)len > total) {
        return -1;
    }
    if (offset > total - (uint32_t)len) {
        return -1;
    }
    return 0;
}
