/*
 * snxw_module.h - decode and structurally check a WebAssembly binary module.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * Follows the WebAssembly Core Specification, release 2.0, chapter 5
 * "Binary Format" (webassembly.github.io/spec/core/binary/). Section
 * numbers in comments below refer to that document.
 *
 * What "structural" means here: every section is read to its end, every
 * count, index width, LEB128 number, type code and length is checked, and
 * the section order is checked. NOT done here (later step, spec 3
 * "Validation"): index ranges across sections, instruction typing, the
 * stack discipline inside function bodies. Function bodies are kept as
 * byte ranges into the caller's buffer.
 *
 * The library never prints and never exits. All memory is owned by the
 * SnxwModule and freed by snxw_module_free().
 */
#ifndef SNXW_MODULE_H
#define SNXW_MODULE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Result codes. 0 is success; every failure is negative. */
typedef enum
{
    SNXW_OK = 0,
    SNXW_ERR_ARG = -1,          /* NULL pointer or other bad parameter */
    SNXW_ERR_NOMEM = -2,        /* an allocation failed */
    SNXW_ERR_TRUNCATED = -3,    /* the bytes end before the item does */
    SNXW_ERR_MAGIC = -4,        /* first four bytes are not \0asm (spec 5.5.16) */
    SNXW_ERR_VERSION = -5,      /* version is not 1 (spec 5.5.16) */
    SNXW_ERR_LEB_TOO_LONG = -6, /* LEB128 uses more bytes than ceil(N/7) (spec 5.2.2) */
    SNXW_ERR_LEB_RANGE = -7,    /* last LEB128 byte has bits that do not fit N (5.2.2) */
    SNXW_ERR_SECTION_ID = -8,   /* section id above 12 (spec 5.5.2) */
    SNXW_ERR_SECTION_ORDER = -9,   /* section out of order or repeated (spec 5.5.16) */
    SNXW_ERR_SECTION_SIZE = -10,   /* contents do not fill the stated size exactly */
    SNXW_ERR_BAD_UTF8 = -11,       /* a name is not valid UTF-8 (spec 5.2.4) */
    SNXW_ERR_BAD_TYPE = -12,       /* unknown value/ref/function type code (spec 5.3) */
    SNXW_ERR_BAD_LIMITS = -13,     /* limits flag not 0/1 (spec 5.3.7) */
    SNXW_ERR_BAD_KIND = -14,       /* unknown import/export kind (spec 5.5.5, 5.5.10) */
    SNXW_ERR_BAD_MUT = -15,        /* global mutability not 0/1 (spec 5.3.10) */
    SNXW_ERR_BAD_CONST_EXPR = -16, /* constant expression has an opcode not allowed */
    SNXW_ERR_BAD_ELEM = -17,       /* element segment flag/kind unknown (spec 5.5.12) */
    SNXW_ERR_BAD_DATA = -18,       /* data segment flag unknown (spec 5.5.14) */
    SNXW_ERR_FUNC_CODE_COUNT = -19, /* function and code section counts differ (5.5.16) */
    SNXW_ERR_DATA_COUNT = -20,      /* data count section differs from data section,
                                     * or is missing while the code uses a data index */
    SNXW_ERR_TOO_MANY_LOCALS = -21, /* total locals of one body above 2^32-1 (5.5.13) */
    SNXW_ERR_LIMIT = -22,           /* an engine limit was hit (see SNXW_MAX_*) */
    SNXW_ERR_BODY_END = -23,        /* function body does not end with 0x0B (5.4.9) */
    SNXW_ERR_INDEX = -24,           /* an index is out of range (spec 3, contexts 3.1.1) */
    SNXW_ERR_TYPE = -25,            /* operand or result types do not match (spec 3.3) */
    SNXW_ERR_INVALID = -26,         /* another validation rule is broken (spec 3) */
    SNXW_ERR_BAD_OPCODE = -27,      /* unknown instruction opcode (spec 5.4) */
    SNXW_ERR_UNSUPPORTED = -28,     /* valid, but not done by this engine */
    SNXW_ERR_IMPORT = -29,          /* an import is not in the host table or differs */
    SNXW_ERR_STATE = -30,           /* call made in the wrong state (not validated ...) */
    SNXW_ERR_TRAP = -31,            /* instantiation trapped (segment out of bounds) */
    SNXW_ERR_BAD_MEMARG = -32,      /* memarg alignment exponent 32 or more: malformed
                                     * by the 2.0 test suite (BUGS.md B1) */
    SNXW_ERR_SNX_NO_VERSION = -33,  /* no snx.version section (snx-format.md B.2) */
    SNXW_ERR_SNX_TOO_NEW = -34,     /* snx.version newer than SNXW_SNX_FORMAT_VERSION */
    SNXW_ERR_SNX_MALFORMED = -35    /* an snx. section does not follow its layout */
} SnxwResult;

/* Engine limits. A module that goes past one is refused with SNXW_ERR_LIMIT. */
#define SNXW_MAX_LOCALS_PER_FUNC 50000u /* engine choice, not spec */

/* Value types (spec 5.3.1 - 5.3.3). The codes are the byte values. */
typedef enum
{
    SNXW_I32 = 0x7F,
    SNXW_I64 = 0x7E,
    SNXW_F32 = 0x7D,
    SNXW_F64 = 0x7C,
    SNXW_V128 = 0x7B,
    SNXW_FUNCREF = 0x70,
    SNXW_EXTERNREF = 0x6F
} SnxwValType;

/* Import and export kinds (spec 5.5.5, 5.5.10). */
typedef enum
{
    SNXW_KIND_FUNC = 0,
    SNXW_KIND_TABLE = 1,
    SNXW_KIND_MEMORY = 2,
    SNXW_KIND_GLOBAL = 3
} SnxwExternKind;

/* A byte range inside the caller's module buffer. */
typedef struct
{
    size_t offset;
    size_t length;
} SnxwSpan;

/* Limits (spec 5.3.7). has_max false means no upper bound. */
typedef struct
{
    uint32_t min;
    uint32_t max;
    bool has_max;
} SnxwLimits;

/* Function type (spec 5.3.6). Types point into SnxwModule.valtypes. */
typedef struct
{
    uint32_t param_count;
    uint32_t result_count;
    const uint8_t *params;  /* param_count bytes, each a SnxwValType */
    const uint8_t *results; /* result_count bytes */
} SnxwFuncType;

typedef struct
{
    uint8_t reftype; /* SNXW_FUNCREF or SNXW_EXTERNREF */
    SnxwLimits limits;
} SnxwTableType;

typedef struct
{
    uint8_t valtype;
    bool is_mutable;
} SnxwGlobalType;

/* A constant expression (spec 5.4.9 with 3.3.10 "Constant Expressions"),
 * kept as the byte range of the instructions including the final 0x0B end. */
typedef SnxwSpan SnxwConstExpr;

typedef struct
{
    SnxwSpan module_name; /* UTF-8, not terminated */
    SnxwSpan field_name;
    uint8_t kind;         /* SnxwExternKind */
    uint32_t func_type;   /* kind FUNC: type index */
    SnxwTableType table;  /* kind TABLE */
    SnxwLimits memory;    /* kind MEMORY */
    SnxwGlobalType global; /* kind GLOBAL */
} SnxwImport;

typedef struct
{
    SnxwSpan name;
    uint8_t kind;
    uint32_t index;
} SnxwExport;

typedef struct
{
    SnxwGlobalType type;
    SnxwConstExpr init;
} SnxwGlobal;

/* Element segment (spec 5.5.12). The eight binary forms are reduced to
 * these fields. Mode: 0 active, 1 passive, 2 declarative. */
typedef struct
{
    uint8_t mode;
    uint8_t reftype;
    uint32_t table;
    SnxwConstExpr offset;    /* active only */
    bool uses_exprs;         /* true: items are const exprs; false: func indices */
    uint32_t item_count;
    SnxwSpan items;          /* raw bytes of the item vector, after the count */
} SnxwElem;

/* Data segment (spec 5.5.14). Mode: 0 active, 1 passive. */
typedef struct
{
    uint8_t mode;
    uint32_t memory;
    SnxwConstExpr offset; /* active only */
    SnxwSpan bytes;
} SnxwData;

/* One function body (spec 5.5.13). */
typedef struct
{
    SnxwSpan body;          /* whole body after the size field */
    uint32_t local_groups;  /* number of (count, type) pairs */
    uint32_t local_count;   /* sum of the counts */
    SnxwSpan locals;        /* raw bytes of the local groups */
    SnxwSpan code;          /* instruction bytes, ending with 0x0B */
} SnxwCode;

/* A custom section (spec 5.5.3), kept by name in file order. */
typedef struct
{
    SnxwSpan name;
    SnxwSpan payload; /* bytes after the name */
    uint8_t after_id; /* id of the last non-custom section before it, 0 if none */
} SnxwCustom;

struct SnxwMeta; /* validation side tables, see snxw_validate.c */

/* A decoded module. Spans refer to the buffer given to snxw_module_decode,
 * which the caller must keep alive while the module is used. */
typedef struct
{
    const uint8_t *bytes;
    size_t size;

    uint32_t type_count;
    SnxwFuncType *types;
    uint8_t *valtypes; /* storage behind every SnxwFuncType params/results */

    uint32_t import_count;
    SnxwImport *imports;

    uint32_t func_count; /* defined functions (function section) */
    uint32_t *func_types;

    uint32_t table_count;
    SnxwTableType *tables;

    uint32_t memory_count;
    SnxwLimits *memories;

    uint32_t global_count;
    SnxwGlobal *globals;

    uint32_t export_count;
    SnxwExport *exports;

    bool has_start;
    uint32_t start_func;

    uint32_t elem_count;
    SnxwElem *elems;

    bool has_data_count;
    uint32_t data_count_value;

    uint32_t code_count;
    SnxwCode *codes;

    uint32_t data_count;
    SnxwData *datas;

    uint32_t custom_count;
    SnxwCustom *customs;

    /* Filled by snxw_module_validate (snxw_engine.h); NULL until then. */
    struct SnxwMeta *meta;
} SnxwModule;

/* Error detail: where decoding stopped. */
typedef struct
{
    SnxwResult code;
    size_t offset;      /* byte offset in the buffer where the fault was seen */
    uint8_t section_id; /* section being read, 0xFF for the header */
} SnxwError;

/*
 * Decode `size` bytes at `bytes` into `out`. On success returns SNXW_OK and
 * `out` owns its arrays (free with snxw_module_free). On failure returns a
 * negative SnxwResult, fills `err` if not NULL, and leaves `out` empty
 * (nothing to free, though calling snxw_module_free is harmless).
 * `bytes` may be NULL only when `size` is 0.
 */
int snxw_module_decode(const uint8_t *bytes, size_t size, SnxwModule *out, SnxwError *err);

/* Free everything owned by `mod` and zero it. NULL is allowed. */
void snxw_module_free(SnxwModule *mod);

/* Short English text for a result code. Never NULL. */
const char *snxw_result_text(int code);

/* Find the first custom section named `name` (length `name_len`).
 * Returns its index in mod->customs, or -1 if none. */
int snxw_module_find_custom(const SnxwModule *mod, const char *name, size_t name_len);

#endif /* SNXW_MODULE_H */
