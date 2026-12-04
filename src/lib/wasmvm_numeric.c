/*
 * wasmvm_numeric.c - numeric instructions (spec 2.0 section 4.3 "Numerics"
 * and 4.4.1 "Numeric Instructions").
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * Values are 64-bit slots (wasmvm_engine.h). Floats are moved in and out of
 * slots with memcpy so their bit patterns, NaN payloads included, are kept.
 *
 * Floating point follows IEEE 754 with round-to-nearest-even, which is the
 * C default; this file never changes the floating-point environment.
 * NaN results: spec 4.3.3 allows any "arithmetic" NaN (quiet bit set) when
 * an input is a NaN, and requires the canonical NaN when every NaN input is
 * canonical. The host's IEEE operations give a quieted input NaN, which
 * meets both rules. abs, neg and copysign work on the sign bit only, as
 * spec 4.3.3 fabs/fneg/fcopysign require (they never change a payload).
 */
#include <math.h>
#include <string.h>

#include "wasmvm_engine_internal.h"

static float as_f32(uint64_t v)
{
    uint32_t u = (uint32_t)v;
    float f;

    memcpy(&f, &u, sizeof f);
    return f;
}

static double as_f64(uint64_t v)
{
    double d;

    memcpy(&d, &v, sizeof d);
    return d;
}

static uint64_t from_f32(float f)
{
    uint32_t u;

    memcpy(&u, &f, sizeof u);
    return u;
}

static uint64_t from_f64(double d)
{
    uint64_t u;

    memcpy(&u, &d, sizeof u);
    return u;
}

/* fmin / fmax of spec 4.3.3: NaN wins; -0 is below +0. */
static double fmin_w(double a, double b)
{
    if (isnan(a) || isnan(b))
    {
        return a + b; /* a quiet NaN made from the NaN input */
    }
    if (a == b)
    {
        return signbit(a) ? a : b;
    }
    return (a < b) ? a : b;
}

static double fmax_w(double a, double b)
{
    if (isnan(a) || isnan(b))
    {
        return a + b;
    }
    if (a == b)
    {
        return signbit(a) ? b : a;
    }
    return (a > b) ? a : b;
}

static float fmin_w32(float a, float b)
{
    if (isnan(a) || isnan(b))
    {
        return a + b;
    }
    if (a == b)
    {
        return signbit(a) ? a : b;
    }
    return (a < b) ? a : b;
}

static float fmax_w32(float a, float b)
{
    if (isnan(a) || isnan(b))
    {
        return a + b;
    }
    if (a == b)
    {
        return signbit(a) ? b : a;
    }
    return (a > b) ? a : b;
}

static uint32_t rotl32(uint32_t x, uint32_t k)
{
    k &= 31u;
    return (k == 0) ? x : ((x << k) | (x >> (32u - k)));
}

static uint64_t rotl64(uint64_t x, uint64_t k)
{
    k &= 63u;
    return (k == 0) ? x : ((x << k) | (x >> (64u - k)));
}

/* i32 binary operators 0x6A-0x78 (spec 4.3.2). */
static int bin_i32(uint32_t op, uint32_t a, uint32_t b, uint64_t *out)
{
    int32_t sa = (int32_t)a;
    int32_t sb = (int32_t)b;
    uint32_t r;

    switch (op)
    {
    case 0x6A: r = a + b; break;
    case 0x6B: r = a - b; break;
    case 0x6C: r = a * b; break;
    case 0x6D: /* div_s: by zero traps; INT_MIN / -1 does not fit and traps */
        if (b == 0)
        {
            return WASMVM_TRAP_DIV_ZERO;
        }
        if (a == 0x80000000u && sb == -1)
        {
            return WASMVM_TRAP_INT_OVERFLOW;
        }
        r = (uint32_t)(sa / sb);
        break;
    case 0x6E:
        if (b == 0)
        {
            return WASMVM_TRAP_DIV_ZERO;
        }
        r = a / b;
        break;
    case 0x6F: /* rem_s: INT_MIN rem -1 is 0 (spec irem_s) */
        if (b == 0)
        {
            return WASMVM_TRAP_DIV_ZERO;
        }
        r = (sb == -1) ? 0u : (uint32_t)(sa % sb);
        break;
    case 0x70:
        if (b == 0)
        {
            return WASMVM_TRAP_DIV_ZERO;
        }
        r = a % b;
        break;
    case 0x71: r = a & b; break;
    case 0x72: r = a | b; break;
    case 0x73: r = a ^ b; break;
    case 0x74: r = a << (b & 31u); break;
    case 0x75: /* shr_s: arithmetic shift, written without relying on >> of negatives */
        r = (sa < 0) ? ~(~a >> (b & 31u)) : (a >> (b & 31u));
        break;
    case 0x76: r = a >> (b & 31u); break;
    case 0x77: r = rotl32(a, b); break;
    default: r = rotl32(a, 32u - (b & 31u)); break; /* 0x78 rotr */
    }
    *out = r;
    return WASMVM_TRAP_NONE;
}

/* i64 binary operators 0x7C-0x8A. */
static int bin_i64(uint32_t op, uint64_t a, uint64_t b, uint64_t *out)
{
    int64_t sa = (int64_t)a;
    int64_t sb = (int64_t)b;
    uint64_t r;

    switch (op)
    {
    case 0x7C: r = a + b; break;
    case 0x7D: r = a - b; break;
    case 0x7E: r = a * b; break;
    case 0x7F:
        if (b == 0)
        {
            return WASMVM_TRAP_DIV_ZERO;
        }
        if (a == 0x8000000000000000u && sb == -1)
        {
            return WASMVM_TRAP_INT_OVERFLOW;
        }
        r = (uint64_t)(sa / sb);
        break;
    case 0x80:
        if (b == 0)
        {
            return WASMVM_TRAP_DIV_ZERO;
        }
        r = a / b;
        break;
    case 0x81:
        if (b == 0)
        {
            return WASMVM_TRAP_DIV_ZERO;
        }
        r = (sb == -1) ? 0u : (uint64_t)(sa % sb);
        break;
    case 0x82:
        if (b == 0)
        {
            return WASMVM_TRAP_DIV_ZERO;
        }
        r = a % b;
        break;
    case 0x83: r = a & b; break;
    case 0x84: r = a | b; break;
    case 0x85: r = a ^ b; break;
    case 0x86: r = a << (b & 63u); break;
    case 0x87: r = (sa < 0) ? ~(~a >> (b & 63u)) : (a >> (b & 63u)); break;
    case 0x88: r = a >> (b & 63u); break;
    case 0x89: r = rotl64(a, b); break;
    default: r = rotl64(a, 64u - (b & 63u)); break; /* 0x8A rotr */
    }
    *out = r;
    return WASMVM_TRAP_NONE;
}

/* Comparisons 0x46-0x4F, 0x51-0x5A: eq ne lt_s lt_u gt_s gt_u le_s le_u ge_s ge_u. */
static uint64_t cmp_int(uint32_t k, uint64_t a, uint64_t b, int64_t sa, int64_t sb)
{
    switch (k)
    {
    case 0: return a == b;
    case 1: return a != b;
    case 2: return sa < sb;
    case 3: return a < b;
    case 4: return sa > sb;
    case 5: return a > b;
    case 6: return sa <= sb;
    case 7: return a <= b;
    case 8: return sa >= sb;
    default: return a >= b;
    }
}

/* Float comparisons: eq ne lt gt le ge (NaN compares false except ne). */
static uint64_t cmp_float(uint32_t k, double a, double b)
{
    switch (k)
    {
    case 0: return a == b;
    case 1: return a != b;
    case 2: return a < b;
    case 3: return a > b;
    case 4: return a <= b;
    default: return a >= b;
    }
}

/* f32 binary 0x92-0x98 and f64 binary 0xA0-0xA6. */
static uint64_t bin_float(uint32_t op, uint64_t a, uint64_t b)
{
    if (op <= 0x98)
    {
        float x = as_f32(a);
        float y = as_f32(b);

        switch (op)
        {
        case 0x92: return from_f32(x + y);
        case 0x93: return from_f32(x - y);
        case 0x94: return from_f32(x * y);
        case 0x95: return from_f32(x / y);
        case 0x96: return from_f32(fmin_w32(x, y));
        case 0x97: return from_f32(fmax_w32(x, y));
        default: return (a & 0x7FFFFFFFu) | (b & 0x80000000u); /* copysign */
        }
    }
    else
    {
        double x = as_f64(a);
        double y = as_f64(b);

        switch (op)
        {
        case 0xA0: return from_f64(x + y);
        case 0xA1: return from_f64(x - y);
        case 0xA2: return from_f64(x * y);
        case 0xA3: return from_f64(x / y);
        case 0xA4: return from_f64(fmin_w(x, y));
        case 0xA5: return from_f64(fmax_w(x, y));
        default: return (a & 0x7FFFFFFFFFFFFFFFu) | (b & 0x8000000000000000u);
        }
    }
}

int wasmvm_num_binary(uint32_t op, uint64_t a, uint64_t b, uint64_t *out)
{
    if (op >= 0x46 && op <= 0x4F)
    {
        *out = cmp_int(op - 0x46u, (uint32_t)a, (uint32_t)b, (int32_t)(uint32_t)a,
                       (int32_t)(uint32_t)b);
        return WASMVM_TRAP_NONE;
    }
    if (op >= 0x51 && op <= 0x5A)
    {
        *out = cmp_int(op - 0x51u, a, b, (int64_t)a, (int64_t)b);
        return WASMVM_TRAP_NONE;
    }
    if (op >= 0x5B && op <= 0x60)
    {
        *out = cmp_float(op - 0x5Bu, as_f32(a), as_f32(b));
        return WASMVM_TRAP_NONE;
    }
    if (op >= 0x61 && op <= 0x66)
    {
        *out = cmp_float(op - 0x61u, as_f64(a), as_f64(b));
        return WASMVM_TRAP_NONE;
    }
    if (op >= 0x6A && op <= 0x78)
    {
        return bin_i32(op, (uint32_t)a, (uint32_t)b, out);
    }
    if (op >= 0x7C && op <= 0x8A)
    {
        return bin_i64(op, a, b, out);
    }
    *out = bin_float(op, a, b);
    return WASMVM_TRAP_NONE;
}

/*
 * Truncation of a float to an integer (spec 4.3.3 trunc_s / trunc_u and the
 * _sat forms). `x` is exact in double for both f32 and f64 inputs. The
 * value is in range when its truncation fits: for signed N bits that is
 * -2^(N-1) - 1 < x < 2^(N-1); for unsigned, -1 < x < 2^N.
 * Returns WASMVM_TRAP_NONE; when `sat` is false, WASMVM_TRAP_BAD_CONVERSION for
 * NaN and WASMVM_TRAP_INT_OVERFLOW for a value out of range (both are traps
 * in spec 4.3.3; the two codes follow the two trap texts of the spec test
 * suite, "invalid conversion to integer" and "integer overflow"); with
 * `sat` the result is clamped and NaN
 * gives 0 (spec trunc_sat).
 */
static int trunc_to(double x, int bits, bool is_signed, bool sat, uint64_t *out)
{
    double lo;
    double hi;

    if (bits == 32)
    {
        lo = is_signed ? -2147483649.0 : -1.0;
        hi = is_signed ? 2147483648.0 : 4294967296.0;
    }
    else
    {
        /* -2^63 - 1 is not a double; -2^63 itself is valid, so use >= -2^63 */
        lo = is_signed ? -9223372036854775808.0 : -1.0;
        hi = is_signed ? 9223372036854775808.0 : 18446744073709551616.0;
    }
    if (isnan(x))
    {
        *out = 0;
        return sat ? WASMVM_TRAP_NONE : WASMVM_TRAP_BAD_CONVERSION;
    }
    if (!(x > lo || (bits == 64 && is_signed && x == lo)) || !(x < hi))
    {
        if (!sat)
        {
            return WASMVM_TRAP_INT_OVERFLOW;
        }
        if (x < 0)
        {
            *out = is_signed ? ((bits == 32) ? 0x80000000u : 0x8000000000000000u) : 0u;
        }
        else
        {
            *out = is_signed ? ((bits == 32) ? 0x7FFFFFFFu : 0x7FFFFFFFFFFFFFFFu)
                             : ((bits == 32) ? 0xFFFFFFFFu : UINT64_MAX);
        }
        return WASMVM_TRAP_NONE;
    }
    if (is_signed)
    {
        int64_t v = (int64_t)x;

        *out = (bits == 32) ? (uint64_t)(uint32_t)(int32_t)v : (uint64_t)v;
    }
    else
    {
        *out = (bits == 32) ? (uint64_t)(uint32_t)x : (uint64_t)x;
    }
    return WASMVM_TRAP_NONE;
}

/* Conversions 0xA7-0xBF (spec 4.3.4) and the saturating group 0x100+n. */
static int convert(uint32_t op, uint64_t a, uint64_t *out)
{
    if (op >= 0x100)
    {
        uint32_t n = op - 0x100u; /* 0..7: i32 f32 s/u, i32 f64 s/u, i64 ... */
        double x = ((n & 2u) == 0) ? (double)as_f32(a) : as_f64(a);

        return trunc_to(x, (n < 4) ? 32 : 64, (n & 1u) == 0, true, out);
    }
    switch (op)
    {
    case 0xA7: *out = (uint32_t)a; return WASMVM_TRAP_NONE;
    case 0xA8: return trunc_to(as_f32(a), 32, true, false, out);
    case 0xA9: return trunc_to(as_f32(a), 32, false, false, out);
    case 0xAA: return trunc_to(as_f64(a), 32, true, false, out);
    case 0xAB: return trunc_to(as_f64(a), 32, false, false, out);
    case 0xAC: *out = (uint64_t)(int64_t)(int32_t)(uint32_t)a; return WASMVM_TRAP_NONE;
    case 0xAD: *out = (uint32_t)a; return WASMVM_TRAP_NONE;
    case 0xAE: return trunc_to(as_f32(a), 64, true, false, out);
    case 0xAF: return trunc_to(as_f32(a), 64, false, false, out);
    case 0xB0: return trunc_to(as_f64(a), 64, true, false, out);
    case 0xB1: return trunc_to(as_f64(a), 64, false, false, out);
    case 0xB2: *out = from_f32((float)(int32_t)(uint32_t)a); return WASMVM_TRAP_NONE;
    case 0xB3: *out = from_f32((float)(uint32_t)a); return WASMVM_TRAP_NONE;
    case 0xB4: *out = from_f32((float)(int64_t)a); return WASMVM_TRAP_NONE;
    case 0xB5: *out = from_f32((float)a); return WASMVM_TRAP_NONE;
    case 0xB6: *out = from_f32((float)as_f64(a)); return WASMVM_TRAP_NONE;
    case 0xB7: *out = from_f64((double)(int32_t)(uint32_t)a); return WASMVM_TRAP_NONE;
    case 0xB8: *out = from_f64((double)(uint32_t)a); return WASMVM_TRAP_NONE;
    case 0xB9: *out = from_f64((double)(int64_t)a); return WASMVM_TRAP_NONE;
    case 0xBA: *out = from_f64((double)a); return WASMVM_TRAP_NONE;
    case 0xBB: *out = from_f64((double)as_f32(a)); return WASMVM_TRAP_NONE;
    default: /* 0xBC-0xBF reinterpret: the bits stay as they are */
        *out = (op == 0xBC || op == 0xBE) ? (uint32_t)a : a;
        return WASMVM_TRAP_NONE;
    }
}

/* f32 unary 0x8B-0x91 and f64 unary 0x99-0x9F: abs neg ceil floor trunc nearest sqrt. */
static uint64_t unary_float(uint32_t op, uint64_t a)
{
    if (op <= 0x91)
    {
        float x = as_f32(a);

        switch (op)
        {
        case 0x8B: return a & 0x7FFFFFFFu;
        case 0x8C: return (a ^ 0x80000000u) & 0xFFFFFFFFu;
        case 0x8D: return from_f32(ceilf(x));
        case 0x8E: return from_f32(floorf(x));
        case 0x8F: return from_f32(truncf(x));
        case 0x90: return from_f32(nearbyintf(x)); /* ties to even, the default mode */
        default: return from_f32(sqrtf(x));
        }
    }
    else
    {
        double x = as_f64(a);

        switch (op)
        {
        case 0x99: return a & 0x7FFFFFFFFFFFFFFFu;
        case 0x9A: return a ^ 0x8000000000000000u;
        case 0x9B: return from_f64(ceil(x));
        case 0x9C: return from_f64(floor(x));
        case 0x9D: return from_f64(trunc(x));
        case 0x9E: return from_f64(nearbyint(x));
        default: return from_f64(sqrt(x));
        }
    }
}

/* Population count without a compiler builtin. */
static uint64_t popcnt64(uint64_t x)
{
    uint64_t n = 0;

    while (x != 0)
    {
        x &= x - 1u;
        n++;
    }
    return n;
}

static uint64_t clz64(uint64_t x, uint32_t bits)
{
    uint64_t n = 0;
    uint64_t top = (uint64_t)1 << (bits - 1u);

    while (n < bits && (x & top) == 0)
    {
        x <<= 1;
        n++;
    }
    return n;
}

static uint64_t ctz64(uint64_t x, uint32_t bits)
{
    uint64_t n = 0;

    while (n < bits && (x & 1u) == 0)
    {
        x >>= 1;
        n++;
    }
    return n;
}

int wasmvm_num_unary(uint32_t op, uint64_t a, uint64_t *out)
{
    uint32_t a32 = (uint32_t)a;

    switch (op)
    {
    case 0x45: *out = (a32 == 0); return WASMVM_TRAP_NONE;
    case 0x50: *out = (a == 0); return WASMVM_TRAP_NONE;
    case 0x67: *out = clz64(a32, 32); return WASMVM_TRAP_NONE;
    case 0x68: *out = ctz64(a32, 32); return WASMVM_TRAP_NONE;
    case 0x69: *out = popcnt64(a32); return WASMVM_TRAP_NONE;
    case 0x79: *out = clz64(a, 64); return WASMVM_TRAP_NONE;
    case 0x7A: *out = ctz64(a, 64); return WASMVM_TRAP_NONE;
    case 0x7B: *out = popcnt64(a); return WASMVM_TRAP_NONE;
    case 0xC0: *out = (uint32_t)(int32_t)(int8_t)(uint8_t)a; return WASMVM_TRAP_NONE;
    case 0xC1: *out = (uint32_t)(int32_t)(int16_t)(uint16_t)a; return WASMVM_TRAP_NONE;
    case 0xC2: *out = (uint64_t)(int64_t)(int8_t)(uint8_t)a; return WASMVM_TRAP_NONE;
    case 0xC3: *out = (uint64_t)(int64_t)(int16_t)(uint16_t)a; return WASMVM_TRAP_NONE;
    case 0xC4: *out = (uint64_t)(int64_t)(int32_t)(uint32_t)a; return WASMVM_TRAP_NONE;
    default:
        if (op >= 0x8B && op <= 0x9F)
        {
            *out = unary_float(op, a);
            return WASMVM_TRAP_NONE;
        }
        return convert(op, a, out);
    }
}
