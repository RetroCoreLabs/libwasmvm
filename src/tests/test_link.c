/*
 * test_link.c - imports of functions, tables, memories and globals from
 * another instance (spec 2.0 section 4.5.4 "Instantiation" with external
 * values of a module instance; import subtyping 3.2.8).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * Module A defines and exports a function, a table, a memory and a mutable
 * global. Module B imports all four. Every change made through B must be
 * seen through A and the other way round, because an import is the same
 * instance, not a copy (spec 4.2.3 store, 4.5.3 allocation).
 * Every call runs with budget 1 per wasmvm_run, so a call that goes from one
 * instance into the other is also paused and resumed at every instruction.
 */
#include <stdint.h>

#include "wasmvm/wasmvm_engine.h"
#include "test_build.h"
#include "test_util.h"

#define DONE WASMVM_RUN_DONE

/* A: f0 () -> 7; f1 readm: i32.load [0]; f2 getg: global 0; f3 call1:
 * call_indirect type 0 through table slot 1. Table 2 funcref with f0 at
 * slot 0, memory 1 page, global mut i32 = 5. */
static const TFunc k_a_funcs[4] = {
    {0, TB(0x00, 0x41, 0x07, 0x0B)},
    {0, TB(0x00, 0x41, 0x00, 0x28, 0x02, 0x00, 0x0B)},
    {0, TB(0x00, 0x23, 0x00, 0x0B)},
    {0, TB(0x00, 0x41, 0x01, 0x11, 0x00, 0x00, 0x0B)},
};

static const uint8_t k_a_types[] = {0x01, 0x60, 0x00, 0x01, 0x7F};
static const uint8_t k_a_tables[] = {0x01, 0x70, 0x00, 0x02};
static const uint8_t k_a_memories[] = {0x01, 0x00, 0x01};
static const uint8_t k_a_globals[] = {0x01, 0x7F, 0x01, 0x41, 0x05, 0x0B};
static const uint8_t k_a_exports[] = {
    0x07, 0x01, 'f', 0x00, 0x00, 0x01, 't', 0x01, 0x00, 0x01, 'm', 0x02, 0x00, 0x01, 'g',
    0x03, 0x00, 0x05, 'r',  'e',  'a',  'd', 'm',  0x00, 0x01, 0x04, 'g', 'e',  't',  'g',
    0x00, 0x02, 0x05, 'c',  'a',  'l',  'l', '1',  0x00, 0x03};
static const uint8_t k_a_elems[] = {0x01, 0x00, 0x41, 0x00, 0x0B, 0x01, 0x00};

/* Section bytes live in static arrays: a TB() literal inside the builder
 * would end with the builder's block. */
static void spec_a(TModSpec *s)
{
    *s = (TModSpec){0};
    s->types = (TBytes){k_a_types, sizeof k_a_types};
    s->funcs = k_a_funcs;
    s->func_count = 4;
    s->tables = (TBytes){k_a_tables, sizeof k_a_tables};
    s->memories = (TBytes){k_a_memories, sizeof k_a_memories};
    s->globals = (TBytes){k_a_globals, sizeof k_a_globals};
    s->exports = (TBytes){k_a_exports, sizeof k_a_exports};
    s->elems = (TBytes){k_a_elems, sizeof k_a_elems};
}

/* B imports a.f (func 0), a.t, a.m, a.g. f1 store: [0] = 1234; f2 setg:
 * global 0 = 99; f3 ci0: call_indirect slot 0; f4 callf: call 0; f5 put:
 * table slot 1 = ref.func 4. Each returns an i32. */
static const TFunc k_b_funcs[5] = {
    {0, TB(0x00, 0x41, 0x00, 0x41, 0xD2, 0x09, 0x36, 0x02, 0x00, 0x41, 0x00, 0x0B)},
    {0, TB(0x00, 0x41, 0xE3, 0x00, 0x24, 0x00, 0x41, 0x00, 0x0B)},
    {0, TB(0x00, 0x41, 0x00, 0x11, 0x00, 0x00, 0x0B)},
    {0, TB(0x00, 0x10, 0x00, 0x0B)},
    {0, TB(0x00, 0x41, 0x01, 0xD2, 0x04, 0x26, 0x00, 0x41, 0x00, 0x0B)},
};

static const uint8_t k_b_types[] = {0x01, 0x60, 0x00, 0x01, 0x7F};
static const uint8_t k_b_imports[] = {
    0x04, 0x01, 'a', 0x01, 'f', 0x00, 0x00, 0x01, 'a', 0x01, 't', 0x01, 0x70, 0x00, 0x02,
    0x01, 'a', 0x01, 'm', 0x02, 0x00, 0x01, 0x01, 'a', 0x01, 'g', 0x03, 0x7F, 0x01};
static const uint8_t k_b_elems[] = {0x01, 0x03, 0x00, 0x01, 0x04};

static void spec_b(TModSpec *s)
{
    *s = (TModSpec){0};
    s->types = (TBytes){k_b_types, sizeof k_b_types};
    s->imports = (TBytes){k_b_imports, sizeof k_b_imports};
    s->funcs = k_b_funcs;
    s->func_count = 5;
    s->elems = (TBytes){k_b_elems, sizeof k_b_elems}; /* declarative: ref.func 4 allowed */
}

static uint64_t call1(WasmvmInstance *inst, uint32_t func, int *status)
{
    uint64_t res[8] = {0};
    uint32_t n = 0;

    *status = tcall(inst, func, NULL, 0, 1, res, &n, NULL);
    return res[0];
}

static void link_shared_imports(void)
{
    TModSpec sa;
    TModSpec sb;
    TInst a;
    TInst b;
    int st = 0;

    spec_a(&sa);
    spec_b(&sb);
    if (CHECK_EQ(topen(&a, &sa, NULL, NULL), WASMVM_OK))
    {
        WasmvmHostExport ex[4] = {
            {"a", "f", a.inst, WASMVM_KIND_FUNC, 0},
            {"a", "t", a.inst, WASMVM_KIND_TABLE, 0},
            {"a", "m", a.inst, WASMVM_KIND_MEMORY, 0},
            {"a", "g", a.inst, WASMVM_KIND_GLOBAL, 0},
        };
        WasmvmHostTable host = {0};

        host.exports = ex;
        host.export_count = 4;
        if (CHECK_EQ(topen(&b, &sb, &host, NULL), WASMVM_OK))
        {
            /* the memory is shared: B stores, A loads */
            (void)call1(b.inst, 1, &st);
            CHECK_EQ(st, DONE);
            CHECK_EQ(call1(a.inst, 1, &st), 1234u);
            /* the mutable global is one cell: B sets, A reads */
            (void)call1(b.inst, 2, &st);
            CHECK_EQ(call1(a.inst, 2, &st), 99u);
            /* call_indirect in B through A's table reaches A's function */
            CHECK_EQ(call1(b.inst, 3, &st), 7u);
            CHECK_EQ(st, DONE);
            /* calling the imported function runs A's code */
            CHECK_EQ(call1(b.inst, 4, &st), 7u);
            CHECK_EQ(st, DONE);
            /* B puts its own function in the shared table; A calls it, and
             * it calls back into A: 7 */
            (void)call1(b.inst, 5, &st);
            CHECK_EQ(call1(a.inst, 3, &st), 7u);
            CHECK_EQ(st, DONE);
        }
        tclose(&b);
    }
    tclose(&a);
}

static void link_failed_instance_stays(void)
{
    /* D imports a.t; segment 1 puts D's function (returns 9) into slot 1,
     * segment 2 is out of bounds, so instantiation traps (spec 4.5.4). The
     * write of segment 1 stays in the shared table, and the function it
     * names must stay callable: the instance is handed back with the trap. */
    TFunc fd = {0, TB(0x00, 0x41, 0x09, 0x0B)};
    TModSpec sa;
    TModSpec sd = {0};
    TInst a;
    TInst d;
    int st = 0;

    spec_a(&sa);
    sd.types = TB(0x01, 0x60, 0x00, 0x01, 0x7F);
    sd.imports = TB(0x01, 0x01, 'a', 0x01, 't', 0x01, 0x70, 0x00, 0x02);
    sd.funcs = &fd;
    sd.func_count = 1;
    sd.elems = TB(0x02, 0x00, 0x41, 0x01, 0x0B, 0x01, 0x00, 0x00, 0x41, 0x05, 0x0B, 0x01, 0x00);
    if (CHECK_EQ(topen(&a, &sa, NULL, NULL), WASMVM_OK))
    {
        WasmvmHostExport ex[1] = {{"a", "t", a.inst, WASMVM_KIND_TABLE, 0}};
        WasmvmHostTable host = {0};

        host.exports = ex;
        host.export_count = 1;
        CHECK_EQ(topen(&d, &sd, &host, NULL), WASMVM_ERR_TRAP);
        CHECK(d.inst != NULL);
        CHECK_EQ(call1(a.inst, 3, &st), 9u);
        CHECK_EQ(st, DONE);
        tclose(&d);
    }
    tclose(&a);
}

static void link_import_matching(void)
{
    TModSpec sa;
    TModSpec sc = {0};
    TInst a;
    TInst c;

    spec_a(&sa);
    if (CHECK_EQ(topen(&a, &sa, NULL, NULL), WASMVM_OK))
    {
        WasmvmHostExport ex[3] = {
            {"a", "t", a.inst, WASMVM_KIND_TABLE, 0},
            {"a", "m", a.inst, WASMVM_KIND_MEMORY, 0},
            {"a", "g", a.inst, WASMVM_KIND_GLOBAL, 0},
        };
        WasmvmHostTable host = {0};

        host.exports = ex;
        host.export_count = 3;
        /* the table has 2 entries; an import asking for at least 3 does not
         * match (limits rule, spec 3.2.8) */
        sc.imports = TB(0x01, 0x01, 'a', 0x01, 't', 0x01, 0x70, 0x00, 0x03);
        CHECK_EQ(topen(&c, &sc, &host, NULL), WASMVM_ERR_IMPORT);
        tclose(&c);
        /* at least 1 entry and no max: matches */
        sc.imports = TB(0x01, 0x01, 'a', 0x01, 't', 0x01, 0x70, 0x00, 0x01);
        CHECK_EQ(topen(&c, &sc, &host, NULL), WASMVM_OK);
        tclose(&c);
        /* the memory has no max; an import with a max does not match */
        sc.imports = TB(0x01, 0x01, 'a', 0x01, 'm', 0x02, 0x01, 0x01, 0x02);
        CHECK_EQ(topen(&c, &sc, &host, NULL), WASMVM_ERR_IMPORT);
        tclose(&c);
        /* externref table for a funcref table: types differ */
        sc.imports = TB(0x01, 0x01, 'a', 0x01, 't', 0x01, 0x6F, 0x00, 0x01);
        CHECK_EQ(topen(&c, &sc, &host, NULL), WASMVM_ERR_IMPORT);
        tclose(&c);
        /* an immutable import of a mutable global does not match */
        sc.imports = TB(0x01, 0x01, 'a', 0x01, 'g', 0x03, 0x7F, 0x00);
        CHECK_EQ(topen(&c, &sc, &host, NULL), WASMVM_ERR_IMPORT);
        tclose(&c);
        /* an export asked for as the wrong kind does not match */
        sc.imports = TB(0x01, 0x01, 'a', 0x01, 'g', 0x02, 0x00, 0x01);
        CHECK_EQ(topen(&c, &sc, &host, NULL), WASMVM_ERR_IMPORT);
        tclose(&c);
    }
    tclose(&a);
}

const TestCase g_link_tests[] = {
    {"link_shared_imports", link_shared_imports},
    {"link_import_matching", link_import_matching},
    {"link_failed_instance_stays", link_failed_instance_stays},
};
const size_t g_link_test_count = sizeof g_link_tests / sizeof g_link_tests[0];
