/*
 * test_build.c - build and run small WebAssembly modules for the tests.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 */
#include "test_build.h"

#include <string.h>

#include "test_util.h"

typedef struct
{
    uint8_t *p;
    size_t n;
    size_t cap;
    int bad;
} Out;

static void put(Out *o, const uint8_t *b, size_t n)
{
    if (o->bad || o->n + n > o->cap)
    {
        o->bad = 1;
        return;
    }
    if (n > 0)
    {
        memcpy(o->p + o->n, b, n);
    }
    o->n += n;
}

/* Unsigned LEB128 (spec 5.2.2). */
static void put_u32(Out *o, uint32_t v)
{
    do
    {
        uint8_t byte = (uint8_t)(v & 0x7Fu);

        v >>= 7;
        if (v != 0)
        {
            byte |= 0x80u;
        }
        put(o, &byte, 1);
    } while (v != 0);
}

static void put_section(Out *o, uint8_t id, TBytes c)
{
    if (c.n == 0)
    {
        return;
    }
    put(o, &id, 1);
    put_u32(o, (uint32_t)c.n);
    put(o, c.b, c.n);
}

/* Function section (spec 5.5.6) and code section (5.5.13) from the list. */
static void put_funcs(Out *o, const TModSpec *s, int code)
{
    uint8_t tmp[8192];
    Out c = {tmp, 0, sizeof tmp, 0};
    uint32_t i;

    if (s->func_count == 0)
    {
        return;
    }
    put_u32(&c, s->func_count);
    for (i = 0; i < s->func_count; i++)
    {
        if (code)
        {
            put_u32(&c, (uint32_t)s->funcs[i].body.n);
            put(&c, s->funcs[i].body.b, s->funcs[i].body.n);
        }
        else
        {
            put_u32(&c, s->funcs[i].type);
        }
    }
    if (c.bad)
    {
        o->bad = 1;
        return;
    }
    put_section(o, code ? 10 : 3, (TBytes){tmp, c.n});
}

size_t tbuild(const TModSpec *s, uint8_t *out, size_t cap)
{
    static const uint8_t header[] = {0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00};
    Out o = {out, 0, cap, 0};

    put(&o, header, sizeof header);
    put_section(&o, 1, s->types);
    put_section(&o, 2, s->imports);
    put_funcs(&o, s, 0);
    put_section(&o, 4, s->tables);
    put_section(&o, 5, s->memories);
    put_section(&o, 6, s->globals);
    put_section(&o, 7, s->exports);
    put_section(&o, 8, s->start);
    put_section(&o, 9, s->elems);
    put_section(&o, 12, s->datacount);
    put_funcs(&o, s, 1);
    put_section(&o, 11, s->datas);
    return o.bad ? 0 : o.n;
}

int tvalidate(const TModSpec *spec)
{
    uint8_t buf[16384];
    WasmvmModule m;
    size_t n = tbuild(spec, buf, sizeof buf);
    int rc;

    if (n == 0)
    {
        return WASMVM_ERR_ARG;
    }
    rc = wasmvm_module_decode(buf, n, &m, NULL);
    if (rc == WASMVM_OK)
    {
        rc = wasmvm_module_validate(&m, NULL);
    }
    wasmvm_module_free(&m);
    return rc;
}

int topen(TInst *t, const TModSpec *spec, const WasmvmHostTable *host, const WasmvmConfig *cfg)
{
    int rc;

    memset(&t->mod, 0, sizeof t->mod);
    t->inst = NULL;
    t->size = tbuild(spec, t->bytes, sizeof t->bytes);
    if (t->size == 0)
    {
        return WASMVM_ERR_ARG;
    }
    rc = wasmvm_module_decode(t->bytes, t->size, &t->mod, &t->err);
    if (rc == WASMVM_OK)
    {
        rc = wasmvm_module_validate(&t->mod, &t->err);
    }
    if (rc == WASMVM_OK)
    {
        rc = wasmvm_instance_new(&t->mod, host, cfg, &t->inst, &t->err);
    }
    return rc;
}

void tclose(TInst *t)
{
    wasmvm_instance_free(t->inst);
    t->inst = NULL;
    wasmvm_module_free(&t->mod);
}

int tcall(WasmvmInstance *inst, uint32_t func, const uint64_t *args, uint32_t argc,
          uint64_t budget, uint64_t *res, uint32_t *nres, uint64_t *steps)
{
    uint64_t count = 0;
    int st;
    int rc = wasmvm_call(inst, func, args, argc);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    do
    {
        st = wasmvm_run(inst, budget);
        count++;
    } while (st == WASMVM_RUN_BUDGET && count < 100000000u);
    if (steps != NULL)
    {
        *steps = count;
    }
    if (st == WASMVM_RUN_DONE && res != NULL)
    {
        uint32_t n = 0;
        const uint64_t *r = wasmvm_results(inst, &n);
        uint32_t i;

        for (i = 0; i < n && i < 8; i++)
        {
            res[i] = r[i];
        }
        if (nres != NULL)
        {
            *nres = n;
        }
    }
    return st;
}

int tsame(const TModSpec *spec, uint32_t func, const uint64_t *args, uint32_t argc,
          uint64_t *res, int *trap)
{
    TInst a;
    TInst b;
    uint64_t ra[8] = {0};
    uint64_t rb[8] = {0};
    uint32_t na = 0;
    uint32_t nb = 0;
    uint64_t steps = 0;
    int sa = -100;
    int sb = -101;
    uint32_t i;

    memset(&a.mod, 0, sizeof a.mod);
    memset(&b.mod, 0, sizeof b.mod);
    a.inst = NULL;
    b.inst = NULL;
    if (CHECK_EQ(topen(&a, spec, NULL, NULL), WASMVM_OK) &&
        CHECK_EQ(topen(&b, spec, NULL, NULL), WASMVM_OK))
    {
        sa = tcall(a.inst, func, args, argc, UINT64_MAX, ra, &na, NULL);
        sb = tcall(b.inst, func, args, argc, 1, rb, &nb, &steps);
        CHECK_EQ(sa, sb);
        CHECK_EQ(na, nb);
        CHECK_EQ(wasmvm_trap_code(a.inst), wasmvm_trap_code(b.inst));
        if (trap != NULL)
        {
            *trap = wasmvm_trap_code(a.inst);
        }
        CHECK(steps >= 1);
        for (i = 0; i < na && i < 8; i++)
        {
            CHECK_EQ(ra[i], rb[i]);
            if (res != NULL)
            {
                res[i] = ra[i];
            }
        }
    }
    tclose(&a);
    tclose(&b);
    return sa;
}

uint64_t tf32(float f)
{
    uint32_t u;

    memcpy(&u, &f, 4);
    return u;
}

uint64_t tf64(double d)
{
    uint64_t u;

    memcpy(&u, &d, 8);
    return u;
}

float tasf32(uint64_t v)
{
    uint32_t u = (uint32_t)v;
    float f;

    memcpy(&f, &u, 4);
    return f;
}

double tasf64(uint64_t v)
{
    double d;

    memcpy(&d, &v, 8);
    return d;
}
