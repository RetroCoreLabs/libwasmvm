/*
 * wasmvm_sections.c - one reader per standard section of a module.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * WebAssembly Core Specification 2.0, section 5.5 "Modules". Each reader
 * gets a WasmvmReader that covers exactly the section contents; the caller
 * (wasmvm_module.c) checks afterwards that the reader reached the end.
 * Each reader fills its arrays in the WasmvmModule; on failure the arrays
 * already stored are freed later by wasmvm_module_free.
 */
#include "wasmvm_internal.h"

#include <stdlib.h>

/* Read a vector of value types into dst (spec 5.1.3 vec + 5.3.4). */
static int read_valtype_vec(WasmvmReader *r, uint8_t *dst, size_t room, uint32_t *count)
{
    uint32_t n;
    uint32_t i;
    int rc = wasmvm_leb_u32(r, &n);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    /* Each type is one byte, so n cannot exceed the bytes left. */
    if ((size_t)n > r->end - r->pos || (size_t)n > room)
    {
        return WASMVM_ERR_TRUNCATED;
    }
    for (i = 0; i < n; i++)
    {
        rc = wasmvm_read_valtype(r, &dst[i]);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
    }
    *count = n;
    return WASMVM_OK;
}

/* Type section, id 1 (spec 5.5.4): vec(functype); functype = 0x60 vec vec. */
int wasmvm_sec_type(WasmvmReader *r, WasmvmModule *m)
{
    uint32_t n;
    uint32_t i;
    size_t used = 0;
    size_t room = r->end - r->pos;
    int rc = wasmvm_leb_u32(r, &n);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    /* Smallest functype is 3 bytes: 0x60, 0x00, 0x00. */
    rc = wasmvm_alloc_vec(r, n, sizeof *m->types, 3, (void **)&m->types);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    /* Every value type takes one byte of the section, so the section size
     * is enough storage for all of them. */
    m->valtypes = malloc(room > 0 ? room : 1);
    if (m->valtypes == NULL)
    {
        return WASMVM_ERR_NOMEM;
    }
    for (i = 0; i < n; i++)
    {
        WasmvmFuncType *t = &m->types[i];
        size_t at = r->pos;
        uint8_t tag;

        rc = wasmvm_leb_byte(r, &tag);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
        if (tag != 0x60u)
        {
            return wasmvm_fail_at(r, at, WASMVM_ERR_BAD_TYPE);
        }
        t->params = m->valtypes + used;
        rc = read_valtype_vec(r, m->valtypes + used, room - used, &t->param_count);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
        used += t->param_count;
        t->results = m->valtypes + used;
        rc = read_valtype_vec(r, m->valtypes + used, room - used, &t->result_count);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
        used += t->result_count;
        m->type_count = i + 1u;
    }
    return WASMVM_OK;
}

/* Read a table type (spec 5.3.9): reftype then limits. */
static int read_tabletype(WasmvmReader *r, WasmvmTableType *t)
{
    int rc = wasmvm_read_reftype(r, &t->reftype);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    return wasmvm_read_limits(r, &t->limits);
}

/* Read a global type (spec 5.3.10): valtype then mut byte 0x00/0x01. */
static int read_globaltype(WasmvmReader *r, WasmvmGlobalType *g)
{
    size_t at;
    uint8_t mut;
    int rc = wasmvm_read_valtype(r, &g->valtype);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    at = r->pos;
    rc = wasmvm_leb_byte(r, &mut);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    if (mut > 1u)
    {
        return wasmvm_fail_at(r, at, WASMVM_ERR_BAD_MUT);
    }
    g->is_mutable = (mut == 1u);
    return WASMVM_OK;
}

/* Read the description part of one import (spec 5.5.5). */
static int read_import_desc(WasmvmReader *r, WasmvmImport *imp)
{
    size_t at = r->pos;
    int rc = wasmvm_leb_byte(r, &imp->kind);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    switch (imp->kind)
    {
    case WASMVM_KIND_FUNC:
        return wasmvm_leb_u32(r, &imp->func_type);
    case WASMVM_KIND_TABLE:
        return read_tabletype(r, &imp->table);
    case WASMVM_KIND_MEMORY:
        return wasmvm_read_limits(r, &imp->memory);
    case WASMVM_KIND_GLOBAL:
        return read_globaltype(r, &imp->global);
    default:
        return wasmvm_fail_at(r, at, WASMVM_ERR_BAD_KIND);
    }
}

/* Import section, id 2 (spec 5.5.5): vec(import); import = name name desc. */
int wasmvm_sec_import(WasmvmReader *r, WasmvmModule *m)
{
    uint32_t n;
    uint32_t i;
    int rc = wasmvm_leb_u32(r, &n);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    /* Smallest import: 0x00 0x00 0x00 0x00 (two empty names, func type 0). */
    rc = wasmvm_alloc_vec(r, n, sizeof *m->imports, 4, (void **)&m->imports);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    for (i = 0; i < n; i++)
    {
        WasmvmImport *imp = &m->imports[i];

        rc = wasmvm_read_name(r, &imp->module_name);
        if (rc == WASMVM_OK)
        {
            rc = wasmvm_read_name(r, &imp->field_name);
        }
        if (rc == WASMVM_OK)
        {
            rc = read_import_desc(r, imp);
        }
        if (rc != WASMVM_OK)
        {
            return rc;
        }
        m->import_count = i + 1u;
    }
    return WASMVM_OK;
}

/* Read a vec(u32) into a fresh array (used by the function section). */
static int read_u32_vec(WasmvmReader *r, uint32_t **out, uint32_t *count)
{
    uint32_t n;
    uint32_t i;
    int rc = wasmvm_leb_u32(r, &n);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    rc = wasmvm_alloc_vec(r, n, sizeof **out, 1, (void **)out);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    for (i = 0; i < n; i++)
    {
        rc = wasmvm_leb_u32(r, &(*out)[i]);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
        *count = i + 1u;
    }
    return WASMVM_OK;
}

/* Function section, id 3 (spec 5.5.6): vec(typeidx). */
int wasmvm_sec_function(WasmvmReader *r, WasmvmModule *m)
{
    return read_u32_vec(r, &m->func_types, &m->func_count);
}

/* Table section, id 4 (spec 5.5.7): vec(tabletype). */
int wasmvm_sec_table(WasmvmReader *r, WasmvmModule *m)
{
    uint32_t n;
    uint32_t i;
    int rc = wasmvm_leb_u32(r, &n);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    rc = wasmvm_alloc_vec(r, n, sizeof *m->tables, 3, (void **)&m->tables);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    for (i = 0; i < n; i++)
    {
        rc = read_tabletype(r, &m->tables[i]);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
        m->table_count = i + 1u;
    }
    return WASMVM_OK;
}

/* Memory section, id 5 (spec 5.5.8): vec(memtype); memtype = limits. */
int wasmvm_sec_memory(WasmvmReader *r, WasmvmModule *m)
{
    uint32_t n;
    uint32_t i;
    int rc = wasmvm_leb_u32(r, &n);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    rc = wasmvm_alloc_vec(r, n, sizeof *m->memories, 2, (void **)&m->memories);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    for (i = 0; i < n; i++)
    {
        rc = wasmvm_read_limits(r, &m->memories[i]);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
        m->memory_count = i + 1u;
    }
    return WASMVM_OK;
}

/* Global section, id 6 (spec 5.5.9): vec(global); global = globaltype expr. */
int wasmvm_sec_global(WasmvmReader *r, WasmvmModule *m)
{
    uint32_t n;
    uint32_t i;
    int rc = wasmvm_leb_u32(r, &n);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    /* Smallest global: valtype, mut, 0x0B = 3 bytes. */
    rc = wasmvm_alloc_vec(r, n, sizeof *m->globals, 3, (void **)&m->globals);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    for (i = 0; i < n; i++)
    {
        rc = read_globaltype(r, &m->globals[i].type);
        if (rc == WASMVM_OK)
        {
            rc = wasmvm_read_const_expr(r, &m->globals[i].init);
        }
        if (rc != WASMVM_OK)
        {
            return rc;
        }
        m->global_count = i + 1u;
    }
    return WASMVM_OK;
}

/* Export section, id 7 (spec 5.5.10): vec(export); export = name kind idx. */
int wasmvm_sec_export(WasmvmReader *r, WasmvmModule *m)
{
    uint32_t n;
    uint32_t i;
    int rc = wasmvm_leb_u32(r, &n);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    rc = wasmvm_alloc_vec(r, n, sizeof *m->exports, 3, (void **)&m->exports);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    for (i = 0; i < n; i++)
    {
        WasmvmExport *e = &m->exports[i];
        size_t at;

        rc = wasmvm_read_name(r, &e->name);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
        at = r->pos;
        rc = wasmvm_leb_byte(r, &e->kind);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
        if (e->kind > WASMVM_KIND_GLOBAL)
        {
            return wasmvm_fail_at(r, at, WASMVM_ERR_BAD_KIND);
        }
        rc = wasmvm_leb_u32(r, &e->index);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
        m->export_count = i + 1u;
    }
    return WASMVM_OK;
}

/* Start section, id 8 (spec 5.5.11): one funcidx. */
int wasmvm_sec_start(WasmvmReader *r, WasmvmModule *m)
{
    int rc = wasmvm_leb_u32(r, &m->start_func);

    if (rc == WASMVM_OK)
    {
        m->has_start = true;
    }
    return rc;
}

/* Data count section, id 12 (spec 5.5.15): one u32. */
int wasmvm_sec_datacount(WasmvmReader *r, WasmvmModule *m)
{
    int rc = wasmvm_leb_u32(r, &m->data_count_value);

    if (rc == WASMVM_OK)
    {
        m->has_data_count = true;
    }
    return rc;
}

/* Custom section, id 0 (spec 5.5.3): name, then any bytes to the end. */
int wasmvm_sec_custom(WasmvmReader *r, WasmvmModule *m, uint8_t after_id)
{
    WasmvmCustom *grown;
    WasmvmCustom *c;
    int rc;

    if (m->custom_count == UINT32_MAX)
    {
        return WASMVM_ERR_LIMIT;
    }
    grown = realloc(m->customs, ((size_t)m->custom_count + 1u) * sizeof *grown);
    if (grown == NULL)
    {
        return WASMVM_ERR_NOMEM;
    }
    m->customs = grown;
    c = &m->customs[m->custom_count];
    rc = wasmvm_read_name(r, &c->name);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    c->payload.offset = r->pos;
    c->payload.length = r->end - r->pos;
    c->after_id = after_id;
    r->pos = r->end;
    m->custom_count++;
    return WASMVM_OK;
}
