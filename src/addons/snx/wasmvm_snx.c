/*
 * wasmvm_snx.c - read the sintranx custom sections of a decoded .snx module.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * Section layouts: docs/snx-format.md Part B, "Decided by the owner,
 * 2026-12-04". Numbers are LEB128 u32 (spec 2.0 section 5.2.2), names are
 * WebAssembly names (spec 5.2.4), as in Part A.
 */
#include <string.h>

#include "wasmvm/wasmvm_leb.h"
#include "wasmvm/wasmvm_snx.h"
/* The engine's name reader (UTF-8 checked, spec 5.2.4). This add-on lives in the
 * engine's repository and is built against the same source, so it may use the
 * engine's private header; the engine never includes anything of the add-on. */
#include "wasmvm_internal.h"

/* A reader over the payload of custom section `idx`. */
static WasmvmReader payload_reader(const WasmvmModule *mod, int idx)
{
    WasmvmReader r;
    const WasmvmSpan *p = &mod->customs[idx].payload;

    r.base = mod->bytes;
    r.pos = p->offset;
    r.end = p->offset + p->length;
    return r;
}

/* True when span `s` of the module buffer holds exactly `text`. */
static bool span_equals(const WasmvmModule *mod, WasmvmSpan s, const char *text)
{
    size_t n = strlen(text);

    return s.length == n && memcmp(mod->bytes + s.offset, text, n) == 0;
}

const char *wasmvm_snx_result_text(int code)
{
    switch (code)
    {
    case WASMVM_SNX_ERR_NO_VERSION:
        return "no snx.version section";
    case WASMVM_SNX_ERR_TOO_NEW:
        return "snx.version is newer than this add-on knows";
    case WASMVM_SNX_ERR_MALFORMED:
        return "badly formed snx. section";
    default:
        return wasmvm_result_text(code);
    }
}

int wasmvm_snx_info(const WasmvmModule *mod, WasmvmSnxInfo *out)
{
    WasmvmReader r;
    uint32_t version = 0;
    int idx;

    if (out != NULL)
    {
        memset(out, 0, sizeof *out);
    }
    if (mod == NULL || out == NULL)
    {
        return WASMVM_ERR_ARG;
    }

    /* snx.version: one u32, nothing after it (B.2). */
    idx = wasmvm_module_find_custom(mod, "snx.version", 11u);
    if (idx < 0)
    {
        return WASMVM_SNX_ERR_NO_VERSION;
    }
    r = payload_reader(mod, idx);
    if (wasmvm_leb_u32(&r, &version) != WASMVM_OK || r.pos != r.end || version == 0u)
    {
        return WASMVM_SNX_ERR_MALFORMED;
    }
    if (version > WASMVM_SNX_FORMAT_VERSION)
    {
        return WASMVM_SNX_ERR_TOO_NEW;
    }

    /* snx.name (optional): program name, language, compiler version (B.7). */
    idx = wasmvm_module_find_custom(mod, "snx.name", 8u);
    if (idx >= 0)
    {
        WasmvmSnxInfo tmp;

        memset(&tmp, 0, sizeof tmp);
        r = payload_reader(mod, idx);
        if (wasmvm_read_name(&r, &tmp.program_name) != WASMVM_OK ||
            wasmvm_read_name(&r, &tmp.language) != WASMVM_OK ||
            wasmvm_read_name(&r, &tmp.compiler) != WASMVM_OK || r.pos != r.end)
        {
            return WASMVM_SNX_ERR_MALFORMED;
        }
        out->program_name = tmp.program_name;
        out->language = tmp.language;
        out->compiler = tmp.compiler;
        out->has_name = true;
    }
    out->format_version = version;
    return WASMVM_OK;
}

/* True when type index `t` is (i32 base, i32 record) -> i32 (the door, B.3). */
static bool is_door_type(const WasmvmModule *mod, uint32_t t)
{
    const WasmvmFuncType *ft;

    if (t >= mod->type_count)
    {
        return false;
    }
    ft = &mod->types[t];
    return ft->param_count == 2u && ft->result_count == 1u && ft->params[0] == WASMVM_I32 &&
           ft->params[1] == WASMVM_I32 &&
           ft->results[0] == WASMVM_I32;
}

/* Type index of function `f` in the function index space (imports first,
 * spec 2.5.1), or UINT32_MAX when out of range. */
static uint32_t func_type_of(const WasmvmModule *mod, uint32_t f)
{
    uint32_t i;
    uint32_t n = 0;

    for (i = 0; i < mod->import_count; i++)
    {
        if (mod->imports[i].kind == WASMVM_KIND_FUNC)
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

int wasmvm_snx_check_entry(const WasmvmModule *mod, WasmvmSnxEntry *out)
{
    uint32_t i;

    if (out != NULL)
    {
        memset(out, 0, sizeof *out);
    }
    if (mod == NULL || out == NULL)
    {
        return WASMVM_ERR_ARG;
    }

    for (i = 0; i < mod->import_count; i++)
    {
        const WasmvmImport *im = &mod->imports[i];

        if (span_equals(mod, im->module_name, "snx") &&
            span_equals(mod, im->field_name, "mon_call"))
        {
            if (im->kind == WASMVM_KIND_FUNC && is_door_type(mod, im->func_type))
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
        const WasmvmExport *ex = &mod->exports[i];

        if (ex->kind == WASMVM_KIND_FUNC && span_equals(mod, ex->name, "_start"))
        {
            uint32_t t = func_type_of(mod, ex->index);

            out->has_start = t < mod->type_count && mod->types[t].param_count == 0u &&
                             mod->types[t].result_count == 0u;
        }
        else if (ex->kind == WASMVM_KIND_MEMORY && span_equals(mod, ex->name, "memory"))
        {
            out->has_memory = true;
        }
    }
    return WASMVM_OK;
}
