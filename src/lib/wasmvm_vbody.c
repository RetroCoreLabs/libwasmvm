/*
 * wasmvm_vbody.c - validation of one function body (spec 2.0 section 3.3
 * "Instructions" and the appendix "Validation Algorithm").
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * The algorithm keeps an operand stack of value types and a control stack
 * of open blocks, exactly as the spec appendix describes. Type code 0
 * stands for "Unknown": a value popped from a stack made polymorphic by
 * unreachable, br, br_table or return (spec 3.3.8.6 and the appendix).
 *
 * While checking, it records for every block and if the position of its
 * else and end (WasmvmCtl), and the largest operand height and block depth,
 * so the interpreter never scans forward and can check its stack limits
 * once per call.
 */
#include <stdlib.h>
#include <string.h>

#include "wasmvm_engine_internal.h"

#define T_UNKNOWN 0u
#define NO_CTL UINT32_MAX

/* One open block on the control stack (appendix: ctrl_frame). */
typedef struct
{
    uint8_t op; /* 0x02 block, 0x03 loop, 0x04 if, 0x05 else, 0 function */
    uint32_t np;
    uint32_t nr;
    const uint8_t *params;
    const uint8_t *results;
    uint32_t height;
    bool unreachable;
    uint32_t ctl; /* index into the side table, NO_CTL for loop and function */
} VCtrl;

typedef struct
{
    const WasmvmModule *m;
    const struct WasmvmMeta *mt;
    const bool *refs;
    WasmvmError *err;
    WasmvmReader r;
    size_t at; /* offset of the instruction being checked */
    uint8_t *vals;
    uint32_t nvals;
    uint32_t capvals;
    VCtrl *ctrls;
    uint32_t nctrl;
    uint32_t capctrl;
    WasmvmFuncMeta *out;
    uint32_t capctl;
} V;

/* Storage for one-value block types (spec 5.4.1: a block type may be a
 * single value type). */
static const uint8_t s_one[] = {WASMVM_I32, WASMVM_I64, WASMVM_F32, WASMVM_F64, WASMVM_V128,
                                WASMVM_FUNCREF, WASMVM_EXTERNREF};

static int vfail(V *v, int code)
{
    if (v->err != NULL)
    {
        v->err->code = (WasmvmResult)code;
        v->err->offset = v->at;
        v->err->section_id = 10;
    }
    return code;
}

/* Grow a stack array by doubling. Returns 0 or WASMVM_ERR_NOMEM. */
static int grow(void **arr, uint32_t *cap, size_t size)
{
    uint32_t ncap = (*cap == 0) ? 16u : *cap * 2u;
    void *p;

    if (ncap < *cap)
    {
        return WASMVM_ERR_NOMEM;
    }
    p = realloc(*arr, (size_t)ncap * size);
    if (p == NULL)
    {
        return WASMVM_ERR_NOMEM;
    }
    *arr = p;
    *cap = ncap;
    return WASMVM_OK;
}

static int push(V *v, uint8_t t)
{
    if (v->nvals == v->capvals &&
        grow((void **)&v->vals, &v->capvals, sizeof v->vals[0]) != WASMVM_OK)
    {
        return vfail(v, WASMVM_ERR_NOMEM);
    }
    v->vals[v->nvals++] = t;
    if (v->nvals > v->out->max_height)
    {
        v->out->max_height = v->nvals;
    }
    return WASMVM_OK;
}

/* Pop one value, expecting `want` (T_UNKNOWN: any). *got may be NULL. */
static int pop(V *v, uint8_t want, uint8_t *got)
{
    const VCtrl *c = &v->ctrls[v->nctrl - 1];
    uint8_t t;

    if (v->nvals == c->height)
    {
        if (!c->unreachable)
        {
            return vfail(v, WASMVM_ERR_TYPE); /* operand stack underflow */
        }
        t = T_UNKNOWN;
    }
    else
    {
        t = v->vals[--v->nvals];
    }
    if (want != T_UNKNOWN && t != T_UNKNOWN && t != want)
    {
        return vfail(v, WASMVM_ERR_TYPE);
    }
    if (got != NULL)
    {
        *got = (t == T_UNKNOWN) ? want : t;
    }
    return WASMVM_OK;
}

static int pop_n(V *v, const uint8_t *types, uint32_t n)
{
    uint32_t i;

    for (i = n; i > 0; i--)
    {
        int rc = pop(v, types[i - 1], NULL);

        if (rc != WASMVM_OK)
        {
            return rc;
        }
    }
    return WASMVM_OK;
}

static int push_n(V *v, const uint8_t *types, uint32_t n)
{
    uint32_t i;

    for (i = 0; i < n; i++)
    {
        int rc = push(v, types[i]);

        if (rc != WASMVM_OK)
        {
            return rc;
        }
    }
    return WASMVM_OK;
}

/*
 * Check that the top n values have the given types without changing the
 * stack. This is the appendix step push_vals(pop_vals(types)) of br_table:
 * popping and pushing back the same values leaves the stack as it was; a
 * value below the block's height counts as Unknown when the block is
 * unreachable. The stack holds Unknown only where select on two Unknown
 * operands pushed it; such a value matches any type.
 */
static int peek_n(V *v, const uint8_t *types, uint32_t n)
{
    const VCtrl *c = &v->ctrls[v->nctrl - 1];
    uint32_t k;

    for (k = 0; k < n; k++)
    {
        uint8_t want = types[n - 1u - k];

        if (v->nvals - c->height <= k)
        {
            if (!c->unreachable)
            {
                return vfail(v, WASMVM_ERR_TYPE);
            }
            continue;
        }
        if (v->vals[v->nvals - 1u - k] != want && v->vals[v->nvals - 1u - k] != T_UNKNOWN)
        {
            return vfail(v, WASMVM_ERR_TYPE);
        }
    }
    return WASMVM_OK;
}

/* Label types of the block `depth` levels out (appendix label_types):
 * a loop's branch carries its parameters, anything else its results. */
static void label_types(const V *v, uint32_t depth, const uint8_t **types, uint32_t *n)
{
    const VCtrl *c = &v->ctrls[v->nctrl - 1 - depth];

    *types = (c->op == 0x03) ? c->params : c->results;
    *n = (c->op == 0x03) ? c->np : c->nr;
}

static void set_unreachable(V *v)
{
    VCtrl *c = &v->ctrls[v->nctrl - 1];

    v->nvals = c->height;
    c->unreachable = true;
}

static int push_ctrl(V *v, uint8_t op, const VCtrl *types, uint32_t ctl)
{
    VCtrl *c;

    if (v->nctrl == v->capctrl &&
        grow((void **)&v->ctrls, &v->capctrl, sizeof v->ctrls[0]) != WASMVM_OK)
    {
        return vfail(v, WASMVM_ERR_NOMEM);
    }
    c = &v->ctrls[v->nctrl++];
    *c = *types;
    c->op = op;
    c->height = v->nvals;
    c->unreachable = false;
    c->ctl = ctl;
    if (v->nctrl > v->out->max_depth)
    {
        v->out->max_depth = v->nctrl;
    }
    return push_n(v, c->params, c->np);
}

/* Appendix pop_ctrl: the results must be exactly on the stack. */
static int pop_ctrl(V *v, VCtrl *out)
{
    const VCtrl *c = &v->ctrls[v->nctrl - 1];
    int rc = pop_n(v, c->results, c->nr);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    if (v->nvals != c->height)
    {
        return vfail(v, WASMVM_ERR_TYPE);
    }
    *out = *c;
    v->nctrl--;
    return WASMVM_OK;
}

/* Read a block type (spec 5.4.1, 3.2.2): 0x40, a value type, or s33 index. */
static int read_blocktype(V *v, VCtrl *bt)
{
    int64_t idx = 0;
    uint8_t b;
    size_t i;

    memset(bt, 0, sizeof *bt);
    if (v->r.pos >= v->r.end)
    {
        return vfail(v, WASMVM_ERR_TRUNCATED);
    }
    b = v->r.base[v->r.pos];
    if (b == 0x40)
    {
        v->r.pos++;
        return WASMVM_OK;
    }
    for (i = 0; i < sizeof s_one; i++)
    {
        if (b == s_one[i])
        {
            v->r.pos++;
            bt->nr = 1;
            bt->results = &s_one[i];
            return WASMVM_OK;
        }
    }
    if (wasmvm_leb_s33(&v->r, &idx) != WASMVM_OK || idx < 0)
    {
        return vfail(v, WASMVM_ERR_BAD_TYPE);
    }
    if ((uint64_t)idx >= v->m->type_count)
    {
        return vfail(v, WASMVM_ERR_INDEX);
    }
    bt->np = v->m->types[idx].param_count;
    bt->params = v->m->types[idx].params;
    bt->nr = v->m->types[idx].result_count;
    bt->results = v->m->types[idx].results;
    return WASMVM_OK;
}

static int u32(V *v, uint32_t *out)
{
    if (wasmvm_leb_u32(&v->r, out) != WASMVM_OK)
    {
        return vfail(v, WASMVM_ERR_TRUNCATED);
    }
    return WASMVM_OK;
}

/* A byte that must be 0x00 (memory index in 2.0, spec 5.4.6). */
static int zero_byte(V *v)
{
    uint8_t b = 1;

    if (wasmvm_leb_byte(&v->r, &b) != WASMVM_OK)
    {
        return vfail(v, WASMVM_ERR_TRUNCATED);
    }
    return (b == 0) ? WASMVM_OK : vfail(v, WASMVM_ERR_BAD_OPCODE);
}

/* Append a side-table entry for a block or if. */
static int add_ctl(V *v, uint32_t *index)
{
    WasmvmFuncMeta *o = v->out;

    if (o->ctl_count == v->capctl &&
        grow((void **)&o->ctl, &v->capctl, sizeof o->ctl[0]) != WASMVM_OK)
    {
        return vfail(v, WASMVM_ERR_NOMEM);
    }
    o->ctl[o->ctl_count].pc = v->at;
    o->ctl[o->ctl_count].else_pc = 0;
    o->ctl[o->ctl_count].end_pc = 0;
    *index = o->ctl_count++;
    return WASMVM_OK;
}

/* block, loop, if (spec 3.3.8.3 - 3.3.8.5). */
static int v_block(V *v, uint8_t op)
{
    VCtrl bt;
    uint32_t ctl = NO_CTL;
    int rc = read_blocktype(v, &bt);

    if (rc == WASMVM_OK && op == 0x04)
    {
        rc = pop(v, WASMVM_I32, NULL);
    }
    if (rc == WASMVM_OK)
    {
        rc = pop_n(v, bt.params, bt.np);
    }
    if (rc == WASMVM_OK && op != 0x03)
    {
        rc = add_ctl(v, &ctl);
    }
    if (rc == WASMVM_OK)
    {
        rc = push_ctrl(v, op, &bt, ctl);
    }
    return rc;
}

static int v_else(V *v)
{
    VCtrl c;
    int rc;

    if (v->ctrls[v->nctrl - 1].op != 0x04)
    {
        return vfail(v, WASMVM_ERR_INVALID);
    }
    rc = pop_ctrl(v, &c);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    v->out->ctl[c.ctl].else_pc = v->at;
    return push_ctrl(v, 0x05, &c, c.ctl);
}

/* end: returns 1 when the function body is closed. */
static int v_end(V *v)
{
    VCtrl c;
    int rc = pop_ctrl(v, &c);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    /* an if without else passes its parameters through: they must equal the
     * results (spec 3.3.8.5, the else branch is empty) */
    if (c.op == 0x04 &&
        (c.np != c.nr || (c.np != 0 && memcmp(c.params, c.results, c.np) != 0)))
    {
        return vfail(v, WASMVM_ERR_TYPE);
    }
    if (c.ctl != NO_CTL)
    {
        v->out->ctl[c.ctl].end_pc = v->at;
    }
    if (v->nctrl == 0)
    {
        return 1;
    }
    return push_n(v, c.results, c.nr);
}

/* br, br_if, br_table (spec 3.3.8.6 - 3.3.8.8). */
static int v_branch(V *v, uint8_t op)
{
    const uint8_t *lt;
    uint32_t ln;
    uint32_t l = 0;
    int rc = WASMVM_OK;

    if (op == 0x0E)
    {
        uint32_t count = 0;
        uint32_t arity;
        uint32_t i;
        WasmvmReader save;

        if (u32(v, &count) != WASMVM_OK || pop(v, WASMVM_I32, NULL) != WASMVM_OK)
        {
            return v->err != NULL ? v->err->code : WASMVM_ERR_TYPE;
        }
        save = v->r;
        /* first find the default label (it comes last) to get the arity */
        for (i = 0; i <= count && rc == WASMVM_OK; i++)
        {
            rc = u32(v, &l);
        }
        if (rc != WASMVM_OK || l >= v->nctrl)
        {
            return (rc != WASMVM_OK) ? rc : vfail(v, WASMVM_ERR_INDEX);
        }
        label_types(v, l, &lt, &arity);
        v->r = save;
        for (i = 0; i < count; i++)
        {
            (void)u32(v, &l);
            if (l >= v->nctrl)
            {
                return vfail(v, WASMVM_ERR_INDEX);
            }
            label_types(v, l, &lt, &ln);
            if (ln != arity)
            {
                return vfail(v, WASMVM_ERR_TYPE);
            }
            rc = peek_n(v, lt, ln);
            if (rc != WASMVM_OK)
            {
                return rc;
            }
        }
        (void)u32(v, &l);
        label_types(v, l, &lt, &ln);
        rc = pop_n(v, lt, ln);
        set_unreachable(v);
        return rc;
    }
    if (u32(v, &l) != WASMVM_OK)
    {
        return WASMVM_ERR_TRUNCATED;
    }
    if (l >= v->nctrl)
    {
        return vfail(v, WASMVM_ERR_INDEX);
    }
    label_types(v, l, &lt, &ln);
    if (op == 0x0D)
    {
        rc = pop(v, WASMVM_I32, NULL);
        if (rc == WASMVM_OK)
        {
            rc = pop_n(v, lt, ln);
        }
        return (rc == WASMVM_OK) ? push_n(v, lt, ln) : rc;
    }
    rc = pop_n(v, lt, ln);
    set_unreachable(v);
    return rc;
}

/* call and call_indirect (spec 3.3.8.10, 3.3.8.11). */
static int v_call(V *v, uint8_t op)
{
    uint32_t x = 0;
    uint32_t t = 0;
    const WasmvmFuncType *ft;
    int rc;

    if (u32(v, &x) != WASMVM_OK || (op == 0x11 && u32(v, &t) != WASMVM_OK))
    {
        return WASMVM_ERR_TRUNCATED;
    }
    if (op == 0x10)
    {
        if (x >= v->mt->func_total)
        {
            return vfail(v, WASMVM_ERR_INDEX);
        }
        ft = &v->m->types[v->mt->func_types[x]];
    }
    else
    {
        if (t >= v->mt->table_total || x >= v->m->type_count)
        {
            return vfail(v, WASMVM_ERR_INDEX);
        }
        if (v->mt->table_types[t].reftype != WASMVM_FUNCREF)
        {
            return vfail(v, WASMVM_ERR_TYPE);
        }
        ft = &v->m->types[x];
        rc = pop(v, WASMVM_I32, NULL);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
    }
    rc = pop_n(v, ft->params, ft->param_count);
    return (rc == WASMVM_OK) ? push_n(v, ft->results, ft->result_count) : rc;
}

/* Value-type helpers. */
static bool is_num(uint8_t t)
{
    return t == WASMVM_I32 || t == WASMVM_I64 || t == WASMVM_F32 || t == WASMVM_F64;
}

static bool is_ref(uint8_t t)
{
    return t == WASMVM_FUNCREF || t == WASMVM_EXTERNREF;
}

/* drop, select, select t (spec 3.3.4). */
static int v_parametric(V *v, uint8_t op)
{
    uint8_t t1 = 0;
    uint8_t t2 = 0;
    int rc;

    if (op == 0x1A)
    {
        return pop(v, T_UNKNOWN, NULL);
    }
    if (op == 0x1C)
    {
        uint32_t n = 0;

        if (u32(v, &n) != WASMVM_OK || wasmvm_leb_byte(&v->r, &t1) != WASMVM_OK)
        {
            return vfail(v, WASMVM_ERR_TRUNCATED);
        }
        if (n != 1)
        {
            return vfail(v, WASMVM_ERR_INVALID);
        }
        if (!is_num(t1) && !is_ref(t1) && t1 != WASMVM_V128)
        {
            return vfail(v, WASMVM_ERR_BAD_TYPE);
        }
        rc = pop(v, WASMVM_I32, NULL);
        rc = (rc == WASMVM_OK) ? pop(v, t1, NULL) : rc;
        rc = (rc == WASMVM_OK) ? pop(v, t1, NULL) : rc;
        return (rc == WASMVM_OK) ? push(v, t1) : rc;
    }
    rc = pop(v, WASMVM_I32, NULL);
    rc = (rc == WASMVM_OK) ? pop(v, T_UNKNOWN, &t1) : rc;
    rc = (rc == WASMVM_OK) ? pop(v, T_UNKNOWN, &t2) : rc;
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    /* untyped select only on numbers and vectors (spec 3.3.4 select: t is a
     * numtype or a vectype) */
    if ((t1 != T_UNKNOWN && !is_num(t1) && t1 != WASMVM_V128) ||
        (t2 != T_UNKNOWN && !is_num(t2) && t2 != WASMVM_V128) ||
        (t1 != T_UNKNOWN && t2 != T_UNKNOWN && t1 != t2))
    {
        return vfail(v, WASMVM_ERR_TYPE);
    }
    /* appendix algorithm: push t1 when known, else t2 - which may be
     * Unknown, and an Unknown value is still a value on the stack */
    t1 = (t1 == T_UNKNOWN) ? t2 : t1;
    return push(v, t1);
}

/* local.get/set/tee, global.get/set (spec 3.3.5). */
static int v_variable(V *v, uint8_t op)
{
    uint32_t x = 0;
    uint8_t t;
    int rc;

    if (u32(v, &x) != WASMVM_OK)
    {
        return WASMVM_ERR_TRUNCATED;
    }
    if (op <= 0x22)
    {
        if (x >= v->out->local_count)
        {
            return vfail(v, WASMVM_ERR_INDEX);
        }
        t = v->out->local_types[x];
        if (op == 0x20)
        {
            return push(v, t);
        }
        rc = pop(v, t, NULL);
        return (rc == WASMVM_OK && op == 0x22) ? push(v, t) : rc;
    }
    if (x >= v->mt->global_total)
    {
        return vfail(v, WASMVM_ERR_INDEX);
    }
    t = v->mt->global_types[x].valtype;
    if (op == 0x23)
    {
        return push(v, t);
    }
    if (!v->mt->global_types[x].is_mutable)
    {
        return vfail(v, WASMVM_ERR_INVALID);
    }
    return pop(v, t, NULL);
}

/*
 * Loads 0x28-0x35 and stores 0x36-0x3E (spec 3.3.7): value type and the
 * natural alignment (log2 of the access size). The memarg alignment must
 * not be larger than the natural one.
 */
static int v_memory(V *v, uint8_t op)
{
    static const uint8_t type[23] = {
        WASMVM_I32, WASMVM_I64, WASMVM_F32, WASMVM_F64, WASMVM_I32, WASMVM_I32, WASMVM_I32, WASMVM_I32,
        WASMVM_I64, WASMVM_I64, WASMVM_I64, WASMVM_I64, WASMVM_I64, WASMVM_I64, WASMVM_I32, WASMVM_I64,
        WASMVM_F32, WASMVM_F64, WASMVM_I32, WASMVM_I32, WASMVM_I64, WASMVM_I64, WASMVM_I64};
    static const uint8_t natural[23] = {2, 3, 2, 3, 0, 0, 1, 1, 0, 0, 1, 1, 2, 2,
                                        2, 3, 2, 3, 0, 1, 0, 1, 2};
    uint32_t align = 0;
    uint32_t offset = 0;
    unsigned k = (unsigned)(op - 0x28u);
    int rc;

    if (u32(v, &align) != WASMVM_OK || u32(v, &offset) != WASMVM_OK)
    {
        return WASMVM_ERR_TRUNCATED;
    }
    /* An alignment exponent of 32 or more is refused as a decode error.
     * The 2.0 text (5.4.6) reads memarg as two plain u32 and leaves the
     * size to validation (3.3.7); the 2.0 test suite (align.wast, "malformed
     * memop flags") makes it malformed. libwasmvm follows the suite (owner
     * decision 2026-12-04, BUGS.md B1). */
    if (align >= 32u)
    {
        return vfail(v, WASMVM_ERR_BAD_MEMARG);
    }
    if (v->mt->memory_total == 0)
    {
        return vfail(v, WASMVM_ERR_INDEX);
    }
    if (align > natural[k])
    {
        return vfail(v, WASMVM_ERR_INVALID);
    }
    if (op <= 0x35)
    {
        rc = pop(v, WASMVM_I32, NULL);
        return (rc == WASMVM_OK) ? push(v, type[k]) : rc;
    }
    rc = pop(v, type[k], NULL);
    return (rc == WASMVM_OK) ? pop(v, WASMVM_I32, NULL) : rc;
}

/*
 * Numeric signature of opcodes 0x45-0xC4 (spec 3.3.1, 5.4.7): operand
 * count, operand type and result type.
 */
static int num_sig(uint8_t op, uint8_t *in, uint8_t *outt)
{
    /* ranges: first opcode, last opcode, operands, operand type, result */
    static const uint8_t ranges[][5] = {
        {0x45, 0x45, 1, WASMVM_I32, WASMVM_I32}, {0x46, 0x4F, 2, WASMVM_I32, WASMVM_I32},
        {0x50, 0x50, 1, WASMVM_I64, WASMVM_I32}, {0x51, 0x5A, 2, WASMVM_I64, WASMVM_I32},
        {0x5B, 0x60, 2, WASMVM_F32, WASMVM_I32}, {0x61, 0x66, 2, WASMVM_F64, WASMVM_I32},
        {0x67, 0x69, 1, WASMVM_I32, WASMVM_I32}, {0x6A, 0x78, 2, WASMVM_I32, WASMVM_I32},
        {0x79, 0x7B, 1, WASMVM_I64, WASMVM_I64}, {0x7C, 0x8A, 2, WASMVM_I64, WASMVM_I64},
        {0x8B, 0x91, 1, WASMVM_F32, WASMVM_F32}, {0x92, 0x98, 2, WASMVM_F32, WASMVM_F32},
        {0x99, 0x9F, 1, WASMVM_F64, WASMVM_F64}, {0xA0, 0xA6, 2, WASMVM_F64, WASMVM_F64},
        {0xA7, 0xA7, 1, WASMVM_I64, WASMVM_I32}, {0xA8, 0xA9, 1, WASMVM_F32, WASMVM_I32},
        {0xAA, 0xAB, 1, WASMVM_F64, WASMVM_I32}, {0xAC, 0xAD, 1, WASMVM_I32, WASMVM_I64},
        {0xAE, 0xAF, 1, WASMVM_F32, WASMVM_I64}, {0xB0, 0xB1, 1, WASMVM_F64, WASMVM_I64},
        {0xB2, 0xB3, 1, WASMVM_I32, WASMVM_F32}, {0xB4, 0xB5, 1, WASMVM_I64, WASMVM_F32},
        {0xB6, 0xB6, 1, WASMVM_F64, WASMVM_F32}, {0xB7, 0xB8, 1, WASMVM_I32, WASMVM_F64},
        {0xB9, 0xBA, 1, WASMVM_I64, WASMVM_F64}, {0xBB, 0xBB, 1, WASMVM_F32, WASMVM_F64},
        {0xBC, 0xBC, 1, WASMVM_F32, WASMVM_I32}, {0xBD, 0xBD, 1, WASMVM_F64, WASMVM_I64},
        {0xBE, 0xBE, 1, WASMVM_I32, WASMVM_F32}, {0xBF, 0xBF, 1, WASMVM_I64, WASMVM_F64},
        {0xC0, 0xC1, 1, WASMVM_I32, WASMVM_I32}, {0xC2, 0xC4, 1, WASMVM_I64, WASMVM_I64},
    };
    size_t i;

    for (i = 0; i < sizeof ranges / sizeof ranges[0]; i++)
    {
        if (op >= ranges[i][0] && op <= ranges[i][1])
        {
            *in = ranges[i][3];
            *outt = ranges[i][4];
            return ranges[i][2];
        }
    }
    return 0;
}

static int v_numeric(V *v, uint8_t op)
{
    uint8_t in = 0;
    uint8_t outt = 0;
    int n = num_sig(op, &in, &outt);
    int rc = pop(v, in, NULL);

    if (rc == WASMVM_OK && n == 2)
    {
        rc = pop(v, in, NULL);
    }
    return (rc == WASMVM_OK) ? push(v, outt) : rc;
}

/* Table and element index checks used by the 0xFC group. */
static int table_idx(V *v, uint32_t *x)
{
    if (u32(v, x) != WASMVM_OK)
    {
        return WASMVM_ERR_TRUNCATED;
    }
    return (*x < v->mt->table_total) ? WASMVM_OK : vfail(v, WASMVM_ERR_INDEX);
}

static int elem_idx(V *v, uint32_t *x)
{
    if (u32(v, x) != WASMVM_OK)
    {
        return WASMVM_ERR_TRUNCATED;
    }
    return (*x < v->m->elem_count) ? WASMVM_OK : vfail(v, WASMVM_ERR_INDEX);
}

/* memory.init, data.drop, memory.copy, memory.fill (spec 3.3.7). */
static int v_bulk_memory(V *v, uint32_t sub)
{
    uint32_t x = 0;
    static const uint8_t three[3] = {WASMVM_I32, WASMVM_I32, WASMVM_I32};

    if (sub == 8 || sub == 9)
    {
        if (u32(v, &x) != WASMVM_OK)
        {
            return WASMVM_ERR_TRUNCATED;
        }
        /* without a data count section a data index in the code makes the
         * module malformed (spec 5.5.16, binary format) */
        if (!v->m->has_data_count)
        {
            return vfail(v, WASMVM_ERR_DATA_COUNT);
        }
        if (x >= v->m->data_count_value)
        {
            return vfail(v, WASMVM_ERR_INDEX);
        }
        if (sub == 9)
        {
            return WASMVM_OK;
        }
    }
    if (zero_byte(v) != WASMVM_OK || (sub == 10 && zero_byte(v) != WASMVM_OK))
    {
        return WASMVM_ERR_BAD_OPCODE;
    }
    if (v->mt->memory_total == 0)
    {
        return vfail(v, WASMVM_ERR_INDEX);
    }
    return pop_n(v, three, 3);
}

/* table.init, elem.drop, table.copy, table.grow, table.size, table.fill. */
static int v_bulk_table(V *v, uint32_t sub)
{
    static const uint8_t three[3] = {WASMVM_I32, WASMVM_I32, WASMVM_I32};
    uint32_t x = 0;
    uint32_t y = 0;
    uint8_t t;
    int rc;

    if (sub == 12 || sub == 13)
    {
        rc = elem_idx(v, &x);
        if (rc != WASMVM_OK || sub == 13)
        {
            return rc;
        }
        rc = table_idx(v, &y);
        if (rc == WASMVM_OK && v->m->elems[x].reftype != v->mt->table_types[y].reftype)
        {
            rc = vfail(v, WASMVM_ERR_TYPE);
        }
        return (rc == WASMVM_OK) ? pop_n(v, three, 3) : rc;
    }
    if (sub == 14)
    {
        rc = table_idx(v, &x);
        rc = (rc == WASMVM_OK) ? table_idx(v, &y) : rc;
        if (rc == WASMVM_OK && v->mt->table_types[x].reftype != v->mt->table_types[y].reftype)
        {
            rc = vfail(v, WASMVM_ERR_TYPE);
        }
        return (rc == WASMVM_OK) ? pop_n(v, three, 3) : rc;
    }
    rc = table_idx(v, &x);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    t = v->mt->table_types[x].reftype;
    if (sub == 16)
    {
        return push(v, WASMVM_I32);
    }
    rc = pop(v, WASMVM_I32, NULL);
    rc = (rc == WASMVM_OK) ? pop(v, t, NULL) : rc;
    if (sub == 15)
    {
        return (rc == WASMVM_OK) ? push(v, WASMVM_I32) : rc;
    }
    return (rc == WASMVM_OK) ? pop(v, WASMVM_I32, NULL) : rc;
}

/* The 0xFC prefix group (spec 5.4.7 saturating truncation, 5.4.5, 5.4.6). */
static int v_prefix_fc(V *v)
{
    static const uint8_t in[8] = {WASMVM_F32, WASMVM_F32, WASMVM_F64, WASMVM_F64,
                                  WASMVM_F32, WASMVM_F32, WASMVM_F64, WASMVM_F64};
    uint32_t sub = 0;
    int rc;

    if (u32(v, &sub) != WASMVM_OK)
    {
        return WASMVM_ERR_TRUNCATED;
    }
    if (sub <= 7)
    {
        rc = pop(v, in[sub], NULL);
        return (rc == WASMVM_OK) ? push(v, (sub < 4) ? WASMVM_I32 : WASMVM_I64) : rc;
    }
    if (sub <= 11)
    {
        return v_bulk_memory(v, sub);
    }
    if (sub <= 17)
    {
        return v_bulk_table(v, sub);
    }
    return vfail(v, WASMVM_ERR_BAD_OPCODE);
}

/* table.get, table.set and the reference instructions (spec 3.3.2, 3.3.6). */
static int v_table_ref(V *v, uint8_t op)
{
    uint32_t x = 0;
    uint8_t t = 0;
    int rc;

    switch (op)
    {
    case 0x25: /* table.get */
    case 0x26: /* table.set */
        rc = table_idx(v, &x);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
        t = v->mt->table_types[x].reftype;
        if (op == 0x25)
        {
            rc = pop(v, WASMVM_I32, NULL);
            return (rc == WASMVM_OK) ? push(v, t) : rc;
        }
        rc = pop(v, t, NULL);
        return (rc == WASMVM_OK) ? pop(v, WASMVM_I32, NULL) : rc;
    case 0xD0: /* ref.null t */
        if (wasmvm_leb_byte(&v->r, &t) != WASMVM_OK)
        {
            return vfail(v, WASMVM_ERR_TRUNCATED);
        }
        return is_ref(t) ? push(v, t) : vfail(v, WASMVM_ERR_BAD_TYPE);
    case 0xD1: /* ref.is_null */
        rc = pop(v, T_UNKNOWN, &t);
        if (rc == WASMVM_OK && t != T_UNKNOWN && !is_ref(t))
        {
            rc = vfail(v, WASMVM_ERR_TYPE);
        }
        return (rc == WASMVM_OK) ? push(v, WASMVM_I32) : rc;
    default: /* 0xD2 ref.func x: x must be in C.refs (spec 3.3.2.3) */
        if (u32(v, &x) != WASMVM_OK)
        {
            return WASMVM_ERR_TRUNCATED;
        }
        if (x >= v->mt->func_total)
        {
            return vfail(v, WASMVM_ERR_INDEX);
        }
        return v->refs[x] ? push(v, WASMVM_FUNCREF) : vfail(v, WASMVM_ERR_INVALID);
    }
}

/*
 * The 0xFD prefix group: vector instructions (spec 2.0 section 3.3.3
 * "Vector Instructions" for the types, 5.4.8 for the encoding). Each
 * sub-opcode falls in one shape class; reserved numbers make the module
 * malformed.
 */
enum
{
    VS_BAD = 0,
    VS_LOAD,       /* memarg: [i32] -> [v128] */
    VS_STORE,      /* memarg: [i32 v128] -> [] */
    VS_LOAD_LANE,  /* memarg lane: [i32 v128] -> [v128] */
    VS_STORE_LANE, /* memarg lane: [i32 v128] -> [] */
    VS_CONST,      /* 16 bytes: [] -> [v128] */
    VS_SHUFFLE,    /* 16 lane indices < 32: [v128 v128] -> [v128] */
    VS_SPLAT,      /* [t] -> [v128] */
    VS_EXTRACT,    /* lane: [v128] -> [t] */
    VS_REPLACE,    /* lane: [v128 t] -> [v128] */
    VS_UNARY,      /* [v128] -> [v128] */
    VS_BINARY,     /* [v128 v128] -> [v128] */
    VS_TERNARY,    /* [v128 v128 v128] -> [v128] */
    VS_TEST,       /* [v128] -> [i32] */
    VS_SHIFT       /* [v128 i32] -> [v128] */
};

/*
 * Shape of sub-opcode `sub`. *t is the scalar type of splat, extract and
 * replace; *lanes the lane count of a lane index (or of the memory lane);
 * *align the natural alignment exponent of a memory access (3.3.3: the
 * memarg alignment must not be larger).
 */
/* size exemption: opcode table */
static int simd_shape(uint32_t sub, uint8_t *t, uint32_t *lanes, uint32_t *align)
{
    static const uint8_t lane_t[] = {WASMVM_I32, WASMVM_I32, WASMVM_I32, WASMVM_I32, WASMVM_I32,
                                     WASMVM_I32, WASMVM_I32, WASMVM_I32, WASMVM_I64, WASMVM_I64,
                                     WASMVM_F32, WASMVM_F32, WASMVM_F64, WASMVM_F64};
    static const uint8_t lane_n[] = {16, 16, 16, 8, 8, 8, 4, 4, 2, 2, 4, 4, 2, 2};

    *t = 0;
    *lanes = 0;
    *align = 0;
    if (sub <= 10) /* v128.load, load8x8..32x2 (8 bytes), load splats */
    {
        static const uint8_t al[] = {4, 3, 3, 3, 3, 3, 3, 0, 1, 2, 3};

        *align = al[sub];
        return VS_LOAD;
    }
    if (sub == 11)
    {
        *align = 4;
        return VS_STORE;
    }
    if (sub == 12)
    {
        return VS_CONST;
    }
    if (sub == 13)
    {
        return VS_SHUFFLE;
    }
    if (sub == 14)
    {
        return VS_BINARY; /* i8x16.swizzle */
    }
    if (sub >= 15 && sub <= 20) /* splats: i8x16 i16x8 i32x4 i64x2 f32x4 f64x2 */
    {
        static const uint8_t st[] = {WASMVM_I32, WASMVM_I32, WASMVM_I32, WASMVM_I64, WASMVM_F32, WASMVM_F64};

        *t = st[sub - 15u];
        return VS_SPLAT;
    }
    if (sub >= 21 && sub <= 34)
    {
        /* 21 i8x16.extract_lane_s, 22 _u, 23 replace, 24/25/26 i16x8,
         * 27/28 i32x4, 29/30 i64x2, 31/32 f32x4, 33/34 f64x2 */
        static const uint8_t is_rep[] = {0, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1};

        *t = lane_t[sub - 21u];
        *lanes = lane_n[sub - 21u];
        return is_rep[sub - 21u] ? VS_REPLACE : VS_EXTRACT;
    }
    if (sub >= 35 && sub <= 76) /* comparisons */
    {
        return VS_BINARY;
    }
    if (sub == 77)
    {
        return VS_UNARY; /* v128.not */
    }
    if (sub >= 78 && sub <= 81)
    {
        return VS_BINARY; /* and andnot or xor */
    }
    if (sub == 82)
    {
        return VS_TERNARY; /* bitselect */
    }
    if (sub == 83)
    {
        return VS_TEST; /* any_true */
    }
    if (sub >= 84 && sub <= 91) /* load8/16/32/64_lane, store8..64_lane */
    {
        *align = (sub - 84u) & 3u;
        *lanes = 16u >> *align;
        return (sub <= 87) ? VS_LOAD_LANE : VS_STORE_LANE;
    }
    if (sub == 92 || sub == 93) /* load32_zero, load64_zero */
    {
        *align = (sub == 92) ? 2u : 3u;
        return VS_LOAD;
    }
    switch (sub)
    {
    case 99: case 100: case 131: case 132: case 163: case 164: case 195: case 196:
        return VS_TEST; /* all_true, bitmask */
    case 107: case 108: case 109: case 139: case 140: case 141:
    case 171: case 172: case 173: case 203: case 204: case 205:
        return VS_SHIFT;
    case 94: case 95: case 96: case 97: case 98:
    case 103: case 104: case 105: case 106: case 116: case 117: case 122:
    case 124: case 125: case 126: case 127: case 128: case 129:
    case 135: case 136: case 137: case 138: case 148:
    case 160: case 161: case 167: case 168: case 169: case 170:
    case 192: case 193: case 199: case 200: case 201: case 202:
    case 224: case 225: case 227: case 236: case 237: case 239:
    case 248: case 249: case 250: case 251: case 252: case 253: case 254: case 255:
        return VS_UNARY;
    case 101: case 102: case 110: case 111: case 112: case 113: case 114: case 115:
    case 118: case 119: case 120: case 121: case 123: case 130: case 133: case 134:
    case 142: case 143: case 144: case 145: case 146: case 147:
    case 149: case 150: case 151: case 152: case 153: case 155:
    case 156: case 157: case 158: case 159: case 174: case 177:
    case 181: case 182: case 183: case 184: case 185: case 186:
    case 188: case 189: case 190: case 191: case 206: case 209:
    case 213: case 214: case 215: case 216: case 217: case 218: case 219:
    case 220: case 221: case 222: case 223:
    case 228: case 229: case 230: case 231: case 232: case 233: case 234: case 235:
    case 240: case 241: case 242: case 243: case 244: case 245: case 246: case 247:
        return VS_BINARY;
    default:
        return VS_BAD; /* reserved numbers (154, 162, 165, ...) and past 255 */
    }
}

/* memarg of a vector memory instruction (spec 3.3.3, 5.4.6). */
static int simd_memarg(V *v, uint32_t natural)
{
    uint32_t align = 0;
    uint32_t offset = 0;

    if (u32(v, &align) != WASMVM_OK || u32(v, &offset) != WASMVM_OK)
    {
        return WASMVM_ERR_TRUNCATED;
    }
    if (align >= 32u) /* malformed, as for the scalar loads (BUGS.md B1) */
    {
        return vfail(v, WASMVM_ERR_BAD_MEMARG);
    }
    if (v->mt->memory_total == 0)
    {
        return vfail(v, WASMVM_ERR_INDEX);
    }
    return (align > natural) ? vfail(v, WASMVM_ERR_INVALID) : WASMVM_OK;
}

/* A lane index byte that must be below `lanes` (spec 3.3.3). */
static int simd_lane(V *v, uint32_t lanes)
{
    uint8_t l = 0;

    if (wasmvm_leb_byte(&v->r, &l) != WASMVM_OK)
    {
        return vfail(v, WASMVM_ERR_TRUNCATED);
    }
    return (l < lanes) ? WASMVM_OK : vfail(v, WASMVM_ERR_INVALID);
}

/* size exemption: one case per shape class */
static int v_simd(V *v)
{
    static const uint8_t two[2] = {WASMVM_V128, WASMVM_V128};
    static const uint8_t three[3] = {WASMVM_V128, WASMVM_V128, WASMVM_V128};
    uint32_t sub = 0;
    uint32_t lanes = 0;
    uint32_t align = 0;
    uint8_t t = 0;
    uint32_t i;
    int rc;

    if (u32(v, &sub) != WASMVM_OK)
    {
        return WASMVM_ERR_TRUNCATED;
    }
    switch (simd_shape(sub, &t, &lanes, &align))
    {
    case VS_LOAD:
        rc = simd_memarg(v, align);
        rc = (rc == WASMVM_OK) ? pop(v, WASMVM_I32, NULL) : rc;
        return (rc == WASMVM_OK) ? push(v, WASMVM_V128) : rc;
    case VS_STORE:
        rc = simd_memarg(v, align);
        rc = (rc == WASMVM_OK) ? pop(v, WASMVM_V128, NULL) : rc;
        return (rc == WASMVM_OK) ? pop(v, WASMVM_I32, NULL) : rc;
    case VS_LOAD_LANE:
    case VS_STORE_LANE:
        rc = simd_memarg(v, align);
        rc = (rc == WASMVM_OK) ? simd_lane(v, lanes) : rc;
        rc = (rc == WASMVM_OK) ? pop(v, WASMVM_V128, NULL) : rc;
        rc = (rc == WASMVM_OK) ? pop(v, WASMVM_I32, NULL) : rc;
        if (rc == WASMVM_OK && sub <= 87)
        {
            rc = push(v, WASMVM_V128);
        }
        return rc;
    case VS_CONST:
        return (wasmvm_leb_skip(&v->r, 16) == WASMVM_OK) ? push(v, WASMVM_V128)
                                                      : vfail(v, WASMVM_ERR_TRUNCATED);
    case VS_SHUFFLE:
        for (i = 0; i < 16u; i++)
        {
            rc = simd_lane(v, 32);
            if (rc != WASMVM_OK)
            {
                return rc;
            }
        }
        rc = pop_n(v, two, 2);
        return (rc == WASMVM_OK) ? push(v, WASMVM_V128) : rc;
    case VS_SPLAT:
        rc = pop(v, t, NULL);
        return (rc == WASMVM_OK) ? push(v, WASMVM_V128) : rc;
    case VS_EXTRACT:
        rc = simd_lane(v, lanes);
        rc = (rc == WASMVM_OK) ? pop(v, WASMVM_V128, NULL) : rc;
        return (rc == WASMVM_OK) ? push(v, t) : rc;
    case VS_REPLACE:
        rc = simd_lane(v, lanes);
        rc = (rc == WASMVM_OK) ? pop(v, t, NULL) : rc;
        rc = (rc == WASMVM_OK) ? pop(v, WASMVM_V128, NULL) : rc;
        return (rc == WASMVM_OK) ? push(v, WASMVM_V128) : rc;
    case VS_UNARY:
        rc = pop(v, WASMVM_V128, NULL);
        return (rc == WASMVM_OK) ? push(v, WASMVM_V128) : rc;
    case VS_BINARY:
        rc = pop_n(v, two, 2);
        return (rc == WASMVM_OK) ? push(v, WASMVM_V128) : rc;
    case VS_TERNARY:
        rc = pop_n(v, three, 3);
        return (rc == WASMVM_OK) ? push(v, WASMVM_V128) : rc;
    case VS_TEST:
        rc = pop(v, WASMVM_V128, NULL);
        return (rc == WASMVM_OK) ? push(v, WASMVM_I32) : rc;
    case VS_SHIFT:
        rc = pop(v, WASMVM_I32, NULL);
        rc = (rc == WASMVM_OK) ? pop(v, WASMVM_V128, NULL) : rc;
        return (rc == WASMVM_OK) ? push(v, WASMVM_V128) : rc;
    default:
        return vfail(v, WASMVM_ERR_BAD_OPCODE);
    }
}

/* Constants (spec 3.3.1.1). */
static int v_const(V *v, uint8_t op)
{
    int32_t a;
    int64_t b;

    switch (op)
    {
    case 0x41:
        return (wasmvm_leb_s32(&v->r, &a) == WASMVM_OK) ? push(v, WASMVM_I32)
                                                     : vfail(v, WASMVM_ERR_TRUNCATED);
    case 0x42:
        return (wasmvm_leb_s64(&v->r, &b) == WASMVM_OK) ? push(v, WASMVM_I64)
                                                     : vfail(v, WASMVM_ERR_TRUNCATED);
    case 0x43:
        return (wasmvm_leb_skip(&v->r, 4) == WASMVM_OK) ? push(v, WASMVM_F32)
                                                     : vfail(v, WASMVM_ERR_TRUNCATED);
    default:
        return (wasmvm_leb_skip(&v->r, 8) == WASMVM_OK) ? push(v, WASMVM_F64)
                                                     : vfail(v, WASMVM_ERR_TRUNCATED);
    }
}

/* One instruction. Returns WASMVM_OK, 1 at the final end, or an error. */
/* size exemption: opcode table */
static int v_instr(V *v, uint8_t op)
{
    switch (op)
    {
    case 0x00: /* unreachable */
        set_unreachable(v);
        return WASMVM_OK;
    case 0x01: /* nop */
        return WASMVM_OK;
    case 0x02:
    case 0x03:
    case 0x04:
        return v_block(v, op);
    case 0x05:
        return v_else(v);
    case 0x0B:
        return v_end(v);
    case 0x0C:
    case 0x0D:
    case 0x0E:
        return v_branch(v, op);
    case 0x0F: /* return: the function's results (spec 3.3.8.9) */
    {
        int rc = pop_n(v, v->ctrls[0].results, v->ctrls[0].nr);

        set_unreachable(v);
        return rc;
    }
    case 0x10:
    case 0x11:
        return v_call(v, op);
    case 0x1A:
    case 0x1B:
    case 0x1C:
        return v_parametric(v, op);
    case 0x20:
    case 0x21:
    case 0x22:
    case 0x23:
    case 0x24:
        return v_variable(v, op);
    case 0x25:
    case 0x26:
    case 0xD0:
    case 0xD1:
    case 0xD2:
        return v_table_ref(v, op);
    case 0x3F: /* memory.size */
    case 0x40: /* memory.grow */
        if (zero_byte(v) != WASMVM_OK)
        {
            return WASMVM_ERR_BAD_OPCODE;
        }
        if (v->mt->memory_total == 0)
        {
            return vfail(v, WASMVM_ERR_INDEX);
        }
        if (op == 0x40 && pop(v, WASMVM_I32, NULL) != WASMVM_OK)
        {
            return WASMVM_ERR_TYPE;
        }
        return push(v, WASMVM_I32);
    case 0x41:
    case 0x42:
    case 0x43:
    case 0x44:
        return v_const(v, op);
    case 0xFC:
        return v_prefix_fc(v);
    case 0xFD:
        return v_simd(v);
    default:
        if (op >= 0x28 && op <= 0x3E)
        {
            return v_memory(v, op);
        }
        if (op >= 0x45 && op <= 0xC4)
        {
            return v_numeric(v, op);
        }
        return vfail(v, WASMVM_ERR_BAD_OPCODE);
    }
}

/* Locals: parameters, then the declared groups (spec 5.5.13). */
static int read_locals(V *v, const WasmvmFuncType *ft, const WasmvmCode *code)
{
    WasmvmReader r = {v->m->bytes, code->locals.offset, code->locals.offset + code->locals.length};
    WasmvmFuncMeta *o = v->out;
    uint32_t n = ft->param_count;
    uint32_t g;

    o->local_count = ft->param_count + code->local_count;
    o->local_types = malloc((o->local_count == 0) ? 1u : o->local_count);
    if (o->local_types == NULL)
    {
        return vfail(v, WASMVM_ERR_NOMEM);
    }
    if (ft->param_count != 0)
    {
        memcpy(o->local_types, ft->params, ft->param_count);
    }
    for (g = 0; g < code->local_groups; g++)
    {
        uint32_t count = 0;
        uint8_t t = 0;

        (void)wasmvm_leb_u32(&r, &count);
        (void)wasmvm_leb_byte(&r, &t);
        memset(o->local_types + n, t, count);
        n += count;
    }
    return WASMVM_OK;
}

static int run_body(V *v, const WasmvmCode *code)
{
    v->r.base = v->m->bytes;
    v->r.pos = code->code.offset;
    v->r.end = code->code.offset + code->code.length;
    for (;;)
    {
        uint8_t op = 0;
        int rc;

        v->at = v->r.pos;
        if (wasmvm_leb_byte(&v->r, &op) != WASMVM_OK)
        {
            return vfail(v, WASMVM_ERR_TRUNCATED);
        }
        rc = v_instr(v, op);
        if (rc == 1)
        {
            /* the function's own end must be the last byte (spec 5.4.9,
             * 5.5.13); bytes after it make the module malformed */
            return (v->r.pos == v->r.end) ? WASMVM_OK : vfail(v, WASMVM_ERR_BODY_END);
        }
        if (rc != WASMVM_OK)
        {
            return rc;
        }
        if (v->r.pos >= v->r.end)
        {
            /* body ended with blocks open: no final 0x0B (5.4.9), malformed */
            return vfail(v, WASMVM_ERR_BODY_END);
        }
    }
}

int wasmvm_validate_body(const WasmvmModule *m, const struct WasmvmMeta *mt, uint32_t def_index,
                       const bool *refs, WasmvmFuncMeta *out, WasmvmError *err)
{
    V v;
    const WasmvmFuncType *ft = &m->types[mt->func_types[mt->import_funcs + def_index]];
    VCtrl fn;
    int rc;

    memset(&v, 0, sizeof v);
    memset(&fn, 0, sizeof fn);
    v.m = m;
    v.mt = mt;
    v.refs = refs;
    v.err = err;
    v.out = out;
    rc = read_locals(&v, ft, &m->codes[def_index]);
    if (rc == WASMVM_OK)
    {
        /* the function body is the outermost block: label type = results */
        fn.nr = ft->result_count;
        fn.results = ft->results;
        v.at = m->codes[def_index].code.offset;
        rc = push_ctrl(&v, 0, &fn, NO_CTL);
    }
    if (rc == WASMVM_OK)
    {
        rc = run_body(&v, &m->codes[def_index]);
    }
    free(v.vals);
    free(v.ctrls);
    return rc;
}
