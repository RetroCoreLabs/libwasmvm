/*
 * test_leb.c - unit tests for the LEB128 reader (spec 2.0 section 5.2.2).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 */
#include <stdint.h>

#include "wasmvm/wasmvm_leb.h"
#include "wasmvm/wasmvm_module.h"
#include "test_util.h"

static WasmvmReader reader_of(const uint8_t *b, size_t n)
{
    WasmvmReader r;

    r.base = b;
    r.pos = 0;
    r.end = n;
    return r;
}

static void leb_u32_small(void)
{
    static const uint8_t b[] = {0x05};
    WasmvmReader r = reader_of(b, sizeof b);
    uint32_t v = 0;

    CHECK_EQ(wasmvm_leb_u32(&r, &v), WASMVM_OK);
    CHECK_EQ(v, 5u);
    CHECK_EQ(r.pos, 1u);
}

static void leb_u32_multi(void)
{
    /* 624485 = 0xE5 0x8E 0x26, the example in the LEB128 description */
    static const uint8_t b[] = {0xE5, 0x8E, 0x26};
    WasmvmReader r = reader_of(b, sizeof b);
    uint32_t v = 0;

    CHECK_EQ(wasmvm_leb_u32(&r, &v), WASMVM_OK);
    CHECK_EQ(v, 624485u);
    CHECK_EQ(r.pos, 3u);
}

static void leb_u32_max(void)
{
    static const uint8_t b[] = {0xFF, 0xFF, 0xFF, 0xFF, 0x0F};
    WasmvmReader r = reader_of(b, sizeof b);
    uint32_t v = 0;

    CHECK_EQ(wasmvm_leb_u32(&r, &v), WASMVM_OK);
    CHECK_EQ(v, 0xFFFFFFFFu);
}

static void leb_u32_padded_ok(void)
{
    /* Non-minimal encodings are allowed if within ceil(32/7) = 5 bytes. */
    static const uint8_t b[] = {0x80, 0x80, 0x80, 0x80, 0x00};
    WasmvmReader r = reader_of(b, sizeof b);
    uint32_t v = 1;

    CHECK_EQ(wasmvm_leb_u32(&r, &v), WASMVM_OK);
    CHECK_EQ(v, 0u);
}

static void leb_u32_too_long(void)
{
    static const uint8_t b[] = {0x80, 0x80, 0x80, 0x80, 0x80, 0x00};
    WasmvmReader r = reader_of(b, sizeof b);
    uint32_t v = 7;

    CHECK_EQ(wasmvm_leb_u32(&r, &v), WASMVM_ERR_LEB_TOO_LONG);
    CHECK_EQ(v, 7u);
}

static void leb_u32_unused_bits(void)
{
    /* Fifth byte may only use its low 4 bits for a 32-bit value. */
    static const uint8_t b[] = {0xFF, 0xFF, 0xFF, 0xFF, 0x1F};
    WasmvmReader r = reader_of(b, sizeof b);
    uint32_t v = 0;

    CHECK_EQ(wasmvm_leb_u32(&r, &v), WASMVM_ERR_LEB_RANGE);
}

static void leb_u32_truncated(void)
{
    static const uint8_t b[] = {0x80, 0x80};
    WasmvmReader r = reader_of(b, sizeof b);
    uint32_t v = 0;

    CHECK_EQ(wasmvm_leb_u32(&r, &v), WASMVM_ERR_TRUNCATED);
}

static void leb_u32_empty(void)
{
    WasmvmReader r = reader_of(NULL, 0);
    uint32_t v = 0;

    CHECK_EQ(wasmvm_leb_u32(&r, &v), WASMVM_ERR_TRUNCATED);
}

static void leb_s32_negative(void)
{
    static const uint8_t b1[] = {0x7F};             /* -1 */
    static const uint8_t b2[] = {0x80, 0x7F};       /* -128 */
    static const uint8_t b3[] = {0x80, 0x80, 0x80, 0x80, 0x78}; /* INT32_MIN */
    WasmvmReader r = reader_of(b1, sizeof b1);
    int32_t v = 0;

    CHECK_EQ(wasmvm_leb_s32(&r, &v), WASMVM_OK);
    CHECK_EQ(v, -1);
    r = reader_of(b2, sizeof b2);
    CHECK_EQ(wasmvm_leb_s32(&r, &v), WASMVM_OK);
    CHECK_EQ(v, -128);
    r = reader_of(b3, sizeof b3);
    CHECK_EQ(wasmvm_leb_s32(&r, &v), WASMVM_OK);
    CHECK_EQ(v, INT32_MIN);
}

static void leb_s32_bad_sign_bits(void)
{
    /* In the fifth byte, bits 0-3 are value bits 28-31 and bits 4-6 must
     * all equal bit 3 (the sign). 0x70 = 0111 0000: bit 3 is 0 while
     * bits 4-6 are 1 - not allowed. */
    static const uint8_t b[] = {0x80, 0x80, 0x80, 0x80, 0x70};
    WasmvmReader r = reader_of(b, sizeof b);
    int32_t v = 0;

    CHECK_EQ(wasmvm_leb_s32(&r, &v), WASMVM_ERR_LEB_RANGE);
}

static void leb_s64_values(void)
{
    static const uint8_t b1[] = {0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x7F};
    static const uint8_t b2[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
    static const uint8_t b3[] = {0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x01};
    WasmvmReader r = reader_of(b1, sizeof b1);
    int64_t v = 0;

    CHECK_EQ(wasmvm_leb_s64(&r, &v), WASMVM_OK);
    CHECK_EQ(v, INT64_MIN);
    r = reader_of(b2, sizeof b2);
    CHECK_EQ(wasmvm_leb_s64(&r, &v), WASMVM_OK);
    CHECK_EQ(v, INT64_MAX);
    r = reader_of(b3, sizeof b3);
    CHECK_EQ(wasmvm_leb_s64(&r, &v), WASMVM_ERR_LEB_RANGE);
}

static void leb_s33_blocktype(void)
{
    static const uint8_t b1[] = {0x40};       /* -64: the empty block type byte */
    static const uint8_t b2[] = {0xFF, 0xFF, 0xFF, 0xFF, 0x0F}; /* 2^32-1 */
    WasmvmReader r = reader_of(b1, sizeof b1);
    int64_t v = 0;

    CHECK_EQ(wasmvm_leb_s33(&r, &v), WASMVM_OK);
    CHECK_EQ(v, -64);
    r = reader_of(b2, sizeof b2);
    CHECK_EQ(wasmvm_leb_s33(&r, &v), WASMVM_OK);
    CHECK_EQ(v, (int64_t)0xFFFFFFFF);
}

static void leb_skip_bounds(void)
{
    static const uint8_t b[] = {1, 2, 3};
    WasmvmReader r = reader_of(b, sizeof b);
    uint8_t x = 0;

    CHECK_EQ(wasmvm_leb_skip(&r, 2), WASMVM_OK);
    CHECK_EQ(wasmvm_leb_byte(&r, &x), WASMVM_OK);
    CHECK_EQ(x, 3u);
    CHECK_EQ(wasmvm_leb_byte(&r, &x), WASMVM_ERR_TRUNCATED);
    r.pos = 1;
    CHECK_EQ(wasmvm_leb_skip(&r, 3), WASMVM_ERR_TRUNCATED);
    CHECK_EQ(wasmvm_leb_skip(&r, SIZE_MAX), WASMVM_ERR_TRUNCATED);
}

const TestCase g_leb_tests[] = {
    {"leb_u32_small", leb_u32_small},
    {"leb_u32_multi", leb_u32_multi},
    {"leb_u32_max", leb_u32_max},
    {"leb_u32_padded_ok", leb_u32_padded_ok},
    {"leb_u32_too_long", leb_u32_too_long},
    {"leb_u32_unused_bits", leb_u32_unused_bits},
    {"leb_u32_truncated", leb_u32_truncated},
    {"leb_u32_empty", leb_u32_empty},
    {"leb_s32_negative", leb_s32_negative},
    {"leb_s32_bad_sign_bits", leb_s32_bad_sign_bits},
    {"leb_s64_values", leb_s64_values},
    {"leb_s33_blocktype", leb_s33_blocktype},
    {"leb_skip_bounds", leb_skip_bounds},
};
const size_t g_leb_test_count = sizeof g_leb_tests / sizeof g_leb_tests[0];
