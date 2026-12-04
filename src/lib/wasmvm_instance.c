/*
 * wasmvm_instance.c - instantiation (spec 2.0 section 4.5.4) and the public
 * call interface of an instance.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * Order of work, as spec 4.5.4 "Instantiation" gives it:
 *   1. match every import against the host table (types must be equal;
 *      a table, memory or global of another instance is shared, not copied);
 *   2. allocate memory, tables and globals (4.5.3 allocation);
 *   3. evaluate global initialisers and element segment items;
 *   4. initialise active element segments, then drop them (and declarative ones);
 *   5. initialise active data segments, then drop them;
 *   6. the start function - here only prepared as the first call, so it runs
 *      under wasmvm_run with a budget like any other call.
 * A segment out of bounds in step 4 or 5 is a trap: instantiation fails.
 */
#include <stdlib.h>
#include <string.h>

#include "wasmvm_engine_internal.h"

static int fail(WasmvmError *err, int code)
{
    if (err != NULL)
    {
        err->code = (WasmvmResult)code;
        err->offset = 0;
        err->section_id = 0xFF;
    }
    return code;
}

void wasmvm_config_default(WasmvmConfig *cfg)
{
    if (cfg == NULL)
    {
        return;
    }
    cfg->max_memory_pages = 256;
    cfg->max_table_size = 100000;
    cfg->max_value_slots = 65536;
    cfg->max_frames = 1024;
    cfg->max_labels = 8192;
}

void wasmvm_instance_free(WasmvmInstance *inst)
{
    uint32_t i;

    if (inst == NULL)
    {
        return;
    }
    for (i = 0; inst->own_tables != NULL && i < inst->table_count; i++)
    {
        free(inst->own_tables[i].refs);
    }
    for (i = 0; inst->elems != NULL && i < inst->mod->elem_count; i++)
    {
        free(inst->elems[i].refs);
    }
    free(inst->tables);
    free(inst->own_tables);
    free(inst->elems);
    free(inst->host_funcs);
    free(inst->own_funcs);
    free(inst->funcs);
    free(inst->own_memory.data);
    free(inst->globals);
    free(inst->global_cells);
    free(inst->data_dropped);
    free(inst->values);
    free(inst->flat);
    free(inst->frames);
    free(inst->labels);
    free(inst);
}

static bool name_is(const WasmvmModule *m, WasmvmSpan s, const char *name)
{
    size_t n = (name != NULL) ? strlen(name) : 0;

    return name != NULL && s.length == n && memcmp(m->bytes + s.offset, name, n) == 0;
}

/* Find the host function for import `im` (spec 4.5.4 step: external types
 * must match, 3.2.8 "Import Subtyping": for functions, types are equal). */
static const WasmvmHostFunc *find_host_func(const WasmvmModule *m, const WasmvmImport *im,
                                          const WasmvmHostTable *host)
{
    const WasmvmFuncType *ft = &m->types[im->func_type];
    uint32_t i;

    for (i = 0; host != NULL && i < host->func_count; i++)
    {
        const WasmvmHostFunc *h = &host->funcs[i];

        if (!name_is(m, im->module_name, h->module) || !name_is(m, im->field_name, h->field))
        {
            continue;
        }
        if (h->fn == NULL || h->param_count != ft->param_count ||
            h->result_count != ft->result_count || h->result_count > 16u ||
            wasmvm_public_slots(ft->results, ft->result_count) > 32u ||
            (ft->param_count != 0 && memcmp(h->params, ft->params, ft->param_count) != 0) ||
            (ft->result_count != 0 &&
             memcmp(h->results, ft->results, ft->result_count) != 0))
        {
            return NULL; /* found by name, but the type differs */
        }
        return h;
    }
    return NULL;
}

static const WasmvmHostGlobal *find_host_global(const WasmvmModule *m, const WasmvmImport *im,
                                              const WasmvmHostTable *host)
{
    uint32_t i;

    for (i = 0; host != NULL && i < host->global_count; i++)
    {
        const WasmvmHostGlobal *g = &host->globals[i];

        if (name_is(m, im->module_name, g->module) && name_is(m, im->field_name, g->field))
        {
            return (g->valtype == im->global.valtype && g->is_mutable == im->global.is_mutable)
                       ? g
                       : NULL;
        }
    }
    return NULL;
}

/* Find an export of another instance offered under the import's names. */
static const WasmvmHostExport *find_export(const WasmvmModule *m, const WasmvmImport *im,
                                         const WasmvmHostTable *host)
{
    uint32_t i;

    for (i = 0; host != NULL && i < host->export_count; i++)
    {
        const WasmvmHostExport *e = &host->exports[i];

        if (name_is(m, im->module_name, e->module) && name_is(m, im->field_name, e->field))
        {
            return (e->kind == im->kind && e->inst != NULL) ? e : NULL;
        }
    }
    return NULL;
}

/* Spec 3.2.8 import subtyping of limits: {min n1, max m1?} matches {min n2, max m2?}
 * when n1 >= n2 and, if m2 is present, m1 is present and m1 <= m2. The
 * first limits are those of the instance now (its current size). */
static bool limits_match(uint32_t n1, bool has_m1, uint32_t m1, const WasmvmLimits *want)
{
    return n1 >= want->min && (!want->has_max || (has_m1 && m1 <= want->max));
}

/* Function type of function `index` of instance `inst`. */
static const WasmvmFuncType *func_type(const WasmvmInstance *inst, uint32_t index)
{
    return &inst->mod->types[inst->meta->func_types[index]];
}

static bool same_functype(const WasmvmFuncType *a, const WasmvmFuncType *b)
{
    return a->param_count == b->param_count && a->result_count == b->result_count &&
           (a->param_count == 0 || memcmp(a->params, b->params, a->param_count) == 0) &&
           (a->result_count == 0 || memcmp(a->results, b->results, a->result_count) == 0);
}

/* Bind one import to an export of another instance (4.5.4 step 1, external
 * types matched by 3.2.8). Counters say where the next import of each kind
 * goes in the index spaces. */
static int bind_export(WasmvmInstance *inst, const WasmvmImport *im, const WasmvmHostExport *e,
                       uint32_t *nf, uint32_t *nt, uint32_t *ng, WasmvmError *err)
{
    WasmvmInstance *src = e->inst;
    const struct WasmvmMeta *sm = src->meta;

    switch (im->kind)
    {
    case WASMVM_KIND_FUNC:
        if (e->index >= sm->func_total ||
            !same_functype(func_type(src, e->index), &inst->mod->types[im->func_type]))
        {
            return fail(err, WASMVM_ERR_IMPORT);
        }
        inst->funcs[*nf] = src->funcs[e->index]; /* the same function instance */
        inst->host_funcs[(*nf)++] = NULL;
        return WASMVM_OK;
    case WASMVM_KIND_TABLE:
    {
        const WasmvmTableInst *t;

        if (e->index >= src->table_count)
        {
            return fail(err, WASMVM_ERR_IMPORT);
        }
        t = src->tables[e->index];
        if (t->reftype != im->table.reftype ||
            !limits_match(t->size, t->has_type_max, t->type_max, &im->table.limits))
        {
            return fail(err, WASMVM_ERR_IMPORT);
        }
        inst->tables[(*nt)++] = src->tables[e->index];
        return WASMVM_OK;
    }
    case WASMVM_KIND_MEMORY:
        if (src->memory == NULL || e->index != 0 ||
            !limits_match(src->memory->pages, src->memory->has_type_max,
                          src->memory->type_max, &im->memory))
        {
            return fail(err, WASMVM_ERR_IMPORT);
        }
        inst->memory = src->memory;
        return WASMVM_OK;
    default: /* WASMVM_KIND_GLOBAL */
        if (e->index >= sm->global_total ||
            sm->global_types[e->index].valtype != im->global.valtype ||
            sm->global_types[e->index].is_mutable != im->global.is_mutable)
        {
            return fail(err, WASMVM_ERR_IMPORT);
        }
        inst->globals[(*ng)++] = src->globals[e->index]; /* the same cell */
        return WASMVM_OK;
    }
}

/* Step 1: imports, from the host table's functions and globals or from
 * exports of other instances. */
static int bind_imports(WasmvmInstance *inst, const WasmvmHostTable *host, WasmvmError *err)
{
    const WasmvmModule *m = inst->mod;
    uint32_t nf = 0;
    uint32_t nt = 0;
    uint32_t ng = 0;
    uint32_t i;

    for (i = 0; i < m->import_count; i++)
    {
        const WasmvmImport *im = &m->imports[i];
        const WasmvmHostExport *e = find_export(m, im, host);
        int rc;

        if (im->kind == WASMVM_KIND_FUNC && find_host_func(m, im, host) != NULL)
        {
            inst->host_funcs[nf] = find_host_func(m, im, host);
            inst->funcs[nf] = &inst->own_funcs[nf];
            nf++;
            continue;
        }
        if (im->kind == WASMVM_KIND_GLOBAL && find_host_global(m, im, host) != NULL)
        {
            /* a host global is copied into a cell of this instance */
            inst->global_cells[ng].lo = find_host_global(m, im, host)->value;
            inst->global_cells[ng].hi = find_host_global(m, im, host)->value_hi;
            inst->globals[ng] = &inst->global_cells[ng];
            ng++;
            continue;
        }
        if (e == NULL)
        {
            return fail(err, WASMVM_ERR_IMPORT);
        }
        rc = bind_export(inst, im, e, &nf, &nt, &ng, err);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
    }
    return WASMVM_OK;
}

int wasmvm_eval_const(const WasmvmInstance *inst, WasmvmConstExpr e, WasmvmSlot *out)
{
    const uint8_t *b = inst->mod->bytes;
    WasmvmReader r = {b, e.offset, e.offset + e.length};
    uint8_t op = 0;
    int32_t v32 = 0;

    out->lo = 0;
    out->hi = 0;
    int64_t v64 = 0;
    uint32_t x = 0;

    (void)wasmvm_leb_byte(&r, &op);
    switch (op)
    {
    case 0x41:
        (void)wasmvm_leb_s32(&r, &v32);
        out->lo = (uint32_t)v32;
        break;
    case 0x42:
        (void)wasmvm_leb_s64(&r, &v64);
        out->lo = (uint64_t)v64;
        break;
    case 0x43:
    {
        uint32_t u;

        memcpy(&u, b + r.pos, 4);
        out->lo = u;
        break;
    }
    case 0x44:
        memcpy(&out->lo, b + r.pos, 8);
        break;
    case 0xD0:
        break;
    case 0xD2:
        (void)wasmvm_leb_u32(&r, &x);
        out->lo = wasmvm_funcref_of(inst, x);
        break;
    case 0xFD: /* v128.const: 0xFD 12:u32, then 16 bytes (spec 5.4.8) */
        (void)wasmvm_leb_u32(&r, &x);
        memcpy(&out->lo, b + r.pos, 8);
        memcpy(&out->hi, b + r.pos + 8u, 8);
        break;
    default: /* 0x23 global.get, validated to an imported global */
        (void)wasmvm_leb_u32(&r, &x);
        *out = *inst->globals[x];
        break;
    }
    return WASMVM_OK;
}

/* Step 2: memory and tables defined here, within the host limits. */
static int alloc_storage(WasmvmInstance *inst, WasmvmError *err)
{
    const struct WasmvmMeta *mt = inst->meta;
    const WasmvmModule *m = inst->mod;
    uint32_t first = mt->table_total - m->table_count; /* imported tables come first */
    uint32_t i;

    if (m->memory_count == 1)
    {
        const WasmvmLimits *l = &m->memories[0];
        WasmvmMemory *mem = &inst->own_memory;

        if (l->min > inst->cfg.max_memory_pages)
        {
            return fail(err, WASMVM_ERR_LIMIT);
        }
        mem->pages = l->min;
        mem->size = (uint64_t)l->min * WASMVM_PAGE_SIZE;
        mem->max = (l->has_max && l->max < inst->cfg.max_memory_pages)
                       ? l->max
                       : inst->cfg.max_memory_pages;
        mem->has_type_max = l->has_max;
        mem->type_max = l->max;
        mem->data = calloc((mem->size == 0) ? 1u : (size_t)mem->size, 1);
        if (mem->data == NULL)
        {
            return fail(err, WASMVM_ERR_NOMEM);
        }
        inst->memory = mem;
    }
    inst->table_count = mt->table_total;
    for (i = first; i < mt->table_total; i++)
    {
        const WasmvmTableType *tt = &mt->table_types[i];
        WasmvmTableInst *t = &inst->own_tables[i];

        if (tt->limits.min > inst->cfg.max_table_size)
        {
            return fail(err, WASMVM_ERR_LIMIT);
        }
        t->reftype = tt->reftype;
        t->size = tt->limits.min;
        t->max = (tt->limits.has_max && tt->limits.max < inst->cfg.max_table_size)
                     ? tt->limits.max
                     : inst->cfg.max_table_size;
        t->has_type_max = tt->limits.has_max;
        t->type_max = tt->limits.max;
        t->refs = calloc((t->size == 0) ? 1u : t->size, sizeof(uint64_t));
        if (t->refs == NULL)
        {
            return fail(err, WASMVM_ERR_NOMEM);
        }
        inst->tables[i] = t;
    }
    return WASMVM_OK;
}

/* Step 3: globals in order, then the items of every element segment. */
static int eval_items(WasmvmInstance *inst, WasmvmError *err)
{
    const WasmvmModule *m = inst->mod;
    uint32_t i;
    uint32_t k;

    for (i = 0; i < m->global_count; i++)
    {
        uint32_t g = inst->meta->import_globals + i;

        inst->globals[g] = &inst->global_cells[g];
        (void)wasmvm_eval_const(inst, m->globals[i].init, inst->globals[g]);
    }
    for (i = 0; i < m->elem_count; i++)
    {
        const WasmvmElem *el = &m->elems[i];
        WasmvmReader r = {m->bytes, el->items.offset, el->items.offset + el->items.length};
        WasmvmElemInst *e = &inst->elems[i];

        e->refs = calloc((el->item_count == 0) ? 1u : el->item_count, sizeof(uint64_t));
        if (e->refs == NULL)
        {
            return fail(err, WASMVM_ERR_NOMEM);
        }
        e->count = el->item_count;
        for (k = 0; k < el->item_count; k++)
        {
            if (el->uses_exprs)
            {
                WasmvmConstExpr ce;

                WasmvmSlot ref;

                (void)wasmvm_read_const_expr(&r, &ce);
                (void)wasmvm_eval_const(inst, ce, &ref);
                e->refs[k] = ref.lo;
            }
            else
            {
                uint32_t f = 0;

                (void)wasmvm_leb_u32(&r, &f);
                e->refs[k] = wasmvm_funcref_of(inst, f);
            }
        }
    }
    return WASMVM_OK;
}

/* Steps 4 and 5: active segments are copied in, then dropped. */
static int init_segments(WasmvmInstance *inst, WasmvmError *err)
{
    const WasmvmModule *m = inst->mod;
    uint32_t i;
    uint64_t off = 0;
    WasmvmSlot cv;

    for (i = 0; i < m->elem_count; i++)
    {
        const WasmvmElem *el = &m->elems[i];
        WasmvmElemInst *e = &inst->elems[i];

        if (el->mode == 0)
        {
            WasmvmTableInst *t = inst->tables[el->table];

            (void)wasmvm_eval_const(inst, el->offset, &cv);
            off = (uint32_t)cv.lo;
            if (off + e->count > t->size)
            {
                return fail(err, WASMVM_ERR_TRAP); /* table.init traps (4.5.4) */
            }
            if (e->count != 0)
            {
                memcpy(t->refs + off, e->refs, (size_t)e->count * sizeof(uint64_t));
            }
        }
        if (el->mode != 1)
        {
            e->count = 0; /* elem.drop for active and declarative segments */
        }
    }
    for (i = 0; i < m->data_count; i++)
    {
        const WasmvmData *d = &m->datas[i];

        if (d->mode != 0)
        {
            continue;
        }
        (void)wasmvm_eval_const(inst, d->offset, &cv);
        off = (uint32_t)cv.lo;
        if (off + d->bytes.length > inst->memory->size)
        {
            return fail(err, WASMVM_ERR_TRAP); /* memory.init traps (4.5.4) */
        }
        if (d->bytes.length != 0)
        {
            memcpy(inst->memory->data + off, m->bytes + d->bytes.offset, d->bytes.length);
        }
        inst->data_dropped[i] = true;
    }
    return WASMVM_OK;
}

static int alloc_arrays(WasmvmInstance *inst, WasmvmError *err)
{
    const struct WasmvmMeta *mt = inst->meta;
    const WasmvmModule *m = inst->mod;

    uint32_t i;

    inst->host_funcs = calloc(mt->import_funcs + 1u, sizeof(WasmvmHostFunc *));
    inst->own_funcs = calloc(mt->func_total + 1u, sizeof(WasmvmFuncInst));
    inst->funcs = calloc(mt->func_total + 1u, sizeof(WasmvmFuncInst *));
    inst->globals = calloc(mt->global_total + 1u, sizeof(WasmvmSlot *));
    inst->global_cells = calloc(mt->global_total + 1u, sizeof(WasmvmSlot));
    inst->tables = calloc(mt->table_total + 1u, sizeof(WasmvmTableInst *));
    inst->own_tables = calloc(mt->table_total + 1u, sizeof(WasmvmTableInst));
    inst->elems = calloc(m->elem_count + 1u, sizeof(WasmvmElemInst));
    inst->data_dropped = calloc(m->data_count + 1u, sizeof(bool));
    inst->values = calloc(inst->cfg.max_value_slots + 1u, sizeof(WasmvmSlot));
    inst->flat = calloc(2u * (size_t)inst->cfg.max_value_slots + 2u, sizeof(uint64_t));
    inst->frames = calloc(inst->cfg.max_frames + 1u, sizeof(WasmvmFrame));
    inst->labels = calloc(inst->cfg.max_labels + 1u, sizeof(WasmvmLabel));
    if (inst->own_funcs != NULL && inst->funcs != NULL)
    {
        /* every function index first names this instance's own record;
         * imports of other instances' functions are re-pointed in step 1 */
        for (i = 0; i < mt->func_total; i++)
        {
            inst->own_funcs[i].owner = inst;
            inst->own_funcs[i].index = i;
            inst->funcs[i] = &inst->own_funcs[i];
        }
    }
    if (inst->host_funcs == NULL || inst->own_funcs == NULL || inst->funcs == NULL ||
        inst->global_cells == NULL || inst->own_tables == NULL ||
        inst->globals == NULL || inst->tables == NULL ||
        inst->elems == NULL || inst->data_dropped == NULL || inst->values == NULL ||
        inst->flat == NULL || inst->frames == NULL || inst->labels == NULL)
    {
        return fail(err, WASMVM_ERR_NOMEM);
    }
    return WASMVM_OK;
}

int wasmvm_instance_new(const WasmvmModule *module, const WasmvmHostTable *host,
                      const WasmvmConfig *cfg, WasmvmInstance **out, WasmvmError *err)
{
    WasmvmInstance *inst;
    int rc;

    if (out == NULL || module == NULL)
    {
        return fail(err, WASMVM_ERR_ARG);
    }
    *out = NULL;
    if (module->meta == NULL)
    {
        return fail(err, WASMVM_ERR_STATE); /* wasmvm_module_validate first */
    }
    inst = calloc(1, sizeof *inst);
    if (inst == NULL)
    {
        return fail(err, WASMVM_ERR_NOMEM);
    }
    inst->mod = module;
    inst->meta = module->meta;
    inst->pending_host = UINT32_MAX;
    if (cfg != NULL)
    {
        inst->cfg = *cfg;
    }
    else
    {
        wasmvm_config_default(&inst->cfg);
    }
    if (inst->cfg.max_memory_pages > WASMVM_SPEC_MAX_PAGES)
    {
        inst->cfg.max_memory_pages = WASMVM_SPEC_MAX_PAGES;
    }
    rc = alloc_arrays(inst, err);
    rc = (rc == WASMVM_OK) ? bind_imports(inst, host, err) : rc;
    rc = (rc == WASMVM_OK) ? alloc_storage(inst, err) : rc;
    rc = (rc == WASMVM_OK) ? eval_items(inst, err) : rc;
    rc = (rc == WASMVM_OK) ? init_segments(inst, err) : rc;
    if (rc == WASMVM_OK && module->has_start)
    {
        rc = wasmvm_call(inst, module->start_func, NULL, 0);
    }
    if (rc == WASMVM_ERR_TRAP)
    {
        /* a segment trapped: the writes of the segments before it stay in
         * imported tables and memories and may name functions of this
         * instance, which stay in the store (spec 4.5.4, steps of
         * table.init / memory.init done before the trap). So the instance
         * is handed back; it is not called, only kept and freed later. */
        inst->state = WASMVM_ST_TRAP;
        inst->trap = WASMVM_TRAP_NONE;
        *out = inst;
        return rc;
    }
    if (rc != WASMVM_OK)
    {
        wasmvm_instance_free(inst);
        return rc;
    }
    *out = inst;
    return WASMVM_OK;
}

int64_t wasmvm_instance_find_func(const WasmvmInstance *inst, const char *name)
{
    uint32_t i;

    if (inst == NULL || name == NULL)
    {
        return -1;
    }
    for (i = 0; i < inst->mod->export_count; i++)
    {
        const WasmvmExport *ex = &inst->mod->exports[i];

        if (ex->kind == WASMVM_KIND_FUNC && name_is(inst->mod, ex->name, name))
        {
            return ex->index;
        }
    }
    return -1;
}

int wasmvm_instance_find_export(const WasmvmInstance *inst, const char *name, size_t len,
                              uint8_t kind, uint32_t *index)
{
    uint32_t i;

    if (inst == NULL || (name == NULL && len != 0) || index == NULL)
    {
        return WASMVM_ERR_ARG;
    }
    for (i = 0; i < inst->mod->export_count; i++)
    {
        const WasmvmExport *ex = &inst->mod->exports[i];

        if (ex->kind == kind && ex->name.length == len &&
            (len == 0 || memcmp(inst->mod->bytes + ex->name.offset, name, len) == 0))
        {
            *index = ex->index;
            return WASMVM_OK;
        }
    }
    return WASMVM_ERR_INDEX;
}

int wasmvm_call(WasmvmInstance *inst, uint32_t func_index, const uint64_t *args, uint32_t arg_count)
{
    const WasmvmFuncType *ft;

    if (inst == NULL || (args == NULL && arg_count != 0))
    {
        return WASMVM_ERR_ARG;
    }
    /* after a trap a new call is allowed: a trap ends the computation, the
     * instance and its store stay (spec 4.4.8, 4.5.5 invocation) */
    if (inst->state != WASMVM_ST_IDLE && inst->state != WASMVM_ST_DONE &&
        inst->state != WASMVM_ST_TRAP)
    {
        return WASMVM_ERR_STATE;
    }
    if (func_index >= inst->meta->func_total)
    {
        return WASMVM_ERR_INDEX;
    }
    ft = &inst->mod->types[inst->meta->func_types[func_index]];
    if (arg_count != wasmvm_public_slots(ft->params, ft->param_count))
    {
        return WASMVM_ERR_TYPE; /* a v128 argument takes two slots */
    }
    if (ft->param_count > inst->cfg.max_value_slots || ft->result_count > inst->cfg.max_value_slots)
    {
        return WASMVM_ERR_LIMIT;
    }
    inst->value_top = 0;
    inst->frame_top = 0;
    inst->label_top = 0;
    inst->result_count = 0;
    inst->trap = WASMVM_TRAP_NONE;
    inst->bulk.left = 0;
    (void)wasmvm_from_public(inst->values, args, ft->params, ft->param_count);
    inst->value_top = ft->param_count;
    inst->call_type = ft;
    inst->state = WASMVM_ST_READY;
    if (func_index < inst->meta->import_funcs && inst->host_funcs[func_index] != NULL)
    {
        inst->pending_host = func_index; /* called from wasmvm_run */
        return WASMVM_OK;
    }
    /* a stack-limit trap on entry shows as WASMVM_RUN_TRAP from wasmvm_run; an
     * import of another instance's function enters that function */
    (void)wasmvm_enter(inst, inst, func_index);
    return WASMVM_OK;
}

int wasmvm_host_resume(WasmvmInstance *inst, const uint64_t *results, uint32_t result_count)
{
    if (inst == NULL || inst->state != WASMVM_ST_PARKED)
    {
        return WASMVM_ERR_STATE;
    }
    if (result_count != wasmvm_public_slots(inst->park_types, inst->park_results) ||
        (results == NULL && result_count != 0))
    {
        return WASMVM_ERR_TYPE; /* a v128 result takes two slots */
    }
    (void)wasmvm_from_public(inst->values + inst->value_top, results, inst->park_types,
                           inst->park_results);
    inst->value_top += inst->park_results;
    inst->state = WASMVM_ST_READY;
    if (inst->frame_top == 0)
    {
        inst->result_count = inst->park_results; /* the parked host call was the whole call */
    }
    return WASMVM_OK;
}

void wasmvm_host_trap(WasmvmInstance *inst)
{
    if (inst != NULL && inst->state == WASMVM_ST_PARKED)
    {
        inst->state = WASMVM_ST_TRAP;
        inst->trap = WASMVM_TRAP_HOST;
    }
}

const uint64_t *wasmvm_results(const WasmvmInstance *inst, uint32_t *count)
{
    uint32_t n;

    if (inst == NULL || inst->state != WASMVM_ST_DONE)
    {
        if (count != NULL)
        {
            *count = 0;
        }
        return NULL;
    }
    /* results in public slots: a v128 takes two (wasmvm_engine.h) */
    n = wasmvm_to_public(inst->flat, inst->values, inst->call_type->results, inst->result_count);
    if (count != NULL)
    {
        *count = n;
    }
    return inst->flat;
}

int wasmvm_trap_code(const WasmvmInstance *inst)
{
    return (inst != NULL && inst->state == WASMVM_ST_TRAP) ? inst->trap : WASMVM_TRAP_NONE;
}

uint8_t *wasmvm_instance_memory(WasmvmInstance *inst, uint64_t *size)
{
    if (inst == NULL || inst->memory == NULL)
    {
        if (size != NULL)
        {
            *size = 0;
        }
        return NULL;
    }
    if (size != NULL)
    {
        *size = inst->memory->size;
    }
    return inst->memory->data;
}

int wasmvm_global_get(const WasmvmInstance *inst, uint32_t index, uint64_t *value)
{
    if (inst == NULL || value == NULL || index >= inst->meta->global_total)
    {
        return WASMVM_ERR_INDEX;
    }
    value[0] = inst->globals[index]->lo;
    if (inst->meta->global_types[index].valtype == WASMVM_V128)
    {
        value[1] = inst->globals[index]->hi;
    }
    return WASMVM_OK;
}

uint8_t wasmvm_global_type(const WasmvmInstance *inst, uint32_t index)
{
    if (inst == NULL || index >= inst->meta->global_total)
    {
        return 0;
    }
    return inst->meta->global_types[index].valtype;
}

int wasmvm_funcref_info(uint64_t ref, WasmvmInstance **owner, uint32_t *index)
{
    const WasmvmFuncInst *f = (const WasmvmFuncInst *)(uintptr_t)ref;

    if (f == NULL)
    {
        return WASMVM_ERR_ARG;
    }
    if (owner != NULL)
    {
        *owner = f->owner;
    }
    if (index != NULL)
    {
        *index = f->index;
    }
    return WASMVM_OK;
}

const char *wasmvm_trap_text(int trap)
{
    switch (trap)
    {
    case WASMVM_TRAP_NONE: return "no trap";
    case WASMVM_TRAP_UNREACHABLE: return "unreachable executed";
    case WASMVM_TRAP_DIV_ZERO: return "integer divide by zero";
    case WASMVM_TRAP_INT_OVERFLOW: return "integer overflow";
    case WASMVM_TRAP_BAD_CONVERSION: return "invalid conversion to integer";
    case WASMVM_TRAP_MEMORY_OOB: return "out of bounds memory access";
    case WASMVM_TRAP_TABLE_OOB: return "out of bounds table access";
    case WASMVM_TRAP_NULL_ELEMENT: return "uninitialized element";
    case WASMVM_TRAP_INDIRECT_TYPE: return "indirect call type mismatch";
    case WASMVM_TRAP_STACK_EXHAUSTED: return "call stack exhausted";
    case WASMVM_TRAP_HOST: return "host function trapped";
    default: return "unknown trap";
    }
}
