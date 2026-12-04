/*
 * wasmvm_segments.c - readers for the element, code and data sections.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * WebAssembly Core Specification 2.0, sections 5.5.12 (element),
 * 5.5.13 (code) and 5.5.14 (data).
 */
#include "wasmvm_internal.h"

/* Read the item vector of an element segment: either vec(funcidx) or
 * vec(expr), kept as a byte range after the count. */
static int read_elem_items(WasmvmReader *r, WasmvmElem *e)
{
    uint32_t i;
    size_t start;
    int rc = wasmvm_leb_u32(r, &e->item_count);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    start = r->pos;
    /* Each item takes at least one byte; refuse an impossible count early
     * so a hostile count cannot make the loop run for billions of steps. */
    if ((size_t)e->item_count > r->end - r->pos)
    {
        return WASMVM_ERR_TRUNCATED;
    }
    for (i = 0; i < e->item_count; i++)
    {
        if (e->uses_exprs)
        {
            WasmvmConstExpr ex;

            rc = wasmvm_read_const_expr(r, &ex);
        }
        else
        {
            uint32_t idx;

            rc = wasmvm_leb_u32(r, &idx);
        }
        if (rc != WASMVM_OK)
        {
            return rc;
        }
    }
    e->items.offset = start;
    e->items.length = r->pos - start;
    return WASMVM_OK;
}

/* Read the element kind byte of forms 1, 2, 3: only 0x00 (funcref) exists. */
static int read_elemkind(WasmvmReader *r, WasmvmElem *e)
{
    size_t at = r->pos;
    uint8_t kind;
    int rc = wasmvm_leb_byte(r, &kind);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    if (kind != 0x00u)
    {
        return wasmvm_fail_at(r, at, WASMVM_ERR_BAD_ELEM);
    }
    e->reftype = WASMVM_FUNCREF;
    return WASMVM_OK;
}

/*
 * One element segment. The flag (a u32, values 0-7) is read as three bits:
 * bit 0 set = passive or declarative, clear = active;
 * bit 1 = with bit 0 set: declarative; with bit 0 clear: explicit table index;
 * bit 2 = items are expressions (with a reftype) instead of function indices
 * (with an elemkind byte). Forms 0 and 4 have neither kind nor type byte.
 */
static int read_elem(WasmvmReader *r, WasmvmElem *e)
{
    size_t at = r->pos;
    uint32_t flag;
    int rc = wasmvm_leb_u32(r, &flag);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    if (flag > 7u)
    {
        return wasmvm_fail_at(r, at, WASMVM_ERR_BAD_ELEM);
    }
    e->uses_exprs = (flag & 4u) != 0;
    e->reftype = WASMVM_FUNCREF;
    if ((flag & 1u) == 0)
    {
        e->mode = 0; /* active */
        if ((flag & 2u) != 0)
        {
            rc = wasmvm_leb_u32(r, &e->table);
            if (rc != WASMVM_OK)
            {
                return rc;
            }
        }
        rc = wasmvm_read_const_expr(r, &e->offset);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
    }
    else
    {
        e->mode = ((flag & 2u) != 0) ? 2u : 1u; /* declarative : passive */
    }
    if ((flag & 3u) != 0) /* every form except 0 and 4 has a kind/type byte */
    {
        rc = e->uses_exprs ? wasmvm_read_reftype(r, &e->reftype) : read_elemkind(r, e);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
    }
    return read_elem_items(r, e);
}

/* Element section, id 9 (spec 5.5.12): vec(elem). */
int wasmvm_sec_element(WasmvmReader *r, WasmvmModule *m)
{
    uint32_t n;
    uint32_t i;
    int rc = wasmvm_leb_u32(r, &n);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    /* Smallest segment: flag 1, kind 0, empty vec = 3 bytes. */
    rc = wasmvm_alloc_vec(r, n, sizeof *m->elems, 3, (void **)&m->elems);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    for (i = 0; i < n; i++)
    {
        rc = read_elem(r, &m->elems[i]);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
        m->elem_count = i + 1u;
    }
    return WASMVM_OK;
}

/* Read the local declarations of one body (spec 5.5.13):
 * vec(locals); locals = n:u32 t:valtype. The total must fit in u32 (spec)
 * and stay within WASMVM_MAX_LOCALS_PER_FUNC (engine limit). */
static int read_locals(WasmvmReader *r, WasmvmCode *c)
{
    size_t start;
    uint32_t i;
    uint64_t total = 0;
    int rc = wasmvm_leb_u32(r, &c->local_groups);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    start = r->pos;
    if ((size_t)c->local_groups > (r->end - r->pos) / 2u)
    {
        return WASMVM_ERR_TRUNCATED;
    }
    for (i = 0; i < c->local_groups; i++)
    {
        size_t at = r->pos;
        uint32_t count;
        uint8_t type;

        rc = wasmvm_leb_u32(r, &count);
        if (rc == WASMVM_OK)
        {
            rc = wasmvm_read_valtype(r, &type);
        }
        if (rc != WASMVM_OK)
        {
            return rc;
        }
        total += count;
        if (total > UINT32_MAX)
        {
            return wasmvm_fail_at(r, at, WASMVM_ERR_TOO_MANY_LOCALS);
        }
    }
    if (total > WASMVM_MAX_LOCALS_PER_FUNC)
    {
        return wasmvm_fail_at(r, start, WASMVM_ERR_LIMIT);
    }
    c->local_count = (uint32_t)total;
    c->locals.offset = start;
    c->locals.length = r->pos - start;
    return WASMVM_OK;
}

/* One code entry: size:u32 then a body of exactly that many bytes. */
static int read_code(WasmvmReader *r, WasmvmCode *c)
{
    uint32_t size;
    WasmvmReader body;
    int rc = wasmvm_leb_u32(r, &size);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    body.base = r->base;
    body.pos = r->pos;
    rc = wasmvm_leb_skip(r, size);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    body.end = r->pos;
    c->body.offset = body.pos;
    c->body.length = size;
    rc = read_locals(&body, c);
    if (rc != WASMVM_OK)
    {
        r->pos = body.pos;
        return rc;
    }
    /* The instructions are checked later by validation (spec 3.3); here
     * only the final `end` (0x0B) that closes the body expr is checked. */
    if (body.pos >= body.end || r->base[body.end - 1u] != 0x0Bu)
    {
        return wasmvm_fail_at(r, body.end > 0 ? body.end - 1u : 0, WASMVM_ERR_BODY_END);
    }
    c->code.offset = body.pos;
    c->code.length = body.end - body.pos;
    return WASMVM_OK;
}

/* Code section, id 10 (spec 5.5.13): vec(code). */
int wasmvm_sec_code(WasmvmReader *r, WasmvmModule *m)
{
    uint32_t n;
    uint32_t i;
    int rc = wasmvm_leb_u32(r, &n);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    /* Smallest entry: size 2, no locals, end = 3 bytes. */
    rc = wasmvm_alloc_vec(r, n, sizeof *m->codes, 3, (void **)&m->codes);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    for (i = 0; i < n; i++)
    {
        rc = read_code(r, &m->codes[i]);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
        m->code_count = i + 1u;
    }
    return WASMVM_OK;
}

/* One data segment (spec 5.5.14). Flag 0: expr vec(byte), active memory 0;
 * 1: vec(byte), passive; 2: memidx expr vec(byte), active. */
static int read_data(WasmvmReader *r, WasmvmData *d)
{
    size_t at = r->pos;
    uint32_t flag;
    uint32_t len;
    int rc = wasmvm_leb_u32(r, &flag);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    if (flag > 2u)
    {
        return wasmvm_fail_at(r, at, WASMVM_ERR_BAD_DATA);
    }
    d->mode = (flag == 1u) ? 1u : 0u;
    if (flag == 2u)
    {
        rc = wasmvm_leb_u32(r, &d->memory);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
    }
    if (flag != 1u)
    {
        rc = wasmvm_read_const_expr(r, &d->offset);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
    }
    rc = wasmvm_leb_u32(r, &len);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    d->bytes.offset = r->pos;
    d->bytes.length = len;
    return wasmvm_leb_skip(r, len);
}

/* Data section, id 11 (spec 5.5.14): vec(data). */
int wasmvm_sec_data(WasmvmReader *r, WasmvmModule *m)
{
    uint32_t n;
    uint32_t i;
    int rc = wasmvm_leb_u32(r, &n);

    if (rc != WASMVM_OK)
    {
        return rc;
    }
    /* Smallest segment: flag 1, empty vec = 2 bytes. */
    rc = wasmvm_alloc_vec(r, n, sizeof *m->datas, 2, (void **)&m->datas);
    if (rc != WASMVM_OK)
    {
        return rc;
    }
    for (i = 0; i < n; i++)
    {
        rc = read_data(r, &m->datas[i]);
        if (rc != WASMVM_OK)
        {
            return rc;
        }
        m->data_count = i + 1u;
    }
    return WASMVM_OK;
}
