/*
 * test_snx.c - unit tests for the sintranx custom section readers (snxw_snx.h).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * Modules are written byte by byte. A custom section is id 0x00, u32 size,
 * the section name as a WebAssembly name, then the payload (spec 2.0
 * section 5.5.3). Section layouts: docs/snx-format.md Part B.
 */
#include <stdint.h>
#include <string.h>

#include "snxw/snxw_module.h"
#include "snxw/snxw_snx.h"
#include "test_modules.h"
#include "test_util.h"

/* snx.version: size 0x0D = 1 (name length) + 11 ("snx.version") + payload. */
#define SNX_VERSION_SEC(v) 0x00, 0x0D, 0x0B, 's', 'n', 'x', '.', 'v', 'e', 'r', 's', 'i', 'o', 'n', (v)

/* snx.name with "P", "PLANC", "1": size 1 + 8 + 2 + 6 + 2 = 0x13. */
#define SNX_NAME_SEC                                                                   \
    0x00, 0x13, 0x08, 's', 'n', 'x', '.', 'n', 'a', 'm', 'e', 0x01, 'P', 0x05, 'P', 'L', \
        'A', 'N', 'C', 0x01, '1'

/* type 0: the door (i32 base, i32 record) -> i32 (snx-format.md B.3); type 1: () -> () */
#define DOOR_TYPES 0x01, 0x0A, 0x02, 0x60, 0x02, 0x7F, 0x7F, 0x01, 0x7F, 0x60, 0x00, 0x00
/* type 0: the first, replaced door form (i32, i32, i32) -> i32 */
#define OLD_DOOR_TYPES 0x01, 0x08, 0x01, 0x60, 0x03, 0x7F, 0x7F, 0x7F, 0x01, 0x7F

/* Decode `b`, run snxw_snx_info, free; return the result. */
static int info_of(const uint8_t *b, size_t n, SnxwSnxInfo *out)
{
    SnxwModule m;
    int rc = snxw_module_decode(b, n, &m, NULL);

    if (rc == SNXW_OK)
    {
        rc = snxw_snx_info(&m, out);
    }
    snxw_module_free(&m);
    return rc;
}

static int span_is(const uint8_t *b, SnxwSpan s, const char *text)
{
    return s.length == strlen(text) && memcmp(b + s.offset, text, s.length) == 0;
}

static void snx_info_version_only(void)
{
    static const uint8_t b[] = {SNXW_TEST_HEADER, SNX_VERSION_SEC(0x01)};
    SnxwSnxInfo info;

    CHECK_EQ(info_of(b, sizeof b, &info), SNXW_OK);
    CHECK_EQ(info.format_version, 1u);
    CHECK(!info.has_name);
}

static void snx_info_with_name(void)
{
    static const uint8_t b[] = {SNXW_TEST_HEADER, SNX_VERSION_SEC(0x01), SNX_NAME_SEC};
    SnxwSnxInfo info;

    CHECK_EQ(info_of(b, sizeof b, &info), SNXW_OK);
    CHECK(info.has_name);
    CHECK(span_is(b, info.program_name, "P"));
    CHECK(span_is(b, info.language, "PLANC"));
    CHECK(span_is(b, info.compiler, "1"));
}

static void snx_info_padded_leb(void)
{
    /* format_version 1 as a padded u32: 0x81 0x00 (spec 5.2.2 allows it). */
    static const uint8_t b[] = {SNXW_TEST_HEADER, 0x00, 0x0E, 0x0B, 's', 'n', 'x', '.',
                                'v', 'e', 'r', 's', 'i', 'o', 'n', 0x81, 0x00};
    SnxwSnxInfo info;

    CHECK_EQ(info_of(b, sizeof b, &info), SNXW_OK);
    CHECK_EQ(info.format_version, 1u);
}

static void snx_info_no_version(void)
{
    static const uint8_t b[] = {SNXW_TEST_HEADER, SNX_NAME_SEC};
    static const uint8_t empty[] = {SNXW_TEST_HEADER};
    SnxwSnxInfo info;

    CHECK_EQ(info_of(b, sizeof b, &info), SNXW_ERR_SNX_NO_VERSION);
    CHECK_EQ(info_of(empty, sizeof empty, &info), SNXW_ERR_SNX_NO_VERSION);
}

static void snx_info_too_new(void)
{
    static const uint8_t b[] = {SNXW_TEST_HEADER, SNX_VERSION_SEC(0x02)};
    SnxwSnxInfo info;

    CHECK_EQ(info_of(b, sizeof b, &info), SNXW_ERR_SNX_TOO_NEW);
}

static void snx_info_malformed_version(void)
{
    /* empty payload */
    static const uint8_t b1[] = {SNXW_TEST_HEADER, 0x00, 0x0C, 0x0B, 's', 'n', 'x', '.',
                                 'v', 'e', 'r', 's', 'i', 'o', 'n'};
    /* LEB128 not finished: 0x80 is the last byte */
    static const uint8_t b2[] = {SNXW_TEST_HEADER, SNX_VERSION_SEC(0x80)};
    /* one byte left over after the number */
    static const uint8_t b3[] = {SNXW_TEST_HEADER, 0x00, 0x0E, 0x0B, 's', 'n', 'x', '.',
                                 'v', 'e', 'r', 's', 'i', 'o', 'n', 0x01, 0x00};
    /* version 0 is not a version */
    static const uint8_t b4[] = {SNXW_TEST_HEADER, SNX_VERSION_SEC(0x00)};
    SnxwSnxInfo info;

    CHECK_EQ(info_of(b1, sizeof b1, &info), SNXW_ERR_SNX_MALFORMED);
    CHECK_EQ(info_of(b2, sizeof b2, &info), SNXW_ERR_SNX_MALFORMED);
    CHECK_EQ(info_of(b3, sizeof b3, &info), SNXW_ERR_SNX_MALFORMED);
    CHECK_EQ(info_of(b4, sizeof b4, &info), SNXW_ERR_SNX_MALFORMED);
}

static void snx_info_malformed_name(void)
{
    /* only two names */
    static const uint8_t b1[] = {SNXW_TEST_HEADER, SNX_VERSION_SEC(0x01), 0x00, 0x0D, 0x08,
                                 's', 'n', 'x', '.', 'n', 'a', 'm', 'e', 0x01, 'P', 0x01,
                                 'C'};
    /* third name is bad UTF-8 (0xFF) */
    static const uint8_t b2[] = {SNXW_TEST_HEADER, SNX_VERSION_SEC(0x01), 0x00, 0x0F, 0x08,
                                 's', 'n', 'x', '.', 'n', 'a', 'm', 'e', 0x01, 'P', 0x01,
                                 'C', 0x01, 0xFF};
    /* a byte left over after the three names */
    static const uint8_t b3[] = {SNXW_TEST_HEADER, SNX_VERSION_SEC(0x01), 0x00, 0x10, 0x08,
                                 's', 'n', 'x', '.', 'n', 'a', 'm', 'e', 0x01, 'P', 0x01,
                                 'C', 0x01, '1', 0x00};
    SnxwSnxInfo info;

    CHECK_EQ(info_of(b1, sizeof b1, &info), SNXW_ERR_SNX_MALFORMED);
    CHECK_EQ(info_of(b2, sizeof b2, &info), SNXW_ERR_SNX_MALFORMED);
    CHECK_EQ(info_of(b3, sizeof b3, &info), SNXW_ERR_SNX_MALFORMED);
}

static void snx_info_null_args(void)
{
    static const uint8_t b[] = {SNXW_TEST_HEADER, SNX_VERSION_SEC(0x01)};
    SnxwModule m;
    SnxwSnxInfo info;

    CHECK_EQ(snxw_snx_info(NULL, &info), SNXW_ERR_ARG);
    CHECK_EQ(snxw_module_decode(b, sizeof b, &m, NULL), SNXW_OK);
    CHECK_EQ(snxw_snx_info(&m, NULL), SNXW_ERR_ARG);
    snxw_module_free(&m);
    CHECK(strcmp(snxw_result_text(SNXW_ERR_SNX_TOO_NEW), "unknown result code") != 0);
}

/* Decode `b`, run snxw_snx_check_entry, free; return the result. */
static int entry_of(const uint8_t *b, size_t n, SnxwSnxEntry *out)
{
    SnxwModule m;
    int rc = snxw_module_decode(b, n, &m, NULL);

    if (rc == SNXW_OK)
    {
        rc = snxw_snx_check_entry(&m, out);
    }
    snxw_module_free(&m);
    return rc;
}

static void snx_entry_full(void)
{
    static const uint8_t b[] = {
        SNXW_TEST_HEADER, SNX_VERSION_SEC(0x01), DOOR_TYPES,
        /* import "snx" "mon_call" func type 0 */
        0x02, 0x10, 0x01, 0x03, 's', 'n', 'x', 0x08, 'm', 'o', 'n', '_', 'c', 'a', 'l', 'l',
        0x00, 0x00,
        /* function section: one function of type 1 */
        0x03, 0x02, 0x01, 0x01,
        /* memory section: one memory, min 1 */
        0x05, 0x03, 0x01, 0x00, 0x01,
        /* export "_start" func 1, "memory" memory 0 */
        0x07, 0x13, 0x02, 0x06, '_', 's', 't', 'a', 'r', 't', 0x00, 0x01, 0x06, 'm', 'e', 'm',
        'o', 'r', 'y', 0x02, 0x00,
        /* code: one empty body */
        0x0A, 0x04, 0x01, 0x02, 0x00, 0x0B};
    SnxwSnxEntry e;

    CHECK_EQ(entry_of(b, sizeof b, &e), SNXW_OK);
    CHECK(e.has_mon_call);
    CHECK(!e.mon_call_wrong_type);
    CHECK_EQ(e.other_import_count, 0u);
    CHECK(e.has_start);
    CHECK(e.has_memory);
}

static void snx_entry_wrong_shapes(void)
{
    static const uint8_t b[] = {
        SNXW_TEST_HEADER, DOOR_TYPES,
        /* import "snx" "mon_call" with type 1 (wrong), and "env" "f" type 1 */
        0x02, 0x18, 0x02, 0x03, 's', 'n', 'x', 0x08, 'm', 'o', 'n', '_', 'c', 'a', 'l', 'l',
        0x00, 0x01, 0x03, 'e', 'n', 'v', 0x01, 'f', 0x00, 0x01,
        /* function section: one function of type 0 */
        0x03, 0x02, 0x01, 0x00,
        /* export "_start" func 2 (type 0, wrong), "memory" as func 2 (wrong kind) */
        0x07, 0x13, 0x02, 0x06, '_', 's', 't', 'a', 'r', 't', 0x00, 0x02, 0x06, 'm', 'e', 'm',
        'o', 'r', 'y', 0x00, 0x02,
        /* code: body returning i32.const 0 */
        0x0A, 0x06, 0x01, 0x04, 0x00, 0x41, 0x00, 0x0B};
    SnxwSnxEntry e;

    CHECK_EQ(entry_of(b, sizeof b, &e), SNXW_OK);
    CHECK(!e.has_mon_call);
    CHECK(e.mon_call_wrong_type);
    CHECK_EQ(e.other_import_count, 1u);
    CHECK(!e.has_start);
    CHECK(!e.has_memory);
}

/* The first door form, (i32, i32, i32) -> i32, replaced by the call record: wrong type. */
static void snx_entry_old_door(void)
{
    static const uint8_t b[] = {
        SNXW_TEST_HEADER, OLD_DOOR_TYPES,
        0x02, 0x10, 0x01, 0x03, 's', 'n', 'x', 0x08, 'm', 'o', 'n', '_', 'c', 'a', 'l', 'l',
        0x00, 0x00};
    SnxwSnxEntry e;

    CHECK_EQ(entry_of(b, sizeof b, &e), SNXW_OK);
    CHECK(!e.has_mon_call);
    CHECK(e.mon_call_wrong_type);
}

static void snx_entry_empty_and_null(void)
{
    static const uint8_t b[] = {SNXW_TEST_HEADER};
    SnxwSnxEntry e;

    CHECK_EQ(entry_of(b, sizeof b, &e), SNXW_OK);
    CHECK(!e.has_mon_call);
    CHECK(!e.has_start);
    CHECK(!e.has_memory);
    CHECK_EQ(snxw_snx_check_entry(NULL, &e), SNXW_ERR_ARG);
}

const TestCase g_snx_tests[] = {
    {"snx_info_version_only", snx_info_version_only},
    {"snx_info_with_name", snx_info_with_name},
    {"snx_info_padded_leb", snx_info_padded_leb},
    {"snx_info_no_version", snx_info_no_version},
    {"snx_info_too_new", snx_info_too_new},
    {"snx_info_malformed_version", snx_info_malformed_version},
    {"snx_info_malformed_name", snx_info_malformed_name},
    {"snx_info_null_args", snx_info_null_args},
    {"snx_entry_full", snx_entry_full},
    {"snx_entry_wrong_shapes", snx_entry_wrong_shapes},
    {"snx_entry_old_door", snx_entry_old_door},
    {"snx_entry_empty_and_null", snx_entry_empty_and_null},
};
const size_t g_snx_test_count = sizeof g_snx_tests / sizeof g_snx_tests[0];
