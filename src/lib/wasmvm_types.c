/*
 * wasmvm_types.c - readers for the small building blocks of a module:
 * names, value types, limits and constant expressions.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * WebAssembly Core Specification 2.0, sections 5.2 "Values", 5.3 "Types"
 * and 5.4 "Instructions" (only the opcodes allowed in a constant
 * expression, spec 3.3.10).
 */
#include "wasmvm_internal.h"

#include <stdlib.h>

int wasmvm_fail_at(WasmvmReader *r, size_t pos, int code)
{
    r->pos = pos;
    return code;
}

int wasmvm_alloc_vec(const WasmvmReader *r, uint32_t count, size_t size, size_t min_bytes,
                   void **out)
{
    void *p;

    *out = NULL;
    if (count == 0)
    {
        return WASMVM_OK;
    }
    if ((size_t)count > (r->end - r->pos) / min_bytes)
    {
        return WASMVM_ERR_TRUNCATED;
    }
    p = calloc((size_t)count, size);
    if (p == NULL)
    {
        return WASMVM_ERR_NOMEM;
    }
    *out = p;
    return WASMVM_OK;
}

/*
 * Check that n bytes at s are well-formed UTF-8 (spec 5.2.4, which refers
 * to Unicode section 3.9): no overlong forms, no surrogates U+D800-U+DFFF,
 * nothing above U+10FFFF. Returns the offset of the first bad byte, or n.
 */
static size_t utf8_check(const uint8_t *s, size_t n)
{
    size_t i = 0;

    while (i < n)
    {
        uint8_t b = s[i];
        size_t len;
        uint32_t cp;
        uint32_t min;
        size_t k;

        if (b < 0x80u)
        {
            i++;
            continue;
        }
        if ((b & 0xE0u) == 0xC0u)
        {
            len = 2;
            cp = b & 0x1Fu;
            min = 0x80u;
        }
        else if ((b & 0xF0u) == 0xE0u)
        {
            len = 3;
            cp = b & 0x0Fu;
            min = 0x800u;
        }
        else if ((b & 0xF8u) == 0xF0u)
        {
            len = 4;
            cp = b & 0x07u;
            min = 0x10000u;
        }
        else
        {
            return i;
        }
        if (len > n - i)
        {
            return i;
        }
        for (k = 1; k < len; k++)
        {
            if ((s[i + k] & 0xC0u) != 0x80u)
            {
                return i;
            }
            cp = (cp << 6u) | (s[i + k] & 0x3Fu);
        }
        if (cp < min || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu))
        {
            return i;
        }
        i += len;
    }
    return n;
}

int wasmvm_read_name(WasmvmReader *r, WasmvmSpan *out)
{
    uint32_t len;
    size_t start;
    size_t bad;
    int rc = wasmvm_leb_u32(r, &len);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    start = r->pos;
    rc = wasmvm_leb_skip(r, len);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    bad = utf8_check(r->base + start, len);
    if (bad != len)
    {
        return wasmvm_fail_at(r, start + bad, WASMVM_ERR_BAD_UTF8);
    }
    out->offset = start;
    out->length = len;
    return WASMVM_OK;
}

int wasmvm_read_valtype(WasmvmReader *r, uint8_t *out)
{
    size_t at = r->pos;
    uint8_t b;
    int rc = wasmvm_leb_byte(r, &b);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    switch (b)
    {
    case WASMVM_I32:
    case WASMVM_I64:
    case WASMVM_F32:
    case WASMVM_F64:
    case WASMVM_V128:
    case WASMVM_FUNCREF:
    case WASMVM_EXTERNREF:
        *out = b;
        return WASMVM_OK;
    default:
        return wasmvm_fail_at(r, at, WASMVM_ERR_BAD_TYPE);
    }
}

int wasmvm_read_reftype(WasmvmReader *r, uint8_t *out)
{
    size_t at = r->pos;
    uint8_t b;
    int rc = wasmvm_leb_byte(r, &b);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    if (b != WASMVM_FUNCREF && b != WASMVM_EXTERNREF)
    {
        return wasmvm_fail_at(r, at, WASMVM_ERR_BAD_TYPE);
    }
    *out = b;
    return WASMVM_OK;
}

int wasmvm_read_limits(WasmvmReader *r, WasmvmLimits *out)
{
    size_t at = r->pos;
    uint8_t flag;
    int rc = wasmvm_leb_byte(r, &flag);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    /* 0x00 min, 0x01 min max. (0x02/0x03 are the threads proposal, not 2.0.) */
    if (flag > 1u)
    {
        return wasmvm_fail_at(r, at, WASMVM_ERR_BAD_LIMITS);
    }
    rc = wasmvm_leb_u32(r, &out->min);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    out->has_max = (flag == 1u);
    out->max = 0;
    if (out->has_max)
    {
        rc = wasmvm_leb_u32(r, &out->max);
    }
    return rc;
}

/*
 * Is `op` the first byte of some instruction of release 2.0 (spec 5.4,
 * appendix "Index of Instructions")? 0xFC and 0xFD are prefixes.
 */
static bool is_known_opcode(uint8_t op)
{
    return op <= 0x05u || (op >= 0x0Bu && op <= 0x11u) || (op >= 0x1Au && op <= 0x1Cu) ||
           (op >= 0x20u && op <= 0x26u) || (op >= 0x28u && op <= 0xC4u) ||
           (op >= 0xD0u && op <= 0xD2u) || op == 0xFCu || op == 0xFDu;
}

/* Read the immediate of one constant-expression opcode `op`. */
static int const_expr_operand(WasmvmReader *r, uint8_t op, size_t at)
{
    int32_t s32;
    int64_t s64;
    uint32_t u32;
    uint8_t ref;

    switch (op)
    {
    case 0x41: /* i32.const n:i32 */
        return wasmvm_leb_s32(r, &s32);
    case 0x42: /* i64.const n:i64 */
        return wasmvm_leb_s64(r, &s64);
    case 0x43: /* f32.const z:f32, 4 bytes little-endian (spec 5.2.3) */
        return wasmvm_leb_skip(r, 4);
    case 0x44: /* f64.const z:f64, 8 bytes */
        return wasmvm_leb_skip(r, 8);
    case 0x23: /* global.get x:globalidx */
    case 0xD2: /* ref.func x:funcidx */
        return wasmvm_leb_u32(r, &u32);
    case 0xD0: /* ref.null t:reftype */
        return wasmvm_read_reftype(r, &ref);
    case 0xFD: /* prefix: only v128.const (0xFD 12:u32, 16 bytes) is constant */
    {
        size_t sub_at = r->pos;
        int rc = wasmvm_leb_u32(r, &u32);

        if (rc != WASMVM_OK)
        {
            return rc;
        }
        if (u32 != 12u)
        {
            return wasmvm_fail_at(r, sub_at, WASMVM_ERR_BAD_CONST_EXPR);
        }
        return wasmvm_leb_skip(r, 16);
    }
    default:
        /* a byte that is no instruction makes the module malformed (5.4);
         * a real instruction that is not constant breaks rule 3.3.10 */
        return wasmvm_fail_at(r, at,
                            is_known_opcode(op) ? WASMVM_ERR_BAD_CONST_EXPR : WASMVM_ERR_BAD_OPCODE);
    }
}

int wasmvm_read_const_expr(WasmvmReader *r, WasmvmConstExpr *out)
{
    size_t start = r->pos;

    for (;;)
    {
        size_t at = r->pos;
        uint8_t op;
        int rc = wasmvm_leb_byte(r, &op);

        if (rc != WASMVM_OK)
        {
            return rc;
        }
        if (op == 0x0Bu) /* end */
        {
            break;
        }
        rc = const_expr_operand(r, op, at);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
    }
    out->offset = start;
    out->length = r->pos - start;
    return WASMVM_OK;
}
