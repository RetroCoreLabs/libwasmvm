/*
 * test_exec.c - unit tests for instantiation and the interpreter
 * (spec 2.0 sections 4.3, 4.4 and 4.5).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * Almost every run goes through tsame(): the call is made once with an
 * unlimited budget and once with a budget of 1 instruction per wasmvm_run,
 * and both must give the same status, trap code and results. So every test
 * here is also a pause/resume test at every instruction boundary.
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
#define DONE WASMVM_RUN_DONE
#define TRAP WASMVM_RUN_TRAP

static uint64_t g_res[8];
static int g_trap;

/* Run one operation: params `pt` (np of them) passed as locals, the
 * instruction bytes `ops`, result type rt (0 = none). */
static int xop(const uint8_t *pt, uint32_t np, uint8_t rt, const uint8_t *ops, size_t nops,
               const uint64_t *args)
{
    uint8_t types[16];
    uint8_t body[64];
    size_t nt = 0;
    size_t nb = 0;
    uint32_t i;
    TFunc f;
    TModSpec s = {0};

    types[nt++] = 0x01;
    types[nt++] = 0x60;
    types[nt++] = (uint8_t)np;
    for (i = 0; i < np; i++)
    {
        types[nt++] = pt[i];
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
    f.type = 0;
    f.body = (TBytes){body, nb};
    s.types = (TBytes){types, nt};
    s.funcs = &f;
    s.func_count = 1;
    memset(g_res, 0, sizeof g_res);
    g_trap = -1;
    return tsame(&s, 0, args, np, g_res, &g_trap);
}

static int un(uint8_t pt, uint8_t rt, uint8_t op, uint64_t a)
{
    uint8_t ops[1] = {op};

    return xop(&pt, 1, rt, ops, 1, &a);
}

static int bin(uint8_t pt, uint8_t rt, uint8_t op, uint64_t a, uint64_t b)
{
    uint8_t p2[2] = {pt, pt};
    uint8_t ops[1] = {op};
    uint64_t args[2] = {a, b};

    return xop(p2, 2, rt, ops, 1, args);
}

static int fc(uint8_t pt, uint8_t rt, uint8_t sub, uint64_t a)
{
    uint8_t ops[2] = {0xFC, sub};

    return xop(&pt, 1, rt, ops, 2, &a);
}

#define OK_EQ(call, want)                                                              \
    do                                                                                 \
    {                                                                                  \
        CHECK_EQ((call), DONE);                                                        \
        CHECK_EQ(g_res[0], (uint64_t)(want));                                          \
    } while (0)

#define TRAPS(call, code)                                                              \
    do                                                                                 \
    {                                                                                  \
        CHECK_EQ((call), TRAP);                                                        \
        CHECK_EQ(g_trap, (code));                                                      \
    } while (0)

static void exec_i32_numeric(void)
{
    OK_EQ(bin(I32, I32, 0x6A, 0xFFFFFFFFu, 2), 1);           /* add wraps */
    OK_EQ(bin(I32, I32, 0x6B, 1, 2), 0xFFFFFFFFu);           /* sub */
    OK_EQ(bin(I32, I32, 0x6C, 0x10000, 0x10000), 0);         /* mul wraps */
    OK_EQ(bin(I32, I32, 0x6D, (uint32_t)-7, 2), (uint32_t)-3); /* div_s rounds to zero */
    OK_EQ(bin(I32, I32, 0x6E, (uint32_t)-7, 2), 0x7FFFFFFCu); /* div_u */
    OK_EQ(bin(I32, I32, 0x6F, (uint32_t)-7, 2), (uint32_t)-1); /* rem_s sign of dividend */
    OK_EQ(bin(I32, I32, 0x6F, 0x80000000u, (uint32_t)-1), 0); /* rem_s min % -1 = 0 */
    OK_EQ(bin(I32, I32, 0x70, (uint32_t)-7, 2), 1);           /* rem_u */
    OK_EQ(bin(I32, I32, 0x71, 0xF0F0, 0xFF00), 0xF000);
    OK_EQ(bin(I32, I32, 0x72, 0xF0F0, 0x0F00), 0xFFF0);
    OK_EQ(bin(I32, I32, 0x73, 0xFF, 0x0F), 0xF0);
    OK_EQ(bin(I32, I32, 0x74, 1, 33), 2);                     /* shl count mod 32 */
    OK_EQ(bin(I32, I32, 0x75, 0x80000000u, 31), 0xFFFFFFFFu); /* shr_s */
    OK_EQ(bin(I32, I32, 0x76, 0x80000000u, 31), 1);           /* shr_u */
    OK_EQ(bin(I32, I32, 0x77, 0x80000001u, 1), 3);            /* rotl */
    OK_EQ(bin(I32, I32, 0x78, 3, 1), 0x80000001u);            /* rotr */
    OK_EQ(bin(I32, I32, 0x78, 3, 32), 3);
    OK_EQ(un(I32, I32, 0x45, 0), 1);                          /* eqz */
    OK_EQ(un(I32, I32, 0x67, 0), 32);                         /* clz of 0 */
    OK_EQ(un(I32, I32, 0x67, 1), 31);
    OK_EQ(un(I32, I32, 0x68, 0), 32);                         /* ctz of 0 */
    OK_EQ(un(I32, I32, 0x68, 0x100), 8);
    OK_EQ(un(I32, I32, 0x69, 0xF0F0F0F0u), 16);               /* popcnt */
    OK_EQ(bin(I32, I32, 0x48, (uint32_t)-1, 0), 1);           /* lt_s */
    OK_EQ(bin(I32, I32, 0x49, (uint32_t)-1, 0), 0);           /* lt_u */
    OK_EQ(bin(I32, I32, 0x4E, 5, 5), 1);                      /* ge_s */
    OK_EQ(un(I32, I32, 0xC0, 0x80), 0xFFFFFF80u);             /* extend8_s */
    OK_EQ(un(I32, I32, 0xC1, 0x7FFF), 0x7FFF);                /* extend16_s */
}

static void exec_i64_numeric(void)
{
    OK_EQ(bin(I64, I64, 0x7C, UINT64_MAX, 2), 1);
    OK_EQ(bin(I64, I64, 0x7F, (uint64_t)-7, 2), (uint64_t)-3);
    OK_EQ(bin(I64, I64, 0x81, 0x8000000000000000u, UINT64_MAX), 0); /* rem_s */
    OK_EQ(bin(I64, I64, 0x86, 1, 65), 2);                             /* shl mod 64 */
    OK_EQ(bin(I64, I64, 0x87, 0x8000000000000000u, 63), UINT64_MAX);  /* shr_s */
    OK_EQ(bin(I64, I64, 0x89, 0x8000000000000001u, 1), 3);           /* rotl */
    OK_EQ(un(I64, I64, 0x79, 0), 64);                                /* clz */
    OK_EQ(un(I64, I64, 0x7A, 0), 64);                                /* ctz */
    OK_EQ(un(I64, I64, 0x7B, UINT64_MAX), 64);                       /* popcnt */
    OK_EQ(un(I64, I32, 0x50, 0), 1);                                 /* eqz */
    OK_EQ(bin(I64, I32, 0x53, UINT64_MAX, 0), 1);                    /* lt_s */
    OK_EQ(un(I64, I64, 0xC4, 0x80000000u), 0xFFFFFFFF80000000u);     /* extend32_s */
    OK_EQ(un(I64, I64, 0xC2, 0x7F), 0x7F);                           /* extend8_s */
    OK_EQ(un(I64, I32, 0xA7, 0x123456789u), 0x23456789u);            /* wrap */
    OK_EQ(un(I32, I64, 0xAC, 0x80000000u), 0xFFFFFFFF80000000u);     /* extend_i32_s */
    OK_EQ(un(I32, I64, 0xAD, 0x80000000u), 0x80000000u);             /* extend_i32_u */
}

static void exec_int_traps(void)
{
    TRAPS(bin(I32, I32, 0x6D, 1, 0), WASMVM_TRAP_DIV_ZERO);
    TRAPS(bin(I32, I32, 0x6E, 1, 0), WASMVM_TRAP_DIV_ZERO);
    TRAPS(bin(I32, I32, 0x6F, 1, 0), WASMVM_TRAP_DIV_ZERO);
    TRAPS(bin(I32, I32, 0x70, 1, 0), WASMVM_TRAP_DIV_ZERO);
    TRAPS(bin(I32, I32, 0x6D, 0x80000000u, 0xFFFFFFFFu), WASMVM_TRAP_INT_OVERFLOW);
    TRAPS(bin(I64, I64, 0x7F, 0x8000000000000000u, UINT64_MAX), WASMVM_TRAP_INT_OVERFLOW);
    TRAPS(bin(I64, I64, 0x82, 1, 0), WASMVM_TRAP_DIV_ZERO);
}

static void exec_float_numeric(void)
{
    uint64_t nan32 = 0x7FC00000u;

    OK_EQ(bin(F32, F32, 0x92, tf32(1.5f), tf32(2.25f)), tf32(3.75f));
    OK_EQ(bin(F32, F32, 0x96, tf32(-0.0f), tf32(0.0f)), tf32(-0.0f)); /* min of zeros */
    OK_EQ(bin(F32, F32, 0x96, tf32(0.0f), tf32(-0.0f)), tf32(-0.0f));
    OK_EQ(bin(F32, F32, 0x97, tf32(-0.0f), tf32(0.0f)), tf32(0.0f));  /* max of zeros */
    CHECK_EQ(bin(F32, F32, 0x96, nan32, tf32(1.0f)), DONE);           /* min with NaN */
    CHECK(isnan(tasf32(g_res[0])));
    CHECK_EQ(bin(F64, F64, 0xA5, tf64(1.0), tf64(NAN)), DONE);        /* max with NaN */
    CHECK(isnan(tasf64(g_res[0])));
    OK_EQ(un(F32, F32, 0x90, tf32(2.5f)), tf32(2.0f));    /* nearest: ties to even */
    OK_EQ(un(F32, F32, 0x90, tf32(3.5f)), tf32(4.0f));
    OK_EQ(un(F32, F32, 0x90, tf32(-0.5f)), tf32(-0.0f));
    OK_EQ(un(F64, F64, 0x9E, tf64(-2.5)), tf64(-2.0));
    OK_EQ(un(F32, F32, 0x8D, tf32(-1.5f)), tf32(-1.0f));  /* ceil */
    OK_EQ(un(F32, F32, 0x8E, tf32(-1.5f)), tf32(-2.0f));  /* floor */
    OK_EQ(un(F32, F32, 0x8F, tf32(-1.5f)), tf32(-1.0f));  /* trunc */
    OK_EQ(un(F64, F64, 0x9F, tf64(2.0)), tf64(sqrt(2.0))); /* sqrt */
    OK_EQ(un(F32, F32, 0x8B, 0xFFC00001u), 0x7FC00001u);  /* abs keeps the NaN payload */
    OK_EQ(un(F32, F32, 0x8C, 0x7FC00001u), 0xFFC00001u);  /* neg flips only the sign */
    OK_EQ(bin(F32, F32, 0x98, tf32(1.0f), tf32(-0.0f)), tf32(-1.0f)); /* copysign */
    OK_EQ(bin(F64, F64, 0xA3, tf64(1.0), tf64(0.0)), tf64(INFINITY));  /* div by zero */
    OK_EQ(bin(F64, I32, 0x61, tf64(NAN), tf64(NAN)), 0);  /* NaN == NaN is false */
    OK_EQ(bin(F64, I32, 0x62, tf64(NAN), tf64(NAN)), 1);  /* NaN != NaN */
    OK_EQ(bin(F32, I32, 0x5B, tf32(0.0f), tf32(-0.0f)), 1); /* +0 == -0 */
}

static void exec_conversions(void)
{
    TRAPS(un(F32, I32, 0xA8, 0x7FC00000u), WASMVM_TRAP_BAD_CONVERSION);    /* NaN */
    TRAPS(un(F64, I32, 0xAA, tf64(2147483648.0)), WASMVM_TRAP_INT_OVERFLOW);
    OK_EQ(un(F64, I32, 0xAA, tf64(-2147483648.9)), 0x80000000u);
    TRAPS(un(F64, I32, 0xAA, tf64(-2147483649.0)), WASMVM_TRAP_INT_OVERFLOW);
    OK_EQ(un(F64, I32, 0xAB, tf64(-0.9)), 0);                           /* u: -0.9 -> 0 */
    TRAPS(un(F64, I32, 0xAB, tf64(-1.0)), WASMVM_TRAP_INT_OVERFLOW);
    OK_EQ(un(F64, I32, 0xAB, tf64(4294967295.9)), 0xFFFFFFFFu);
    TRAPS(un(F64, I64, 0xB1, tf64(18446744073709551616.0)), WASMVM_TRAP_INT_OVERFLOW);
    OK_EQ(un(F64, I64, 0xB0, tf64(-9223372036854775808.0)), 0x8000000000000000u);
    TRAPS(un(F32, I64, 0xAE, tf32(9223372036854775808.0f)), WASMVM_TRAP_INT_OVERFLOW);
    OK_EQ(fc(F32, I32, 0x00, 0x7FC00000u), 0);                         /* sat NaN -> 0 */
    OK_EQ(fc(F64, I32, 0x02, tf64(1e10)), 0x7FFFFFFFu);
    OK_EQ(fc(F64, I32, 0x02, tf64(-1e10)), 0x80000000u);
    OK_EQ(fc(F64, I32, 0x03, tf64(-5.0)), 0);
    OK_EQ(fc(F64, I64, 0x07, tf64(1e30)), UINT64_MAX);
    OK_EQ(fc(F32, I64, 0x04, tf32(-1e30f)), 0x8000000000000000u);
    OK_EQ(un(I64, F32, 0xB5, UINT64_MAX), tf32(18446744073709551616.0f)); /* u64 -> f32 */
    OK_EQ(un(I32, F64, 0xB8, 0xFFFFFFFFu), tf64(4294967295.0));
    OK_EQ(un(I32, F32, 0xB2, 0x80000000u), tf32(-2147483648.0f));
    OK_EQ(un(F64, F32, 0xB6, tf64(1.5)), tf32(1.5f));                   /* demote */
    OK_EQ(un(F32, F64, 0xBB, tf32(1.5f)), tf64(1.5));                   /* promote */
    OK_EQ(un(F32, I32, 0xBC, tf32(1.0f)), 0x3F800000u);                 /* reinterpret */
    OK_EQ(un(I64, F64, 0xBF, 0x3FF0000000000000u), tf64(1.0));
}

/* One-function module with a memory of 1 page (max 2) and optional data.
 * `body` has no final 0x0B; it is added here. */
static int xmem(TBytes types, TBytes body, TBytes datas, TBytes datacount, const uint64_t *args,
                uint32_t argc)
{
    uint8_t code[128];
    TFunc f;
    TModSpec s = {0};

    /* the bodies below leave out the final end; add it */
    memcpy(code, body.b, body.n);
    code[body.n] = 0x0B;
    f.type = 0;
    f.body = (TBytes){code, body.n + 1};
    s.types = types;
    s.funcs = &f;
    s.func_count = 1;
    s.memories = TB(0x01, 0x01, 0x01, 0x02);
    s.datas = datas;
    s.datacount = datacount;
    memset(g_res, 0, sizeof g_res);
    g_trap = -1;
    return tsame(&s, 0, args, argc, g_res, &g_trap);
}

#define TY_I_I TB(0x01, 0x60, 0x01, 0x7F, 0x01, 0x7F)
#define TY_V_I TB(0x01, 0x60, 0x00, 0x01, 0x7F)
#define NONE ((TBytes){0})

static void exec_memory(void)
{
    uint64_t a;

    /* store 0x11223344 at arg, then load8_s at arg+3, load16_u at arg */
    a = 100;
    OK_EQ(xmem(TY_I_I,
               TB(0x00, 0x20, 0x00, 0x41, 0xC4, 0xE6, 0x88, 0x89, 0x01, 0x36, 0x02, 0x00, 0x20,
                  0x00, 0x2C, 0x00, 0x03),
               NONE, NONE, &a, 1),
          0x11);
    OK_EQ(xmem(TY_I_I,
               TB(0x00, 0x20, 0x00, 0x41, 0xFF, 0x01, 0x3A, 0x00, 0x00, 0x20, 0x00, 0x2C, 0x00,
                  0x00),
               NONE, NONE, &a, 1),
          0xFFFFFFFFu); /* store8 255, load8_s gives -1 */
    /* i32.load at 65533 reads past the end of the page */
    a = 65533;
    TRAPS(xmem(TY_I_I, TB(0x00, 0x20, 0x00, 0x28, 0x02, 0x00), NONE, NONE, &a, 1),
          WASMVM_TRAP_MEMORY_OOB);
    a = 65532;
    OK_EQ(xmem(TY_I_I, TB(0x00, 0x20, 0x00, 0x28, 0x02, 0x00), NONE, NONE, &a, 1), 0);
    /* offset 0xFFFFFFFF plus address 1 must not wrap around */
    a = 1;
    TRAPS(xmem(TY_I_I, TB(0x00, 0x20, 0x00, 0x2D, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F), NONE,
               NONE, &a, 1),
          WASMVM_TRAP_MEMORY_OOB);
    /* memory.grow 1 returns 1 (old size), grow 1 more is past max 2 -> -1 */
    a = 1;
    OK_EQ(xmem(TY_I_I, TB(0x00, 0x20, 0x00, 0x40, 0x00), NONE, NONE, &a, 1), 1);
    a = 2;
    OK_EQ(xmem(TY_I_I, TB(0x00, 0x20, 0x00, 0x40, 0x00), NONE, NONE, &a, 1), 0xFFFFFFFFu);
    /* grow then memory.size, and the new page is readable */
    OK_EQ(xmem(TY_V_I,
               TB(0x00, 0x41, 0x01, 0x40, 0x00, 0x1A, 0x41, 0x80, 0x80, 0x04, 0x28, 0x02, 0x00,
                  0x3F, 0x00, 0x6A),
               NONE, NONE, NULL, 0),
          2);
}

static void exec_bulk_memory(void)
{
    /* active data "Hi" at 16: load16_u 16 */
    OK_EQ(xmem(TY_V_I, TB(0x00, 0x41, 0x10, 0x2F, 0x01, 0x00),
               TB(0x01, 0x00, 0x41, 0x10, 0x0B, 0x02, 'H', 'i'), NONE, NULL, 0),
          0x6948);
    /* memory.fill 10..13 with 7, memory.copy 10 -> 11 (overlap), load 12 */
    OK_EQ(xmem(TY_V_I,
               TB(0x00, 0x41, 0x0A, 0x41, 0x07, 0x41, 0x03, 0xFC, 0x0B, 0x00, 0x41, 0x0B, 0x41,
                  0x0A, 0x41, 0x03, 0xFC, 0x0A, 0x00, 0x00, 0x41, 0x0A, 0x28, 0x02, 0x00),
               NONE, NONE, NULL, 0),
          0x07070707u);
    /* passive segment "AB": memory.init 0 to address 4, offset 1, length 1 */
    OK_EQ(xmem(TY_V_I,
               TB(0x00, 0x41, 0x04, 0x41, 0x01, 0x41, 0x01, 0xFC, 0x08, 0x00, 0x00, 0x41, 0x04,
                  0x2D, 0x00, 0x00),
               TB(0x01, 0x01, 0x02, 'A', 'B'), TB(0x01), NULL, 0),
          'B');
    /* data.drop then memory.init of 1 byte traps; of 0 bytes does not */
    TRAPS(xmem(TY_V_I,
               TB(0x00, 0xFC, 0x09, 0x00, 0x41, 0x04, 0x41, 0x00, 0x41, 0x01, 0xFC, 0x08, 0x00,
                  0x00, 0x41, 0x00),
               TB(0x01, 0x01, 0x02, 'A', 'B'), TB(0x01), NULL, 0),
          WASMVM_TRAP_MEMORY_OOB);
    OK_EQ(xmem(TY_V_I,
               TB(0x00, 0xFC, 0x09, 0x00, 0x41, 0x04, 0x41, 0x00, 0x41, 0x00, 0xFC, 0x08, 0x00,
                  0x00, 0x41, 0x05),
               TB(0x01, 0x01, 0x02, 'A', 'B'), TB(0x01), NULL, 0),
          5);
    /* memory.fill past the end traps */
    TRAPS(xmem(TY_V_I,
               TB(0x00, 0x41, 0x80, 0x80, 0x04, 0x41, 0x00, 0x41, 0x01, 0xFC, 0x0B, 0x00, 0x41,
                  0x00),
               NONE, NONE, NULL, 0),
          WASMVM_TRAP_MEMORY_OOB);
}

/*
 * Table module: type 0 (i32)->(i32), type 1 ()->(i32).
 * f0: call_indirect type 1 through table 0 at index arg.
 * f1: returns 11 (type 1). f2: returns 22 (type 1). f3: (i32)->(i32) identity.
 * Table of 4 funcref; elem: table 0 at 0 = f1 f2 f3; slot 3 null.
 */
static int xtable(TBytes f0body, uint64_t arg)
{
    TFunc f[4] = {{0, f0body},
                  {1, TB(0x00, 0x41, 0x0B, 0x0B)},
                  {1, TB(0x00, 0x41, 0x16, 0x0B)},
                  {0, TB(0x00, 0x20, 0x00, 0x0B)}};
    TModSpec s = {0};

    s.types = TB(0x02, 0x60, 0x01, 0x7F, 0x01, 0x7F, 0x60, 0x00, 0x01, 0x7F);
    s.funcs = f;
    s.func_count = 4;
    s.tables = TB(0x01, 0x70, 0x01, 0x04, 0x08); /* funcref min 4 max 8 */
    s.elems = TB(0x02, 0x00, 0x41, 0x00, 0x0B, 0x03, 0x01, 0x02, 0x03, /* active */
                 0x01, 0x00, 0x02, 0x02, 0x01);                       /* passive f2 f1 */
    s.datacount = NONE;
    memset(g_res, 0, sizeof g_res);
    g_trap = -1;
    return tsame(&s, 0, &arg, 1, g_res, &g_trap);
}

static void exec_tables(void)
{
    TBytes ci = TB(0x00, 0x20, 0x00, 0x11, 0x01, 0x00, 0x0B);

    OK_EQ(xtable(ci, 0), 11);
    OK_EQ(xtable(ci, 1), 22);
    TRAPS(xtable(ci, 2), WASMVM_TRAP_INDIRECT_TYPE); /* f3 has type 0 */
    TRAPS(xtable(ci, 3), WASMVM_TRAP_NULL_ELEMENT);
    TRAPS(xtable(ci, 4), WASMVM_TRAP_TABLE_OOB);
    /* table.size; table.grow by arg with null returns old size 4 */
    OK_EQ(xtable(TB(0x00, 0xFC, 0x10, 0x00, 0x0B), 0), 4);
    OK_EQ(xtable(TB(0x00, 0xD0, 0x70, 0x20, 0x00, 0xFC, 0x0F, 0x00, 0x0B), 4), 4);
    OK_EQ(xtable(TB(0x00, 0xD0, 0x70, 0x20, 0x00, 0xFC, 0x0F, 0x00, 0x0B), 5), 0xFFFFFFFFu);
    /* table.get 0 is not null; table.get 3 is null */
    OK_EQ(xtable(TB(0x00, 0x20, 0x00, 0x25, 0x00, 0xD1, 0x0B), 0), 0);
    OK_EQ(xtable(TB(0x00, 0x20, 0x00, 0x25, 0x00, 0xD1, 0x0B), 3), 1);
    TRAPS(xtable(TB(0x00, 0x20, 0x00, 0x25, 0x00, 0xD1, 0x0B), 9), WASMVM_TRAP_TABLE_OOB);
    /* table.init 1: slots 3.. from passive (f2 f1), offset 0 length 1; call slot 3 */
    OK_EQ(xtable(TB(0x00, 0x41, 0x03, 0x41, 0x00, 0x41, 0x01, 0xFC, 0x0C, 0x01, 0x00, 0x41,
                    0x03, 0x11, 0x01, 0x00, 0x0B),
                 0),
          22);
    /* elem.drop 1 then table.init of 1 traps */
    TRAPS(xtable(TB(0x00, 0xFC, 0x0D, 0x01, 0x41, 0x03, 0x41, 0x00, 0x41, 0x01, 0xFC, 0x0C,
                    0x01, 0x00, 0x41, 0x00, 0x0B),
                 0),
          WASMVM_TRAP_TABLE_OOB);
    /* table.copy slot 1 -> slot 0, then call slot 0 */
    OK_EQ(xtable(TB(0x00, 0x41, 0x00, 0x41, 0x01, 0x41, 0x01, 0xFC, 0x0E, 0x00, 0x00, 0x41,
                    0x00, 0x11, 0x01, 0x00, 0x0B),
                 0),
          22);
    /* table.fill slots 0..1 with null, then call slot 1 traps */
    TRAPS(xtable(TB(0x00, 0x41, 0x00, 0xD0, 0x70, 0x41, 0x02, 0xFC, 0x11, 0x00, 0x41, 0x01,
                    0x11, 0x01, 0x00, 0x0B),
                 0),
          WASMVM_TRAP_NULL_ELEMENT);
    /* table.set slot 3 = ref.func 2 (declared by the elem segment), call it */
    OK_EQ(xtable(TB(0x00, 0x41, 0x03, 0xD2, 0x02, 0x26, 0x00, 0x41, 0x03, 0x11, 0x01, 0x00,
                    0x0B),
                 0),
          22);
}

/* One-function module, no memory. */
static int x1(TBytes types, TBytes body, const uint64_t *args, uint32_t argc)
{
    TFunc f = {0, body};
    TModSpec s = {0};

    s.types = types;
    s.funcs = &f;
    s.func_count = 1;
    memset(g_res, 0, sizeof g_res);
    g_trap = -1;
    return tsame(&s, 0, args, argc, g_res, &g_trap);
}

static void exec_control(void)
{
    uint64_t a;

    /* sum 1..n with a loop: local 1 = acc
     * loop: acc += n; n -= 1; br_if 0 (n != 0); end; acc */
    a = 1000;
    OK_EQ(x1(TY_I_I, TB(0x01, 0x01, 0x7F, 0x03, 0x40, 0x20, 0x01, 0x20, 0x00, 0x6A, 0x21,
                        0x01, 0x20, 0x00, 0x41, 0x01, 0x6B, 0x22, 0x00, 0x0D, 0x00, 0x0B, 0x20,
                        0x01, 0x0B),
             &a, 1),
          500500);
    /* br_table: block block block (br_table 0 1 2 default 2 on arg) ... returns 10/20/30 */
    {
        TBytes b = TB(0x00, 0x02, 0x40, 0x02, 0x40, 0x02, 0x40, 0x20, 0x00, 0x0E, 0x02, 0x00,
                      0x01, 0x02, 0x0B, 0x41, 0x0A, 0x0F, 0x0B, 0x41, 0x14, 0x0F, 0x0B, 0x41,
                      0x1E, 0x0B);

        a = 0;
        OK_EQ(x1(TY_I_I, b, &a, 1), 10);
        a = 1;
        OK_EQ(x1(TY_I_I, b, &a, 1), 20);
        a = 7;
        OK_EQ(x1(TY_I_I, b, &a, 1), 30);
    }
    /* if/else */
    a = 0;
    OK_EQ(x1(TY_I_I, TB(0x00, 0x20, 0x00, 0x04, 0x7F, 0x41, 0x01, 0x05, 0x41, 0x02, 0x0B,
                        0x0B),
             &a, 1),
          2);
    /* if without else, false: skips the body */
    OK_EQ(x1(TY_I_I, TB(0x00, 0x20, 0x00, 0x04, 0x40, 0x00, 0x0B, 0x41, 0x09, 0x0B), &a, 1), 9);
    /* select picks the first when the condition is not 0 */
    a = 5;
    OK_EQ(x1(TY_I_I, TB(0x00, 0x41, 0x01, 0x41, 0x02, 0x20, 0x00, 0x1B, 0x0B), &a, 1), 1);
    /* br out of a block carries its value and drops the extra one below */
    OK_EQ(x1(TY_V_I, TB(0x00, 0x02, 0x7F, 0x41, 0x63, 0x41, 0x07, 0x0C, 0x00, 0x0B, 0x0B), NULL,
             0),
          7);
    /* unreachable traps */
    TRAPS(x1(TY_V_I, TB(0x00, 0x00, 0x0B), NULL, 0), WASMVM_TRAP_UNREACHABLE);
}

static void exec_multi_value(void)
{
    /* type 0: () -> (i32 i32); type 1: (i32 i32) -> (i32 i32) used as block type.
     * f0: i32.const 3, i32.const 4, block (type 1) swap via locals? keep simple:
     * block type 1 with the two params, br 0 keeps both. Then sub: 3-4 = -1. */
    TFunc f[2] = {{0, TB(0x00, 0x41, 0x03, 0x41, 0x04, 0x02, 0x01, 0x0C, 0x00, 0x0B, 0x0B)},
                  {2, TB(0x00, 0x10, 0x00, 0x6B, 0x0B)}};
    TModSpec s = {0};
    uint32_t n = 0;
    TInst t;

    s.types = TB(0x03, 0x60, 0x00, 0x02, 0x7F, 0x7F, 0x60, 0x02, 0x7F, 0x7F, 0x02, 0x7F, 0x7F,
                 0x60, 0x00, 0x01, 0x7F);
    s.funcs = f;
    s.func_count = 2;
    OK_EQ(tsame(&s, 1, NULL, 0, g_res, &g_trap), 0xFFFFFFFFu);
    if (CHECK_EQ(topen(&t, &s, NULL, NULL), WASMVM_OK))
    {
        CHECK_EQ(tcall(t.inst, 0, NULL, 0, 1000, g_res, &n, NULL), DONE);
        CHECK_EQ(n, 2u);
        CHECK_EQ(g_res[0], 3u);
        CHECK_EQ(g_res[1], 4u);
    }
    tclose(&t);
}

static void exec_calls_and_stack(void)
{
    /* f0: factorial by recursion, i64 (i64) -> (i64):
     * local.get 0 i64.eqz if (result i64) i64.const 1 else
     * local.get 0 local.get 0 i64.const 1 i64.sub call 0 i64.mul end */
    TFunc f = {0, TB(0x00, 0x20, 0x00, 0x50, 0x04, 0x7E, 0x42, 0x01, 0x05, 0x20, 0x00, 0x20,
                     0x00, 0x42, 0x01, 0x7D, 0x10, 0x00, 0x7E, 0x0B, 0x0B)};
    TFunc g = {1, TB(0x00, 0x10, 0x00, 0x0B)}; /* endless recursion */
    TModSpec s = {0};
    uint64_t a = 20;
    WasmvmConfig cfg;
    TInst t;

    s.types = TB(0x01, 0x60, 0x01, 0x7E, 0x01, 0x7E);
    s.funcs = &f;
    s.func_count = 1;
    CHECK_EQ(tsame(&s, 0, &a, 1, g_res, &g_trap), DONE);
    CHECK_EQ(g_res[0], 2432902008176640000u);

    s.types = TB(0x02, 0x60, 0x01, 0x7E, 0x01, 0x7E, 0x60, 0x00, 0x00);
    s.funcs = &g;
    CHECK_EQ(tsame(&s, 0, NULL, 0, NULL, &g_trap), TRAP);
    CHECK_EQ(g_trap, WASMVM_TRAP_STACK_EXHAUSTED);
    wasmvm_config_default(&cfg);
    cfg.max_frames = 10;
    if (CHECK_EQ(topen(&t, &s, NULL, &cfg), WASMVM_OK))
    {
        uint64_t steps = 0;

        CHECK_EQ(tcall(t.inst, 0, NULL, 0, 1, NULL, NULL, &steps), TRAP);
        CHECK_EQ(wasmvm_trap_code(t.inst), WASMVM_TRAP_STACK_EXHAUSTED);
        /* wasmvm_call makes frame 1; runs 1-9 make frames 2-10; run 10 traps */
        CHECK_EQ(steps, 10u);
        /* after a trap the instance takes a new call (spec 4.4.8: the trap
         * ends the computation, not the instance), with empty stacks */
        CHECK_EQ(tcall(t.inst, 0, NULL, 0, 1, NULL, NULL, &steps), TRAP);
        CHECK_EQ(steps, 10u);
    }
    tclose(&t);
}

static void exec_globals_and_start(void)
{
    /* global 0: mutable i32 = 5. start f1 sets it to 42. f0 returns it. */
    TFunc f[2] = {{1, TB(0x00, 0x23, 0x00, 0x0B)}, {0, TB(0x00, 0x41, 0x2A, 0x24, 0x00, 0x0B)}};
    TModSpec s = {0};
    TInst t;
    uint32_t n;

    s.types = TB(0x02, 0x60, 0x00, 0x00, 0x60, 0x00, 0x01, 0x7F);
    s.funcs = f;
    s.func_count = 2;
    s.globals = TB(0x01, 0x7F, 0x01, 0x41, 0x05, 0x0B);
    if (CHECK_EQ(topen(&t, &s, NULL, NULL), WASMVM_OK))
    {
        CHECK_EQ(tcall(t.inst, 0, NULL, 0, 1000, g_res, &n, NULL), DONE);
        CHECK_EQ(g_res[0], 5u);
    }
    tclose(&t);
    s.start = TB(0x01);
    if (CHECK_EQ(topen(&t, &s, NULL, NULL), WASMVM_OK))
    {
        CHECK_EQ(wasmvm_run(t.inst, 1000), DONE); /* the start function */
        CHECK_EQ(tcall(t.inst, 0, NULL, 0, 1000, g_res, &n, NULL), DONE);
        CHECK_EQ(g_res[0], 42u);
    }
    tclose(&t);
}

/* Host functions for the tests. */
static int host_add(void *user, WasmvmInstance *inst, const uint64_t *args, uint64_t *results)
{
    (void)inst;
    (*(int *)user)++;
    results[0] = (uint32_t)(args[0] + args[1]);
    return WASMVM_HOST_DONE;
}

static int host_park(void *user, WasmvmInstance *inst, const uint64_t *args, uint64_t *results)
{
    (void)inst;
    (void)results;
    *(uint64_t *)user = args[0];
    return WASMVM_HOST_PARK;
}

static int host_trap(void *user, WasmvmInstance *inst, const uint64_t *args, uint64_t *results)
{
    (void)user;
    (void)inst;
    (void)args;
    (void)results;
    return WASMVM_HOST_TRAP;
}

static void exec_host_calls(void)
{
    static const uint8_t ii[2] = {I32, I32};
    static const uint8_t i[1] = {I32};
    int count = 0;
    uint64_t parked_arg = 0;
    WasmvmHostFunc hf[3] = {{"env", "add", ii, 2, i, 1, host_add, &count},
                          {"env", "wait", i, 1, i, 1, host_park, &parked_arg},
                          {"env", "boom", NULL, 0, NULL, 0, host_trap, NULL}};
    WasmvmHostTable host = {hf, 3, NULL, 0, NULL, 0};
    /* imports: env.add (type 0), env.wait (type 1); f2: add(2,3) + wait(7) */
    TFunc f = {2, TB(0x00, 0x41, 0x02, 0x41, 0x03, 0x10, 0x00, 0x41, 0x07, 0x10, 0x01, 0x6A,
                     0x0B)};
    TModSpec s = {0};
    TInst t;
    uint64_t budget;

    s.types = TB(0x03, 0x60, 0x02, 0x7F, 0x7F, 0x01, 0x7F, 0x60, 0x01, 0x7F, 0x01, 0x7F, 0x60,
                 0x00, 0x01, 0x7F);
    s.imports = TB(0x02, 0x03, 'e', 'n', 'v', 0x03, 'a', 'd', 'd', 0x00, 0x00, 0x03, 'e', 'n',
                   'v', 0x04, 'w', 'a', 'i', 't', 0x00, 0x01);
    s.funcs = &f;
    s.func_count = 1;
    for (budget = 1; budget <= 1000; budget *= 1000)
    {
        int st;
        uint32_t n = 0;

        if (CHECK_EQ(topen(&t, &s, &host, NULL), WASMVM_OK) &&
            CHECK_EQ(wasmvm_call(t.inst, 2, NULL, 0), WASMVM_OK))
        {
            do
            {
                st = wasmvm_run(t.inst, budget);
            } while (st == WASMVM_RUN_BUDGET);
            CHECK_EQ(st, WASMVM_RUN_PARKED);
            CHECK_EQ(parked_arg, 7u);
            CHECK_EQ(wasmvm_run(t.inst, budget), WASMVM_RUN_PARKED); /* still waiting */
            CHECK_EQ(wasmvm_host_resume(t.inst, &parked_arg, 2), WASMVM_ERR_TYPE);
            parked_arg = 100;
            CHECK_EQ(wasmvm_host_resume(t.inst, &parked_arg, 1), WASMVM_OK);
            do
            {
                st = wasmvm_run(t.inst, budget);
            } while (st == WASMVM_RUN_BUDGET);
            CHECK_EQ(st, DONE);
            CHECK_EQ(wasmvm_results(t.inst, &n)[0], 105u);
            CHECK_EQ(n, 1u);
        }
        tclose(&t);
    }
    CHECK_EQ(count, 2);
    /* a missing import and a wrong type are refused */
    host.func_count = 1;
    CHECK_EQ(topen(&t, &s, &host, NULL), WASMVM_ERR_IMPORT);
    tclose(&t);
    hf[1].param_count = 0;
    host.func_count = 2;
    CHECK_EQ(topen(&t, &s, &host, NULL), WASMVM_ERR_IMPORT);
    tclose(&t);
    /* a host trap ends the instance with WASMVM_TRAP_HOST */
    {
        TFunc g = {0, TB(0x00, 0x10, 0x00, 0x0B)};
        TModSpec s2 = {0};

        s2.types = TB(0x01, 0x60, 0x00, 0x00);
        s2.imports = TB(0x01, 0x03, 'e', 'n', 'v', 0x04, 'b', 'o', 'o', 'm', 0x00, 0x00);
        s2.funcs = &g;
        s2.func_count = 1;
        host.func_count = 3;
        if (CHECK_EQ(topen(&t, &s2, &host, NULL), WASMVM_OK))
        {
            CHECK_EQ(tcall(t.inst, 1, NULL, 0, 100, NULL, NULL, NULL), TRAP);
            CHECK_EQ(wasmvm_trap_code(t.inst), WASMVM_TRAP_HOST);
        }
        tclose(&t);
    }
}

static void exec_isolation(void)
{
    /* two instances of the same module: one traps, the other still runs */
    TFunc f = {0, TB(0x00, 0x20, 0x00, 0x41, 0x00, 0x6D, 0x0B)}; /* arg / 0 or ... */
    TModSpec s = {0};
    TInst a;
    TInst b;
    uint64_t arg = 1;
    WasmvmConfig cfg;

    s.types = TY_I_I;
    s.funcs = &f;
    s.func_count = 1;
    if (CHECK_EQ(topen(&a, &s, NULL, NULL), WASMVM_OK) &&
        CHECK_EQ(topen(&b, &s, NULL, NULL), WASMVM_OK))
    {
        CHECK_EQ(tcall(a.inst, 0, &arg, 1, 100, NULL, NULL, NULL), TRAP);
        CHECK_EQ(wasmvm_call(b.inst, 0, &arg, 1), WASMVM_OK);
        CHECK_EQ(wasmvm_run(b.inst, 2), WASMVM_RUN_BUDGET);
        CHECK_EQ(wasmvm_trap_code(b.inst), WASMVM_TRAP_NONE);
    }
    tclose(&a);
    tclose(&b);
    /* memory larger than the host page limit is refused at instantiation */
    s.memories = TB(0x01, 0x00, 0x05);
    wasmvm_config_default(&cfg);
    cfg.max_memory_pages = 4;
    CHECK_EQ(topen(&a, &s, NULL, &cfg), WASMVM_ERR_LIMIT);
    tclose(&a);
    /* an active data segment out of bounds makes instantiation trap */
    s.memories = TB(0x01, 0x00, 0x01);
    s.datas = TB(0x01, 0x00, 0x41, 0xFF, 0xFF, 0x03, 0x0B, 0x02, 'H', 'i');
    CHECK_EQ(topen(&a, &s, NULL, NULL), WASMVM_ERR_TRAP);
    tclose(&a);
}

static void exec_host_globals_and_tables(void)
{
    static const uint8_t ii[2] = {I32, I32};
    static const uint8_t i[1] = {I32};
    int count = 0;
    WasmvmHostFunc hf[1] = {{"env", "add", ii, 2, i, 1, host_add, &count}};
    WasmvmHostGlobal hg[1] = {{"env", "base", I32, false, 40, 0}};
    WasmvmHostTable host = {hf, 1, hg, 1, NULL, 0};
    /* import env.add (func 0) and env.base (global 0, const i32);
     * global 1 = global.get 0; table holds func 0 (the host function);
     * f1: call_indirect add(global 1, 2) through table slot 0 */
    TFunc f = {1, TB(0x00, 0x23, 0x01, 0x41, 0x02, 0x41, 0x00, 0x11, 0x00, 0x00, 0x0B)};
    TModSpec s = {0};
    TInst t;
    uint32_t n = 0;

    s.types = TB(0x02, 0x60, 0x02, 0x7F, 0x7F, 0x01, 0x7F, 0x60, 0x00, 0x01, 0x7F);
    s.imports = TB(0x02, 0x03, 'e', 'n', 'v', 0x03, 'a', 'd', 'd', 0x00, 0x00, 0x03, 'e', 'n',
                   'v', 0x04, 'b', 'a', 's', 'e', 0x03, 0x7F, 0x00);
    s.funcs = &f;
    s.func_count = 1;
    s.tables = TB(0x01, 0x70, 0x00, 0x01);
    s.globals = TB(0x01, 0x7F, 0x00, 0x23, 0x00, 0x0B);
    s.elems = TB(0x01, 0x00, 0x41, 0x00, 0x0B, 0x01, 0x00);
    for (n = 0; n < 2; n++)
    {
        uint32_t nres = 0;
        uint64_t budget = (n == 0) ? 1u : 1000u;

        if (CHECK_EQ(topen(&t, &s, &host, NULL), WASMVM_OK))
        {
            CHECK_EQ(tcall(t.inst, 1, NULL, 0, budget, g_res, &nres, NULL), DONE);
            CHECK_EQ(g_res[0], 42u);
            CHECK_EQ(nres, 1u);
        }
        tclose(&t);
    }
    CHECK_EQ(count, 2);
    /* a host global of the wrong mutability is refused */
    hg[0].is_mutable = true;
    CHECK_EQ(topen(&t, &s, &host, NULL), WASMVM_ERR_IMPORT);
    tclose(&t);
    /* calling the host function directly as the whole call */
    hg[0].is_mutable = false;
    if (CHECK_EQ(topen(&t, &s, &host, NULL), WASMVM_OK))
    {
        uint64_t args[2] = {5, 6};

        CHECK_EQ(tcall(t.inst, 0, args, 2, 1, g_res, &n, NULL), DONE);
        CHECK_EQ(g_res[0], 11u);
    }
    tclose(&t);
}

static void exec_start_trap(void)
{
    /* the start function runs under wasmvm_run and may trap */
    TFunc f = {0, TB(0x00, 0x00, 0x0B)};
    TModSpec s = {0};
    TInst t;

    s.types = TB(0x01, 0x60, 0x00, 0x00);
    s.funcs = &f;
    s.func_count = 1;
    s.start = TB(0x00);
    if (CHECK_EQ(topen(&t, &s, NULL, NULL), WASMVM_OK))
    {
        CHECK_EQ(wasmvm_run(t.inst, 0), WASMVM_RUN_BUDGET); /* budget 0 runs nothing */
        CHECK_EQ(wasmvm_run(t.inst, 10), TRAP);
        CHECK_EQ(wasmvm_trap_code(t.inst), WASMVM_TRAP_UNREACHABLE);
        CHECK_EQ(wasmvm_run(t.inst, 10), TRAP); /* the trapped call does not go on */
        /* spec 4.4.8 / 4.5.5: a trap ends the computation, not the instance;
         * its store stays and a new call may be made */
        CHECK_EQ(wasmvm_call(t.inst, 0, NULL, 0), WASMVM_OK);
        CHECK_EQ(wasmvm_run(t.inst, 10), TRAP);
        CHECK_EQ(wasmvm_trap_code(t.inst), WASMVM_TRAP_UNREACHABLE);
    }
    tclose(&t);
}

/*
 * Bulk instructions are charged by length (design.md section 4): one
 * budget unit per started 4096 bytes (memory) or 512 entries (table), at
 * least one. xbulk runs `spec` through tsame (unlimited against budget 1,
 * so a bulk instruction is paused and resumed between its pieces) and
 * returns the number of wasmvm_run calls the budget-1 run needed.
 */
static uint64_t xbulk(const TModSpec *spec)
{
    TInst t;
    uint64_t steps = 0;

    memset(g_res, 0, sizeof g_res);
    g_trap = -1;
    (void)tsame(spec, 0, NULL, 0, g_res, &g_trap);
    memset(&t.mod, 0, sizeof t.mod);
    t.inst = NULL;
    if (CHECK_EQ(topen(&t, spec, NULL, NULL), WASMVM_OK))
    {
        (void)tcall(t.inst, 0, NULL, 0, 1, NULL, NULL, &steps);
    }
    tclose(&t);
    return steps;
}

/* One function of type ()->(i32) over one memory page; `body` without its end. */
static uint64_t xbulk_mem(TBytes body, TBytes datas, TBytes datacount)
{
    uint8_t code[160];
    TFunc f;
    TModSpec s = {0};

    code[0] = 0x00; /* no locals */
    memcpy(code + 1, body.b, body.n);
    code[body.n + 1] = 0x0B;
    f.type = 0;
    f.body = (TBytes){code, body.n + 2};
    s.types = TY_V_I;
    s.funcs = &f;
    s.func_count = 1;
    s.memories = TB(0x01, 0x00, 0x01);
    s.datas = datas;
    s.datacount = datacount;
    return xbulk(&s);
}

static void exec_bulk_budget(void)
{
    static uint8_t seg[5004];
    uint64_t zero;
    uint64_t full;
    size_t i;

    /* memory.fill of 0 bytes costs 1; of 65536 bytes 16; of 4097 bytes 2 */
    zero = xbulk_mem(TB(0x41, 0x00, 0x41, 0x07, 0x41, 0x00, 0xFC, 0x0B, 0x00, 0x41, 0x00), NONE,
                     NONE);
    full = xbulk_mem(TB(0x41, 0x00, 0x41, 0x07, 0x41, 0x80, 0x80, 0x04, 0xFC, 0x0B, 0x00, 0x41,
                        0xFF, 0xFF, 0x03, 0x2D, 0x00, 0x00),
                     NONE, NONE);
    CHECK_EQ(g_res[0], 7u);
    CHECK_EQ(full - zero, 15u + 1u); /* 15 more units, and one instruction more */
    full = xbulk_mem(TB(0x41, 0x00, 0x41, 0x07, 0x41, 0x81, 0x20, 0xFC, 0x0B, 0x00, 0x41, 0x00),
                     NONE, NONE);
    CHECK_EQ(full - zero, 1u);

    /* memory.copy of 12288 overlapping bytes, destination above the source:
     * three fills of 4096 (1, 2, 3), copy 0 -> 100, read 4195, 4196, 12387 */
    full = xbulk_mem(TB(0x41, 0x00, 0x41, 0x01, 0x41, 0x80, 0x20, 0xFC, 0x0B, 0x00,
                        0x41, 0x80, 0x20, 0x41, 0x02, 0x41, 0x80, 0x20, 0xFC, 0x0B, 0x00,
                        0x41, 0x80, 0xC0, 0x00, 0x41, 0x03, 0x41, 0x80, 0x20, 0xFC, 0x0B, 0x00,
                        0x41, 0xE4, 0x00, 0x41, 0x00, 0x41, 0x80, 0xE0, 0x00, 0xFC, 0x0A, 0x00, 0x00,
                        0x41, 0xE3, 0x20, 0x2D, 0x00, 0x00,
                        0x41, 0xE4, 0x20, 0x2D, 0x00, 0x00, 0x41, 0x10, 0x6C, 0x6A,
                        0x41, 0xE3, 0xE0, 0x00, 0x2D, 0x00, 0x00, 0x41, 0x80, 0x02, 0x6C, 0x6A),
                     NONE, NONE);
    CHECK_EQ(g_trap, WASMVM_TRAP_NONE);
    CHECK_EQ(g_res[0], 801u);
    /* the same with the destination below the source: copy 100 -> 0, read
     * 3995, 3996, 12187 */
    (void)xbulk_mem(TB(0x41, 0x00, 0x41, 0x01, 0x41, 0x80, 0x20, 0xFC, 0x0B, 0x00,
                       0x41, 0x80, 0x20, 0x41, 0x02, 0x41, 0x80, 0x20, 0xFC, 0x0B, 0x00,
                       0x41, 0x80, 0xC0, 0x00, 0x41, 0x03, 0x41, 0x80, 0x20, 0xFC, 0x0B, 0x00,
                       0x41, 0x00, 0x41, 0xE4, 0x00, 0x41, 0x80, 0xE0, 0x00, 0xFC, 0x0A, 0x00, 0x00,
                       0x41, 0x9B, 0x1F, 0x2D, 0x00, 0x00,
                       0x41, 0x9C, 0x1F, 0x2D, 0x00, 0x00, 0x41, 0x10, 0x6C, 0x6A,
                       0x41, 0x9B, 0xDF, 0x00, 0x2D, 0x00, 0x00, 0x41, 0x80, 0x02, 0x6C, 0x6A),
                    NONE, NONE);
    CHECK_EQ(g_res[0], 801u);

    /* memory.init of a 5000-byte passive segment (byte i = i & 0xFF) costs 2;
     * read 4999 */
    seg[0] = 0x01; /* one segment */
    seg[1] = 0x01; /* passive */
    seg[2] = 0x88; /* length 5000 */
    seg[3] = 0x27;
    for (i = 0; i < 5000u; i++)
    {
        seg[4 + i] = (uint8_t)(i & 0xFFu);
    }
    zero = xbulk_mem(TB(0x41, 0x00, 0x41, 0x00, 0x41, 0x00, 0xFC, 0x08, 0x00, 0x00, 0x41, 0x00),
                     (TBytes){seg, sizeof seg}, TB(0x01));
    full = xbulk_mem(TB(0x41, 0x00, 0x41, 0x00, 0x41, 0x88, 0x27, 0xFC, 0x08, 0x00, 0x00, 0x41,
                        0x87, 0x27, 0x2D, 0x00, 0x00),
                     (TBytes){seg, sizeof seg}, TB(0x01));
    CHECK_EQ(g_res[0], 4999u & 0xFFu);
    CHECK_EQ(full - zero, 1u + 1u);
}

static void exec_bulk_budget_table(void)
{
    static const uint8_t code[] = {
        0x00,                                                             /* no locals */
        0x41, 0x00, 0xD2, 0x00, 0x41, 0xDC, 0x0B, 0xFC, 0x11, 0x00,       /* fill 0..1500 f0 */
        0x41, 0x0A, 0x41, 0x00, 0x41, 0xDC, 0x0B, 0xFC, 0x0E, 0x00, 0x00, /* copy 0 -> 10 */
        0x41, 0xE5, 0x0B, 0x25, 0x00, 0xD1,                               /* 1509 null? */
        0x41, 0xE6, 0x0B, 0x25, 0x00, 0xD1, 0x41, 0x02, 0x6C, 0x6A,       /* 1510 null? */
        0x41, 0x09, 0x25, 0x00, 0xD1, 0x41, 0x04, 0x6C, 0x6A,             /* 9 null? */
        0x0B};
    static const uint8_t code0[] = {
        0x00,
        0x41, 0x00, 0xD2, 0x00, 0x41, 0x00, 0xFC, 0x11, 0x00,
        0x41, 0x0A, 0x41, 0x00, 0x41, 0x00, 0xFC, 0x0E, 0x00, 0x00,
        0x41, 0x00, 0x0B};
    TFunc f = {0, {code, sizeof code}};
    TModSpec s = {0};
    uint64_t full;
    uint64_t zero;

    s.types = TY_V_I;
    s.funcs = &f;
    s.func_count = 1;
    s.tables = TB(0x01, 0x70, 0x00, 0xD0, 0x0F);  /* 2000 funcref */
    s.elems = TB(0x01, 0x03, 0x00, 0x01, 0x00); /* declares f0 for ref.func */
    full = xbulk(&s);
    CHECK_EQ(g_trap, WASMVM_TRAP_NONE);
    CHECK_EQ(g_res[0], 2u);
    f.body = (TBytes){code0, sizeof code0};
    zero = xbulk(&s);
    /* fill and copy of 1500 cost 3 each (2 more each); the reads differ by
     * 14 instructions */
    CHECK_EQ(full - zero, 2u + 2u + 14u);
}

const TestCase g_exec_tests[] = {
    {"exec_host_globals_and_tables", exec_host_globals_and_tables},
    {"exec_start_trap", exec_start_trap},
    {"exec_i32_numeric", exec_i32_numeric},
    {"exec_i64_numeric", exec_i64_numeric},
    {"exec_int_traps", exec_int_traps},
    {"exec_float_numeric", exec_float_numeric},
    {"exec_conversions", exec_conversions},
    {"exec_memory", exec_memory},
    {"exec_bulk_memory", exec_bulk_memory},
    {"exec_bulk_budget", exec_bulk_budget},
    {"exec_bulk_budget_table", exec_bulk_budget_table},
    {"exec_tables", exec_tables},
    {"exec_control", exec_control},
    {"exec_multi_value", exec_multi_value},
    {"exec_calls_and_stack", exec_calls_and_stack},
    {"exec_globals_and_start", exec_globals_and_start},
    {"exec_host_calls", exec_host_calls},
    {"exec_isolation", exec_isolation},
};
const size_t g_exec_test_count = sizeof g_exec_tests / sizeof g_exec_tests[0];
