/*
 * wasmvm_simd.c - the vector instructions, prefix 0xFD (spec 2.0 section
 * 4.4.3 "Vector Instructions"; encoding 5.4.8; validation 3.3.3, done in
 * wasmvm_vbody.c).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * Plain portable C, one lane at a time: no host SIMD intrinsics. A v128
 * sits in one value-stack slot (WasmvmSlot, lo = bytes 0-7, hi = bytes
 * 8-15). It is unpacked into a union of lane arrays; reading a union
 * member other than the one last written is defined in C11 (6.5.2.3,
 * footnote 95) and gives the same bytes, and the host is little-endian
 * (checked in wasmvm_engine_internal.h), so lane i of every shape is at the
 * byte positions the spec gives (4.3.1 Representations, vectors: lanes in
 * little-endian order).
 *
 * Float lanes use the scalar operators of wasmvm_numeric.c lane by lane,
 * because the spec defines every float vector operator as the scalar
 * operator applied to each lane (4.3.3 for fadd, fmin, fnearest, ...,
 * 4.4.3 "lanewise"). So NaN results, signed zeros and rounding are the
 * scalar ones.
 *
 * The code was validated: immediates are read without bounds checks.
 */
#include <string.h>

#include "wasmvm_engine_internal.h"

/* One v128, seen as any lane shape. */
typedef union
{
    uint8_t u8[16];
    int8_t i8[16];
    uint16_t u16[8];
    int16_t i16[8];
    uint32_t u32[4];
    int32_t i32[4];
    uint64_t u64[2];
    int64_t i64[2];
} V128;

static V128 unpack(WasmvmSlot s)
{
    V128 v;

    v.u64[0] = s.lo;
    v.u64[1] = s.hi;
    return v;
}

static WasmvmSlot pack(const V128 *v)
{
    WasmvmSlot s;

    s.lo = v->u64[0];
    s.hi = v->u64[1];
    return s;
}

static uint32_t rd_u32(const uint8_t *b, size_t *pc)
{
    uint32_t v = 0;
    unsigned shift = 0;
    uint8_t byte;

    do
    {
        byte = b[(*pc)++];
        if (shift < 32)
        {
            v |= (uint32_t)(byte & 0x7Fu) << shift;
        }
        shift += 7;
    } while ((byte & 0x80u) != 0);
    return v;
}

/* Saturation helpers (spec 4.3.2 sat_s, sat_u). */
static int8_t sat_s8(int32_t x)
{
    return (int8_t)((x < -128) ? -128 : ((x > 127) ? 127 : x));
}

static uint8_t sat_u8(int32_t x)
{
    return (uint8_t)((x < 0) ? 0 : ((x > 255) ? 255 : x));
}

static int16_t sat_s16(int32_t x)
{
    return (int16_t)((x < -32768) ? -32768 : ((x > 32767) ? 32767 : x));
}

static uint16_t sat_u16(int32_t x)
{
    return (uint16_t)((x < 0) ? 0 : ((x > 65535) ? 65535 : x));
}

/* ---- memory (spec 4.4.3 v128.load*, v128.store*, 4.4.7 bounds) ---- */

static uint8_t *mem_at(WasmvmInstance *cur, WasmvmSlot addr, uint32_t offset, uint32_t size)
{
    uint64_t ea = (uint64_t)(uint32_t)addr.lo + offset;

    if (ea + size > cur->memory->size)
    {
        return NULL;
    }
    return cur->memory->data + ea;
}

/* Loads 0-10, 92, 93. The address is replaced by the vector. */
static int simd_load(WasmvmInstance *cur, uint32_t sub, uint32_t offset, WasmvmSlot *top)
{
    static const uint8_t size[11] = {16, 8, 8, 8, 8, 8, 8, 1, 2, 4, 8};
    uint32_t n = (sub == 92) ? 4u : ((sub == 93) ? 8u : size[sub]);
    const uint8_t *p = mem_at(cur, *top, offset, n);
    V128 r;
    V128 m;
    unsigned i;

    if (p == NULL)
    {
        return WASMVM_TRAP_MEMORY_OOB;
    }
    memset(&r, 0, sizeof r);
    memset(&m, 0, sizeof m);
    memcpy(m.u8, p, n);
    switch (sub)
    {
    case 0:  /* v128.load */
    case 92: /* v128.load32_zero: the other lanes are 0 */
    case 93: /* v128.load64_zero */
        r = m;
        break;
    case 1: for (i = 0; i < 8; i++) { r.i16[i] = m.i8[i]; } break;   /* load8x8_s */
    case 2: for (i = 0; i < 8; i++) { r.u16[i] = m.u8[i]; } break;   /* load8x8_u */
    case 3: for (i = 0; i < 4; i++) { r.i32[i] = m.i16[i]; } break;  /* load16x4_s */
    case 4: for (i = 0; i < 4; i++) { r.u32[i] = m.u16[i]; } break;  /* load16x4_u */
    case 5: for (i = 0; i < 2; i++) { r.i64[i] = m.i32[i]; } break;  /* load32x2_s */
    case 6: for (i = 0; i < 2; i++) { r.u64[i] = m.u32[i]; } break;  /* load32x2_u */
    case 7: for (i = 0; i < 16; i++) { r.u8[i] = m.u8[0]; } break;   /* load8_splat */
    case 8: for (i = 0; i < 8; i++) { r.u16[i] = m.u16[0]; } break;  /* load16_splat */
    case 9: for (i = 0; i < 4; i++) { r.u32[i] = m.u32[0]; } break;  /* load32_splat */
    default: r.u64[0] = m.u64[0]; r.u64[1] = m.u64[0]; break;        /* load64_splat */
    }
    *top = pack(&r);
    return WASMVM_TRAP_NONE;
}

/* load8/16/32/64_lane (84-87) and store8..64_lane (88-91). */
static int simd_lane_mem(WasmvmInstance *cur, uint32_t sub, uint32_t offset, uint8_t lane,
                         WasmvmSlot *vs, uint32_t *sp)
{
    uint32_t n = 1u << ((sub - 84u) & 3u);
    V128 v = unpack(vs[*sp - 1u]);
    uint8_t *p = mem_at(cur, vs[*sp - 2u], offset, n);

    if (p == NULL)
    {
        return WASMVM_TRAP_MEMORY_OOB;
    }
    if (sub <= 87)
    {
        memcpy(&v.u8[lane * n], p, n);
        *sp -= 1u;
        vs[*sp - 1u] = pack(&v);
        return WASMVM_TRAP_NONE;
    }
    memcpy(p, &v.u8[lane * n], n);
    *sp -= 2u;
    return WASMVM_TRAP_NONE;
}

/* ---- lanewise float operators through the scalar ones (spec 4.3.3) ---- */

/* f32 lanes: unary op on each of the 4 lanes. */
static void f32_unary(uint32_t op, V128 *a)
{
    unsigned i;

    for (i = 0; i < 4; i++)
    {
        uint64_t r = 0;

        (void)wasmvm_num_unary(op, a->u32[i], &r);
        a->u32[i] = (uint32_t)r;
    }
}

static void f64_unary(uint32_t op, V128 *a)
{
    unsigned i;

    for (i = 0; i < 2; i++)
    {
        uint64_t r = 0;

        (void)wasmvm_num_unary(op, a->u64[i], &r);
        a->u64[i] = r;
    }
}

/* Binary op; a comparison (result 0/1) becomes an all-ones mask when
 * `mask` is set (spec 4.4.3 vrelop: lanes of 1 bits for true). */
static void f32_binary(uint32_t op, V128 *a, const V128 *b, bool mask)
{
    unsigned i;

    for (i = 0; i < 4; i++)
    {
        uint64_t r = 0;

        (void)wasmvm_num_binary(op, a->u32[i], b->u32[i], &r);
        a->u32[i] = mask ? (uint32_t)(0u - (uint32_t)r) : (uint32_t)r;
    }
}

static void f64_binary(uint32_t op, V128 *a, const V128 *b, bool mask)
{
    unsigned i;

    for (i = 0; i < 2; i++)
    {
        uint64_t r = 0;

        (void)wasmvm_num_binary(op, a->u64[i], b->u64[i], &r);
        a->u64[i] = mask ? (uint64_t)(0u - r) : r;
    }
}

/* f32 less-than for pmin/pmax (spec 4.3.3 fpmin: flt(z2, z1) ? z2 : z1;
 * fpmax: flt(z1, z2) ? z2 : z1). */
static bool f32_lt(uint32_t x, uint32_t y)
{
    uint64_t r = 0;

    (void)wasmvm_num_binary(0x5D, x, y, &r);
    return r != 0;
}

static bool f64_lt(uint64_t x, uint64_t y)
{
    uint64_t r = 0;

    (void)wasmvm_num_binary(0x63, x, y, &r);
    return r != 0;
}

/* ---- integer comparisons 35-64 and 214-219 (spec 4.3.2 ieq ... ige) ---- */

/* k: 0 eq, 1 ne, 2 lt_s, 3 lt_u, 4 gt_s, 5 gt_u, 6 le_s, 7 le_u, 8 ge_s, 9 ge_u */
static bool icmp(unsigned k, int64_t sa, int64_t sb, uint64_t ua, uint64_t ub)
{
    switch (k)
    {
    case 0: return ua == ub;
    case 1: return ua != ub;
    case 2: return sa < sb;
    case 3: return ua < ub;
    case 4: return sa > sb;
    case 5: return ua > ub;
    case 6: return sa <= sb;
    case 7: return ua <= ub;
    case 8: return sa >= sb;
    default: return ua >= ub;
    }
}

static void int_compare(uint32_t sub, V128 *a, const V128 *b)
{
    unsigned i;

    if (sub <= 44)
    {
        for (i = 0; i < 16; i++)
        {
            a->u8[i] = icmp(sub - 35u, a->i8[i], b->i8[i], a->u8[i], b->u8[i]) ? 0xFFu : 0u;
        }
    }
    else if (sub <= 54)
    {
        for (i = 0; i < 8; i++)
        {
            a->u16[i] = icmp(sub - 45u, a->i16[i], b->i16[i], a->u16[i], b->u16[i]) ? 0xFFFFu : 0u;
        }
    }
    else if (sub <= 64)
    {
        for (i = 0; i < 4; i++)
        {
            a->u32[i] = icmp(sub - 55u, a->i32[i], b->i32[i], a->u32[i], b->u32[i]) ? ~0u : 0u;
        }
    }
    else
    {
        /* i64x2: 214 eq, 215 ne, 216 lt_s, 217 gt_s, 218 le_s, 219 ge_s */
        static const uint8_t k64[6] = {0, 1, 2, 4, 6, 8};

        for (i = 0; i < 2; i++)
        {
            a->u64[i] = icmp(k64[sub - 214u], a->i64[i], b->i64[i], a->u64[i], b->u64[i])
                            ? ~(uint64_t)0
                            : 0u;
        }
    }
}

/* ---- per-shape integer arithmetic ---- */

/* i8x16 binary ops 101-123 (not 116, 117, 122: f64x2 rounding). */
static void i8_binary(uint32_t sub, V128 *a, const V128 *b)
{
    V128 r;
    unsigned i;

    if (sub == 101 || sub == 102) /* narrow_i16x8_s / _u: a gives lanes 0-7 */
    {
        for (i = 0; i < 8; i++)
        {
            r.i8[i] = (sub == 101) ? sat_s8(a->i16[i]) : (int8_t)sat_u8(a->i16[i]);
            r.i8[i + 8] = (sub == 101) ? sat_s8(b->i16[i]) : (int8_t)sat_u8(b->i16[i]);
        }
        *a = r;
        return;
    }
    for (i = 0; i < 16; i++)
    {
        int32_t x = a->i8[i];
        int32_t y = b->i8[i];
        uint32_t ux = a->u8[i];
        uint32_t uy = b->u8[i];

        switch (sub)
        {
        case 110: a->u8[i] = (uint8_t)(ux + uy); break;
        case 111: a->i8[i] = sat_s8(x + y); break;
        case 112: a->u8[i] = sat_u8((int32_t)(ux + uy)); break;
        case 113: a->u8[i] = (uint8_t)(ux - uy); break;
        case 114: a->i8[i] = sat_s8(x - y); break;
        case 115: a->u8[i] = sat_u8((int32_t)ux - (int32_t)uy); break;
        case 118: a->i8[i] = (int8_t)((x < y) ? x : y); break;
        case 119: a->u8[i] = (uint8_t)((ux < uy) ? ux : uy); break;
        case 120: a->i8[i] = (int8_t)((x > y) ? x : y); break;
        case 121: a->u8[i] = (uint8_t)((ux > uy) ? ux : uy); break;
        default: a->u8[i] = (uint8_t)((ux + uy + 1u) / 2u); break; /* 123 avgr_u */
        }
    }
}

/* i16x8 binary ops 130-159. */
static void i16_binary(uint32_t sub, V128 *a, const V128 *b)
{
    V128 r;
    unsigned i;

    if (sub == 133 || sub == 134) /* narrow_i32x4_s / _u */
    {
        for (i = 0; i < 4; i++)
        {
            r.i16[i] = (sub == 133) ? sat_s16(a->i32[i]) : (int16_t)sat_u16(a->i32[i]);
            r.i16[i + 4] = (sub == 133) ? sat_s16(b->i32[i]) : (int16_t)sat_u16(b->i32[i]);
        }
        *a = r;
        return;
    }
    if (sub >= 156) /* extmul_low/high_i8x16_s/_u: 156 low_s 157 high_s 158 low_u 159 high_u */
    {
        unsigned base = (sub == 157 || sub == 159) ? 8u : 0u;

        for (i = 0; i < 8; i++)
        {
            if (sub <= 157)
            {
                r.i16[i] = (int16_t)(a->i8[base + i] * b->i8[base + i]);
            }
            else
            {
                r.u16[i] = (uint16_t)(a->u8[base + i] * b->u8[base + i]);
            }
        }
        *a = r;
        return;
    }
    for (i = 0; i < 8; i++)
    {
        int32_t x = a->i16[i];
        int32_t y = b->i16[i];
        uint32_t ux = a->u16[i];
        uint32_t uy = b->u16[i];

        switch (sub)
        {
        case 130: /* q15mulr_sat_s: sat_s16((x * y + 2^14) >> 15) (spec 4.3.2 iq15mulrsat_s) */
            a->i16[i] = sat_s16((x * y + 0x4000) >> 15);
            break;
        case 142: a->u16[i] = (uint16_t)(ux + uy); break;
        case 143: a->i16[i] = sat_s16(x + y); break;
        case 144: a->u16[i] = sat_u16((int32_t)(ux + uy)); break;
        case 145: a->u16[i] = (uint16_t)(ux - uy); break;
        case 146: a->i16[i] = sat_s16(x - y); break;
        case 147: a->u16[i] = sat_u16((int32_t)ux - (int32_t)uy); break;
        case 149: a->u16[i] = (uint16_t)(ux * uy); break;
        case 150: a->i16[i] = (int16_t)((x < y) ? x : y); break;
        case 151: a->u16[i] = (uint16_t)((ux < uy) ? ux : uy); break;
        case 152: a->i16[i] = (int16_t)((x > y) ? x : y); break;
        case 153: a->u16[i] = (uint16_t)((ux > uy) ? ux : uy); break;
        default: a->u16[i] = (uint16_t)((ux + uy + 1u) / 2u); break; /* 155 avgr_u */
        }
    }
}

/* i32x4 binary ops 174-191. */
static void i32_binary(uint32_t sub, V128 *a, const V128 *b)
{
    V128 r;
    unsigned i;

    if (sub == 186) /* dot_i16x8_s: pairwise products added, wrapping */
    {
        for (i = 0; i < 4; i++)
        {
            int64_t p = (int64_t)a->i16[2 * i] * b->i16[2 * i] +
                        (int64_t)a->i16[2 * i + 1] * b->i16[2 * i + 1];

            r.u32[i] = (uint32_t)p;
        }
        *a = r;
        return;
    }
    if (sub >= 188) /* extmul_low/high_i16x8_s/_u */
    {
        unsigned base = (sub == 189 || sub == 191) ? 4u : 0u;

        for (i = 0; i < 4; i++)
        {
            if (sub <= 189)
            {
                r.i32[i] = (int32_t)a->i16[base + i] * b->i16[base + i];
            }
            else
            {
                r.u32[i] = (uint32_t)a->u16[base + i] * b->u16[base + i];
            }
        }
        *a = r;
        return;
    }
    for (i = 0; i < 4; i++)
    {
        int32_t x = a->i32[i];
        int32_t y = b->i32[i];
        uint32_t ux = a->u32[i];
        uint32_t uy = b->u32[i];

        switch (sub)
        {
        case 174: a->u32[i] = ux + uy; break;
        case 177: a->u32[i] = ux - uy; break;
        case 181: a->u32[i] = ux * uy; break;
        case 182: a->i32[i] = (x < y) ? x : y; break;
        case 183: a->u32[i] = (ux < uy) ? ux : uy; break;
        case 184: a->i32[i] = (x > y) ? x : y; break;
        default: a->u32[i] = (ux > uy) ? ux : uy; break; /* 185 max_u */
        }
    }
}

/* i64x2 binary ops 206, 209, 213, 220-223. */
static void i64_binary(uint32_t sub, V128 *a, const V128 *b)
{
    V128 r;
    unsigned i;

    if (sub >= 220) /* extmul_low/high_i32x4_s/_u */
    {
        unsigned base = (sub == 221 || sub == 223) ? 2u : 0u;

        for (i = 0; i < 2; i++)
        {
            if (sub <= 221)
            {
                r.i64[i] = (int64_t)a->i32[base + i] * b->i32[base + i];
            }
            else
            {
                r.u64[i] = (uint64_t)a->u32[base + i] * b->u32[base + i];
            }
        }
        *a = r;
        return;
    }
    for (i = 0; i < 2; i++)
    {
        switch (sub)
        {
        case 206: a->u64[i] = a->u64[i] + b->u64[i]; break;
        case 209: a->u64[i] = a->u64[i] - b->u64[i]; break;
        default: a->u64[i] = a->u64[i] * b->u64[i]; break; /* 213 mul */
        }
    }
}

/* f32x4 228-235 and f64x2 240-247 binary arithmetic. */
static void float_binary(uint32_t sub, V128 *a, const V128 *b)
{
    unsigned i;

    if (sub == 234 || sub == 235) /* f32x4.pmin / pmax */
    {
        for (i = 0; i < 4; i++)
        {
            bool take_b = (sub == 234) ? f32_lt(b->u32[i], a->u32[i]) : f32_lt(a->u32[i], b->u32[i]);

            a->u32[i] = take_b ? b->u32[i] : a->u32[i];
        }
        return;
    }
    if (sub == 246 || sub == 247) /* f64x2.pmin / pmax */
    {
        for (i = 0; i < 2; i++)
        {
            bool take_b = (sub == 246) ? f64_lt(b->u64[i], a->u64[i]) : f64_lt(a->u64[i], b->u64[i]);

            a->u64[i] = take_b ? b->u64[i] : a->u64[i];
        }
        return;
    }
    if (sub <= 233) /* add sub mul div min max -> scalar f32 0x92..0x97 */
    {
        f32_binary(0x92u + (sub - 228u), a, b, false);
    }
    else /* 240-245 -> scalar f64 0xA0..0xA5 */
    {
        f64_binary(0xA0u + (sub - 240u), a, b, false);
    }
}

/* All [v128 v128] -> [v128] instructions. */
static void simd_binary(uint32_t sub, V128 *a, const V128 *b)
{
    unsigned i;

    if (sub == 14) /* i8x16.swizzle: an index of 16 or more gives 0 */
    {
        V128 r;

        for (i = 0; i < 16; i++)
        {
            r.u8[i] = (b->u8[i] < 16u) ? a->u8[b->u8[i]] : 0u;
        }
        *a = r;
    }
    else if ((sub >= 35 && sub <= 64) || (sub >= 214 && sub <= 219))
    {
        int_compare(sub, a, b);
    }
    else if (sub >= 65 && sub <= 70) /* f32x4 eq ne lt gt le ge -> 0x5B..0x60 */
    {
        f32_binary(0x5Bu + (sub - 65u), a, b, true);
    }
    else if (sub >= 71 && sub <= 76) /* f64x2 -> 0x61..0x66 */
    {
        f64_binary(0x61u + (sub - 71u), a, b, true);
    }
    else if (sub >= 78 && sub <= 81)
    {
        for (i = 0; i < 2; i++)
        {
            uint64_t x = a->u64[i];
            uint64_t y = b->u64[i];

            a->u64[i] = (sub == 78) ? (x & y) : (sub == 79) ? (x & ~y) : (sub == 80) ? (x | y)
                                                                                      : (x ^ y);
        }
    }
    else if (sub <= 123)
    {
        i8_binary(sub, a, b);
    }
    else if (sub <= 159)
    {
        i16_binary(sub, a, b);
    }
    else if (sub <= 191)
    {
        i32_binary(sub, a, b);
    }
    else if (sub <= 223)
    {
        i64_binary(sub, a, b);
    }
    else
    {
        float_binary(sub, a, b);
    }
}

/* Integer abs/neg/popcnt, extend, extadd for one lane shape. */
static void int_unary(uint32_t sub, V128 *a)
{
    V128 r = *a;
    unsigned i;

    switch (sub)
    {
    case 96: for (i = 0; i < 16; i++) { r.u8[i] = (a->i8[i] < 0) ? (uint8_t)(0u - a->u8[i]) : a->u8[i]; } break;
    case 97: for (i = 0; i < 16; i++) { r.u8[i] = (uint8_t)(0u - a->u8[i]); } break;
    case 98: /* i8x16.popcnt */
        for (i = 0; i < 16; i++)
        {
            unsigned c = 0;
            unsigned x = a->u8[i];

            while (x != 0)
            {
                c += x & 1u;
                x >>= 1;
            }
            r.u8[i] = (uint8_t)c;
        }
        break;
    case 124: for (i = 0; i < 8; i++) { r.i16[i] = (int16_t)(a->i8[2 * i] + a->i8[2 * i + 1]); } break;
    case 125: for (i = 0; i < 8; i++) { r.u16[i] = (uint16_t)(a->u8[2 * i] + a->u8[2 * i + 1]); } break;
    case 126: for (i = 0; i < 4; i++) { r.i32[i] = a->i16[2 * i] + a->i16[2 * i + 1]; } break;
    case 127: for (i = 0; i < 4; i++) { r.u32[i] = (uint32_t)a->u16[2 * i] + a->u16[2 * i + 1]; } break;
    case 128: for (i = 0; i < 8; i++) { r.u16[i] = (a->i16[i] < 0) ? (uint16_t)(0u - a->u16[i]) : a->u16[i]; } break;
    case 129: for (i = 0; i < 8; i++) { r.u16[i] = (uint16_t)(0u - a->u16[i]); } break;
    case 135: for (i = 0; i < 8; i++) { r.i16[i] = a->i8[i]; } break;
    case 136: for (i = 0; i < 8; i++) { r.i16[i] = a->i8[i + 8]; } break;
    case 137: for (i = 0; i < 8; i++) { r.u16[i] = a->u8[i]; } break;
    case 138: for (i = 0; i < 8; i++) { r.u16[i] = a->u8[i + 8]; } break;
    case 160: for (i = 0; i < 4; i++) { r.u32[i] = (a->i32[i] < 0) ? 0u - a->u32[i] : a->u32[i]; } break;
    case 161: for (i = 0; i < 4; i++) { r.u32[i] = 0u - a->u32[i]; } break;
    case 167: for (i = 0; i < 4; i++) { r.i32[i] = a->i16[i]; } break;
    case 168: for (i = 0; i < 4; i++) { r.i32[i] = a->i16[i + 4]; } break;
    case 169: for (i = 0; i < 4; i++) { r.u32[i] = a->u16[i]; } break;
    case 170: for (i = 0; i < 4; i++) { r.u32[i] = a->u16[i + 4]; } break;
    case 192: for (i = 0; i < 2; i++) { r.u64[i] = (a->i64[i] < 0) ? 0u - a->u64[i] : a->u64[i]; } break;
    case 193: for (i = 0; i < 2; i++) { r.u64[i] = 0u - a->u64[i]; } break;
    case 199: for (i = 0; i < 2; i++) { r.i64[i] = a->i32[i]; } break;
    case 200: for (i = 0; i < 2; i++) { r.i64[i] = a->i32[i + 2]; } break;
    case 201: for (i = 0; i < 2; i++) { r.u64[i] = a->u32[i]; } break;
    default: for (i = 0; i < 2; i++) { r.u64[i] = a->u32[i + 2]; } break; /* 202 */
    }
    *a = r;
}

/* Float rounding, sign, sqrt and the conversions (spec 4.3.3, 4.3.4). */
static void float_unary(uint32_t sub, V128 *a)
{
    V128 r;
    unsigned i;
    uint64_t x = 0;

    switch (sub)
    {
    case 103: f32_unary(0x8D, a); return; /* ceil */
    case 104: f32_unary(0x8E, a); return; /* floor */
    case 105: f32_unary(0x8F, a); return; /* trunc */
    case 106: f32_unary(0x90, a); return; /* nearest */
    case 224: f32_unary(0x8B, a); return; /* abs */
    case 225: f32_unary(0x8C, a); return; /* neg */
    case 227: f32_unary(0x91, a); return; /* sqrt */
    case 116: f64_unary(0x9B, a); return;
    case 117: f64_unary(0x9C, a); return;
    case 122: f64_unary(0x9D, a); return;
    case 148: f64_unary(0x9E, a); return;
    case 236: f64_unary(0x99, a); return;
    case 237: f64_unary(0x9A, a); return;
    case 239: f64_unary(0x9F, a); return;
    case 94: /* f32x4.demote_f64x2_zero */
        memset(&r, 0, sizeof r);
        for (i = 0; i < 2; i++)
        {
            (void)wasmvm_num_unary(0xB6, a->u64[i], &x);
            r.u32[i] = (uint32_t)x;
        }
        break;
    case 95: /* f64x2.promote_low_f32x4 */
        for (i = 0; i < 2; i++)
        {
            (void)wasmvm_num_unary(0xBB, a->u32[i], &x);
            r.u64[i] = x;
        }
        break;
    case 248: /* i32x4.trunc_sat_f32x4_s / _u (0xFC 0 / 1) */
    case 249:
        for (i = 0; i < 4; i++)
        {
            (void)wasmvm_num_unary(0x100u + (sub - 248u), a->u32[i], &x);
            r.u32[i] = (uint32_t)x;
        }
        break;
    case 250: /* f32x4.convert_i32x4_s / _u (0xB2 / 0xB3) */
    case 251:
        for (i = 0; i < 4; i++)
        {
            (void)wasmvm_num_unary(0xB2u + (sub - 250u), a->u32[i], &x);
            r.u32[i] = (uint32_t)x;
        }
        break;
    case 252: /* i32x4.trunc_sat_f64x2_s_zero / _u_zero (0xFC 2 / 3) */
    case 253:
        memset(&r, 0, sizeof r);
        for (i = 0; i < 2; i++)
        {
            (void)wasmvm_num_unary(0x102u + (sub - 252u), a->u64[i], &x);
            r.u32[i] = (uint32_t)x;
        }
        break;
    default: /* 254, 255 f64x2.convert_low_i32x4_s / _u (0xB7 / 0xB8) */
        for (i = 0; i < 2; i++)
        {
            (void)wasmvm_num_unary(0xB7u + (sub - 254u), a->u32[i], &x);
            r.u64[i] = x;
        }
        break;
    }
    *a = r;
}

static void simd_unary(uint32_t sub, V128 *a)
{
    if (sub == 77) /* v128.not */
    {
        a->u64[0] = ~a->u64[0];
        a->u64[1] = ~a->u64[1];
    }
    else if ((sub >= 96 && sub <= 98) || (sub >= 124 && sub <= 138) || (sub >= 160 && sub <= 202))
    {
        int_unary(sub, a);
    }
    else
    {
        float_unary(sub, a);
    }
}

/* any_true 83, all_true 99/131/163/195, bitmask 100/132/164/196. */
static uint32_t simd_test(uint32_t sub, const V128 *a)
{
    uint32_t r = 0;
    unsigned shape = (sub == 83) ? 0u : (sub - 99u) / 32u; /* 0 i8 1 i16 2 i32 3 i64 */
    unsigned lanes = 16u >> shape;
    unsigned i;

    if (sub == 83)
    {
        return (a->u64[0] | a->u64[1]) != 0;
    }
    for (i = 0; i < lanes; i++)
    {
        uint64_t x;
        uint64_t top;

        switch (shape)
        {
        case 0: x = a->u8[i]; top = x >> 7; break;
        case 1: x = a->u16[i]; top = x >> 15; break;
        case 2: x = a->u32[i]; top = x >> 31; break;
        default: x = a->u64[i]; top = x >> 63; break;
        }
        if ((sub & 1u) != 0) /* all_true (odd numbers 99, 131, 163, 195) */
        {
            if (x == 0)
            {
                return 0;
            }
        }
        else
        {
            r |= (uint32_t)top << i;
        }
    }
    return ((sub & 1u) != 0) ? 1u : r;
}

/* Shifts: the count is taken modulo the lane width (spec 4.4.3 vishiftop). */
static void simd_shift(uint32_t sub, V128 *a, uint32_t n)
{
    unsigned i;

    switch (sub)
    {
    case 107: for (i = 0; i < 16; i++) { a->u8[i] = (uint8_t)(a->u8[i] << (n & 7u)); } break;
    case 108: for (i = 0; i < 16; i++) { a->i8[i] = (int8_t)(a->i8[i] >> (n & 7u)); } break;
    case 109: for (i = 0; i < 16; i++) { a->u8[i] = (uint8_t)(a->u8[i] >> (n & 7u)); } break;
    case 139: for (i = 0; i < 8; i++) { a->u16[i] = (uint16_t)(a->u16[i] << (n & 15u)); } break;
    case 140: for (i = 0; i < 8; i++) { a->i16[i] = (int16_t)(a->i16[i] >> (n & 15u)); } break;
    case 141: for (i = 0; i < 8; i++) { a->u16[i] = (uint16_t)(a->u16[i] >> (n & 15u)); } break;
    case 171: for (i = 0; i < 4; i++) { a->u32[i] = a->u32[i] << (n & 31u); } break;
    case 172: for (i = 0; i < 4; i++) { a->i32[i] = a->i32[i] >> (n & 31u); } break;
    case 173: for (i = 0; i < 4; i++) { a->u32[i] = a->u32[i] >> (n & 31u); } break;
    case 203: for (i = 0; i < 2; i++) { a->u64[i] = a->u64[i] << (n & 63u); } break;
    case 204: for (i = 0; i < 2; i++) { a->i64[i] = a->i64[i] >> (n & 63u); } break;
    default: for (i = 0; i < 2; i++) { a->u64[i] = a->u64[i] >> (n & 63u); } break; /* 205 */
    }
}

/* Splat 15-20: the scalar slot into every lane. */
static void simd_splat(uint32_t sub, uint64_t x, V128 *r)
{
    unsigned i;

    switch (sub)
    {
    case 15: for (i = 0; i < 16; i++) { r->u8[i] = (uint8_t)x; } break;
    case 16: for (i = 0; i < 8; i++) { r->u16[i] = (uint16_t)x; } break;
    case 17:
    case 19: for (i = 0; i < 4; i++) { r->u32[i] = (uint32_t)x; } break;
    default: r->u64[0] = x; r->u64[1] = x; break; /* 18 i64x2, 20 f64x2 */
    }
}

/* extract_lane 21-33 (odd pattern, see wasmvm_vbody.c) into a scalar slot. */
static uint64_t simd_extract(uint32_t sub, const V128 *a, uint8_t l)
{
    switch (sub)
    {
    case 21: return (uint32_t)(int32_t)a->i8[l];
    case 22: return a->u8[l];
    case 24: return (uint32_t)(int32_t)a->i16[l];
    case 25: return a->u16[l];
    case 27:
    case 31: return a->u32[l];
    default: return a->u64[l]; /* 29 i64x2, 33 f64x2 */
    }
}

static void simd_replace(uint32_t sub, V128 *a, uint8_t l, uint64_t x)
{
    switch (sub)
    {
    case 23: a->u8[l] = (uint8_t)x; break;
    case 26: a->u16[l] = (uint16_t)x; break;
    case 28:
    case 32: a->u32[l] = (uint32_t)x; break;
    default: a->u64[l] = x; break; /* 30 i64x2, 34 f64x2 */
    }
}

/* size exemption: one dispatch over the sub-opcode groups */
int wasmvm_simd(WasmvmInstance *cur, const uint8_t *code, size_t *pc, WasmvmSlot *vs, uint32_t *sp)
{
    uint32_t sub = rd_u32(code, pc);
    uint32_t offset;
    V128 a;
    V128 b;
    unsigned i;

    if (sub <= 11 || (sub >= 84 && sub <= 93))
    {
        (void)rd_u32(code, pc); /* alignment hint: no effect on results */
        offset = rd_u32(code, pc);
        if (sub == 11) /* v128.store */
        {
            uint8_t *p = mem_at(cur, vs[*sp - 2u], offset, 16);

            if (p == NULL)
            {
                return WASMVM_TRAP_MEMORY_OOB;
            }
            a = unpack(vs[*sp - 1u]);
            memcpy(p, a.u8, 16);
            *sp -= 2u;
            return WASMVM_TRAP_NONE;
        }
        if (sub >= 84 && sub <= 91)
        {
            return simd_lane_mem(cur, sub, offset, code[(*pc)++], vs, sp);
        }
        return simd_load(cur, sub, offset, &vs[*sp - 1u]);
    }
    if (sub == 12) /* v128.const */
    {
        memcpy(a.u8, code + *pc, 16);
        *pc += 16;
        vs[(*sp)++] = pack(&a);
        return WASMVM_TRAP_NONE;
    }
    if (sub == 13) /* i8x16.shuffle: index < 16 from the first, else the second */
    {
        V128 r;

        b = unpack(vs[--*sp]);
        a = unpack(vs[*sp - 1u]);
        for (i = 0; i < 16; i++)
        {
            uint8_t l = code[*pc + i];

            r.u8[i] = (l < 16u) ? a.u8[l] : b.u8[l - 16u];
        }
        *pc += 16;
        vs[*sp - 1u] = pack(&r);
        return WASMVM_TRAP_NONE;
    }
    if (sub >= 15 && sub <= 20)
    {
        simd_splat(sub, vs[*sp - 1u].lo, &a);
        vs[*sp - 1u] = pack(&a);
        return WASMVM_TRAP_NONE;
    }
    if (sub >= 21 && sub <= 34)
    {
        uint8_t l = code[(*pc)++];

        if (sub == 23 || sub == 26 || sub == 28 || sub == 30 || sub == 32 || sub == 34)
        {
            uint64_t x = vs[--*sp].lo;

            a = unpack(vs[*sp - 1u]);
            simd_replace(sub, &a, l, x);
            vs[*sp - 1u] = pack(&a);
            return WASMVM_TRAP_NONE;
        }
        a = unpack(vs[*sp - 1u]);
        vs[*sp - 1u].lo = simd_extract(sub, &a, l);
        vs[*sp - 1u].hi = 0;
        return WASMVM_TRAP_NONE;
    }
    if (sub == 82) /* v128.bitselect: bits of the first where c is 1 */
    {
        WasmvmSlot c = vs[--*sp];
        WasmvmSlot y = vs[--*sp];
        WasmvmSlot *x = &vs[*sp - 1u];

        x->lo = (x->lo & c.lo) | (y.lo & ~c.lo);
        x->hi = (x->hi & c.hi) | (y.hi & ~c.hi);
        return WASMVM_TRAP_NONE;
    }
    if (sub == 83 || sub == 99 || sub == 100 || sub == 131 || sub == 132 || sub == 163 ||
        sub == 164 || sub == 195 || sub == 196)
    {
        a = unpack(vs[*sp - 1u]);
        vs[*sp - 1u].lo = simd_test(sub, &a);
        vs[*sp - 1u].hi = 0;
        return WASMVM_TRAP_NONE;
    }
    if (sub == 107 || sub == 108 || sub == 109 || sub == 139 || sub == 140 || sub == 141 ||
        sub == 171 || sub == 172 || sub == 173 || sub == 203 || sub == 204 || sub == 205)
    {
        uint32_t n = (uint32_t)vs[--*sp].lo;

        a = unpack(vs[*sp - 1u]);
        simd_shift(sub, &a, n);
        vs[*sp - 1u] = pack(&a);
        return WASMVM_TRAP_NONE;
    }
    if (sub == 77 || (sub >= 94 && sub <= 98) || (sub >= 103 && sub <= 106) || sub == 116 ||
        sub == 117 || sub == 122 || (sub >= 124 && sub <= 129) || (sub >= 135 && sub <= 138) ||
        sub == 148 || sub == 160 || sub == 161 || (sub >= 167 && sub <= 170) || sub == 192 ||
        sub == 193 || (sub >= 199 && sub <= 202) || sub == 224 || sub == 225 || sub == 227 ||
        sub == 236 || sub == 237 || sub == 239 || sub >= 248)
    {
        a = unpack(vs[*sp - 1u]);
        simd_unary(sub, &a);
        vs[*sp - 1u] = pack(&a);
        return WASMVM_TRAP_NONE;
    }
    /* everything left is [v128 v128] -> [v128] (validated) */
    b = unpack(vs[--*sp]);
    a = unpack(vs[*sp - 1u]);
    simd_binary(sub, &a, &b);
    vs[*sp - 1u] = pack(&a);
    return WASMVM_TRAP_NONE;
}
