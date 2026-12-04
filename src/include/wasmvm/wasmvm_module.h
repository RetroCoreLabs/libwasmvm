/*
 * wasmvm_module.h - decode and structurally check a WebAssembly binary module.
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
 * WasmvmModule and freed by wasmvm_module_free().
 */
#ifndef WASMVM_MODULE_H
#define WASMVM_MODULE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Result codes. 0 is success; every failure is negative. */
typedef enum
{
    WASMVM_OK = 0,
    WASMVM_ERR_ARG = -1,          /* NULL pointer or other bad parameter */
    WASMVM_ERR_NOMEM = -2,        /* an allocation failed */
    WASMVM_ERR_TRUNCATED = -3,    /* the bytes end before the item does */
    WASMVM_ERR_MAGIC = -4,        /* first four bytes are not \0asm (spec 5.5.16) */
    WASMVM_ERR_VERSION = -5,      /* version is not 1 (spec 5.5.16) */
    WASMVM_ERR_LEB_TOO_LONG = -6, /* LEB128 uses more bytes than ceil(N/7) (spec 5.2.2) */
    WASMVM_ERR_LEB_RANGE = -7,    /* last LEB128 byte has bits that do not fit N (5.2.2) */
    WASMVM_ERR_SECTION_ID = -8,   /* section id above 12 (spec 5.5.2) */
    WASMVM_ERR_SECTION_ORDER = -9,   /* section out of order or repeated (spec 5.5.16) */
    WASMVM_ERR_SECTION_SIZE = -10,   /* contents do not fill the stated size exactly */
    WASMVM_ERR_BAD_UTF8 = -11,       /* a name is not valid UTF-8 (spec 5.2.4) */
    WASMVM_ERR_BAD_TYPE = -12,       /* unknown value/ref/function type code (spec 5.3) */
    WASMVM_ERR_BAD_LIMITS = -13,     /* limits flag not 0/1 (spec 5.3.7) */
    WASMVM_ERR_BAD_KIND = -14,       /* unknown import/export kind (spec 5.5.5, 5.5.10) */
    WASMVM_ERR_BAD_MUT = -15,        /* global mutability not 0/1 (spec 5.3.10) */
    WASMVM_ERR_BAD_CONST_EXPR = -16, /* constant expression has an opcode not allowed */
    WASMVM_ERR_BAD_ELEM = -17,       /* element segment flag/kind unknown (spec 5.5.12) */
    WASMVM_ERR_BAD_DATA = -18,       /* data segment flag unknown (spec 5.5.14) */
    WASMVM_ERR_FUNC_CODE_COUNT = -19, /* function and code section counts differ (5.5.16) */
    WASMVM_ERR_DATA_COUNT = -20,      /* data count section differs from data section,
                                     * or is missing while the code uses a data index */
    WASMVM_ERR_TOO_MANY_LOCALS = -21, /* total locals of one body above 2^32-1 (5.5.13) */
    WASMVM_ERR_LIMIT = -22,           /* an engine limit was hit (see WASMVM_MAX_*) */
    WASMVM_ERR_BODY_END = -23,        /* function body does not end with 0x0B (5.4.9) */
    WASMVM_ERR_INDEX = -24,           /* an index is out of range (spec 3, contexts 3.1.1) */
    WASMVM_ERR_TYPE = -25,            /* operand or result types do not match (spec 3.3) */
    WASMVM_ERR_INVALID = -26,         /* another validation rule is broken (spec 3) */
    WASMVM_ERR_BAD_OPCODE = -27,      /* unknown instruction opcode (spec 5.4) */
    WASMVM_ERR_UNSUPPORTED = -28,     /* valid, but not done by this engine */
    WASMVM_ERR_IMPORT = -29,          /* an import is not in the host table or differs */
    WASMVM_ERR_STATE = -30,           /* call made in the wrong state (not validated ...) */
    WASMVM_ERR_TRAP = -31,            /* instantiation trapped (segment out of bounds) */
    WASMVM_ERR_BAD_MEMARG = -32,      /* memarg alignment exponent 32 or more: malformed
                                     * by the 2.0 test suite (BUGS.md B1) */
    /* -33 to -99 are kept for the engine. Codes from -100 down belong to add-on
     * libraries built on the engine; each add-on documents its own range. */
} WasmvmResult;

/* Engine limits. A module that goes past one is refused with WASMVM_ERR_LIMIT. */
#define WASMVM_MAX_LOCALS_PER_FUNC 50000u /* engine choice, not spec */

/* Value types (spec 5.3.1 - 5.3.3). The codes are the byte values. */
typedef enum
{
    WASMVM_I32 = 0x7F,
    WASMVM_I64 = 0x7E,
    WASMVM_F32 = 0x7D,
    WASMVM_F64 = 0x7C,
    WASMVM_V128 = 0x7B,
    WASMVM_FUNCREF = 0x70,
    WASMVM_EXTERNREF = 0x6F
} WasmvmValType;

/* Import and export kinds (spec 5.5.5, 5.5.10). */
typedef enum
{
    WASMVM_KIND_FUNC = 0,
    WASMVM_KIND_TABLE = 1,
    WASMVM_KIND_MEMORY = 2,
    WASMVM_KIND_GLOBAL = 3
} WasmvmExternKind;

/* A byte range inside the caller's module buffer. */
typedef struct
{
    size_t offset;
    size_t length;
} WasmvmSpan;

/* Limits (spec 5.3.7). has_max false means no upper bound. */
typedef struct
{
    uint32_t min;
    uint32_t max;
    bool has_max;
} WasmvmLimits;

/* Function type (spec 5.3.6). Types point into WasmvmModule.valtypes. */
typedef struct
{
    uint32_t param_count;
    uint32_t result_count;
    const uint8_t *params;  /* param_count bytes, each a WasmvmValType */
    const uint8_t *results; /* result_count bytes */
} WasmvmFuncType;

typedef struct
{
    uint8_t reftype; /* WASMVM_FUNCREF or WASMVM_EXTERNREF */
    WasmvmLimits limits;
} WasmvmTableType;

typedef struct
{
    uint8_t valtype;
    bool is_mutable;
} WasmvmGlobalType;

/* A constant expression (spec 5.4.9 with 3.3.10 "Constant Expressions"),
 * kept as the byte range of the instructions including the final 0x0B end. */
typedef WasmvmSpan WasmvmConstExpr;

typedef struct
{
    WasmvmSpan module_name; /* UTF-8, not terminated */
    WasmvmSpan field_name;
    uint8_t kind;         /* WasmvmExternKind */
    uint32_t func_type;   /* kind FUNC: type index */
    WasmvmTableType table;  /* kind TABLE */
    WasmvmLimits memory;    /* kind MEMORY */
    WasmvmGlobalType global; /* kind GLOBAL */
} WasmvmImport;

typedef struct
{
    WasmvmSpan name;
    uint8_t kind;
    uint32_t index;
} WasmvmExport;

typedef struct
{
    WasmvmGlobalType type;
    WasmvmConstExpr init;
} WasmvmGlobal;

/* Element segment (spec 5.5.12). The eight binary forms are reduced to
 * these fields. Mode: 0 active, 1 passive, 2 declarative. */
typedef struct
{
    uint8_t mode;
    uint8_t reftype;
    uint32_t table;
    WasmvmConstExpr offset;    /* active only */
    bool uses_exprs;         /* true: items are const exprs; false: func indices */
    uint32_t item_count;
    WasmvmSpan items;          /* raw bytes of the item vector, after the count */
} WasmvmElem;

/* Data segment (spec 5.5.14). Mode: 0 active, 1 passive. */
typedef struct
{
    uint8_t mode;
    uint32_t memory;
    WasmvmConstExpr offset; /* active only */
    WasmvmSpan bytes;
} WasmvmData;

/* One function body (spec 5.5.13). */
typedef struct
{
    WasmvmSpan body;          /* whole body after the size field */
    uint32_t local_groups;  /* number of (count, type) pairs */
    uint32_t local_count;   /* sum of the counts */
    WasmvmSpan locals;        /* raw bytes of the local groups */
    WasmvmSpan code;          /* instruction bytes, ending with 0x0B */
} WasmvmCode;

/* A custom section (spec 5.5.3), kept by name in file order. */
typedef struct
{
    WasmvmSpan name;
    WasmvmSpan payload; /* bytes after the name */
    uint8_t after_id; /* id of the last non-custom section before it, 0 if none */
} WasmvmCustom;

struct WasmvmMeta; /* validation side tables, see wasmvm_validate.c */

/* A decoded module. Spans refer to the buffer given to wasmvm_module_decode,
 * which the caller must keep alive while the module is used. */
typedef struct
{
    const uint8_t *bytes;
    size_t size;

    uint32_t type_count;
    WasmvmFuncType *types;
    uint8_t *valtypes; /* storage behind every WasmvmFuncType params/results */

    uint32_t import_count;
    WasmvmImport *imports;

    uint32_t func_count; /* defined functions (function section) */
    uint32_t *func_types;

    uint32_t table_count;
    WasmvmTableType *tables;

    uint32_t memory_count;
    WasmvmLimits *memories;

    uint32_t global_count;
    WasmvmGlobal *globals;

    uint32_t export_count;
    WasmvmExport *exports;

    bool has_start;
    uint32_t start_func;

    uint32_t elem_count;
    WasmvmElem *elems;

    bool has_data_count;
    uint32_t data_count_value;

    uint32_t code_count;
    WasmvmCode *codes;

    uint32_t data_count;
    WasmvmData *datas;

    uint32_t custom_count;
    WasmvmCustom *customs;

    /* Filled by wasmvm_module_validate (wasmvm_engine.h); NULL until then. */
    struct WasmvmMeta *meta;
} WasmvmModule;

/* Error detail: where decoding stopped. */
typedef struct
{
    WasmvmResult code;
    size_t offset;      /* byte offset in the buffer where the fault was seen */
    uint8_t section_id; /* section being read, 0xFF for the header */
} WasmvmError;

/*
 * Decode `size` bytes at `bytes` into `out`. On success returns WASMVM_OK and
 * `out` owns its arrays (free with wasmvm_module_free). On failure returns a
 * negative WasmvmResult, fills `err` if not NULL, and leaves `out` empty
 * (nothing to free, though calling wasmvm_module_free is harmless).
 * `bytes` may be NULL only when `size` is 0.
 */
int wasmvm_module_decode(const uint8_t *bytes, size_t size, WasmvmModule *out, WasmvmError *err);

/* Free everything owned by `mod` and zero it. NULL is allowed. */
void wasmvm_module_free(WasmvmModule *mod);

/* Short English text for a result code. Never NULL. */
const char *wasmvm_result_text(int code);

/* Find the first custom section named `name` (length `name_len`).
 * Returns its index in mod->customs, or -1 if none. */
int wasmvm_module_find_custom(const WasmvmModule *mod, const char *name, size_t name_len);

#endif /* WASMVM_MODULE_H */
