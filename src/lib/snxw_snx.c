/*
 * snxw_snx.c - read the sintranx custom sections of a decoded .snx module.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * Section layouts: docs/snx-format.md Part B, "Decided by the owner,
 * 2026-12-04". Numbers are LEB128 u32 (spec 2.0 section 5.2.2), names are
 * WebAssembly names (spec 5.2.4), as in Part A.
 */
#include <string.h>

#include "snxw/snxw_leb.h"
#include "snxw/snxw_snx.h"
#include "snxw_internal.h"

/* A reader over the payload of custom section `idx`. */
static SnxwReader payload_reader(const SnxwModule *mod, int idx)
{
    SnxwReader r;
    const SnxwSpan *p = &mod->customs[idx].payload;

    r.base = mod->bytes;
    r.pos = p->offset;
    r.end = p->offset + p->length;
    return r;
}

/* True when span `s` of the module buffer holds exactly `text`. */
static bool span_equals(const SnxwModule *mod, SnxwSpan s, const char *text)
{
    size_t n = strlen(text);

    return s.length == n && memcmp(mod->bytes + s.offset, text, n) == 0;
}

int snxw_snx_info(const SnxwModule *mod, SnxwSnxInfo *out)
{
    SnxwReader r;
    uint32_t version = 0;
    int idx;

    if (out != NULL)
    {
        memset(out, 0, sizeof *out);
    }
    if (mod == NULL || out == NULL)
    {
        return SNXW_ERR_ARG;
    }

    /* snx.version: one u32, nothing after it (B.2). */
    idx = snxw_module_find_custom(mod, "snx.version", 11u);
    if (idx < 0)
    {
        return SNXW_ERR_SNX_NO_VERSION;
    }
    r = payload_reader(mod, idx);
    if (snxw_leb_u32(&r, &version) != SNXW_OK || r.pos != r.end || version == 0u)
    {
        return SNXW_ERR_SNX_MALFORMED;
    }
    if (version > SNXW_SNX_FORMAT_VERSION)
    {
        return SNXW_ERR_SNX_TOO_NEW;
    }

    /* snx.name (optional): program name, language, compiler version (B.7). */
    idx = snxw_module_find_custom(mod, "snx.name", 8u);
    if (idx >= 0)
    {
        SnxwSnxInfo tmp;

        memset(&tmp, 0, sizeof tmp);
        r = payload_reader(mod, idx);
        if (snxw_read_name(&r, &tmp.program_name) != SNXW_OK ||
            snxw_read_name(&r, &tmp.language) != SNXW_OK ||
            snxw_read_name(&r, &tmp.compiler) != SNXW_OK || r.pos != r.end)
        {
            return SNXW_ERR_SNX_MALFORMED;
        }
        out->program_name = tmp.program_name;
        out->language = tmp.language;
        out->compiler = tmp.compiler;
        out->has_name = true;
    }
    out->format_version = version;
    return SNXW_OK;
}

/* True when type index `t` is (i32 i32 i32) -> i32 (the door, B.3). */
static bool is_door_type(const SnxwModule *mod, uint32_t t)
{
    const SnxwFuncType *ft;

    if (t >= mod->type_count)
    {
        return false;
    }
    ft = &mod->types[t];
    return ft->param_count == 3u && ft->result_count == 1u && ft->params[0] == SNXW_I32 &&
           ft->params[1] == SNXW_I32 && ft->params[2] == SNXW_I32 &&
           ft->results[0] == SNXW_I32;
}

/* Type index of function `f` in the function index space (imports first,
 * spec 2.5.1), or UINT32_MAX when out of range. */
static uint32_t func_type_of(const SnxwModule *mod, uint32_t f)
{
    uint32_t i;
    uint32_t n = 0;

    for (i = 0; i < mod->import_count; i++)
    {
        if (mod->imports[i].kind == SNXW_KIND_FUNC)
        {
            if (n == f)
            {
                return mod->imports[i].func_type;
            }
            n++;
        }
    }
    if (f - n < mod->func_count)
    {
        return mod->func_types[f - n];
    }
    return UINT32_MAX;
}

int snxw_snx_check_entry(const SnxwModule *mod, SnxwSnxEntry *out)
{
    uint32_t i;

    if (out != NULL)
    {
        memset(out, 0, sizeof *out);
    }
    if (mod == NULL || out == NULL)
    {
        return SNXW_ERR_ARG;
    }

    for (i = 0; i < mod->import_count; i++)
    {
        const SnxwImport *im = &mod->imports[i];

        if (span_equals(mod, im->module_name, "snx") &&
            span_equals(mod, im->field_name, "mon_call"))
        {
            if (im->kind == SNXW_KIND_FUNC && is_door_type(mod, im->func_type))
            {
                out->has_mon_call = true;
            }
            else
            {
                out->mon_call_wrong_type = true;
            }
        }
        else
        {
            out->other_import_count++;
        }
    }

    for (i = 0; i < mod->export_count; i++)
    {
        const SnxwExport *ex = &mod->exports[i];

        if (ex->kind == SNXW_KIND_FUNC && span_equals(mod, ex->name, "_start"))
        {
            uint32_t t = func_type_of(mod, ex->index);

            out->has_start = t < mod->type_count && mod->types[t].param_count == 0u &&
                             mod->types[t].result_count == 0u;
        }
        else if (ex->kind == SNXW_KIND_MEMORY && span_equals(mod, ex->name, "memory"))
        {
            out->has_memory = true;
        }
    }
    return SNXW_OK;
}
