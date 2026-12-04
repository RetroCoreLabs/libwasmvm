/*
 * wasmvm_engine_internal.h - types shared by the validator, the instance code
 * and the interpreter. Not installed.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 */
#ifndef WASMVM_ENGINE_INTERNAL_H
#define WASMVM_ENGINE_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "wasmvm/wasmvm_engine.h"
#include "wasmvm_internal.h"

#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__)
#error "libwasmvm loads and stores memory with memcpy and needs a little-endian host"
#endif

/*
 * One value-stack slot. Every value takes one slot: numbers and references
 * use lo (i32/f32 in its low half, as in the public slot format); a v128
 * (spec 2.0 section 2.3.2 vector types) uses both halves, lanes in
 * little-endian order: bytes 0-7 in lo, bytes 8-15 in hi.
 * At the public interface (wasmvm_engine.h) a v128 takes two uint64_t slots
 * instead, lo first.
 */
typedef struct
{
    uint64_t lo;
    uint64_t hi;
} WasmvmSlot;

/* Spec 2.0 section 2.5.5 / 4.2.8: one page of linear memory. */
#define WASMVM_PAGE_SIZE 65536u
/* Spec 2.0 section 3.2.5: memory limits are at most 2^16 pages. */
#define WASMVM_SPEC_MAX_PAGES 65536u

/*
 * Side-table entry for one block or if (built by the validator, used by the
 * interpreter so it never scans forward for a matching end).
 * Positions are byte offsets in the module buffer:
 *   pc      - the block (0x02) or if (0x04) opcode
 *   else_pc - the else (0x05) opcode of an if, 0 when there is none
 *   end_pc  - the end (0x0B) opcode that closes it
 * Entries are kept in the order of pc, so a binary search finds one.
 */
typedef struct
{
    size_t pc;
    size_t else_pc;
    size_t end_pc;
} WasmvmCtl;

/* What the validator learned about one defined function. */
typedef struct
{
    uint32_t local_count;  /* parameters + declared locals */
    uint8_t *local_types;  /* local_count value-type codes */
    uint32_t max_height;   /* most operand values ever on the stack in this body */
    uint32_t max_depth;    /* most nested blocks, function body included */
    WasmvmCtl *ctl;
    uint32_t ctl_count;
} WasmvmFuncMeta;

/* Validation result for a whole module (WasmvmModule.meta). */
struct WasmvmMeta
{
    uint32_t func_total;   /* imported + defined functions */
    uint32_t import_funcs; /* imported functions come first in the index space */
    uint32_t global_total;
    uint32_t import_globals;
    uint32_t table_total;
    uint32_t memory_total;
    WasmvmFuncMeta *funcs;   /* one per defined function */
    uint32_t *func_types;  /* type index of every function, imports first */
    WasmvmGlobalType *global_types; /* every global, imports first */
    WasmvmTableType *table_types;   /* every table, imports first */
    WasmvmLimits memory;     /* the memory, when memory_total is 1 */
};

/* Validate one function body (wasmvm_vbody.c). `refs` marks the function
 * indices allowed in ref.func (spec 3.4.10 C.refs). */
int wasmvm_validate_body(const WasmvmModule *m, const struct WasmvmMeta *mt, uint32_t def_index,
                       const bool *refs, WasmvmFuncMeta *out, WasmvmError *err);

/* ---- Run-time state (design.md section 4) ---- */

/* One call frame. The stacks belong to the instance that wasmvm_call was
 * made on; a frame may run a function of another instance (an imported
 * function, or one reached through a shared table). */
typedef struct
{
    WasmvmInstance *owner;  /* instance whose function this frame runs */
    uint32_t func;        /* function index in owner (a defined function) */
    size_t pc;            /* next instruction, offset into the module buffer */
    uint32_t locals_base; /* value-stack index of local 0 */
    uint32_t label_base;  /* label-stack index of this frame's first label */
    uint32_t arity;       /* result count */
} WasmvmFrame;

/* One open block (spec 4.2.14 stack: labels). */
typedef struct
{
    size_t cont;     /* where a branch to this label continues */
    uint32_t height; /* value-stack height below the block's parameters */
    uint32_t arity;  /* values a branch carries (results; params for loop) */
    bool is_loop;    /* a branch keeps the label open (loop) */
} WasmvmLabel;

/* A table instance (spec 4.2.7). Owned by the instance that defined it;
 * importers point at it. */
typedef struct
{
    uint64_t *refs;
    uint32_t size;
    uint32_t max;  /* the lower of the type's max and the host limit */
    uint8_t reftype;
    bool has_type_max; /* the type's own limits, for import subtyping (3.2.8) */
    uint32_t type_max;
} WasmvmTableInst;

/* A memory instance (spec 4.2.8). Owned like a table. */
typedef struct
{
    uint8_t *data;
    uint64_t size;  /* bytes */
    uint32_t pages;
    uint32_t max;   /* the lower of the type's max and the host limit */
    bool has_type_max;
    uint32_t type_max;
} WasmvmMemory;

/* A function instance (spec 4.2.6): the instance that owns the code (or
 * the host function binding) and the index there. A funcref value is a
 * pointer to one of these. */
typedef struct
{
    WasmvmInstance *owner;
    uint32_t index;
} WasmvmFuncInst;

typedef struct
{
    uint64_t *refs; /* evaluated references (spec 4.2.10 element instances) */
    uint32_t count; /* 0 once dropped */
} WasmvmElemInst;

/* Budget weight of the bulk instructions (design.md section 4): one unit
 * moves at most this many bytes (memory.fill / copy / init) or table
 * entries (table.fill / copy / init). 512 entries are 4096 bytes. */
#define WASMVM_BULK_BYTES_PER_UNIT 4096u
#define WASMVM_BULK_REFS_PER_UNIT 512u

/* Kinds of bulk instruction in progress. */
enum
{
    WASMVM_BULK_MEM_FILL = 0,
    WASMVM_BULK_MEM_COPY = 1, /* memory.copy and memory.init (source in src_bytes) */
    WASMVM_BULK_TAB_FILL = 2,
    WASMVM_BULK_TAB_COPY = 3  /* table.copy and table.init (source in src_refs) */
};

/*
 * A bulk instruction that was started but not finished when the budget ran
 * out. Its bounds were checked over the whole range before the first
 * element was written (spec 2.0 section 4.4.6 / 4.4.7), so what is left
 * can no longer trap. Positions are element indexes, not pointers: a
 * memory or table shared with another instance may be grown (and moved)
 * by that instance between two wasmvm_run calls.
 */
typedef struct
{
    uint64_t left;            /* elements still to move; 0 = nothing in progress */
    uint64_t d;               /* next destination index (one past it when down) */
    uint64_t s;               /* next source index (one past it when down) */
    uint64_t value;           /* fill byte or fill reference */
    WasmvmMemory *mem;          /* memory written (memory kinds) */
    const uint8_t *src_bytes; /* memory.init: the segment's bytes; NULL = mem */
    WasmvmTableInst *dt;        /* table written (table kinds) */
    WasmvmTableInst *st;        /* table.copy source; NULL for table.init */
    const WasmvmElemInst *se;   /* table.init source */
    uint8_t kind;             /* WASMVM_BULK_* */
    bool down;                /* copy from the high end (destination above source) */
} WasmvmBulk;

/* Run states of an instance. */
enum
{
    WASMVM_ST_IDLE = 0,   /* no call prepared */
    WASMVM_ST_READY = 1,  /* a call is prepared or paused; wasmvm_run goes on */
    WASMVM_ST_PARKED = 2, /* waiting for wasmvm_host_resume */
    WASMVM_ST_DONE = 3,   /* the last call finished */
    WASMVM_ST_TRAP = 4    /* dead */
};

struct WasmvmInstance
{
    const WasmvmModule *mod;
    const struct WasmvmMeta *meta;
    WasmvmConfig cfg;

    const WasmvmHostFunc **host_funcs; /* one per imported function; NULL when
                                      * the import is another instance's */
    WasmvmFuncInst *own_funcs;          /* one record per function index */
    const WasmvmFuncInst **funcs;       /* what function index x is: own_funcs[x],
                                      * or the exporter's record for an import */

    WasmvmMemory *memory;    /* NULL when the module has no memory */
    WasmvmMemory own_memory; /* used when the memory is defined here */

    WasmvmTableInst **tables;    /* table index -> instance (own or imported) */
    WasmvmTableInst *own_tables; /* tables defined here, or NULL slots */
    uint32_t table_count;
    WasmvmSlot **globals;        /* global index -> its value cell */
    WasmvmSlot *global_cells;    /* cells of the globals defined here (and copies
                                * of host globals) */
    WasmvmElemInst *elems;
    bool *data_dropped;

    WasmvmSlot *values;
    uint32_t value_top;
    WasmvmFrame *frames;
    uint32_t frame_top;
    WasmvmLabel *labels;
    uint32_t label_top;

    int state;
    int trap;
    uint32_t result_count; /* results at values[0 .. result_count) when DONE */
    uint64_t *flat;        /* public-format copy of arguments or results
                            * (2 * max_value_slots + 2 entries) */
    uint32_t park_results; /* result count the parked host call owes */
    const uint8_t *park_types; /* their value types */
    const WasmvmFuncType *call_type; /* type of the function wasmvm_call started */
    uint32_t pending_host; /* host function called by wasmvm_call itself, else UINT32_MAX */
    WasmvmBulk bulk;         /* bulk instruction paused in the middle */
    uint64_t scratch[32];  /* host results in public slots: at most 16
                            * values, each v128 taking two */
};

/* Numeric instructions (wasmvm_numeric.c), spec 4.3. Each returns
 * WASMVM_TRAP_NONE and the result in *out, or a trap code. `op` is the
 * opcode byte; for the 0xFC saturating group, `op` is 0x100 + sub-opcode. */
int wasmvm_num_unary(uint32_t op, uint64_t a, uint64_t *out);
int wasmvm_num_binary(uint32_t op, uint64_t a, uint64_t b, uint64_t *out);

/* One 0xFD (SIMD) instruction (wasmvm_simd.c), spec 2.0 section 4.4.3
 * "Vector Instructions". cur owns the code and the memory; the
 * sub-opcode has not been read yet (*pc is just after 0xFD). Operands are
 * popped from vs / *sp and the result pushed. Returns a trap code. */
int wasmvm_simd(WasmvmInstance *cur, const uint8_t *code, size_t *pc, WasmvmSlot *vs, uint32_t *sp);

/* Number of public uint64_t slots for n value types (a v128 takes two). */
static inline uint32_t wasmvm_public_slots(const uint8_t *types, uint32_t n)
{
    uint32_t k = n;
    uint32_t i;

    for (i = 0; i < n; i++)
    {
        k += (types[i] == WASMVM_V128) ? 1u : 0u;
    }
    return k;
}

/* Copy n values of the given types from public slots src into stack
 * slots dst; returns the public slots used. */
static inline uint32_t wasmvm_from_public(WasmvmSlot *dst, const uint64_t *src, const uint8_t *types,
                                        uint32_t n)
{
    uint32_t k = 0;
    uint32_t i;

    for (i = 0; i < n; i++)
    {
        dst[i].lo = src[k++];
        dst[i].hi = (types[i] == WASMVM_V128) ? src[k++] : 0u;
    }
    return k;
}

/* Copy n stack slots into public slots; returns the public slots used. */
static inline uint32_t wasmvm_to_public(uint64_t *dst, const WasmvmSlot *src, const uint8_t *types,
                                      uint32_t n)
{
    uint32_t k = 0;
    uint32_t i;

    for (i = 0; i < n; i++)
    {
        dst[k++] = src[i].lo;
        if (types[i] == WASMVM_V128)
        {
            dst[k++] = src[i].hi;
        }
    }
    return k;
}

/* Enter function `func` of instance `owner` with its arguments already on
 * the value stack of `inst` (wasmvm_exec.c). Host functions run at once.
 * Returns a WASMVM_ST_* state (of `inst`). */
int wasmvm_enter(WasmvmInstance *inst, WasmvmInstance *owner, uint32_t func);

/* The funcref value of function `x` of `inst` (spec 4.4.2 ref.func). */
static inline uint64_t wasmvm_funcref_of(const WasmvmInstance *inst, uint32_t x)
{
    return (uint64_t)(uintptr_t)inst->funcs[x];
}

/* Evaluate a constant expression of the module (wasmvm_instance.c). */
int wasmvm_eval_const(const WasmvmInstance *inst, WasmvmConstExpr e, WasmvmSlot *out);

#endif /* WASMVM_ENGINE_INTERNAL_H */
