/*
 * test_simd.c - unit tests for the vector instructions, prefix 0xFD
 * (spec 2.0 sections 3.3.3, 4.4.3, 5.4.8), one test per instruction group.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * Every run goes through tsame(): unlimited budget and budget 1 per
 * wasmvm_run must give the same results, so each case is also a pause and
 * resume test. A v128 crosses the public interface as two slots, bytes 0-7
 * first (wasmvm_engine.h).
 */
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "wasmvm/wasmvm_engine.h"
#include "test_build.h"
#include "test_util.h"

#define I32 0x7F
#define I64 0x7E
#define F32 0x7D
#define F64 0x7C
#define V128 0x7B
#define DONE WASMVM_RUN_DONE
#define TRAP WASMVM_RUN_TRAP

static uint64_t g_res[8];
static int g_trap;

/*
 * Run one function: params pt[0..np) pushed with local.get, then `ops`,
 * result type rt (0 = none). One page of memory holding bytes 0..255 at
 * address 0. args are public slots (a v128 takes two).
 */
static int sop(const uint8_t *pt, uint32_t np, uint8_t rt, const uint8_t *ops, size_t nops,
               const uint64_t *args)
{
    uint8_t types[16];
    uint8_t body[160];
    uint8_t data[8 + 256];
    size_t nt = 0;
    size_t nb = 0;
    uint32_t i;
    uint32_t slots = 0;
    TFunc f;
    TModSpec s = {0};

    types[nt++] = 0x01;
    types[nt++] = 0x60;
    types[nt++] = (uint8_t)np;
    for (i = 0; i < np; i++)
    {
        types[nt++] = pt[i];
        slots += (pt[i] == V128) ? 2u : 1u;
    }
    types[nt++] = (rt != 0) ? 1 : 0;
    if (rt != 0)
    {
        types[nt++] = rt;
    }
    body[nb++] = 0x00;
    for (i = 0; i < np; i++)
    {
        body[nb++] = 0x20;
        body[nb++] = (uint8_t)i;
    }
    memcpy(body + nb, ops, nops);
    nb += nops;
    body[nb++] = 0x0B;
    /* data segment 0: active, memory 0, offset i32.const 0, 256 bytes 0..255 */
    data[0] = 0x01;
    data[1] = 0x00;
    data[2] = 0x41;
    data[3] = 0x00;
    data[4] = 0x0B;
    data[5] = 0x80;
    data[6] = 0x02;
    for (i = 0; i < 256; i++)
    {
        data[7 + i] = (uint8_t)i;
    }
    f.type = 0;
    f.body = (TBytes){body, nb};
    s.types = (TBytes){types, nt};
    s.funcs = &f;
    s.func_count = 1;
    s.memories = TB(0x01, 0x00, 0x01);
    s.datas = (TBytes){data, 7 + 256};
    memset(g_res, 0, sizeof g_res);
    g_trap = -1;
    return tsame(&s, 0, args, slots, g_res, &g_trap);
}

/* Binary [v128 v128] -> v128 on (a, b): op is the 0xFD sub-opcode. */
static int vbin(uint32_t sub, uint64_t alo, uint64_t ahi, uint64_t blo, uint64_t bhi)
{
    static const uint8_t pt[2] = {V128, V128};
    uint8_t ops[4] = {0xFD, (uint8_t)(sub | 0x80u), (uint8_t)(sub >> 7), 0};
    uint64_t args[4] = {alo, ahi, blo, bhi};

    return sop(pt, 2, V128, ops, 3, args);
}

/* Unary [v128] -> rt. */
static int vun(uint32_t sub, uint8_t rt, uint64_t alo, uint64_t ahi)
{
    static const uint8_t pt[1] = {V128};
    uint8_t ops[3] = {0xFD, (uint8_t)(sub | 0x80u), (uint8_t)(sub >> 7)};
    uint64_t args[2] = {alo, ahi};

    return sop(pt, 1, rt, ops, 3, args);
}

/* Four f32 lanes as two slots. */
static void f4(float a, float b, float c, float d, uint64_t *lo, uint64_t *hi)
{
    *lo = tf32(a) | (tf32(b) << 32);
    *hi = tf32(c) | (tf32(d) << 32);
}

#define EXPECT_V(lo, hi)                                                                     \
    do                                                                                      \
    {                                                                                       \
        CHECK_EQ(g_res[0], (uint64_t)(lo));                                                 \
        CHECK_EQ(g_res[1], (uint64_t)(hi));                                                 \
    } while (0)

static void simd_validate(void)
{
    static const uint8_t one_v[] = {0x01, 0x60, 0x01, V128, 0x01, V128};
    TFunc f = {0, TB(0x00, 0x20, 0x00, 0x0B)};
    TModSpec s = {0};

    s.types = (TBytes){one_v, sizeof one_v};
    s.funcs = &f;
    s.func_count = 1;
    s.memories = TB(0x01, 0x00, 0x01);
    /* v128 params, results and locals are valid now */
    CHECK_EQ(tvalidate(&s), WASMVM_OK);
    f.body = TB(0x01, 0x01, V128, 0x20, 0x01, 0x0B);
    CHECK_EQ(tvalidate(&s), WASMVM_OK);
    /* reserved sub-opcode 154 (0x9A 0x01) is malformed */
    f.body = TB(0x00, 0x20, 0x00, 0xFD, 0x9A, 0x01, 0x0B);
    CHECK_EQ(tvalidate(&s), WASMVM_ERR_BAD_OPCODE);
    /* i8x16.extract_lane_s with lane 16 is invalid */
    f.body = TB(0x00, 0x20, 0x00, 0xFD, 0x15, 0x10, 0x1A, 0x20, 0x00, 0x0B);
    CHECK_EQ(tvalidate(&s), WASMVM_ERR_INVALID);
    /* lane 15 is fine */
    f.body = TB(0x00, 0x20, 0x00, 0xFD, 0x15, 0x0F, 0x1A, 0x20, 0x00, 0x0B);
    CHECK_EQ(tvalidate(&s), WASMVM_OK);
    /* shuffle lane index 32 is invalid, 31 valid */
    f.body = TB(0x00, 0x20, 0x00, 0x20, 0x00, 0xFD, 0x0D, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11,
                12, 13, 14, 32, 0x0B);
    CHECK_EQ(tvalidate(&s), WASMVM_ERR_INVALID);
    f.body = TB(0x00, 0x20, 0x00, 0x20, 0x00, 0xFD, 0x0D, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11,
                12, 13, 14, 31, 0x0B);
    CHECK_EQ(tvalidate(&s), WASMVM_OK);
    /* v128.load with alignment 2^5 is invalid (natural is 2^4) */
    f.body = TB(0x00, 0x41, 0x00, 0xFD, 0x00, 0x05, 0x00, 0x0B);
    CHECK_EQ(tvalidate(&s), WASMVM_ERR_INVALID);
    f.body = TB(0x00, 0x41, 0x00, 0xFD, 0x00, 0x04, 0x00, 0x0B);
    CHECK_EQ(tvalidate(&s), WASMVM_OK);
    /* i32x4.add with an i32 operand is a type error */
    f.body = TB(0x00, 0x20, 0x00, 0x41, 0x00, 0xFD, 0xAE, 0x01, 0x0B);
    CHECK_EQ(tvalidate(&s), WASMVM_ERR_TYPE);
    /* untyped select and drop take v128 */
    f.body = TB(0x00, 0x20, 0x00, 0x20, 0x00, 0x41, 0x01, 0x1B, 0x0B);
    CHECK_EQ(tvalidate(&s), WASMVM_OK);
    /* typed select v128 */
    f.body = TB(0x00, 0x20, 0x00, 0x20, 0x00, 0x41, 0x01, 0x1C, 0x01, V128, 0x0B);
    CHECK_EQ(tvalidate(&s), WASMVM_OK);
}

static void simd_const_lanes(void)
{
    static const uint8_t pt_v[1] = {V128};
    static const uint8_t pt_vi[2] = {V128, I32};
    uint64_t a[3] = {0x8070605040302010ull, 0xFFEEDDCCBBAA9988ull, 0};
    /* v128.const bytes 0..15 */
    static const uint8_t c[] = {0xFD, 0x0C, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    uint8_t op[4];

    CHECK_EQ(sop(NULL, 0, V128, c, sizeof c, NULL), DONE);
    EXPECT_V(0x0706050403020100ull, 0x0F0E0D0C0B0A0908ull);
    /* i8x16.extract_lane_s 15 = 0xFF -> -1; _u 15 -> 255 */
    op[0] = 0xFD; op[1] = 0x15; op[2] = 15;
    CHECK_EQ(sop(pt_v, 1, I32, op, 3, a), DONE);
    CHECK_EQ(g_res[0], 0xFFFFFFFFull);
    op[1] = 0x16;
    CHECK_EQ(sop(pt_v, 1, I32, op, 3, a), DONE);
    CHECK_EQ(g_res[0], 0xFFull);
    /* i16x8.extract_lane_s 7 = 0xFFEE -> sign extended */
    op[1] = 0x18; op[2] = 7;
    CHECK_EQ(sop(pt_v, 1, I32, op, 3, a), DONE);
    CHECK_EQ(g_res[0], 0xFFFFFFEEull);
    /* i64x2.extract_lane 1 */
    op[1] = 0x1D; op[2] = 1;
    CHECK_EQ(sop(pt_v, 1, I64, op, 3, a), DONE);
    CHECK_EQ(g_res[0], 0xFFEEDDCCBBAA9988ull);
    /* i32x4.replace_lane 2 with 0x11223344 */
    a[2] = 0x11223344u;
    op[1] = 0x1C; op[2] = 2;
    CHECK_EQ(sop(pt_vi, 2, V128, op, 3, a), DONE);
    EXPECT_V(0x8070605040302010ull, 0xFFEEDDCC11223344ull);
    /* i8x16.splat of 0x1AB keeps the low byte */
    {
        static const uint8_t pt_i[1] = {I32};
        uint64_t x = 0x1ABu;

        op[1] = 0x0F;
        CHECK_EQ(sop(pt_i, 1, V128, op, 2, &x), DONE);
        EXPECT_V(0xABABABABABABABABull, 0xABABABABABABABABull);
    }
}

static void simd_int_arith(void)
{
    /* i8x16.add_sat_s: 0x7F + 1 = 0x7F, 0x80 + 0xFF (-128 + -1) = 0x80 */
    CHECK_EQ(vbin(111, 0x807F, 0, 0xFF01, 0), DONE);
    EXPECT_V(0x807F, 0);
    /* i8x16.add_sat_u: 0xFF + 1 = 0xFF; sub_sat_u 0 - 1 = 0 */
    CHECK_EQ(vbin(112, 0xFF, 0, 0x01, 0), DONE);
    EXPECT_V(0xFF, 0);
    CHECK_EQ(vbin(115, 0x00, 0, 0x01, 0), DONE);
    EXPECT_V(0, 0);
    /* i8x16.add wraps */
    CHECK_EQ(vbin(110, 0xFF, 0, 0x01, 0), DONE);
    EXPECT_V(0, 0);
    /* i8x16.avgr_u (255 + 0 + 1) / 2 = 128 */
    CHECK_EQ(vbin(123, 0xFF, 0, 0x00, 0), DONE);
    EXPECT_V(0x80, 0);
    /* i8x16.narrow_i16x8_s: 300 -> 127, -300 -> -128; _u: -1 -> 0, 300 -> 255 */
    CHECK_EQ(vbin(101, 0xFED4012Cull, 0, 0, 0), DONE);
    EXPECT_V(0x807F, 0);
    CHECK_EQ(vbin(102, 0xFFFF012Cull, 0, 0, 0), DONE);
    EXPECT_V(0x00FF, 0);
    /* i16x8.q15mulr_sat_s: 0x8000 * 0x8000 -> 0x7FFF (saturates) */
    CHECK_EQ(vbin(130, 0x8000, 0, 0x8000, 0), DONE);
    EXPECT_V(0x7FFF, 0);
    /* i32x4.dot_i16x8_s: (-32768 * -32768) * 2 = 2^31 wraps to 0x80000000 */
    CHECK_EQ(vbin(186, 0x80008000ull, 0, 0x80008000ull, 0), DONE);
    EXPECT_V(0x80000000ull, 0);
    /* i64x2.extmul_low_i32x4_u: 0xFFFFFFFF^2 */
    CHECK_EQ(vbin(222, 0xFFFFFFFFull, 0, 0xFFFFFFFFull, 0), DONE);
    EXPECT_V(0xFFFFFFFE00000001ull, 0);
    /* i32x4.abs of INT_MIN stays INT_MIN; i8x16.popcnt */
    CHECK_EQ(vun(160, V128, 0x80000000ull, 0), DONE);
    EXPECT_V(0x80000000ull, 0);
    CHECK_EQ(vun(98, V128, 0xFF0F0301ull, 0), DONE);
    EXPECT_V(0x08040201ull, 0);
    /* i16x8.extend_high_i8x16_s, i32x4.extadd_pairwise_i16x8_u */
    CHECK_EQ(vun(136, V128, 0, 0x80ull), DONE);
    EXPECT_V(0xFF80ull, 0);
    CHECK_EQ(vun(127, V128, 0xFFFFFFFFull, 0), DONE);
    EXPECT_V(0x1FFFEull, 0);
    /* i64x2.mul */
    CHECK_EQ(vbin(213, 3, 5, 7, 11), DONE);
    EXPECT_V(21, 55);
}

static void simd_shifts_tests(void)
{
    static const uint8_t pt[2] = {V128, I32};
    uint64_t args[3] = {0x8001ull, 0, 9}; /* shift 9 on i8 lanes is 9 mod 8 = 1 */
    uint8_t op[3] = {0xFD, 0x6B, 0};

    CHECK_EQ(sop(pt, 2, V128, op, 2, args), DONE); /* i8x16.shl */
    EXPECT_V(0x0002ull, 0);
    op[1] = 0x6C; /* i8x16.shr_s: 0x80 >> 1 = 0xC0 */
    CHECK_EQ(sop(pt, 2, V128, op, 2, args), DONE);
    EXPECT_V(0xC000ull, 0);
    op[1] = 0x6D; /* shr_u */
    CHECK_EQ(sop(pt, 2, V128, op, 2, args), DONE);
    EXPECT_V(0x4000ull, 0);
    /* i64x2.shr_s by 65 = by 1 */
    args[0] = 0x8000000000000000ull;
    args[2] = 65;
    op[1] = 0xCC;
    op[2] = 0x01;
    CHECK_EQ(sop(pt, 2, V128, op, 3, args), DONE);
    EXPECT_V(0xC000000000000000ull, 0);
}

static void simd_compare_tests(void)
{
    /* i8x16.lt_s: 0x80 < 0x01 true; i8x16.lt_u false */
    CHECK_EQ(vbin(37, 0x80, 0, 0x01, 0), DONE);
    EXPECT_V(0xFFull, 0);
    CHECK_EQ(vbin(38, 0x80, 0, 0x01, 0), DONE);
    EXPECT_V(0, 0); /* 0x80 < 0x01 is false unsigned, and 0 < 0 is false */
    /* i64x2.gt_s */
    CHECK_EQ(vbin(217, 1, (uint64_t)-1, 0, 0), DONE);
    EXPECT_V(~0ull, 0);
    /* bitmask and all_true / any_true */
    CHECK_EQ(vun(100, I32, 0x80ull, 0x8000000000000000ull), DONE);
    CHECK_EQ(g_res[0], 0x8001ull);
    CHECK_EQ(vun(163, I32, 0x0000000100000001ull, 0x0000000100000000ull), DONE);
    CHECK_EQ(g_res[0], 0u);
    CHECK_EQ(vun(83, I32, 0, 0x10), DONE);
    CHECK_EQ(g_res[0], 1u);
    /* f32x4.eq: NaN is not equal to itself */
    {
        uint64_t lo;
        uint64_t hi;

        f4(NAN, 1.0f, 2.0f, 3.0f, &lo, &hi);
        CHECK_EQ(vbin(65, lo, hi, lo, hi), DONE);
        EXPECT_V(0xFFFFFFFF00000000ull, ~0ull);
    }
}

static void simd_float_tests(void)
{
    uint64_t alo;
    uint64_t ahi;
    uint64_t blo;
    uint64_t bhi;

    /* f32x4.min: -0 vs +0 gives -0; NaN gives a NaN */
    f4(-0.0f, NAN, 1.0f, 5.0f, &alo, &ahi);
    f4(0.0f, 1.0f, 2.0f, 4.0f, &blo, &bhi);
    CHECK_EQ(vbin(232, alo, ahi, blo, bhi), DONE);
    CHECK_EQ((uint32_t)g_res[0], 0x80000000u);
    CHECK(isnan(tasf32(g_res[0] >> 32)));
    CHECK_EQ(g_res[1], tf32(1.0f) | (tf32(4.0f) << 32));
    /* f32x4.pmin: b < a ? b : a, so a NaN in a is kept only when b is not less */
    CHECK_EQ(vbin(234, alo, ahi, blo, bhi), DONE);
    CHECK_EQ((uint32_t)g_res[0], 0x80000000u); /* +0 < -0 is false: a */
    CHECK(isnan(tasf32(g_res[0] >> 32)));      /* 1 < NaN is false: a */
    /* f32x4.nearest: 2.5 -> 2, -1.5 -> -2 (ties to even) */
    f4(2.5f, -1.5f, 0.5f, 3.5f, &alo, &ahi);
    CHECK_EQ(vun(106, V128, alo, ahi), DONE);
    f4(2.0f, -2.0f, 0.0f, 4.0f, &blo, &bhi);
    EXPECT_V(blo, bhi);
    /* f64x2.add */
    CHECK_EQ(vbin(240, tf64(1.5), tf64(-2.0), tf64(0.25), tf64(2.0)), DONE);
    EXPECT_V(tf64(1.75), tf64(0.0));
    /* i32x4.trunc_sat_f32x4_s: NaN -> 0, 3e9 -> INT_MAX, -3e9 -> INT_MIN */
    f4(NAN, 3e9f, -3e9f, -1.9f, &alo, &ahi);
    CHECK_EQ(vun(248, V128, alo, ahi), DONE);
    EXPECT_V(0x7FFFFFFF00000000ull, 0xFFFFFFFF80000000ull);
    /* i32x4.trunc_sat_f64x2_u_zero: upper lanes 0 */
    CHECK_EQ(vun(253, V128, tf64(-1.0), tf64(4294967296.0)), DONE);
    EXPECT_V(0xFFFFFFFF00000000ull, 0);
    /* f32x4.convert_i32x4_u of 0xFFFFFFFF rounds to 2^32 */
    CHECK_EQ(vun(251, V128, 0xFFFFFFFFull, 0), DONE);
    CHECK_EQ(g_res[0], tf32(4294967296.0f));
    /* f64x2.promote_low_f32x4 and f32x4.demote_f64x2_zero */
    f4(1.5f, -2.0f, 7.0f, 8.0f, &alo, &ahi);
    CHECK_EQ(vun(95, V128, alo, ahi), DONE);
    EXPECT_V(tf64(1.5), tf64(-2.0));
    CHECK_EQ(vun(94, V128, tf64(1.5), tf64(-2.0)), DONE);
    EXPECT_V(tf32(1.5f) | (tf32(-2.0f) << 32), 0);
}

static void simd_memory_tests(void)
{
    static const uint8_t pt_i[1] = {I32};
    static const uint8_t pt_iv[2] = {I32, V128};
    uint64_t addr[3] = {1, 0, 0};
    uint8_t op[8] = {0xFD, 0x00, 0x00, 0x00};

    /* v128.load at 1: bytes 1..16 */
    CHECK_EQ(sop(pt_i, 1, V128, op, 4, addr), DONE);
    EXPECT_V(0x0807060504030201ull, 0x100F0E0D0C0B0A09ull);
    /* v128.load at 241 reads 241..256: out of bounds */
    addr[0] = 241;
    CHECK_EQ(sop(pt_i, 1, V128, op, 4, addr), DONE); /* memory is one page; still inside */
    addr[0] = 65521;
    CHECK_EQ(sop(pt_i, 1, V128, op, 4, addr), TRAP);
    CHECK_EQ(g_trap, WASMVM_TRAP_MEMORY_OOB);
    /* load8x8_s at 0x80: bytes 0x80.. sign extended */
    addr[0] = 0x80;
    op[1] = 0x01;
    CHECK_EQ(sop(pt_i, 1, V128, op, 4, addr), DONE);
    EXPECT_V(0xFF83FF82FF81FF80ull, 0xFF87FF86FF85FF84ull);
    /* load16_splat at 2 */
    addr[0] = 2;
    op[1] = 0x08;
    CHECK_EQ(sop(pt_i, 1, V128, op, 4, addr), DONE);
    EXPECT_V(0x0302030203020302ull, 0x0302030203020302ull);
    /* load32_zero at 4 */
    addr[0] = 4;
    op[1] = 0x5C;
    CHECK_EQ(sop(pt_i, 1, V128, op, 4, addr), DONE);
    EXPECT_V(0x07060504ull, 0);
    /* load16_lane 3 at 10 into zero vector: memarg then lane byte */
    addr[0] = 10;
    op[1] = 0x55;
    op[2] = 0x00;
    op[3] = 0x00;
    op[4] = 3;
    CHECK_EQ(sop(pt_iv, 2, V128, op, 5, addr), DONE);
    EXPECT_V(0x0B0A000000000000ull, 0);
    /* store32_lane 1 (bytes 4-7 of lo) at 0, then i32.load 0 */
    {
        uint64_t a2[3] = {0, 0x11223344AABBCCDDull, 0};
        uint8_t ops[] = {0xFD, 0x5A, 0x00, 0x00, 1, 0x41, 0x00, 0x28, 0x02, 0x00};

        CHECK_EQ(sop(pt_iv, 2, I32, ops, sizeof ops, a2), DONE);
        CHECK_EQ(g_res[0], 0x11223344ull);
    }
}

static void simd_shuffle_tests(void)
{
    static const uint8_t pt[2] = {V128, V128};
    uint64_t args[4] = {0x0706050403020100ull, 0x0F0E0D0C0B0A0908ull, 0x1716151413121110ull,
                        0x1F1E1D1C1B1A1918ull};
    static const uint8_t ops[18] = {0xFD, 0x0D, 31, 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6,
                                    22, 15};

    CHECK_EQ(sop(pt, 2, V128, ops, sizeof ops, args), DONE);
    CHECK_EQ((uint8_t)g_res[0], 0x1F);
    CHECK_EQ((uint8_t)(g_res[0] >> 8), 0x00);
    CHECK_EQ((uint8_t)(g_res[0] >> 16), 0x10);
    CHECK_EQ((uint8_t)(g_res[1] >> 56), 0x0F);
    /* swizzle: index 0x10 and 0xFF give 0, index 2 gives byte 2 */
    CHECK_EQ(vbin(14, 0x0706050403020100ull, 0x0F0E0D0C0B0A0908ull, 0xFF1002ull, 0), DONE);
    EXPECT_V(0x02ull, 0);
    /* bitselect (ternary) */
    {
        static const uint8_t pt3[3] = {V128, V128, V128};
        uint64_t a3[6] = {0xFFFF, 0, 0x0000, ~0ull, 0x00FF, 0xF0F0};
        uint8_t op3[2] = {0xFD, 0x52};

        CHECK_EQ(sop(pt3, 3, V128, op3, 2, a3), DONE);
        EXPECT_V(0x00FFull, 0xFFFFFFFFFFFF0F0Full);
    }
}

/* A host function taking and giving a v128: two public slots each way. */
static int host_swap(void *user, WasmvmInstance *inst, const uint64_t *args, uint64_t *results)
{
    (void)user;
    (void)inst;
    results[0] = args[1];
    results[1] = args[0];
    return WASMVM_HOST_DONE;
}

static void simd_host_and_globals(void)
{
    static const uint8_t vt[1] = {V128};
    WasmvmHostFunc hf[1] = {{"env", "swap", vt, 1, vt, 1, host_swap, NULL}};
    WasmvmHostGlobal hg[1] = {{"env", "g", V128, false, 0x1111, 0x2222}};
    WasmvmHostTable host = {hf, 1, hg, 1, NULL, 0};
    TFunc f = {1, TB(0x00, 0x23, 0x00, 0x10, 0x00, 0x0B)}; /* global.get 0; call 0 */
    TModSpec s = {0};
    TInst t;
    uint64_t res[8] = {0};
    uint32_t nres = 0;
    uint64_t g[2] = {0, 0};

    /* types: 0 = [v128]->[v128], 1 = []->[v128] */
    s.types = TB(0x02, 0x60, 0x01, V128, 0x01, V128, 0x60, 0x00, 0x01, V128);
    /* imports: env.swap func type 0, env.g global v128 const */
    s.imports = TB(0x02, 0x03, 'e', 'n', 'v', 0x04, 's', 'w', 'a', 'p', 0x00, 0x00, 0x03, 'e', 'n',
                   'v', 0x01, 'g', 0x03, V128, 0x00);
    s.funcs = &f;
    s.func_count = 1;
    /* a defined v128 global, initialised by v128.const */
    s.globals = TB(0x01, V128, 0x00, 0xFD, 0x0C, 1, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0,
                   0x0B);
    CHECK_EQ(topen(&t, &s, &host, NULL), WASMVM_OK);
    CHECK_EQ(tcall(t.inst, 1, NULL, 0, 1, res, &nres, NULL), DONE);
    CHECK_EQ(nres, 2u);
    CHECK_EQ(res[0], 0x2222u);
    CHECK_EQ(res[1], 0x1111u);
    CHECK_EQ(wasmvm_global_get(t.inst, 1, g), WASMVM_OK);
    CHECK_EQ(g[0], 1u);
    CHECK_EQ(g[1], 2u);
    /* the v128 argument count is two slots: one slot is refused */
    CHECK_EQ(wasmvm_call(t.inst, 0, res, 1), WASMVM_ERR_TYPE);
    tclose(&t);
}

const TestCase g_simd_tests[] = {
    {"simd_validate", simd_validate},
    {"simd_const_lanes", simd_const_lanes},
    {"simd_int_arith", simd_int_arith},
    {"simd_shifts", simd_shifts_tests},
    {"simd_compare", simd_compare_tests},
    {"simd_float", simd_float_tests},
    {"simd_memory", simd_memory_tests},
    {"simd_shuffle", simd_shuffle_tests},
    {"simd_host_and_globals", simd_host_and_globals},
};
const size_t g_simd_test_count = sizeof g_simd_tests / sizeof g_simd_tests[0];
