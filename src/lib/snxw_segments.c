/*
 * snxw_segments.c - readers for the element, code and data sections.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * WebAssembly Core Specification 2.0, sections 5.5.12 (element),
 * 5.5.13 (code) and 5.5.14 (data).
 */
#include "snxw_internal.h"

/* Read the item vector of an element segment: either vec(funcidx) or
 * vec(expr), kept as a byte range after the count. */
static int read_elem_items(SnxwReader *r, SnxwElem *e)
{
    uint32_t i;
    size_t start;
    int rc = snxw_leb_u32(r, &e->item_count);

    if (rc != SNXW_OK)
    {
        return rc;
    }
    start = r->pos;
    /* Each item takes at least one byte; refuse an impossible count early
     * so a hostile count cannot make the loop run for billions of steps. */
    if ((size_t)e->item_count > r->end - r->pos)
    {
        return SNXW_ERR_TRUNCATED;
    }
    for (i = 0; i < e->item_count; i++)
    {
        if (e->uses_exprs)
        {
            SnxwConstExpr ex;

            rc = snxw_read_const_expr(r, &ex);
        }
        else
        {
            uint32_t idx;

            rc = snxw_leb_u32(r, &idx);
        }
        if (rc != SNXW_OK)
        {
            return rc;
        }
    }
    e->items.offset = start;
    e->items.length = r->pos - start;
    return SNXW_OK;
}

/* Read the element kind byte of forms 1, 2, 3: only 0x00 (funcref) exists. */
static int read_elemkind(SnxwReader *r, SnxwElem *e)
{
    size_t at = r->pos;
    uint8_t kind;
    int rc = snxw_leb_byte(r, &kind);

    if (rc != SNXW_OK)
    {
        return rc;
    }
    if (kind != 0x00u)
    {
        return snxw_fail_at(r, at, SNXW_ERR_BAD_ELEM);
    }
    e->reftype = SNXW_FUNCREF;
    return SNXW_OK;
}

/*
 * One element segment. The flag (a u32, values 0-7) is read as three bits:
 * bit 0 set = passive or declarative, clear = active;
 * bit 1 = with bit 0 set: declarative; with bit 0 clear: explicit table index;
 * bit 2 = items are expressions (with a reftype) instead of function indices
 * (with an elemkind byte). Forms 0 and 4 have neither kind nor type byte.
 */
static int read_elem(SnxwReader *r, SnxwElem *e)
{
    size_t at = r->pos;
    uint32_t flag;
    int rc = snxw_leb_u32(r, &flag);

    if (rc != SNXW_OK)
    {
        return rc;
    }
    if (flag > 7u)
    {
        return snxw_fail_at(r, at, SNXW_ERR_BAD_ELEM);
    }
    e->uses_exprs = (flag & 4u) != 0;
    e->reftype = SNXW_FUNCREF;
    if ((flag & 1u) == 0)
    {
        e->mode = 0; /* active */
        if ((flag & 2u) != 0)
        {
            rc = snxw_leb_u32(r, &e->table);
            if (rc != SNXW_OK)
            {
                return rc;
            }
        }
        rc = snxw_read_const_expr(r, &e->offset);
        if (rc != SNXW_OK)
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
        rc = e->uses_exprs ? snxw_read_reftype(r, &e->reftype) : read_elemkind(r, e);
        if (rc != SNXW_OK)
        {
            return rc;
        }
    }
    return read_elem_items(r, e);
}

/* Element section, id 9 (spec 5.5.12): vec(elem). */
int snxw_sec_element(SnxwReader *r, SnxwModule *m)
{
    uint32_t n;
    uint32_t i;
    int rc = snxw_leb_u32(r, &n);

    if (rc != SNXW_OK)
    {
        return rc;
    }
    /* Smallest segment: flag 1, kind 0, empty vec = 3 bytes. */
    rc = snxw_alloc_vec(r, n, sizeof *m->elems, 3, (void **)&m->elems);
    if (rc != SNXW_OK)
    {
        return rc;
    }
    for (i = 0; i < n; i++)
    {
        rc = read_elem(r, &m->elems[i]);
        if (rc != SNXW_OK)
        {
            return rc;
        }
        m->elem_count = i + 1u;
    }
    return SNXW_OK;
}

/* Read the local declarations of one body (spec 5.5.13):
 * vec(locals); locals = n:u32 t:valtype. The total must fit in u32 (spec)
 * and stay within SNXW_MAX_LOCALS_PER_FUNC (engine limit). */
static int read_locals(SnxwReader *r, SnxwCode *c)
{
    size_t start;
    uint32_t i;
    uint64_t total = 0;
    int rc = snxw_leb_u32(r, &c->local_groups);

    if (rc != SNXW_OK)
    {
        return rc;
    }
    start = r->pos;
    if ((size_t)c->local_groups > (r->end - r->pos) / 2u)
    {
        return SNXW_ERR_TRUNCATED;
    }
    for (i = 0; i < c->local_groups; i++)
    {
        size_t at = r->pos;
        uint32_t count;
        uint8_t type;

        rc = snxw_leb_u32(r, &count);
        if (rc == SNXW_OK)
        {
            rc = snxw_read_valtype(r, &type);
        }
        if (rc != SNXW_OK)
        {
            return rc;
        }
        total += count;
        if (total > UINT32_MAX)
        {
            return snxw_fail_at(r, at, SNXW_ERR_TOO_MANY_LOCALS);
        }
    }
    if (total > SNXW_MAX_LOCALS_PER_FUNC)
    {
        return snxw_fail_at(r, start, SNXW_ERR_LIMIT);
    }
    c->local_count = (uint32_t)total;
    c->locals.offset = start;
    c->locals.length = r->pos - start;
    return SNXW_OK;
}

/* One code entry: size:u32 then a body of exactly that many bytes. */
static int read_code(SnxwReader *r, SnxwCode *c)
{
    uint32_t size;
    SnxwReader body;
    int rc = snxw_leb_u32(r, &size);

    if (rc != SNXW_OK)
    {
        return rc;
    }
    body.base = r->base;
    body.pos = r->pos;
    rc = snxw_leb_skip(r, size);
    if (rc != SNXW_OK)
    {
        return rc;
    }
    body.end = r->pos;
    c->body.offset = body.pos;
    c->body.length = size;
    rc = read_locals(&body, c);
    if (rc != SNXW_OK)
    {
        r->pos = body.pos;
        return rc;
    }
    /* The instructions are checked later by validation (spec 3.3); here
     * only the final `end` (0x0B) that closes the body expr is checked. */
    if (body.pos >= body.end || r->base[body.end - 1u] != 0x0Bu)
    {
        return snxw_fail_at(r, body.end > 0 ? body.end - 1u : 0, SNXW_ERR_BODY_END);
    }
    c->code.offset = body.pos;
    c->code.length = body.end - body.pos;
    return SNXW_OK;
}

/* Code section, id 10 (spec 5.5.13): vec(code). */
int snxw_sec_code(SnxwReader *r, SnxwModule *m)
{
    uint32_t n;
    uint32_t i;
    int rc = snxw_leb_u32(r, &n);

    if (rc != SNXW_OK)
    {
        return rc;
    }
    /* Smallest entry: size 2, no locals, end = 3 bytes. */
    rc = snxw_alloc_vec(r, n, sizeof *m->codes, 3, (void **)&m->codes);
    if (rc != SNXW_OK)
    {
        return rc;
    }
    for (i = 0; i < n; i++)
    {
        rc = read_code(r, &m->codes[i]);
        if (rc != SNXW_OK)
        {
            return rc;
        }
        m->code_count = i + 1u;
    }
    return SNXW_OK;
}

/* One data segment (spec 5.5.14). Flag 0: expr vec(byte), active memory 0;
 * 1: vec(byte), passive; 2: memidx expr vec(byte), active. */
static int read_data(SnxwReader *r, SnxwData *d)
{
    size_t at = r->pos;
    uint32_t flag;
    uint32_t len;
    int rc = snxw_leb_u32(r, &flag);

    if (rc != SNXW_OK)
    {
        return rc;
    }
    if (flag > 2u)
    {
        return snxw_fail_at(r, at, SNXW_ERR_BAD_DATA);
    }
    d->mode = (flag == 1u) ? 1u : 0u;
    if (flag == 2u)
    {
        rc = snxw_leb_u32(r, &d->memory);
        if (rc != SNXW_OK)
        {
            return rc;
        }
    }
    if (flag != 1u)
    {
        rc = snxw_read_const_expr(r, &d->offset);
        if (rc != SNXW_OK)
        {
            return rc;
        }
    }
    rc = snxw_leb_u32(r, &len);
    if (rc != SNXW_OK)
    {
        return rc;
    }
    d->bytes.offset = r->pos;
    d->bytes.length = len;
    return snxw_leb_skip(r, len);
}

/* Data section, id 11 (spec 5.5.14): vec(data). */
int snxw_sec_data(SnxwReader *r, SnxwModule *m)
{
    uint32_t n;
    uint32_t i;
    int rc = snxw_leb_u32(r, &n);

    if (rc != SNXW_OK)
    {
        return rc;
    }
    /* Smallest segment: flag 1, empty vec = 2 bytes. */
    rc = snxw_alloc_vec(r, n, sizeof *m->datas, 2, (void **)&m->datas);
    if (rc != SNXW_OK)
    {
        return rc;
    }
    for (i = 0; i < n; i++)
    {
        rc = read_data(r, &m->datas[i]);
        if (rc != SNXW_OK)
        {
            return rc;
        }
        m->data_count = i + 1u;
    }
    return SNXW_OK;
}
