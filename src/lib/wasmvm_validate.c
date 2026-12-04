/*
 * wasmvm_validate.c - module-level validation (spec 2.0 chapter 3, section 3.4
 * "Modules"): index spaces, limits, constant expressions, segments, start
 * function, exports. Function bodies are checked in wasmvm_vbody.c.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 */
#include <stdlib.h>
#include <string.h>

#include "wasmvm_engine_internal.h"

/* Record an error and return its code. */
static int fail(WasmvmError *err, int code, size_t offset)
{
    if (err != NULL)
    {
        err->code = (WasmvmResult)code;
        err->offset = offset;
        err->section_id = 0xFF;
    }
    return code;
}

void wasmvm_meta_free(struct WasmvmMeta *meta)
{
    uint32_t i;

    if (meta == NULL)
    {
        return;
    }
    if (meta->funcs != NULL)
    {
        for (i = 0; i < meta->func_total - meta->import_funcs; i++)
        {
            free(meta->funcs[i].local_types);
            free(meta->funcs[i].ctl);
        }
    }
    free(meta->funcs);
    free(meta->func_types);
    free(meta->global_types);
    free(meta->table_types);
    free(meta);
}

/* Allocate n zeroed items, at least one so that n == 0 is not a failure. */
static void *zalloc(size_t n, size_t size)
{
    return calloc((n == 0) ? 1 : n, size);
}

/* Spec 3.4 "Modules": build the index spaces, imports first (spec 2.5.1). */
static int build_spaces(const WasmvmModule *m, struct WasmvmMeta *mt, WasmvmError *err)
{
    uint32_t i;
    uint32_t nf = 0;
    uint32_t ng = 0;
    uint32_t nt = 0;
    uint32_t nm = 0;

    for (i = 0; i < m->import_count; i++)
    {
        const WasmvmImport *im = &m->imports[i];

        nf += (im->kind == WASMVM_KIND_FUNC) ? 1u : 0u;
        ng += (im->kind == WASMVM_KIND_GLOBAL) ? 1u : 0u;
        nt += (im->kind == WASMVM_KIND_TABLE) ? 1u : 0u;
        nm += (im->kind == WASMVM_KIND_MEMORY) ? 1u : 0u;
    }
    mt->import_funcs = nf;
    mt->import_globals = ng;
    mt->func_total = nf + m->func_count;
    mt->global_total = ng + m->global_count;
    mt->table_total = nt + m->table_count;
    mt->memory_total = nm + m->memory_count;
    mt->func_types = zalloc(mt->func_total, sizeof(uint32_t));
    mt->global_types = zalloc(mt->global_total, sizeof(WasmvmGlobalType));
    mt->table_types = zalloc(mt->table_total, sizeof(WasmvmTableType));
    mt->funcs = zalloc(m->func_count, sizeof(WasmvmFuncMeta));
    if (mt->func_types == NULL || mt->global_types == NULL || mt->table_types == NULL ||
        mt->funcs == NULL)
    {
        return fail(err, WASMVM_ERR_NOMEM, 0);
    }
    nf = ng = nt = 0;
    for (i = 0; i < m->import_count; i++)
    {
        const WasmvmImport *im = &m->imports[i];

        if (im->kind == WASMVM_KIND_FUNC)
        {
            if (im->func_type >= m->type_count) /* spec 3.4.9 imports */
            {
                return fail(err, WASMVM_ERR_INDEX, im->field_name.offset);
            }
            mt->func_types[nf++] = im->func_type;
        }
        else if (im->kind == WASMVM_KIND_GLOBAL)
        {
            mt->global_types[ng++] = im->global;
        }
        else if (im->kind == WASMVM_KIND_TABLE)
        {
            mt->table_types[nt++] = im->table;
        }
        else
        {
            mt->memory = im->memory;
        }
    }
    for (i = 0; i < m->func_count; i++)
    {
        if (m->func_types[i] >= m->type_count)
        {
            return fail(err, WASMVM_ERR_INDEX, 0);
        }
        mt->func_types[nf + i] = m->func_types[i];
    }
    for (i = 0; i < m->global_count; i++)
    {
        mt->global_types[ng + i] = m->globals[i].type;
    }
    for (i = 0; i < m->table_count; i++)
    {
        mt->table_types[nt + i] = m->tables[i];
    }
    if (m->memory_count == 1)
    {
        mt->memory = m->memories[0];
    }
    return WASMVM_OK;
}

/* Spec 3.2.1 limits and 3.2.5 memory types; 2.0 allows one memory (3.4). */
static int check_limits(const struct WasmvmMeta *mt, WasmvmError *err)
{
    uint32_t i;

    for (i = 0; i < mt->table_total; i++)
    {
        const WasmvmLimits *l = &mt->table_types[i].limits;

        if (l->has_max && l->min > l->max)
        {
            return fail(err, WASMVM_ERR_INVALID, 0);
        }
    }
    if (mt->memory_total > 1)
    {
        return fail(err, WASMVM_ERR_INVALID, 0);
    }
    if (mt->memory_total == 1)
    {
        const WasmvmLimits *l = &mt->memory;

        if (l->min > WASMVM_SPEC_MAX_PAGES || (l->has_max && l->max > WASMVM_SPEC_MAX_PAGES) ||
            (l->has_max && l->min > l->max))
        {
            return fail(err, WASMVM_ERR_INVALID, 0);
        }
    }
    return WASMVM_OK;
}

/*
 * Spec 3.3.10 constant expressions: exactly one of t.const, ref.null,
 * ref.func, global.get (of an immutable global below `global_limit`),
 * giving type `want`. When `refs` is not NULL, ref.func marks the index
 * there instead of checking it (first pass that builds C.refs).
 */
static int check_const(const WasmvmModule *m, const struct WasmvmMeta *mt, WasmvmConstExpr e,
                       uint8_t want, uint32_t global_limit, bool *refs, WasmvmError *err)
{
    WasmvmReader r = {m->bytes, e.offset, e.offset + e.length};
    uint32_t depth = 0;
    uint8_t got = 0;

    for (;;)
    {
        size_t at = r.pos;
        uint8_t op = 0;
        uint32_t idx = 0;
        int64_t v64;
        int32_t v32;

        if (wasmvm_leb_byte(&r, &op) != WASMVM_OK)
        {
            return fail(err, WASMVM_ERR_TRUNCATED, at);
        }
        if (op == 0x0B)
        {
            break;
        }
        depth++;
        switch (op)
        {
        case 0x41:
            (void)wasmvm_leb_s32(&r, &v32);
            got = WASMVM_I32;
            break;
        case 0x42:
            (void)wasmvm_leb_s64(&r, &v64);
            got = WASMVM_I64;
            break;
        case 0x43:
            (void)wasmvm_leb_skip(&r, 4);
            got = WASMVM_F32;
            break;
        case 0x44:
            (void)wasmvm_leb_skip(&r, 8);
            got = WASMVM_F64;
            break;
        case 0xD0:
            (void)wasmvm_leb_byte(&r, &got);
            break;
        case 0xD2:
            (void)wasmvm_leb_u32(&r, &idx);
            if (idx >= mt->func_total)
            {
                return fail(err, WASMVM_ERR_INDEX, at);
            }
            if (refs != NULL)
            {
                refs[idx] = true;
            }
            got = WASMVM_FUNCREF;
            break;
        case 0x23:
            (void)wasmvm_leb_u32(&r, &idx);
            if (refs != NULL)
            {
                break; /* first pass: only ref.func matters */
            }
            if (idx >= global_limit)
            {
                return fail(err, WASMVM_ERR_INDEX, at);
            }
            if (mt->global_types[idx].is_mutable)
            {
                return fail(err, WASMVM_ERR_INVALID, at);
            }
            got = mt->global_types[idx].valtype;
            break;
        default: /* 0xFD v128.const, the only constant 0xFD instruction
                  * (spec 3.3.10 constant expressions; the decoder checked
                  * the sub-opcode 12 and the 16 bytes) */
            (void)wasmvm_leb_u32(&r, &idx);
            (void)wasmvm_leb_skip(&r, 16);
            got = WASMVM_V128;
            break;
        }
    }
    if (refs != NULL)
    {
        return WASMVM_OK;
    }
    if (depth != 1 || got != want)
    {
        return fail(err, WASMVM_ERR_TYPE, e.offset);
    }
    return WASMVM_OK;
}

/* Spec 3.4.10: C.refs is every function index named in globals, element
 * segments and exports (outside function bodies). */
static int collect_refs(const WasmvmModule *m, const struct WasmvmMeta *mt, bool *refs,
                        WasmvmError *err)
{
    uint32_t i;
    uint32_t k;
    int rc;

    for (i = 0; i < m->global_count; i++)
    {
        rc = check_const(m, mt, m->globals[i].init, 0, mt->global_total, refs, err);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
    }
    for (i = 0; i < m->export_count; i++)
    {
        if (m->exports[i].kind == WASMVM_KIND_FUNC && m->exports[i].index < mt->func_total)
        {
            refs[m->exports[i].index] = true;
        }
    }
    for (i = 0; i < m->elem_count; i++)
    {
        const WasmvmElem *el = &m->elems[i];
        WasmvmReader r = {m->bytes, el->items.offset, el->items.offset + el->items.length};

        for (k = 0; k < el->item_count; k++)
        {
            if (el->uses_exprs)
            {
                WasmvmConstExpr e;

                if (wasmvm_read_const_expr(&r, &e) != WASMVM_OK)
                {
                    return fail(err, WASMVM_ERR_TRUNCATED, r.pos);
                }
                rc = check_const(m, mt, e, 0, mt->global_total, refs, err);
            }
            else
            {
                uint32_t f = 0;

                (void)wasmvm_leb_u32(&r, &f);
                rc = (f < mt->func_total) ? WASMVM_OK : fail(err, WASMVM_ERR_INDEX, r.pos);
                if (rc == WASMVM_OK)
                {
                    refs[f] = true;
                }
            }
            if (rc != WASMVM_OK)
            {
                return rc;
            }
        }
    }
    return WASMVM_OK;
}

/* Spec 3.4.4 globals, 3.4.5 element segments, 3.4.6 data segments; all are
 * validated under C' of spec 3.4.10, which holds only the imported globals. */
static int check_segments(const WasmvmModule *m, const struct WasmvmMeta *mt, WasmvmError *err)
{
    uint32_t i;
    uint32_t k;
    int rc;

    for (i = 0; i < m->global_count; i++)
    {
        /* initialisers see only the imported globals (spec 3.4.10, C') */
        rc = check_const(m, mt, m->globals[i].init, m->globals[i].type.valtype,
                         mt->import_globals, NULL, err);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
    }
    for (i = 0; i < m->elem_count; i++)
    {
        const WasmvmElem *el = &m->elems[i];
        WasmvmReader r = {m->bytes, el->items.offset, el->items.offset + el->items.length};

        if (el->mode == 0)
        {
            if (el->table >= mt->table_total)
            {
                return fail(err, WASMVM_ERR_INDEX, el->offset.offset);
            }
            if (mt->table_types[el->table].reftype != el->reftype)
            {
                return fail(err, WASMVM_ERR_TYPE, el->offset.offset);
            }
            rc = check_const(m, mt, el->offset, WASMVM_I32, mt->import_globals, NULL, err);
            if (rc != WASMVM_OK)
            {
                return rc;
            }
        }
        for (k = 0; el->uses_exprs && k < el->item_count; k++)
        {
            WasmvmConstExpr e;

            (void)wasmvm_read_const_expr(&r, &e);
            rc = check_const(m, mt, e, el->reftype, mt->import_globals, NULL, err);
            if (rc != WASMVM_OK)
            {
                return rc;
            }
        }
    }
    for (i = 0; i < m->data_count; i++)
    {
        const WasmvmData *d = &m->datas[i];

        if (d->mode == 0)
        {
            if (d->memory >= mt->memory_total)
            {
                return fail(err, WASMVM_ERR_INDEX, d->offset.offset);
            }
            rc = check_const(m, mt, d->offset, WASMVM_I32, mt->import_globals, NULL, err);
            if (rc != WASMVM_OK)
            {
                return rc;
            }
        }
    }
    return WASMVM_OK;
}

/* Spec 3.4.7 start function and 3.4.8 exports (names unique, 3.4.10). */
static int check_start_exports(const WasmvmModule *m, const struct WasmvmMeta *mt, WasmvmError *err)
{
    uint32_t i;
    uint32_t k;

    if (m->has_start)
    {
        const WasmvmFuncType *ft;

        if (m->start_func >= mt->func_total)
        {
            return fail(err, WASMVM_ERR_INDEX, 0);
        }
        ft = &m->types[mt->func_types[m->start_func]];
        if (ft->param_count != 0 || ft->result_count != 0)
        {
            return fail(err, WASMVM_ERR_TYPE, 0);
        }
    }
    for (i = 0; i < m->export_count; i++)
    {
        const WasmvmExport *ex = &m->exports[i];
        uint32_t limit = (ex->kind == WASMVM_KIND_FUNC)     ? mt->func_total
                         : (ex->kind == WASMVM_KIND_TABLE)  ? mt->table_total
                         : (ex->kind == WASMVM_KIND_MEMORY) ? mt->memory_total
                                                          : mt->global_total;

        if (ex->index >= limit)
        {
            return fail(err, WASMVM_ERR_INDEX, ex->name.offset);
        }
        for (k = 0; k < i; k++)
        {
            const WasmvmExport *o = &m->exports[k];

            if (o->name.length == ex->name.length &&
                memcmp(m->bytes + o->name.offset, m->bytes + ex->name.offset,
                       ex->name.length) == 0)
            {
                return fail(err, WASMVM_ERR_INVALID, ex->name.offset);
            }
        }
    }
    return WASMVM_OK;
}

static int validate_all(WasmvmModule *m, struct WasmvmMeta *mt, WasmvmError *err)
{
    bool *refs;
    uint32_t i;
    int rc = build_spaces(m, mt, err);

    if (rc == WASMVM_OK)
    {
        rc = check_limits(mt, err);
    }
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    refs = zalloc(mt->func_total, sizeof(bool));
    if (refs == NULL)
    {
        return fail(err, WASMVM_ERR_NOMEM, 0);
    }
    rc = collect_refs(m, mt, refs, err);
    if (rc == WASMVM_OK)
    {
        rc = check_segments(m, mt, err);
    }
    if (rc == WASMVM_OK)
    {
        rc = check_start_exports(m, mt, err);
    }
    for (i = 0; rc == WASMVM_OK && i < m->code_count; i++)
    {
        rc = wasmvm_validate_body(m, mt, i, refs, &mt->funcs[i], err);
    }
    free(refs);
    return rc;
}

int wasmvm_module_validate(WasmvmModule *module, WasmvmError *err)
{
    struct WasmvmMeta *mt;
    int rc;

    if (module == NULL || (module->bytes == NULL && module->size != 0))
    {
        return fail(err, WASMVM_ERR_ARG, 0);
    }
    wasmvm_meta_free(module->meta);
    module->meta = NULL;
    mt = calloc(1, sizeof *mt);
    if (mt == NULL)
    {
        return fail(err, WASMVM_ERR_NOMEM, 0);
    }
    rc = validate_all(module, mt, err);
    if (rc != WASMVM_OK)
    {
        wasmvm_meta_free(mt);
        return rc;
    }
    module->meta = mt;
    return WASMVM_OK;
}
