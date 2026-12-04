/*
 * snxw_module.c - decode a WebAssembly binary module: header, section loop,
 * section order, cross-section counts, and freeing.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * WebAssembly Core Specification 2.0, section 5.5 "Modules", in particular
 * 5.5.2 (sections), 5.5.16 (modules: magic, version, section order).
 */
#include "snxw/snxw_module.h"

#include <stdlib.h>
#include <string.h>

#include "snxw_internal.h"

/*
 * Position of each non-custom section id in the required order
 * (spec 5.5.16): type, import, function, table, memory, global, export,
 * start, element, data count, code, data. Custom sections (id 0) may
 * appear anywhere and are not ranked.
 */
// clang-format off
static const uint8_t s_order_rank[SNXW_SEC_LAST + 1] = {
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

void snxw_module_free(SnxwModule *mod)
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
    snxw_meta_free(mod->meta);
    memset(mod, 0, sizeof *mod);
}

/* Run the reader for standard section `id` over `r`. */
static int read_section(uint8_t id, SnxwReader *r, SnxwModule *m)
{
    switch (id)
    {
    case SNXW_SEC_TYPE:
        return snxw_sec_type(r, m);
    case SNXW_SEC_IMPORT:
        return snxw_sec_import(r, m);
    case SNXW_SEC_FUNCTION:
        return snxw_sec_function(r, m);
    case SNXW_SEC_TABLE:
        return snxw_sec_table(r, m);
    case SNXW_SEC_MEMORY:
        return snxw_sec_memory(r, m);
    case SNXW_SEC_GLOBAL:
        return snxw_sec_global(r, m);
    case SNXW_SEC_EXPORT:
        return snxw_sec_export(r, m);
    case SNXW_SEC_START:
        return snxw_sec_start(r, m);
    case SNXW_SEC_ELEMENT:
        return snxw_sec_element(r, m);
    case SNXW_SEC_CODE:
        return snxw_sec_code(r, m);
    case SNXW_SEC_DATA:
        return snxw_sec_data(r, m);
    case SNXW_SEC_DATACOUNT:
        return snxw_sec_datacount(r, m);
    default:
        return SNXW_ERR_SECTION_ID;
    }
}

/* Check the 8-byte header (spec 5.5.16): magic 00 61 73 6D, version
 * 01 00 00 00 (little-endian u32 1). */
static int read_header(SnxwReader *r)
{
    static const uint8_t magic[4] = {0x00, 0x61, 0x73, 0x6D};
    static const uint8_t version[4] = {0x01, 0x00, 0x00, 0x00};

    if (r->end - r->pos < 4u)
    {
        return SNXW_ERR_TRUNCATED;
    }
    if (memcmp(r->base + r->pos, magic, 4) != 0)
    {
        return SNXW_ERR_MAGIC;
    }
    r->pos += 4u;
    if (r->end - r->pos < 4u)
    {
        return SNXW_ERR_TRUNCATED;
    }
    if (memcmp(r->base + r->pos, version, 4) != 0)
    {
        return SNXW_ERR_VERSION;
    }
    r->pos += 4u;
    return SNXW_OK;
}

/* Read one section starting at r->pos. *last_rank holds the rank of the
 * last standard section seen; *last_id its id (for custom placement). */
static int read_one_section(SnxwReader *r, SnxwModule *m, uint8_t *last_rank, uint8_t *last_id,
                            uint8_t *cur_id)
{
    size_t id_at = r->pos;
    uint8_t id;
    uint32_t size;
    SnxwReader sec;
    int rc = snxw_leb_byte(r, &id);

    if (rc != SNXW_OK)
    {
        return rc;
    }
    *cur_id = id;
    if (id > SNXW_SEC_LAST)
    {
        return snxw_fail_at(r, id_at, SNXW_ERR_SECTION_ID);
    }
    if (id != SNXW_SEC_CUSTOM && s_order_rank[id] <= *last_rank)
    {
        return snxw_fail_at(r, id_at, SNXW_ERR_SECTION_ORDER);
    }
    rc = snxw_leb_u32(r, &size);
    if (rc != SNXW_OK)
    {
        return rc;
    }
    sec.base = r->base;
    sec.pos = r->pos;
    rc = snxw_leb_skip(r, size);
    if (rc != SNXW_OK)
    {
        return rc;
    }
    sec.end = r->pos;
    rc = (id == SNXW_SEC_CUSTOM) ? snxw_sec_custom(&sec, m, *last_id) : read_section(id, &sec, m);
    if (rc != SNXW_OK)
    {
        r->pos = sec.pos;
        return rc;
    }
    if (sec.pos != sec.end)
    {
        return snxw_fail_at(r, sec.pos, SNXW_ERR_SECTION_SIZE);
    }
    if (id != SNXW_SEC_CUSTOM)
    {
        *last_rank = s_order_rank[id];
        *last_id = id;
    }
    return SNXW_OK;
}

/* Checks that need the whole module (spec 5.5.16): function and code
 * sections have the same count; a data count section matches the data
 * section (an absent data section counts as 0). */
static int check_counts(const SnxwModule *m)
{
    if (m->func_count != m->code_count)
    {
        return SNXW_ERR_FUNC_CODE_COUNT;
    }
    if (m->has_data_count && m->data_count_value != m->data_count)
    {
        return SNXW_ERR_DATA_COUNT;
    }
    return SNXW_OK;
}

static void set_error(SnxwError *err, int code, size_t offset, uint8_t section_id)
{
    if (err != NULL)
    {
        err->code = (SnxwResult)code;
        err->offset = offset;
        err->section_id = section_id;
    }
}

int snxw_module_decode(const uint8_t *bytes, size_t size, SnxwModule *out, SnxwError *err)
{
    SnxwReader r;
    uint8_t last_rank = 0;
    uint8_t last_id = 0;
    uint8_t cur_id = 0xFF;
    int rc;

    set_error(err, SNXW_OK, 0, 0xFF);
    if (out == NULL || (bytes == NULL && size != 0))
    {
        set_error(err, SNXW_ERR_ARG, 0, 0xFF);
        return SNXW_ERR_ARG;
    }
    memset(out, 0, sizeof *out);
    r.base = bytes;
    r.pos = 0;
    r.end = size;
    rc = read_header(&r);
    while (rc == SNXW_OK && r.pos < r.end)
    {
        rc = read_one_section(&r, out, &last_rank, &last_id, &cur_id);
    }
    if (rc == SNXW_OK)
    {
        cur_id = 0xFF;
        rc = check_counts(out);
    }
    if (rc != SNXW_OK)
    {
        set_error(err, rc, r.pos, cur_id);
        snxw_module_free(out);
        return rc;
    }
    out->bytes = bytes;
    out->size = size;
    return SNXW_OK;
}

const char *snxw_result_text(int code)
{
    switch (code)
    {
    case SNXW_OK:
        return "ok";
    case SNXW_ERR_ARG:
        return "bad argument";
    case SNXW_ERR_NOMEM:
        return "out of memory";
    case SNXW_ERR_TRUNCATED:
        return "unexpected end of data";
    case SNXW_ERR_MAGIC:
        return "not a WebAssembly module (bad magic)";
    case SNXW_ERR_VERSION:
        return "unknown binary version";
    case SNXW_ERR_LEB_TOO_LONG:
        return "integer representation too long";
    case SNXW_ERR_LEB_RANGE:
        return "integer too large";
    case SNXW_ERR_SECTION_ID:
        return "unknown section id";
    case SNXW_ERR_SECTION_ORDER:
        return "section out of order or repeated";
    case SNXW_ERR_SECTION_SIZE:
        return "section size does not match its contents";
    case SNXW_ERR_BAD_UTF8:
        return "malformed UTF-8 in a name";
    case SNXW_ERR_BAD_TYPE:
        return "unknown type code";
    case SNXW_ERR_BAD_LIMITS:
        return "bad limits flag";
    case SNXW_ERR_BAD_KIND:
        return "unknown import or export kind";
    case SNXW_ERR_BAD_MUT:
        return "bad global mutability";
    case SNXW_ERR_BAD_CONST_EXPR:
        return "instruction not allowed in a constant expression";
    case SNXW_ERR_BAD_MEMARG:
        return "memory alignment exponent of 32 or more";
    case SNXW_ERR_SNX_NO_VERSION:
        return "no snx.version section";
    case SNXW_ERR_SNX_TOO_NEW:
        return "snx.version is newer than this engine knows";
    case SNXW_ERR_SNX_MALFORMED:
        return "badly formed snx. section";
    case SNXW_ERR_BAD_ELEM:
        return "bad element segment";
    case SNXW_ERR_BAD_DATA:
        return "bad data segment";
    case SNXW_ERR_FUNC_CODE_COUNT:
        return "function and code section have different counts";
    case SNXW_ERR_DATA_COUNT:
        return "data count and data section differ";
    case SNXW_ERR_TOO_MANY_LOCALS:
        return "too many locals";
    case SNXW_ERR_LIMIT:
        return "engine limit exceeded";
    case SNXW_ERR_BODY_END:
        return "function body does not end with end";
    case SNXW_ERR_INDEX:
        return "index out of range";
    case SNXW_ERR_TYPE:
        return "type mismatch";
    case SNXW_ERR_INVALID:
        return "invalid module";
    case SNXW_ERR_BAD_OPCODE:
        return "unknown opcode";
    case SNXW_ERR_UNSUPPORTED:
        return "not supported by this engine yet";
    case SNXW_ERR_IMPORT:
        return "import not found or of the wrong type";
    case SNXW_ERR_STATE:
        return "wrong state for this call";
    case SNXW_ERR_TRAP:
        return "instantiation trapped";
    default:
        return "unknown result";
    }
}

int snxw_module_find_custom(const SnxwModule *mod, const char *name, size_t name_len)
{
    uint32_t i;

    if (mod == NULL || name == NULL || mod->bytes == NULL)
    {
        return -1;
    }
    for (i = 0; i < mod->custom_count && i < (uint32_t)INT32_MAX; i++)
    {
        const SnxwSpan *s = &mod->customs[i].name;

        if (s->length == name_len && memcmp(mod->bytes + s->offset, name, name_len) == 0)
        {
            return (int)i;
        }
    }
    return -1;
}
