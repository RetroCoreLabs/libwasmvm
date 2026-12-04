/*
 * wasmvm_internal.h - helpers shared by the decoder files. Not installed.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 */
#ifndef WASMVM_INTERNAL_H
#define WASMVM_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

#include "wasmvm/wasmvm_leb.h"
#include "wasmvm/wasmvm_module.h"

/* Section ids, spec 2.0 section 5.5.2. */
enum
{
    WASMVM_SEC_CUSTOM = 0,
    WASMVM_SEC_TYPE = 1,
    WASMVM_SEC_IMPORT = 2,
    WASMVM_SEC_FUNCTION = 3,
    WASMVM_SEC_TABLE = 4,
    WASMVM_SEC_MEMORY = 5,
    WASMVM_SEC_GLOBAL = 6,
    WASMVM_SEC_EXPORT = 7,
    WASMVM_SEC_START = 8,
    WASMVM_SEC_ELEMENT = 9,
    WASMVM_SEC_CODE = 10,
    WASMVM_SEC_DATA = 11,
    WASMVM_SEC_DATACOUNT = 12,
    WASMVM_SEC_LAST = 12
};

/* Set r->pos to `pos` and return `code`. Used to report the offset of the
 * first byte of a bad item rather than the byte after it. */
int wasmvm_fail_at(WasmvmReader *r, size_t pos, int code);

/* Allocate `count` zeroed elements of `size` bytes for a vector read from
 * `r`. Every element takes at least `min_bytes` bytes in the module, so a
 * count larger than (bytes left / min_bytes) is refused as truncated before
 * any memory is asked for: a 10-byte module cannot make us allocate 4 GB.
 * Returns 0 and *out (NULL when count is 0), or a negative WasmvmResult. */
int wasmvm_alloc_vec(const WasmvmReader *r, uint32_t count, size_t size, size_t min_bytes,
                   void **out);

/* Read a name (spec 5.2.4): u32 length, then that many bytes of UTF-8. */
int wasmvm_read_name(WasmvmReader *r, WasmvmSpan *out);

/* Read a value type byte (spec 5.3.4) or a reference type byte (5.3.3). */
int wasmvm_read_valtype(WasmvmReader *r, uint8_t *out);
int wasmvm_read_reftype(WasmvmReader *r, uint8_t *out);

/* Read limits (spec 5.3.7). */
int wasmvm_read_limits(WasmvmReader *r, WasmvmLimits *out);

/* Read a constant expression up to and including its 0x0B end. */
int wasmvm_read_const_expr(WasmvmReader *r, WasmvmConstExpr *out);

/* One reader per standard section; `r` covers exactly the section contents. */
int wasmvm_sec_type(WasmvmReader *r, WasmvmModule *m);
int wasmvm_sec_import(WasmvmReader *r, WasmvmModule *m);
int wasmvm_sec_function(WasmvmReader *r, WasmvmModule *m);
int wasmvm_sec_table(WasmvmReader *r, WasmvmModule *m);
int wasmvm_sec_memory(WasmvmReader *r, WasmvmModule *m);
int wasmvm_sec_global(WasmvmReader *r, WasmvmModule *m);
int wasmvm_sec_export(WasmvmReader *r, WasmvmModule *m);
int wasmvm_sec_start(WasmvmReader *r, WasmvmModule *m);
int wasmvm_sec_element(WasmvmReader *r, WasmvmModule *m);
int wasmvm_sec_datacount(WasmvmReader *r, WasmvmModule *m);
int wasmvm_sec_code(WasmvmReader *r, WasmvmModule *m);
int wasmvm_sec_data(WasmvmReader *r, WasmvmModule *m);
int wasmvm_sec_custom(WasmvmReader *r, WasmvmModule *m, uint8_t after_id);

/* Free the validation side tables (wasmvm_validate.c). NULL is allowed. */
void wasmvm_meta_free(struct WasmvmMeta *meta);

#endif /* WASMVM_INTERNAL_H */
