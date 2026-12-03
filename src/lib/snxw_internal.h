/*
 * snxw_internal.h - helpers shared by the decoder files. Not installed.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 */
#ifndef SNXW_INTERNAL_H
#define SNXW_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

#include "snxw/snxw_leb.h"
#include "snxw/snxw_module.h"

/* Section ids, spec 2.0 section 5.5.2. */
enum
{
    SNXW_SEC_CUSTOM = 0,
    SNXW_SEC_TYPE = 1,
    SNXW_SEC_IMPORT = 2,
    SNXW_SEC_FUNCTION = 3,
    SNXW_SEC_TABLE = 4,
    SNXW_SEC_MEMORY = 5,
    SNXW_SEC_GLOBAL = 6,
    SNXW_SEC_EXPORT = 7,
    SNXW_SEC_START = 8,
    SNXW_SEC_ELEMENT = 9,
    SNXW_SEC_CODE = 10,
    SNXW_SEC_DATA = 11,
    SNXW_SEC_DATACOUNT = 12,
    SNXW_SEC_LAST = 12
};

/* Set r->pos to `pos` and return `code`. Used to report the offset of the
 * first byte of a bad item rather than the byte after it. */
int snxw_fail_at(SnxwReader *r, size_t pos, int code);

/* Allocate `count` zeroed elements of `size` bytes for a vector read from
 * `r`. Every element takes at least `min_bytes` bytes in the module, so a
 * count larger than (bytes left / min_bytes) is refused as truncated before
 * any memory is asked for: a 10-byte module cannot make us allocate 4 GB.
 * Returns 0 and *out (NULL when count is 0), or a negative SnxwResult. */
int snxw_alloc_vec(const SnxwReader *r, uint32_t count, size_t size, size_t min_bytes,
                   void **out);

/* Read a name (spec 5.2.4): u32 length, then that many bytes of UTF-8. */
int snxw_read_name(SnxwReader *r, SnxwSpan *out);

/* Read a value type byte (spec 5.3.4) or a reference type byte (5.3.3). */
int snxw_read_valtype(SnxwReader *r, uint8_t *out);
int snxw_read_reftype(SnxwReader *r, uint8_t *out);

/* Read limits (spec 5.3.7). */
int snxw_read_limits(SnxwReader *r, SnxwLimits *out);

/* Read a constant expression up to and including its 0x0B end. */
int snxw_read_const_expr(SnxwReader *r, SnxwConstExpr *out);

/* One reader per standard section; `r` covers exactly the section contents. */
int snxw_sec_type(SnxwReader *r, SnxwModule *m);
int snxw_sec_import(SnxwReader *r, SnxwModule *m);
int snxw_sec_function(SnxwReader *r, SnxwModule *m);
int snxw_sec_table(SnxwReader *r, SnxwModule *m);
int snxw_sec_memory(SnxwReader *r, SnxwModule *m);
int snxw_sec_global(SnxwReader *r, SnxwModule *m);
int snxw_sec_export(SnxwReader *r, SnxwModule *m);
int snxw_sec_start(SnxwReader *r, SnxwModule *m);
int snxw_sec_element(SnxwReader *r, SnxwModule *m);
int snxw_sec_datacount(SnxwReader *r, SnxwModule *m);
int snxw_sec_code(SnxwReader *r, SnxwModule *m);
int snxw_sec_data(SnxwReader *r, SnxwModule *m);
int snxw_sec_custom(SnxwReader *r, SnxwModule *m, uint8_t after_id);

/* Free the validation side tables (snxw_validate.c). NULL is allowed. */
void snxw_meta_free(struct SnxwMeta *meta);

#endif /* SNXW_INTERNAL_H */
