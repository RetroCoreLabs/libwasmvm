/*
 * test_decode.c - unit tests for wasmvm_module_decode on hand-built modules.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * Every module is written out byte by byte with a comment, following the
 * WebAssembly Core Specification 2.0 chapter 5. Section layout: id byte,
 * u32 LEB128 size, then the contents (spec 5.5.2).
 */
#include <stdint.h>
#include <string.h>

#include "wasmvm/wasmvm_module.h"
#include "test_util.h"
#include "test_modules.h"

/* Decode and free; return the result code. */
static int decode_result(const uint8_t *b, size_t n)
{
    WasmvmModule m;
    int rc = wasmvm_module_decode(b, n, &m, NULL);

    wasmvm_module_free(&m);
    return rc;
}

static void decode_empty_module(void)
{
    static const uint8_t b[] = {WASMVM_TEST_HEADER};
    WasmvmModule m;

    CHECK_EQ(wasmvm_module_decode(b, sizeof b, &m, NULL), WASMVM_OK);
    CHECK_EQ(m.type_count, 0u);
    CHECK_EQ(m.func_count, 0u);
    CHECK_EQ(m.custom_count, 0u);
    CHECK(!m.has_start);
    wasmvm_module_free(&m);
}

static void decode_null_args(void)
{
    static const uint8_t b[] = {WASMVM_TEST_HEADER};
    WasmvmModule m;

    CHECK_EQ(wasmvm_module_decode(b, sizeof b, NULL, NULL), WASMVM_ERR_ARG);
    CHECK_EQ(wasmvm_module_decode(NULL, 8, &m, NULL), WASMVM_ERR_ARG);
    wasmvm_module_free(NULL);
}

static void decode_short_header(void)
{
    static const uint8_t b[] = {0x00, 0x61, 0x73, 0x6D, 0x01};

    CHECK_EQ(decode_result(b, 0), WASMVM_ERR_TRUNCATED);
    CHECK_EQ(decode_result(b, sizeof b), WASMVM_ERR_TRUNCATED);
}

static void decode_bad_magic(void)
{
    static const uint8_t b[] = {0x00, 0x61, 0x73, 0x6E, 0x01, 0x00, 0x00, 0x00};

    CHECK_EQ(decode_result(b, sizeof b), WASMVM_ERR_MAGIC);
}

static void decode_bad_version(void)
{
    static const uint8_t b[] = {0x00, 0x61, 0x73, 0x6D, 0x02, 0x00, 0x00, 0x00};
    static const uint8_t b2[] = {0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x01};

    CHECK_EQ(decode_result(b, sizeof b), WASMVM_ERR_VERSION);
    CHECK_EQ(decode_result(b2, sizeof b2), WASMVM_ERR_VERSION);
}

static void decode_type_section(void)
{
    /* type section: 1 type, func (i32 i32) -> (i32) */
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x01, 0x07, 0x01, 0x60, 0x02,
                                0x7F, 0x7F, 0x01, 0x7F};
    WasmvmModule m;

    CHECK_EQ(wasmvm_module_decode(b, sizeof b, &m, NULL), WASMVM_OK);
    if (CHECK_EQ(m.type_count, 1u))
    {
        CHECK_EQ(m.types[0].param_count, 2u);
        CHECK_EQ(m.types[0].result_count, 1u);
        CHECK_EQ(m.types[0].params[1], WASMVM_I32);
        CHECK_EQ(m.types[0].results[0], WASMVM_I32);
    }
    wasmvm_module_free(&m);
}

static void decode_bad_functype_tag(void)
{
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x01, 0x04, 0x01, 0x61, 0x00, 0x00};

    CHECK_EQ(decode_result(b, sizeof b), WASMVM_ERR_BAD_TYPE);
}

static void decode_bad_valtype(void)
{
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x01, 0x05, 0x01, 0x60, 0x01, 0x40, 0x00};

    CHECK_EQ(decode_result(b, sizeof b), WASMVM_ERR_BAD_TYPE);
}

static void decode_import_func(void)
{
    /* type ()->(); import "env" "call" func type 0 */
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x01, 0x04, 0x01, 0x60, 0x00, 0x00,
                                0x02, 0x0C, 0x01, 0x03, 'e', 'n', 'v', 0x04, 'c', 'a',
                                'l', 'l', 0x00, 0x00};
    WasmvmModule m;

    CHECK_EQ(wasmvm_module_decode(b, sizeof b, &m, NULL), WASMVM_OK);
    if (CHECK_EQ(m.import_count, 1u))
    {
        CHECK_EQ(m.imports[0].kind, WASMVM_KIND_FUNC);
        CHECK_EQ(m.imports[0].module_name.length, 3u);
        CHECK(memcmp(b + m.imports[0].field_name.offset, "call", 4) == 0);
        CHECK_EQ(m.imports[0].func_type, 0u);
    }
    wasmvm_module_free(&m);
}

static void decode_import_bad_kind(void)
{
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x02, 0x06, 0x01, 0x01, 'a',
                                0x01, 'b', 0x04};

    CHECK_EQ(decode_result(b, sizeof b), WASMVM_ERR_BAD_KIND);
}

static void decode_memory_limits(void)
{
    /* memory section: 1 memory, flag 1, min 1, max 2 */
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x05, 0x04, 0x01, 0x01, 0x01, 0x02};
    static const uint8_t bad[] = {WASMVM_TEST_HEADER, 0x05, 0x04, 0x01, 0x02, 0x01, 0x02};
    WasmvmModule m;

    CHECK_EQ(wasmvm_module_decode(b, sizeof b, &m, NULL), WASMVM_OK);
    if (CHECK_EQ(m.memory_count, 1u))
    {
        CHECK_EQ(m.memories[0].min, 1u);
        CHECK(m.memories[0].has_max);
        CHECK_EQ(m.memories[0].max, 2u);
    }
    wasmvm_module_free(&m);
    CHECK_EQ(decode_result(bad, sizeof bad), WASMVM_ERR_BAD_LIMITS);
}

static void decode_global(void)
{
    /* global i32 immutable = i32.const 42 */
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x06, 0x06, 0x01, 0x7F, 0x00,
                                0x41, 0x2A, 0x0B};
    WasmvmModule m;

    CHECK_EQ(wasmvm_module_decode(b, sizeof b, &m, NULL), WASMVM_OK);
    if (CHECK_EQ(m.global_count, 1u))
    {
        CHECK(!m.globals[0].type.is_mutable);
        CHECK_EQ(m.globals[0].init.length, 3u);
    }
    wasmvm_module_free(&m);
}

static void decode_global_bad_mut(void)
{
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x06, 0x06, 0x01, 0x7F, 0x02,
                                0x41, 0x2A, 0x0B};

    CHECK_EQ(decode_result(b, sizeof b), WASMVM_ERR_BAD_MUT);
}

static void decode_global_bad_const_expr(void)
{
    /* i32.const 1 i32.const 2 i32.add end - i32.add is not constant in 2.0 */
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x06, 0x09, 0x01, 0x7F, 0x00, 0x41,
                                0x01, 0x41, 0x02, 0x6A, 0x0B};
    /* the expression runs off the end of the section without 0x0B */
    static const uint8_t b2[] = {WASMVM_TEST_HEADER, 0x06, 0x05, 0x01, 0x7F, 0x00, 0x41, 0x01};

    /* 0xF3 is no instruction at all (spec 5.4): malformed, not "not constant" */
    static const uint8_t b3[] = {WASMVM_TEST_HEADER, 0x06, 0x05, 0x01, 0x7F, 0x00, 0xF3, 0x0B};

    CHECK_EQ(decode_result(b, sizeof b), WASMVM_ERR_BAD_CONST_EXPR);
    CHECK_EQ(decode_result(b2, sizeof b2), WASMVM_ERR_TRUNCATED);
    CHECK_EQ(decode_result(b3, sizeof b3), WASMVM_ERR_BAD_OPCODE);
}

static void decode_export_and_start(void)
{
    /* type ()->(); func 0; export "main" func 0; start 0; code: empty body */
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x01, 0x04, 0x01, 0x60, 0x00, 0x00,
                                0x03, 0x02, 0x01, 0x00, 0x07, 0x08, 0x01, 0x04, 'm',
                                'a', 'i', 'n', 0x00, 0x00, 0x08, 0x01, 0x00, 0x0A,
                                0x04, 0x01, 0x02, 0x00, 0x0B};
    WasmvmModule m;

    CHECK_EQ(wasmvm_module_decode(b, sizeof b, &m, NULL), WASMVM_OK);
    CHECK_EQ(m.export_count, 1u);
    CHECK(m.has_start);
    CHECK_EQ(m.start_func, 0u);
    if (CHECK_EQ(m.code_count, 1u))
    {
        CHECK_EQ(m.codes[0].local_count, 0u);
        CHECK_EQ(m.codes[0].code.length, 1u);
    }
    wasmvm_module_free(&m);
}

static void decode_func_without_code(void)
{
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x01, 0x04, 0x01, 0x60, 0x00, 0x00,
                                0x03, 0x02, 0x01, 0x00};

    CHECK_EQ(decode_result(b, sizeof b), WASMVM_ERR_FUNC_CODE_COUNT);
}

static void decode_code_locals(void)
{
    /* body: 1 local group of 2 x i32, then end */
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x01, 0x04, 0x01, 0x60, 0x00, 0x00,
                                0x03, 0x02, 0x01, 0x00, 0x0A, 0x06, 0x01, 0x04, 0x01,
                                0x02, 0x7F, 0x0B};
    WasmvmModule m;

    CHECK_EQ(wasmvm_module_decode(b, sizeof b, &m, NULL), WASMVM_OK);
    if (CHECK_EQ(m.code_count, 1u))
    {
        CHECK_EQ(m.codes[0].local_groups, 1u);
        CHECK_EQ(m.codes[0].local_count, 2u);
    }
    wasmvm_module_free(&m);
}

static void decode_code_bad_end(void)
{
    /* body of 2 bytes: no locals, then 0x01 (nop) - no final end */
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x01, 0x04, 0x01, 0x60, 0x00, 0x00,
                                0x03, 0x02, 0x01, 0x00, 0x0A, 0x04, 0x01, 0x02, 0x00, 0x01};

    CHECK_EQ(decode_result(b, sizeof b), WASMVM_ERR_BODY_END);
}

static void decode_code_too_many_locals(void)
{
    /* two groups of 2^32-1 locals each: sum overflows u32 */
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x01, 0x04, 0x01, 0x60, 0x00, 0x00,
                                0x03, 0x02, 0x01, 0x00, 0x0A, 0x10, 0x01, 0x0E, 0x02,
                                0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 0x7F, 0xFF, 0xFF, 0xFF,
                                0xFF, 0x0F, 0x7F, 0x0B};

    CHECK(decode_result(b, sizeof b) < 0);
}

static void decode_data_segments(void)
{
    /* memory 1; data: active mem 0 offset i32.const 0 "X"; passive "Y" */
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x05, 0x03, 0x01, 0x00, 0x01,
                                0x0B, 0x0A, 0x02, 0x00, 0x41, 0x00, 0x0B, 0x01, 'X',
                                0x01, 0x01, 'Y'};
    WasmvmModule m;

    CHECK_EQ(wasmvm_module_decode(b, sizeof b, &m, NULL), WASMVM_OK);
    if (CHECK_EQ(m.data_count, 2u))
    {
        CHECK_EQ(m.datas[0].mode, 0u);
        CHECK_EQ(b[m.datas[0].bytes.offset], 'X');
        CHECK_EQ(m.datas[1].mode, 1u);
        CHECK_EQ(b[m.datas[1].bytes.offset], 'Y');
    }
    wasmvm_module_free(&m);
}

static void decode_data_bad_flag(void)
{
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x0B, 0x04, 0x01, 0x03, 0x01, 'Y'};

    CHECK_EQ(decode_result(b, sizeof b), WASMVM_ERR_BAD_DATA);
}

static void decode_data_count(void)
{
    static const uint8_t ok[] = {WASMVM_TEST_HEADER, 0x0C, 0x01, 0x01,
                                 0x0B, 0x04, 0x01, 0x01, 0x01, 'Y'};
    static const uint8_t bad[] = {WASMVM_TEST_HEADER, 0x0C, 0x01, 0x02,
                                  0x0B, 0x04, 0x01, 0x01, 0x01, 'Y'};
    /* data count with no data section at all: count must be 0 */
    static const uint8_t bad2[] = {WASMVM_TEST_HEADER, 0x0C, 0x01, 0x01};

    CHECK_EQ(decode_result(ok, sizeof ok), WASMVM_OK);
    CHECK_EQ(decode_result(bad, sizeof bad), WASMVM_ERR_DATA_COUNT);
    CHECK_EQ(decode_result(bad2, sizeof bad2), WASMVM_ERR_DATA_COUNT);
}

static void decode_table_and_elem(void)
{
    /* table funcref min 1; elem flag 0 offset i32.const 0, 1 func index 0 */
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x04, 0x04, 0x01, 0x70, 0x00, 0x01,
                                0x09, 0x07, 0x01, 0x00, 0x41, 0x00, 0x0B, 0x01, 0x00};
    WasmvmModule m;

    CHECK_EQ(wasmvm_module_decode(b, sizeof b, &m, NULL), WASMVM_OK);
    CHECK_EQ(m.table_count, 1u);
    if (CHECK_EQ(m.elem_count, 1u))
    {
        CHECK_EQ(m.elems[0].mode, 0u);
        CHECK_EQ(m.elems[0].item_count, 1u);
        CHECK(!m.elems[0].uses_exprs);
        CHECK_EQ(m.elems[0].reftype, WASMVM_FUNCREF);
    }
    wasmvm_module_free(&m);
}

static void decode_elem_forms(void)
{
    /* flag 5: passive, reftype funcref, 1 expr (ref.null func end)
     * flag 7: declarative, reftype funcref, 1 expr (ref.func 0 end)
     * flag 1: passive, elemkind 0, 1 index */
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x09, 0x11, 0x03, 0x05, 0x70, 0x01,
                                0xD0, 0x70, 0x0B, 0x07, 0x70, 0x01, 0xD2, 0x00, 0x0B,
                                0x01, 0x00, 0x01, 0x00};
    WasmvmModule m;

    CHECK_EQ(wasmvm_module_decode(b, sizeof b, &m, NULL), WASMVM_OK);
    if (CHECK_EQ(m.elem_count, 3u))
    {
        CHECK_EQ(m.elems[0].mode, 1u);
        CHECK(m.elems[0].uses_exprs);
        CHECK_EQ(m.elems[1].mode, 2u);
        CHECK(!m.elems[2].uses_exprs);
    }
    wasmvm_module_free(&m);
}

static void decode_elem_bad_flag(void)
{
    /* flag 8, padded so the segment is long enough to be read at all */
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x09, 0x04, 0x01, 0x08, 0x00, 0x00};

    CHECK_EQ(decode_result(b, sizeof b), WASMVM_ERR_BAD_ELEM);
}

static void decode_custom_sections(void)
{
    /* custom "snx.x" payload AB CD before the type section; custom "z" after */
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x00, 0x08, 0x05, 's', 'n', 'x', '.',
                                'x', 0xAB, 0xCD, 0x01, 0x01, 0x00, 0x00, 0x02,
                                0x01, 'z'};
    WasmvmModule m;

    CHECK_EQ(wasmvm_module_decode(b, sizeof b, &m, NULL), WASMVM_OK);
    if (CHECK_EQ(m.custom_count, 2u))
    {
        CHECK_EQ(m.customs[0].payload.length, 2u);
        CHECK_EQ(b[m.customs[0].payload.offset], 0xABu);
        CHECK_EQ(m.customs[0].after_id, 0u);
        CHECK_EQ(m.customs[1].after_id, 1u);
        CHECK_EQ(m.customs[1].payload.length, 0u);
    }
    CHECK_EQ(wasmvm_module_find_custom(&m, "z", 1), 1);
    CHECK_EQ(wasmvm_module_find_custom(&m, "snx.x", 5), 0);
    CHECK_EQ(wasmvm_module_find_custom(&m, "snx", 3), -1);
    wasmvm_module_free(&m);
}

static void decode_custom_bad_name(void)
{
    static const uint8_t bad_byte[] = {WASMVM_TEST_HEADER, 0x00, 0x02, 0x01, 0xFF};
    /* overlong encoding of '/' (C0 AF) */
    static const uint8_t overlong[] = {WASMVM_TEST_HEADER, 0x00, 0x03, 0x02, 0xC0, 0xAF};
    /* surrogate U+D800 (ED A0 80) */
    static const uint8_t surrogate[] = {WASMVM_TEST_HEADER, 0x00, 0x04, 0x03, 0xED, 0xA0, 0x80};
    /* name length past the section */
    static const uint8_t long_name[] = {WASMVM_TEST_HEADER, 0x00, 0x02, 0x05, 'a'};
    /* valid: U+00E9 (C3 A9), U+1F600 (F0 9F 98 80) */
    static const uint8_t good[] = {WASMVM_TEST_HEADER, 0x00, 0x07, 0x06, 0xC3, 0xA9,
                                   0xF0, 0x9F, 0x98, 0x80};

    CHECK_EQ(decode_result(bad_byte, sizeof bad_byte), WASMVM_ERR_BAD_UTF8);
    CHECK_EQ(decode_result(overlong, sizeof overlong), WASMVM_ERR_BAD_UTF8);
    CHECK_EQ(decode_result(surrogate, sizeof surrogate), WASMVM_ERR_BAD_UTF8);
    CHECK_EQ(decode_result(long_name, sizeof long_name), WASMVM_ERR_TRUNCATED);
    CHECK_EQ(decode_result(good, sizeof good), WASMVM_OK);
}

static void decode_section_order(void)
{
    /* memory (5) then type (1) */
    static const uint8_t wrong[] = {WASMVM_TEST_HEADER, 0x05, 0x01, 0x00, 0x01, 0x01, 0x00};
    /* type twice */
    static const uint8_t twice[] = {WASMVM_TEST_HEADER, 0x01, 0x01, 0x00, 0x01, 0x01, 0x00};
    /* data count (12) after code (10) */
    static const uint8_t dc_late[] = {WASMVM_TEST_HEADER, 0x0A, 0x01, 0x00, 0x0C, 0x01, 0x00};
    /* data count before code: allowed */
    static const uint8_t dc_ok[] = {WASMVM_TEST_HEADER, 0x0C, 0x01, 0x00, 0x0A, 0x01, 0x00};

    CHECK_EQ(decode_result(wrong, sizeof wrong), WASMVM_ERR_SECTION_ORDER);
    CHECK_EQ(decode_result(twice, sizeof twice), WASMVM_ERR_SECTION_ORDER);
    CHECK_EQ(decode_result(dc_late, sizeof dc_late), WASMVM_ERR_SECTION_ORDER);
    CHECK_EQ(decode_result(dc_ok, sizeof dc_ok), WASMVM_OK);
}

static void decode_section_bad_id(void)
{
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x0D, 0x00};

    CHECK_EQ(decode_result(b, sizeof b), WASMVM_ERR_SECTION_ID);
}

static void decode_section_past_end(void)
{
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x01, 0x05, 0x00};
    /* section header with no size byte */
    static const uint8_t b2[] = {WASMVM_TEST_HEADER, 0x01};

    CHECK_EQ(decode_result(b, sizeof b), WASMVM_ERR_TRUNCATED);
    CHECK_EQ(decode_result(b2, sizeof b2), WASMVM_ERR_TRUNCATED);
}

static void decode_section_size_mismatch(void)
{
    /* start section of size 2 holding only one LEB byte plus a spare byte */
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x08, 0x02, 0x00, 0x00};
    /* type section claims 1 type of 3 bytes in a 5-byte section */
    static const uint8_t b2[] = {WASMVM_TEST_HEADER, 0x01, 0x05, 0x01, 0x60, 0x00,
                                 0x00, 0x00};

    CHECK_EQ(decode_result(b, sizeof b), WASMVM_ERR_SECTION_SIZE);
    CHECK_EQ(decode_result(b2, sizeof b2), WASMVM_ERR_SECTION_SIZE);
}

static void decode_huge_count(void)
{
    /* type count 2^32-1 in a 6-byte section: must fail without a huge allocation */
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x01, 0x06, 0xFF, 0xFF, 0xFF,
                                0xFF, 0x0F, 0x60};

    CHECK_EQ(decode_result(b, sizeof b), WASMVM_ERR_TRUNCATED);
}

static void decode_oversized_leb(void)
{
    /* section size written in 6 bytes */
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x01, 0x80, 0x80, 0x80, 0x80, 0x80, 0x00};

    CHECK_EQ(decode_result(b, sizeof b), WASMVM_ERR_LEB_TOO_LONG);
}

static void decode_error_detail(void)
{
    static const uint8_t b[] = {WASMVM_TEST_HEADER, 0x01, 0x04, 0x01, 0x61, 0x00, 0x00};
    WasmvmModule m;
    WasmvmError e;

    CHECK_EQ(wasmvm_module_decode(b, sizeof b, &m, &e), WASMVM_ERR_BAD_TYPE);
    CHECK_EQ(e.code, WASMVM_ERR_BAD_TYPE);
    CHECK_EQ(e.section_id, 1u);
    CHECK_EQ(e.offset, 11u);
    CHECK_EQ(m.type_count, 0u);
    CHECK(m.types == NULL);
}

static void decode_result_text(void)
{
    int c;

    for (c = 0; c >= -30; c--)
    {
        CHECK(wasmvm_result_text(c) != NULL);
    }
    CHECK(strcmp(wasmvm_result_text(WASMVM_ERR_MAGIC), "unknown result") != 0);
}

static void decode_all_sample_modules(void)
{
    size_t i;

    for (i = 0; i < g_sample_module_count; i++)
    {
        if (!CHECK_EQ(decode_result(g_sample_modules[i].bytes, g_sample_modules[i].size),
                      WASMVM_OK))
        {
            break;
        }
    }
}

const TestCase g_decode_tests[] = {
    {"decode_empty_module", decode_empty_module},
    {"decode_null_args", decode_null_args},
    {"decode_short_header", decode_short_header},
    {"decode_bad_magic", decode_bad_magic},
    {"decode_bad_version", decode_bad_version},
    {"decode_type_section", decode_type_section},
    {"decode_bad_functype_tag", decode_bad_functype_tag},
    {"decode_bad_valtype", decode_bad_valtype},
    {"decode_import_func", decode_import_func},
    {"decode_import_bad_kind", decode_import_bad_kind},
    {"decode_memory_limits", decode_memory_limits},
    {"decode_global", decode_global},
    {"decode_global_bad_mut", decode_global_bad_mut},
    {"decode_global_bad_const_expr", decode_global_bad_const_expr},
    {"decode_export_and_start", decode_export_and_start},
    {"decode_func_without_code", decode_func_without_code},
    {"decode_code_locals", decode_code_locals},
    {"decode_code_bad_end", decode_code_bad_end},
    {"decode_code_too_many_locals", decode_code_too_many_locals},
    {"decode_data_segments", decode_data_segments},
    {"decode_data_bad_flag", decode_data_bad_flag},
    {"decode_data_count", decode_data_count},
    {"decode_table_and_elem", decode_table_and_elem},
    {"decode_elem_forms", decode_elem_forms},
    {"decode_elem_bad_flag", decode_elem_bad_flag},
    {"decode_custom_sections", decode_custom_sections},
    {"decode_custom_bad_name", decode_custom_bad_name},
    {"decode_section_order", decode_section_order},
    {"decode_section_bad_id", decode_section_bad_id},
    {"decode_section_past_end", decode_section_past_end},
    {"decode_section_size_mismatch", decode_section_size_mismatch},
    {"decode_huge_count", decode_huge_count},
    {"decode_oversized_leb", decode_oversized_leb},
    {"decode_error_detail", decode_error_detail},
    {"decode_result_text", decode_result_text},
    {"decode_all_sample_modules", decode_all_sample_modules},
};
const size_t g_decode_test_count = sizeof g_decode_tests / sizeof g_decode_tests[0];
