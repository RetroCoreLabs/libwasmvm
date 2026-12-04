/*
 * test_validate.c - unit tests for wasmvm_module_validate (spec 2.0 chapter 3).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * Each test builds a small module with test_build.c. Function bodies are
 * written as bytes: first the local groups (5.5.13), then the instructions
 * (5.4), then 0x0B end.
 */
#include <stdint.h>

#include "wasmvm/wasmvm_engine.h"
#include "test_build.h"
#include "test_util.h"

/* Type section contents used below. */
#define TY_V_V 0x01, 0x60, 0x00, 0x00                         /* () -> () */
#define TY_V_I 0x01, 0x60, 0x00, 0x01, 0x7F                   /* () -> (i32) */
#define TY_I_I 0x01, 0x60, 0x01, 0x7F, 0x01, 0x7F             /* (i32) -> (i32) */
#define TY_II_I 0x01, 0x60, 0x02, 0x7F, 0x7F, 0x01, 0x7F      /* (i32 i32) -> (i32) */

/* Validate a module with one function of type 0. */
static int v1(TBytes types, TBytes body)
{
    TFunc f = {0, body};
    TModSpec s = {0};

    s.types = types;
    s.funcs = &f;
    s.func_count = 1;
    return tvalidate(&s);
}

/* The same with one memory of 1 page. */
static int v1mem(TBytes types, TBytes body)
{
    TFunc f = {0, body};
    TModSpec s = {0};

    s.types = types;
    s.funcs = &f;
    s.func_count = 1;
    s.memories = TB(0x01, 0x00, 0x01);
    return tvalidate(&s);
}

static void validate_simple_ok(void)
{
    /* local.get 0, local.get 1, i32.add */
    CHECK_EQ(v1(TB(TY_II_I), TB(0x00, 0x20, 0x00, 0x20, 0x01, 0x6A, 0x0B)), WASMVM_OK);
    CHECK_EQ(v1(TB(TY_V_V), TB(0x00, 0x0B)), WASMVM_OK);
}

static void validate_operand_types(void)
{
    /* i32.const 1, i64.const 2, i32.add: second operand is i64 (3.3.1.2) */
    CHECK_EQ(v1(TB(TY_V_I), TB(0x00, 0x41, 0x01, 0x42, 0x02, 0x6A, 0x0B)), WASMVM_ERR_TYPE);
    /* i32.add with one operand only: stack underflow */
    CHECK_EQ(v1(TB(TY_V_I), TB(0x00, 0x41, 0x01, 0x6A, 0x0B)), WASMVM_ERR_TYPE);
    /* result left over: () -> () with an i32 on the stack at end */
    CHECK_EQ(v1(TB(TY_V_V), TB(0x00, 0x41, 0x01, 0x0B)), WASMVM_ERR_TYPE);
    /* missing result */
    CHECK_EQ(v1(TB(TY_V_I), TB(0x00, 0x0B)), WASMVM_ERR_TYPE);
    /* f32.const as i32 result */
    CHECK_EQ(v1(TB(TY_V_I), TB(0x00, 0x43, 0, 0, 0, 0, 0x0B)), WASMVM_ERR_TYPE);
}

static void validate_unreachable_select(void)
{
    /* unreachable, select: select on two Unknown operands still pushes one
     * (Unknown) value (appendix algorithm, select), so a () -> () body has
     * a value left over at end (spec suite unreached-invalid.wast) */
    CHECK_EQ(v1(TB(TY_V_V), TB(0x00, 0x00, 0x1B, 0x0B)), WASMVM_ERR_TYPE);
    /* the same value satisfies a () -> (i32) body */
    CHECK_EQ(v1(TB(TY_V_I), TB(0x00, 0x00, 0x1B, 0x0B)), WASMVM_OK);
    /* unreachable, i32.const 0, select: still one value left */
    CHECK_EQ(v1(TB(TY_V_V), TB(0x00, 0x00, 0x41, 0x00, 0x1B, 0x0B)), WASMVM_ERR_TYPE);
}

static void validate_blocks(void)
{
    /* block (result i32) i32.const 1 end */
    CHECK_EQ(v1(TB(TY_V_I), TB(0x00, 0x02, 0x7F, 0x41, 0x01, 0x0B, 0x0B)), WASMVM_OK);
    /* block (result i32) end: missing value */
    CHECK_EQ(v1(TB(TY_V_I), TB(0x00, 0x02, 0x7F, 0x0B, 0x0B)), WASMVM_ERR_TYPE);
    /* block reaching below its own height: i32.const 1 block drop end */
    CHECK_EQ(v1(TB(TY_V_V), TB(0x00, 0x41, 0x01, 0x02, 0x40, 0x1A, 0x0B, 0x1A, 0x0B)),
             WASMVM_ERR_TYPE);
    /* block with type index 1: (i32) -> (i32), takes the i32 as parameter */
    {
        TFunc f = {0, TB(0x00, 0x41, 0x05, 0x02, 0x01, 0x41, 0x01, 0x6A, 0x0B, 0x0B)};
        TModSpec s = {0};

        s.types = TB(0x02, 0x60, 0x00, 0x01, 0x7F, 0x60, 0x01, 0x7F, 0x01, 0x7F);
        s.funcs = &f;
        s.func_count = 1;
        CHECK_EQ(tvalidate(&s), WASMVM_OK);
    }
    /* block type index out of range */
    CHECK_EQ(v1(TB(TY_V_V), TB(0x00, 0x02, 0x05, 0x0B, 0x0B)), WASMVM_ERR_INDEX);
    /* if without else must have results equal to params (3.3.8.5) */
    CHECK_EQ(v1(TB(TY_V_I), TB(0x00, 0x41, 0x01, 0x04, 0x7F, 0x41, 0x02, 0x0B, 0x0B)),
             WASMVM_ERR_TYPE);
    /* if/else both giving i32 */
    CHECK_EQ(v1(TB(TY_V_I),
                TB(0x00, 0x41, 0x01, 0x04, 0x7F, 0x41, 0x02, 0x05, 0x41, 0x03, 0x0B, 0x0B)),
             WASMVM_OK);
    /* the body bytes end while a block is still open: the expr production
     * (spec 5.4.9) has no final 0x0B, the module is malformed */
    CHECK_EQ(v1(TB(TY_V_V), TB(0x00, 0x02, 0x40, 0x0B)), WASMVM_ERR_BODY_END);
    /* else outside an if */
    CHECK_EQ(v1(TB(TY_V_V), TB(0x00, 0x02, 0x40, 0x05, 0x0B, 0x0B)), WASMVM_ERR_INVALID);
    /* loop label takes the loop parameters (none): br 0 with nothing */
    CHECK_EQ(v1(TB(TY_V_I), TB(0x00, 0x03, 0x7F, 0x0C, 0x00, 0x0B, 0x0B)), WASMVM_OK);
}

static void validate_branches(void)
{
    /* br 1 out of a block to the function: needs the i32 result */
    CHECK_EQ(v1(TB(TY_V_I), TB(0x00, 0x02, 0x40, 0x41, 0x07, 0x0C, 0x01, 0x0B, 0x41, 0x00,
                               0x0B)),
             WASMVM_OK);
    /* br 2: no such label */
    CHECK_EQ(v1(TB(TY_V_V), TB(0x00, 0x02, 0x40, 0x0C, 0x02, 0x0B, 0x0B)), WASMVM_ERR_INDEX);
    /* br_if needs an i32 condition */
    CHECK_EQ(v1(TB(TY_V_V), TB(0x00, 0x42, 0x00, 0x0D, 0x00, 0x0B)), WASMVM_ERR_TYPE);
    /* br_table with labels of different arity: block(result i32) block br_table 0 1 */
    CHECK_EQ(v1(TB(TY_V_I), TB(0x00, 0x02, 0x7F, 0x02, 0x40, 0x41, 0x00, 0x0E, 0x01, 0x00,
                               0x01, 0x0B, 0x41, 0x00, 0x0B, 0x0B)),
             WASMVM_ERR_TYPE);
    /* code after br is unreachable: the stack is polymorphic (3.3.8.6) */
    CHECK_EQ(v1(TB(TY_V_I), TB(0x00, 0x41, 0x01, 0x0C, 0x00, 0x6A, 0x0B)), WASMVM_OK);
    /* unreachable then i64.add with nothing: valid; but its i64 is not an i32 result */
    CHECK_EQ(v1(TB(TY_V_I), TB(0x00, 0x00, 0x7C, 0x0B)), WASMVM_ERR_TYPE);
    CHECK_EQ(v1(TB(TY_V_I), TB(0x00, 0x00, 0x0B)), WASMVM_OK);
    /* br_table after unreachable: labels of (i32) take the Unknown operand */
    CHECK_EQ(v1(TB(TY_V_I), TB(0x00, 0x02, 0x7F, 0x00, 0x41, 0x00, 0x0E, 0x01, 0x00, 0x01,
                               0x0B, 0x0B)),
             WASMVM_OK);
    /* br_table with an i64 where the labels want i32 */
    CHECK_EQ(v1(TB(TY_V_I), TB(0x00, 0x02, 0x7F, 0x42, 0x00, 0x41, 0x00, 0x0E, 0x01, 0x00,
                               0x01, 0x0B, 0x0B)),
             WASMVM_ERR_TYPE);
    /* return checks the function results */
    CHECK_EQ(v1(TB(TY_V_I), TB(0x00, 0x42, 0x00, 0x0F, 0x0B)), WASMVM_ERR_TYPE);
}

static void validate_locals_globals(void)
{
    /* local index 1 of a function with only local 0 */
    CHECK_EQ(v1(TB(TY_I_I), TB(0x00, 0x20, 0x01, 0x0B)), WASMVM_ERR_INDEX);
    /* declared local i64, local.set with an i32 */
    CHECK_EQ(v1(TB(TY_V_V), TB(0x01, 0x01, 0x7E, 0x41, 0x00, 0x21, 0x00, 0x0B)),
             WASMVM_ERR_TYPE);
    /* global.set of an immutable global */
    {
        TFunc f = {0, TB(0x00, 0x41, 0x00, 0x24, 0x00, 0x0B)};
        TModSpec s = {0};

        s.types = TB(TY_V_V);
        s.funcs = &f;
        s.func_count = 1;
        s.globals = TB(0x01, 0x7F, 0x00, 0x41, 0x00, 0x0B);
        CHECK_EQ(tvalidate(&s), WASMVM_ERR_INVALID);
        s.globals = TB(0x01, 0x7F, 0x01, 0x41, 0x00, 0x0B);
        CHECK_EQ(tvalidate(&s), WASMVM_OK);
        /* constant expression of the wrong type */
        s.globals = TB(0x01, 0x7F, 0x01, 0x42, 0x00, 0x0B);
        CHECK_EQ(tvalidate(&s), WASMVM_ERR_TYPE);
        /* global.get in an initialiser may only name an imported global */
        s.globals = TB(0x02, 0x7F, 0x01, 0x41, 0x00, 0x0B, 0x7F, 0x00, 0x23, 0x00, 0x0B);
        CHECK_EQ(tvalidate(&s), WASMVM_ERR_INDEX);
        /* the offset of a data segment sees only imported globals too
         * (spec 3.4.10: data and elem are validated under C') */
        s.globals = TB(0x01, 0x7F, 0x00, 0x41, 0x00, 0x0B);
        s.memories = TB(0x01, 0x00, 0x01);
        s.datas = TB(0x01, 0x00, 0x23, 0x00, 0x0B, 0x01, 'a');
        CHECK_EQ(tvalidate(&s), WASMVM_ERR_INDEX);
        /* the same for an element segment offset */
        s.datas = (TBytes){0};
        s.memories = (TBytes){0};
        s.tables = TB(0x01, 0x70, 0x00, 0x01);
        s.elems = TB(0x01, 0x00, 0x23, 0x00, 0x0B, 0x01, 0x00);
        CHECK_EQ(tvalidate(&s), WASMVM_ERR_INDEX);
    }
}

static void validate_memory(void)
{
    /* i32.load without a memory */
    CHECK_EQ(v1(TB(TY_V_I), TB(0x00, 0x41, 0x00, 0x28, 0x02, 0x00, 0x0B)), WASMVM_ERR_INDEX);
    CHECK_EQ(v1mem(TB(TY_V_I), TB(0x00, 0x41, 0x00, 0x28, 0x02, 0x00, 0x0B)), WASMVM_OK);
    /* alignment 2^3 is more than the natural 4 bytes of i32.load (3.3.7) */
    CHECK_EQ(v1mem(TB(TY_V_I), TB(0x00, 0x41, 0x00, 0x28, 0x03, 0x00, 0x0B)),
             WASMVM_ERR_INVALID);
    /* alignment exponent 32 and 64: refused while decoding (malformed), as
     * the 2.0 spec test suite requires; the 2.0 text would read them and
     * refuse them as invalid (BUGS.md B1, owner decision 2026-12-04) */
    CHECK_EQ(v1mem(TB(TY_V_I), TB(0x00, 0x41, 0x00, 0x28, 0x20, 0x00, 0x0B)),
             WASMVM_ERR_BAD_MEMARG);
    CHECK_EQ(v1mem(TB(TY_V_I), TB(0x00, 0x41, 0x00, 0x28, 0x40, 0x00, 0x0B)),
             WASMVM_ERR_BAD_MEMARG);
    /* exponent 31 still decodes and is invalid (too large for i32.load) */
    CHECK_EQ(v1mem(TB(TY_V_I), TB(0x00, 0x41, 0x00, 0x28, 0x1F, 0x00, 0x0B)),
             WASMVM_ERR_INVALID);
    /* memory.size and memory.grow */
    CHECK_EQ(v1mem(TB(TY_V_I), TB(0x00, 0x41, 0x01, 0x40, 0x00, 0x1A, 0x3F, 0x00, 0x0B)),
             WASMVM_OK);
    /* data.drop without a data count section: spec 5.5.16 makes the module
     * malformed (the binary format rule), so a decode code */
    CHECK_EQ(v1mem(TB(TY_V_V), TB(0x00, 0xFC, 0x09, 0x00, 0x0B)), WASMVM_ERR_DATA_COUNT);
    /* memory above 65536 pages */
    {
        TModSpec s = {0};

        s.memories = TB(0x01, 0x00, 0x81, 0x80, 0x04);
        CHECK_EQ(tvalidate(&s), WASMVM_ERR_INVALID);
        s.memories = TB(0x01, 0x01, 0x02, 0x01); /* min 2 above max 1 */
        CHECK_EQ(tvalidate(&s), WASMVM_ERR_INVALID);
    }
}

static void validate_calls_refs(void)
{
    /* call 0 from function 1: function 0 is (i32) -> (i32) */
    {
        TFunc f[2] = {{0, TB(0x00, 0x20, 0x00, 0x0B)},
                      {1, TB(0x00, 0x42, 0x00, 0x10, 0x00, 0x1A, 0x0B)}};
        TModSpec s = {0};

        s.types = TB(0x02, 0x60, 0x01, 0x7F, 0x01, 0x7F, 0x60, 0x00, 0x00);
        s.funcs = f;
        s.func_count = 2;
        CHECK_EQ(tvalidate(&s), WASMVM_ERR_TYPE); /* i64 given for an i32 */
        f[1].body = TB(0x00, 0x41, 0x00, 0x10, 0x00, 0x1A, 0x0B);
        CHECK_EQ(tvalidate(&s), WASMVM_OK);
        f[1].body = TB(0x00, 0x41, 0x00, 0x10, 0x05, 0x1A, 0x0B);
        CHECK_EQ(tvalidate(&s), WASMVM_ERR_INDEX);
    }
    /* ref.func 0 is valid only if function 0 is declared in C.refs (3.4.10) */
    {
        TFunc f = {0, TB(0x00, 0xD2, 0x00, 0x1A, 0x0B)};
        TModSpec s = {0};

        s.types = TB(TY_V_V);
        s.funcs = &f;
        s.func_count = 1;
        CHECK_EQ(tvalidate(&s), WASMVM_ERR_INVALID);
        s.exports = TB(0x01, 0x01, 'f', 0x00, 0x00);
        CHECK_EQ(tvalidate(&s), WASMVM_OK);
    }
    /* select without a type on references is invalid (3.3.4.2) */
    CHECK_EQ(v1(TB(TY_V_V), TB(0x00, 0xD0, 0x70, 0xD0, 0x70, 0x41, 0x00, 0x1B, 0x1A, 0x0B)),
             WASMVM_ERR_TYPE);
    CHECK_EQ(v1(TB(TY_V_V),
                TB(0x00, 0xD0, 0x70, 0xD0, 0x70, 0x41, 0x00, 0x1C, 0x01, 0x70, 0x1A, 0x0B)),
             WASMVM_OK);
    /* call_indirect without a table */
    CHECK_EQ(v1(TB(TY_V_V), TB(0x00, 0x41, 0x00, 0x11, 0x00, 0x00, 0x0B)), WASMVM_ERR_INDEX);
}

static void validate_module_rules(void)
{
    TFunc f = {1, TB(0x00, 0x0B)};
    TModSpec s = {0};

    /* start function must be () -> () (3.4.7) */
    s.types = TB(0x02, 0x60, 0x00, 0x00, 0x60, 0x01, 0x7F, 0x00);
    s.funcs = &f;
    s.func_count = 1;
    s.start = TB(0x00);
    CHECK_EQ(tvalidate(&s), WASMVM_ERR_TYPE);
    /* export names must differ (3.4.10) */
    s.start = (TBytes){0};
    s.exports = TB(0x02, 0x01, 'a', 0x00, 0x00, 0x01, 'a', 0x00, 0x00);
    CHECK_EQ(tvalidate(&s), WASMVM_ERR_INVALID);
    s.exports = TB(0x01, 0x01, 'a', 0x00, 0x01); /* function 1 does not exist */
    CHECK_EQ(tvalidate(&s), WASMVM_ERR_INDEX);
    /* function type index out of range */
    s.exports = (TBytes){0};
    f.type = 7;
    CHECK_EQ(tvalidate(&s), WASMVM_ERR_INDEX);
    /* unknown opcode 0xFF in a body */
    f.type = 0;
    f.body = TB(0x00, 0xFF, 0x0B);
    CHECK_EQ(tvalidate(&s), WASMVM_ERR_BAD_OPCODE);
    /* v128.const then drop is valid (SIMD, spec 3.3.3) */
    f.body = TB(0x00, 0xFD, 0x0C, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x1A, 0x0B);
    CHECK_EQ(tvalidate(&s), WASMVM_OK);
    /* an end inside the body before the last byte (bytes after the function end) */
    f.body = TB(0x00, 0x0B, 0x01, 0x0B);
    CHECK_EQ(tvalidate(&s), WASMVM_ERR_BODY_END);
}

const TestCase g_validate_tests[] = {
    {"validate_unreachable_select", validate_unreachable_select},
    {"validate_simple_ok", validate_simple_ok},
    {"validate_operand_types", validate_operand_types},
    {"validate_blocks", validate_blocks},
    {"validate_branches", validate_branches},
    {"validate_locals_globals", validate_locals_globals},
    {"validate_memory", validate_memory},
    {"validate_calls_refs", validate_calls_refs},
    {"validate_module_rules", validate_module_rules},
};
const size_t g_validate_test_count = sizeof g_validate_tests / sizeof g_validate_tests[0];
