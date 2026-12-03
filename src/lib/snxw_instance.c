/*
 * snxw_instance.c - instantiation (spec 2.0 section 4.5.4) and the public
 * call interface of an instance.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * Order of work, as spec 4.5.4 "Instantiation" gives it:
 *   1. match every import against the host table (types must be equal);
 *   2. allocate memory, tables and globals (4.5.3 allocation);
 *   3. evaluate global initialisers and element segment items;
 *   4. initialise active element segments, then drop them (and declarative ones);
 *   5. initialise active data segments, then drop them;
 *   6. the start function - here only prepared as the first call, so it runs
 *      under snxw_run with a budget like any other call.
 * A segment out of bounds in step 4 or 5 is a trap: instantiation fails.
 */
#include <stdlib.h>
#include <string.h>

#include "snxw_engine_internal.h"

static int fail(SnxwError *err, int code)
{
    if (err != NULL)
    {
        err->code = (SnxwResult)code;
        err->offset = 0;
        err->section_id = 0xFF;
    }
    return code;
}

void snxw_config_default(SnxwConfig *cfg)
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

void snxw_instance_free(SnxwInstance *inst)
{
    uint32_t i;

    if (inst == NULL)
    {
        return;
    }
    for (i = 0; inst->tables != NULL && i < inst->table_count; i++)
    {
        free(inst->tables[i].refs);
    }
    for (i = 0; inst->elems != NULL && i < inst->mod->elem_count; i++)
    {
        free(inst->elems[i].refs);
    }
    free(inst->tables);
    free(inst->elems);
    free(inst->host_funcs);
    free(inst->mem);
    free(inst->globals);
    free(inst->data_dropped);
    free(inst->values);
    free(inst->frames);
    free(inst->labels);
    free(inst);
}

static bool name_is(const SnxwModule *m, SnxwSpan s, const char *name)
{
    size_t n = (name != NULL) ? strlen(name) : 0;

    return name != NULL && s.length == n && memcmp(m->bytes + s.offset, name, n) == 0;
}

/* Find the host function for import `im` (spec 4.5.4 step: external types
 * must match, 4.5.3.1 "Import Subtyping": for functions, types are equal). */
static const SnxwHostFunc *find_host_func(const SnxwModule *m, const SnxwImport *im,
                                          const SnxwHostTable *host)
{
    const SnxwFuncType *ft = &m->types[im->func_type];
    uint32_t i;

    for (i = 0; host != NULL && i < host->func_count; i++)
    {
        const SnxwHostFunc *h = &host->funcs[i];

        if (!name_is(m, im->module_name, h->module) || !name_is(m, im->field_name, h->field))
        {
            continue;
        }
        if (h->fn == NULL || h->param_count != ft->param_count ||
            h->result_count != ft->result_count || h->result_count > 16u ||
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

static const SnxwHostGlobal *find_host_global(const SnxwModule *m, const SnxwImport *im,
                                              const SnxwHostTable *host)
{
    uint32_t i;

    for (i = 0; host != NULL && i < host->global_count; i++)
    {
        const SnxwHostGlobal *g = &host->globals[i];

        if (name_is(m, im->module_name, g->module) && name_is(m, im->field_name, g->field))
        {
            return (g->valtype == im->global.valtype && g->is_mutable == im->global.is_mutable)
                       ? g
                       : NULL;
        }
    }
    return NULL;
}

/* Step 1: imports. Tables and memories cannot be imported yet. */
static int bind_imports(SnxwInstance *inst, const SnxwHostTable *host, SnxwError *err)
{
    const SnxwModule *m = inst->mod;
    uint32_t nf = 0;
    uint32_t ng = 0;
    uint32_t i;

    for (i = 0; i < m->import_count; i++)
    {
        const SnxwImport *im = &m->imports[i];

        if (im->kind == SNXW_KIND_FUNC)
        {
            inst->host_funcs[nf] = find_host_func(m, im, host);
            if (inst->host_funcs[nf++] == NULL)
            {
                return fail(err, SNXW_ERR_IMPORT);
            }
        }
        else if (im->kind == SNXW_KIND_GLOBAL)
        {
            const SnxwHostGlobal *g = find_host_global(m, im, host);

            if (g == NULL)
            {
                return fail(err, SNXW_ERR_IMPORT);
            }
            inst->globals[ng++] = g->value;
        }
        else
        {
            return fail(err, SNXW_ERR_UNSUPPORTED); /* PLAN.md: table/memory imports */
        }
    }
    return SNXW_OK;
}

int snxw_eval_const(const SnxwInstance *inst, SnxwConstExpr e, uint64_t *out)
{
    const uint8_t *b = inst->mod->bytes;
    SnxwReader r = {b, e.offset, e.offset + e.length};
    uint8_t op = 0;
    int32_t v32 = 0;
    int64_t v64 = 0;
    uint32_t x = 0;

    (void)snxw_leb_byte(&r, &op);
    switch (op)
    {
    case 0x41:
        (void)snxw_leb_s32(&r, &v32);
        *out = (uint32_t)v32;
        break;
    case 0x42:
        (void)snxw_leb_s64(&r, &v64);
        *out = (uint64_t)v64;
        break;
    case 0x43:
    {
        uint32_t u;

        memcpy(&u, b + r.pos, 4);
        *out = u;
        break;
    }
    case 0x44:
        memcpy(out, b + r.pos, 8);
        break;
    case 0xD0:
        *out = 0;
        break;
    case 0xD2:
        (void)snxw_leb_u32(&r, &x);
        *out = (uint64_t)x + 1u;
        break;
    default: /* 0x23 global.get, validated to an earlier global */
        (void)snxw_leb_u32(&r, &x);
        *out = inst->globals[x];
        break;
    }
    return SNXW_OK;
}

/* Step 2: memory and tables, within the host limits. */
static int alloc_storage(SnxwInstance *inst, SnxwError *err)
{
    const struct SnxwMeta *mt = inst->meta;
    uint32_t i;

    if (mt->memory_total == 1)
    {
        const SnxwLimits *l = &mt->memory;

        if (l->min > inst->cfg.max_memory_pages)
        {
            return fail(err, SNXW_ERR_LIMIT);
        }
        inst->has_mem = true;
        inst->mem_pages = l->min;
        inst->mem_size = (uint64_t)l->min * SNXW_PAGE_SIZE;
        inst->mem_max = (l->has_max && l->max < inst->cfg.max_memory_pages)
                            ? l->max
                            : inst->cfg.max_memory_pages;
        inst->mem = calloc((inst->mem_size == 0) ? 1u : (size_t)inst->mem_size, 1);
        if (inst->mem == NULL)
        {
            return fail(err, SNXW_ERR_NOMEM);
        }
    }
    inst->table_count = mt->table_total;
    for (i = 0; i < mt->table_total; i++)
    {
        const SnxwTableType *tt = &mt->table_types[i];
        SnxwTableInst *t = &inst->tables[i];

        if (tt->limits.min > inst->cfg.max_table_size)
        {
            return fail(err, SNXW_ERR_LIMIT);
        }
        t->reftype = tt->reftype;
        t->size = tt->limits.min;
        t->max = (tt->limits.has_max && tt->limits.max < inst->cfg.max_table_size)
                     ? tt->limits.max
                     : inst->cfg.max_table_size;
        t->refs = calloc((t->size == 0) ? 1u : t->size, sizeof(uint64_t));
        if (t->refs == NULL)
        {
            return fail(err, SNXW_ERR_NOMEM);
        }
    }
    return SNXW_OK;
}

/* Step 3: globals in order, then the items of every element segment. */
static int eval_items(SnxwInstance *inst, SnxwError *err)
{
    const SnxwModule *m = inst->mod;
    uint32_t i;
    uint32_t k;

    for (i = 0; i < m->global_count; i++)
    {
        uint64_t *slot = &inst->globals[inst->meta->import_globals + i];

        (void)snxw_eval_const(inst, m->globals[i].init, slot);
    }
    for (i = 0; i < m->elem_count; i++)
    {
        const SnxwElem *el = &m->elems[i];
        SnxwReader r = {m->bytes, el->items.offset, el->items.offset + el->items.length};
        SnxwElemInst *e = &inst->elems[i];

        e->refs = calloc((el->item_count == 0) ? 1u : el->item_count, sizeof(uint64_t));
        if (e->refs == NULL)
        {
            return fail(err, SNXW_ERR_NOMEM);
        }
        e->count = el->item_count;
        for (k = 0; k < el->item_count; k++)
        {
            if (el->uses_exprs)
            {
                SnxwConstExpr ce;

                (void)snxw_read_const_expr(&r, &ce);
                (void)snxw_eval_const(inst, ce, &e->refs[k]);
            }
            else
            {
                uint32_t f = 0;

                (void)snxw_leb_u32(&r, &f);
                e->refs[k] = (uint64_t)f + 1u;
            }
        }
    }
    return SNXW_OK;
}

/* Steps 4 and 5: active segments are copied in, then dropped. */
static int init_segments(SnxwInstance *inst, SnxwError *err)
{
    const SnxwModule *m = inst->mod;
    uint32_t i;
    uint64_t off = 0;

    for (i = 0; i < m->elem_count; i++)
    {
        const SnxwElem *el = &m->elems[i];
        SnxwElemInst *e = &inst->elems[i];

        if (el->mode == 0)
        {
            SnxwTableInst *t = &inst->tables[el->table];

            (void)snxw_eval_const(inst, el->offset, &off);
            off = (uint32_t)off;
            if (off + e->count > t->size)
            {
                return fail(err, SNXW_ERR_TRAP); /* table.init traps (4.5.4) */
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
        const SnxwData *d = &m->datas[i];

        if (d->mode != 0)
        {
            continue;
        }
        (void)snxw_eval_const(inst, d->offset, &off);
        off = (uint32_t)off;
        if (off + d->bytes.length > inst->mem_size)
        {
            return fail(err, SNXW_ERR_TRAP); /* memory.init traps (4.5.4) */
        }
        if (d->bytes.length != 0)
        {
            memcpy(inst->mem + off, m->bytes + d->bytes.offset, d->bytes.length);
        }
        inst->data_dropped[i] = true;
    }
    return SNXW_OK;
}

static int alloc_arrays(SnxwInstance *inst, SnxwError *err)
{
    const struct SnxwMeta *mt = inst->meta;
    const SnxwModule *m = inst->mod;

    inst->host_funcs = calloc(mt->import_funcs + 1u, sizeof(SnxwHostFunc *));
    inst->globals = calloc(mt->global_total + 1u, sizeof(uint64_t));
    inst->tables = calloc(mt->table_total + 1u, sizeof(SnxwTableInst));
    inst->elems = calloc(m->elem_count + 1u, sizeof(SnxwElemInst));
    inst->data_dropped = calloc(m->data_count + 1u, sizeof(bool));
    inst->values = calloc(inst->cfg.max_value_slots + 1u, sizeof(uint64_t));
    inst->frames = calloc(inst->cfg.max_frames + 1u, sizeof(SnxwFrame));
    inst->labels = calloc(inst->cfg.max_labels + 1u, sizeof(SnxwLabel));
    if (inst->host_funcs == NULL || inst->globals == NULL || inst->tables == NULL ||
        inst->elems == NULL || inst->data_dropped == NULL || inst->values == NULL ||
        inst->frames == NULL || inst->labels == NULL)
    {
        return fail(err, SNXW_ERR_NOMEM);
    }
    return SNXW_OK;
}

int snxw_instance_new(const SnxwModule *module, const SnxwHostTable *host,
                      const SnxwConfig *cfg, SnxwInstance **out, SnxwError *err)
{
    SnxwInstance *inst;
    int rc;

    if (out == NULL || module == NULL)
    {
        return fail(err, SNXW_ERR_ARG);
    }
    *out = NULL;
    if (module->meta == NULL)
    {
        return fail(err, SNXW_ERR_STATE); /* snxw_module_validate first */
    }
    inst = calloc(1, sizeof *inst);
    if (inst == NULL)
    {
        return fail(err, SNXW_ERR_NOMEM);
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
        snxw_config_default(&inst->cfg);
    }
    if (inst->cfg.max_memory_pages > SNXW_SPEC_MAX_PAGES)
    {
        inst->cfg.max_memory_pages = SNXW_SPEC_MAX_PAGES;
    }
    rc = alloc_arrays(inst, err);
    rc = (rc == SNXW_OK) ? bind_imports(inst, host, err) : rc;
    rc = (rc == SNXW_OK) ? alloc_storage(inst, err) : rc;
    rc = (rc == SNXW_OK) ? eval_items(inst, err) : rc;
    rc = (rc == SNXW_OK) ? init_segments(inst, err) : rc;
    if (rc == SNXW_OK && module->has_start)
    {
        rc = snxw_call(inst, module->start_func, NULL, 0);
    }
    if (rc != SNXW_OK)
    {
        snxw_instance_free(inst);
        return rc;
    }
    *out = inst;
    return SNXW_OK;
}

int64_t snxw_instance_find_func(const SnxwInstance *inst, const char *name)
{
    uint32_t i;

    if (inst == NULL || name == NULL)
    {
        return -1;
    }
    for (i = 0; i < inst->mod->export_count; i++)
    {
        const SnxwExport *ex = &inst->mod->exports[i];

        if (ex->kind == SNXW_KIND_FUNC && name_is(inst->mod, ex->name, name))
        {
            return ex->index;
        }
    }
    return -1;
}

int snxw_call(SnxwInstance *inst, uint32_t func_index, const uint64_t *args, uint32_t arg_count)
{
    const SnxwFuncType *ft;

    if (inst == NULL || (args == NULL && arg_count != 0))
    {
        return SNXW_ERR_ARG;
    }
    if (inst->state != SNXW_ST_IDLE && inst->state != SNXW_ST_DONE)
    {
        return SNXW_ERR_STATE;
    }
    if (func_index >= inst->meta->func_total)
    {
        return SNXW_ERR_INDEX;
    }
    ft = &inst->mod->types[inst->meta->func_types[func_index]];
    if (arg_count != ft->param_count)
    {
        return SNXW_ERR_TYPE;
    }
    if (ft->param_count > inst->cfg.max_value_slots || ft->result_count > inst->cfg.max_value_slots)
    {
        return SNXW_ERR_LIMIT;
    }
    inst->value_top = 0;
    inst->frame_top = 0;
    inst->label_top = 0;
    inst->result_count = 0;
    if (arg_count != 0)
    {
        memcpy(inst->values, args, (size_t)arg_count * sizeof(uint64_t));
    }
    inst->value_top = arg_count;
    inst->state = SNXW_ST_READY;
    if (func_index < inst->meta->import_funcs)
    {
        inst->pending_host = func_index; /* called from snxw_run */
        return SNXW_OK;
    }
    /* a stack-limit trap on entry shows as SNXW_RUN_TRAP from snxw_run */
    (void)snxw_enter(inst, func_index);
    return SNXW_OK;
}

int snxw_host_resume(SnxwInstance *inst, const uint64_t *results, uint32_t result_count)
{
    uint32_t i;

    if (inst == NULL || inst->state != SNXW_ST_PARKED)
    {
        return SNXW_ERR_STATE;
    }
    if (result_count != inst->park_results || (results == NULL && result_count != 0))
    {
        return SNXW_ERR_TYPE;
    }
    for (i = 0; i < result_count; i++)
    {
        inst->values[inst->value_top++] = results[i];
    }
    inst->state = SNXW_ST_READY;
    if (inst->frame_top == 0)
    {
        inst->result_count = result_count; /* the parked host call was the whole call */
    }
    return SNXW_OK;
}

void snxw_host_trap(SnxwInstance *inst)
{
    if (inst != NULL && inst->state == SNXW_ST_PARKED)
    {
        inst->state = SNXW_ST_TRAP;
        inst->trap = SNXW_TRAP_HOST;
    }
}

const uint64_t *snxw_results(const SnxwInstance *inst, uint32_t *count)
{
    if (inst == NULL || inst->state != SNXW_ST_DONE)
    {
        if (count != NULL)
        {
            *count = 0;
        }
        return NULL;
    }
    if (count != NULL)
    {
        *count = inst->result_count;
    }
    return inst->values;
}

int snxw_trap_code(const SnxwInstance *inst)
{
    return (inst != NULL && inst->state == SNXW_ST_TRAP) ? inst->trap : SNXW_TRAP_NONE;
}

uint8_t *snxw_instance_memory(SnxwInstance *inst, uint64_t *size)
{
    if (inst == NULL || !inst->has_mem)
    {
        if (size != NULL)
        {
            *size = 0;
        }
        return NULL;
    }
    if (size != NULL)
    {
        *size = inst->mem_size;
    }
    return inst->mem;
}

int snxw_global_get(const SnxwInstance *inst, uint32_t index, uint64_t *value)
{
    if (inst == NULL || value == NULL || index >= inst->meta->global_total)
    {
        return SNXW_ERR_INDEX;
    }
    *value = inst->globals[index];
    return SNXW_OK;
}

const char *snxw_trap_text(int trap)
{
    switch (trap)
    {
    case SNXW_TRAP_NONE: return "no trap";
    case SNXW_TRAP_UNREACHABLE: return "unreachable executed";
    case SNXW_TRAP_DIV_ZERO: return "integer divide by zero";
    case SNXW_TRAP_INT_OVERFLOW: return "integer overflow";
    case SNXW_TRAP_BAD_CONVERSION: return "invalid conversion to integer";
    case SNXW_TRAP_MEMORY_OOB: return "out of bounds memory access";
    case SNXW_TRAP_TABLE_OOB: return "out of bounds table access";
    case SNXW_TRAP_NULL_ELEMENT: return "uninitialized element";
    case SNXW_TRAP_INDIRECT_TYPE: return "indirect call type mismatch";
    case SNXW_TRAP_STACK_EXHAUSTED: return "call stack exhausted";
    case SNXW_TRAP_HOST: return "host function trapped";
    default: return "unknown trap";
    }
}
