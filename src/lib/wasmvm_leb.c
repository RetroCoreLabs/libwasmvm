/*
 * wasmvm_leb.c - bounded byte reader with LEB128 numbers.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * WebAssembly Core Specification 2.0, section 5.2.2 "Integers".
 * Unsigned uN: bytes carry 7 value bits each, low bits first; bit 7 set
 * means another byte follows. At most ceil(N/7) bytes. In the last allowed
 * byte, value bits at positions >= N must be 0.
 * Signed sN: the same, and the value is sign-extended from the last bit
 * read. In the last allowed byte the bits at positions >= N-1 must all be
 * equal (all 0 or all 1), so the number fits N bits.
 */
#include "wasmvm/wasmvm_leb.h"

#include "wasmvm/wasmvm_module.h"

int wasmvm_leb_byte(WasmvmReader *r, uint8_t *out)
{
    if (r->pos >= r->end)
    {
        return WASMVM_ERR_TRUNCATED;
    }
    *out = r->base[r->pos];
    r->pos++;
    return WASMVM_OK;
}

int wasmvm_leb_skip(WasmvmReader *r, size_t n)
{
    /* Written as a subtraction so a huge n cannot wrap pos around. */
    if (n > r->end - r->pos)
    {
        return WASMVM_ERR_TRUNCATED;
    }
    r->pos += n;
    return WASMVM_OK;
}

/*
 * Read an unsigned LEB128 number of `bits` bits (1..64) into *out.
 * Common code for the unsigned readers.
 */
static int leb_read_unsigned(WasmvmReader *r, unsigned bits, uint64_t *out)
{
    const unsigned max_bytes = (bits + 6u) / 7u;
    size_t p = r->pos;
    uint64_t value = 0;
    unsigned i;

    for (i = 0; i < max_bytes; i++)
    {
        uint8_t b;
        unsigned shift = i * 7u;

        if (p >= r->end)
        {
            r->pos = p;
            return WASMVM_ERR_TRUNCATED;
        }
        b = r->base[p];
        if (i == max_bytes - 1u)
        {
            /* Last allowed byte: no continuation bit, and only the value
             * bits that still fit in `bits` may be set. */
            unsigned used = bits - shift; /* 1..7 */
            uint8_t unused_mask = (uint8_t)(0x7Fu & ~((1u << used) - 1u));

            if ((b & 0x80u) != 0)
            {
                r->pos = p;
                return WASMVM_ERR_LEB_TOO_LONG;
            }
            if ((b & unused_mask) != 0)
            {
                r->pos = p;
                return WASMVM_ERR_LEB_RANGE;
            }
        }
        value |= (uint64_t)(b & 0x7Fu) << shift;
        p++;
        if ((b & 0x80u) == 0)
        {
            r->pos = p;
            *out = value;
            return WASMVM_OK;
        }
    }
    /* Not reached: the last byte either returned or was refused above. */
    r->pos = p;
    return WASMVM_ERR_LEB_TOO_LONG;
}

/*
 * Read a signed LEB128 number of `bits` bits (1..64) into *out.
 */
static int leb_read_signed(WasmvmReader *r, unsigned bits, int64_t *out)
{
    const unsigned max_bytes = (bits + 6u) / 7u;
    size_t p = r->pos;
    uint64_t value = 0;
    unsigned i;

    for (i = 0; i < max_bytes; i++)
    {
        uint8_t b;
        unsigned shift = i * 7u;

        if (p >= r->end)
        {
            r->pos = p;
            return WASMVM_ERR_TRUNCATED;
        }
        b = r->base[p];
        if (i == max_bytes - 1u)
        {
            /* Bits from position (bits-1-shift) to 6 of this byte hold the
             * sign bit and everything above it: they must all be equal. */
            unsigned sign_pos = bits - 1u - shift; /* 0..6 */
            uint8_t top_mask = (uint8_t)(0x7Fu & ~((1u << sign_pos) - 1u));
            uint8_t top = (uint8_t)(b & top_mask);

            if ((b & 0x80u) != 0)
            {
                r->pos = p;
                return WASMVM_ERR_LEB_TOO_LONG;
            }
            if (top != 0 && top != top_mask)
            {
                r->pos = p;
                return WASMVM_ERR_LEB_RANGE;
            }
        }
        value |= (uint64_t)(b & 0x7Fu) << shift;
        p++;
        if ((b & 0x80u) == 0)
        {
            unsigned total = shift + 7u;

            /* Sign-extend from bit total-1 when it is set. */
            if (total < 64u && (b & 0x40u) != 0)
            {
                value |= ~(uint64_t)0 << total;
            }
            r->pos = p;
            /* uint64 -> int64 for a value above INT64_MAX is
             * implementation-defined in C11 (6.3.1.3); gcc and clang define
             * it as reduction modulo 2^64, which is two's complement. */
            *out = (int64_t)value;
            return WASMVM_OK;
        }
    }
    r->pos = p;
    return WASMVM_ERR_LEB_TOO_LONG;
}

int wasmvm_leb_u32(WasmvmReader *r, uint32_t *out)
{
    uint64_t v = 0;
    int rc = leb_read_unsigned(r, 32u, &v);

    if (rc == WASMVM_OK)
    {
        *out = (uint32_t)v;
    }
    return rc;
}

int wasmvm_leb_s32(WasmvmReader *r, int32_t *out)
{
    int64_t v = 0;
    int rc = leb_read_signed(r, 32u, &v);

    if (rc == WASMVM_OK)
    {
        *out = (int32_t)v;
    }
    return rc;
}

int wasmvm_leb_s33(WasmvmReader *r, int64_t *out)
{
    return leb_read_signed(r, 33u, out);
}

int wasmvm_leb_s64(WasmvmReader *r, int64_t *out)
{
    return leb_read_signed(r, 64u, out);
}
