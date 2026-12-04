/*
 * wasmvm_module.c - decode a WebAssembly binary module: header, section loop,
 * section order, cross-section counts, and freeing.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * WebAssembly Core Specification 2.0, section 5.5 "Modules", in particular
 * 5.5.2 (sections), 5.5.16 (modules: magic, version, section order).
 */
#include "wasmvm/wasmvm_module.h"

#include <stdlib.h>
#include <string.h>

#include "wasmvm_internal.h"

/*
 * Position of each non-custom section id in the required order
 * (spec 5.5.16): type, import, function, table, memory, global, export,
 * start, element, data count, code, data. Custom sections (id 0) may
 * appear anywhere and are not ranked.
 */
// clang-format off
static const uint8_t s_order_rank[WASMVM_SEC_LAST + 1] = {
    0,  /* 0 custom */
    1,  /* 1 type */
    2,  /* 2 import */
    3,  /* 3 function */
    4,  /* 4 table */
    5,  /* 5 memory */
    6,  /* 6 global */
    7,  /* 7 export */
    8,  /* 8 start */
    9,  /* 9 element */
    11, /* 10 code */
    12, /* 11 data */
    10, /* 12 data count: between element and code */
};
// clang-format on

void wasmvm_module_free(WasmvmModule *mod)
{
    if (mod == NULL)
    {
        return;
    }
    free(mod->types);
    free(mod->valtypes);
    free(mod->imports);
    free(mod->func_types);
    free(mod->tables);
    free(mod->memories);
    free(mod->globals);
    free(mod->exports);
    free(mod->elems);
    free(mod->codes);
    free(mod->datas);
    free(mod->customs);
    wasmvm_meta_free(mod->meta);
    memset(mod, 0, sizeof *mod);
}

/* Run the reader for standard section `id` over `r`. */
static int read_section(uint8_t id, WasmvmReader *r, WasmvmModule *m)
{
    switch (id)
    {
    case WASMVM_SEC_TYPE:
        return wasmvm_sec_type(r, m);
    case WASMVM_SEC_IMPORT:
        return wasmvm_sec_import(r, m);
    case WASMVM_SEC_FUNCTION:
        return wasmvm_sec_function(r, m);
    case WASMVM_SEC_TABLE:
        return wasmvm_sec_table(r, m);
    case WASMVM_SEC_MEMORY:
        return wasmvm_sec_memory(r, m);
    case WASMVM_SEC_GLOBAL:
        return wasmvm_sec_global(r, m);
    case WASMVM_SEC_EXPORT:
        return wasmvm_sec_export(r, m);
    case WASMVM_SEC_START:
        return wasmvm_sec_start(r, m);
    case WASMVM_SEC_ELEMENT:
        return wasmvm_sec_element(r, m);
    case WASMVM_SEC_CODE:
        return wasmvm_sec_code(r, m);
    case WASMVM_SEC_DATA:
        return wasmvm_sec_data(r, m);
    case WASMVM_SEC_DATACOUNT:
        return wasmvm_sec_datacount(r, m);
    default:
        return WASMVM_ERR_SECTION_ID;
    }
}

/* Check the 8-byte header (spec 5.5.16): magic 00 61 73 6D, version
 * 01 00 00 00 (little-endian u32 1). */
static int read_header(WasmvmReader *r)
{
    static const uint8_t magic[4] = {0x00, 0x61, 0x73, 0x6D};
    static const uint8_t version[4] = {0x01, 0x00, 0x00, 0x00};

    if (r->end - r->pos < 4u)
    {
        return WASMVM_ERR_TRUNCATED;
    }
    if (memcmp(r->base + r->pos, magic, 4) != 0)
    {
        return WASMVM_ERR_MAGIC;
    }
    r->pos += 4u;
    if (r->end - r->pos < 4u)
    {
        return WASMVM_ERR_TRUNCATED;
    }
    if (memcmp(r->base + r->pos, version, 4) != 0)
    {
        return WASMVM_ERR_VERSION;
    }
    r->pos += 4u;
    return WASMVM_OK;
}

/* Read one section starting at r->pos. *last_rank holds the rank of the
 * last standard section seen; *last_id its id (for custom placement). */
static int read_one_section(WasmvmReader *r, WasmvmModule *m, uint8_t *last_rank, uint8_t *last_id,
                            uint8_t *cur_id)
{
    size_t id_at = r->pos;
    uint8_t id;
    uint32_t size;
    WasmvmReader sec;
    int rc = wasmvm_leb_byte(r, &id);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    *cur_id = id;
    if (id > WASMVM_SEC_LAST)
    {
        return wasmvm_fail_at(r, id_at, WASMVM_ERR_SECTION_ID);
    }
    if (id != WASMVM_SEC_CUSTOM && s_order_rank[id] <= *last_rank)
    {
        return wasmvm_fail_at(r, id_at, WASMVM_ERR_SECTION_ORDER);
    }
    rc = wasmvm_leb_u32(r, &size);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    sec.base = r->base;
    sec.pos = r->pos;
    rc = wasmvm_leb_skip(r, size);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    sec.end = r->pos;
    rc = (id == WASMVM_SEC_CUSTOM) ? wasmvm_sec_custom(&sec, m, *last_id) : read_section(id, &sec, m);
    if (rc != WASMVM_OK)
    {
        r->pos = sec.pos;
        return rc;
    }
    if (sec.pos != sec.end)
    {
        return wasmvm_fail_at(r, sec.pos, WASMVM_ERR_SECTION_SIZE);
    }
    if (id != WASMVM_SEC_CUSTOM)
    {
        *last_rank = s_order_rank[id];
        *last_id = id;
    }
    return WASMVM_OK;
}

/* Checks that need the whole module (spec 5.5.16): function and code
 * sections have the same count; a data count section matches the data
 * section (an absent data section counts as 0). */
static int check_counts(const WasmvmModule *m)
{
    if (m->func_count != m->code_count)
    {
        return WASMVM_ERR_FUNC_CODE_COUNT;
    }
    if (m->has_data_count && m->data_count_value != m->data_count)
    {
        return WASMVM_ERR_DATA_COUNT;
    }
    return WASMVM_OK;
}

static void set_error(WasmvmError *err, int code, size_t offset, uint8_t section_id)
{
    if (err != NULL)
    {
        err->code = (WasmvmResult)code;
        err->offset = offset;
        err->section_id = section_id;
    }
}

int wasmvm_module_decode(const uint8_t *bytes, size_t size, WasmvmModule *out, WasmvmError *err)
{
    WasmvmReader r;
    uint8_t last_rank = 0;
    uint8_t last_id = 0;
    uint8_t cur_id = 0xFF;
    int rc;

    set_error(err, WASMVM_OK, 0, 0xFF);
    if (out == NULL || (bytes == NULL && size != 0))
    {
        set_error(err, WASMVM_ERR_ARG, 0, 0xFF);
        return WASMVM_ERR_ARG;
    }
    memset(out, 0, sizeof *out);
    r.base = bytes;
    r.pos = 0;
    r.end = size;
    rc = read_header(&r);
    while (rc == WASMVM_OK && r.pos < r.end)
    {
        rc = read_one_section(&r, out, &last_rank, &last_id, &cur_id);
    }
    if (rc == WASMVM_OK)
    {
        cur_id = 0xFF;
        rc = check_counts(out);
    }
    if (rc != WASMVM_OK)
    {
        set_error(err, rc, r.pos, cur_id);
        wasmvm_module_free(out);
        return rc;
    }
    out->bytes = bytes;
    out->size = size;
    return WASMVM_OK;
}

const char *wasmvm_result_text(int code)
{
    switch (code)
    {
    case WASMVM_OK:
        return "ok";
    case WASMVM_ERR_ARG:
        return "bad argument";
    case WASMVM_ERR_NOMEM:
        return "out of memory";
    case WASMVM_ERR_TRUNCATED:
        return "unexpected end of data";
    case WASMVM_ERR_MAGIC:
        return "not a WebAssembly module (bad magic)";
    case WASMVM_ERR_VERSION:
        return "unknown binary version";
    case WASMVM_ERR_LEB_TOO_LONG:
        return "integer representation too long";
    case WASMVM_ERR_LEB_RANGE:
        return "integer too large";
    case WASMVM_ERR_SECTION_ID:
        return "unknown section id";
    case WASMVM_ERR_SECTION_ORDER:
        return "section out of order or repeated";
    case WASMVM_ERR_SECTION_SIZE:
        return "section size does not match its contents";
    case WASMVM_ERR_BAD_UTF8:
        return "malformed UTF-8 in a name";
    case WASMVM_ERR_BAD_TYPE:
        return "unknown type code";
    case WASMVM_ERR_BAD_LIMITS:
        return "bad limits flag";
    case WASMVM_ERR_BAD_KIND:
        return "unknown import or export kind";
    case WASMVM_ERR_BAD_MUT:
        return "bad global mutability";
    case WASMVM_ERR_BAD_CONST_EXPR:
        return "instruction not allowed in a constant expression";
    case WASMVM_ERR_BAD_MEMARG:
        return "memory alignment exponent of 32 or more";
    case WASMVM_ERR_BAD_ELEM:
        return "bad element segment";
    case WASMVM_ERR_BAD_DATA:
        return "bad data segment";
    case WASMVM_ERR_FUNC_CODE_COUNT:
        return "function and code section have different counts";
    case WASMVM_ERR_DATA_COUNT:
        return "data count and data section differ";
    case WASMVM_ERR_TOO_MANY_LOCALS:
        return "too many locals";
    case WASMVM_ERR_LIMIT:
        return "engine limit exceeded";
    case WASMVM_ERR_BODY_END:
        return "function body does not end with end";
    case WASMVM_ERR_INDEX:
        return "index out of range";
    case WASMVM_ERR_TYPE:
        return "type mismatch";
    case WASMVM_ERR_INVALID:
        return "invalid module";
    case WASMVM_ERR_BAD_OPCODE:
        return "unknown opcode";
    case WASMVM_ERR_UNSUPPORTED:
        return "not supported by this engine yet";
    case WASMVM_ERR_IMPORT:
        return "import not found or of the wrong type";
    case WASMVM_ERR_STATE:
        return "wrong state for this call";
    case WASMVM_ERR_TRAP:
        return "instantiation trapped";
    default:
        return "unknown result";
    }
}

int wasmvm_module_find_custom(const WasmvmModule *mod, const char *name, size_t name_len)
{
    uint32_t i;

    if (mod == NULL || name == NULL || mod->bytes == NULL)
    {
        return -1;
    }
    for (i = 0; i < mod->custom_count && i < (uint32_t)INT32_MAX; i++)
    {
        const WasmvmSpan *s = &mod->customs[i].name;

        if (s->length == name_len && memcmp(mod->bytes + s->offset, name, name_len) == 0)
        {
            return (int)i;
        }
    }
    return -1;
}
