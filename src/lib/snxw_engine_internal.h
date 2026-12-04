/*
 * snxw_engine_internal.h - types shared by the validator, the instance code
 * and the interpreter. Not installed.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 */
#ifndef SNXW_ENGINE_INTERNAL_H
#define SNXW_ENGINE_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "snxw/snxw_engine.h"
#include "snxw_internal.h"

#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__)
#error "snxwasm loads and stores memory with memcpy and needs a little-endian host"
#endif

/* Spec 2.0 section 2.5.5 / 4.2.8: one page of linear memory. */
#define SNXW_PAGE_SIZE 65536u
/* Spec 2.0 section 3.2.5: memory limits are at most 2^16 pages. */
#define SNXW_SPEC_MAX_PAGES 65536u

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
} SnxwCtl;

/* What the validator learned about one defined function. */
typedef struct
{
    uint32_t local_count;  /* parameters + declared locals */
    uint8_t *local_types;  /* local_count value-type codes */
    uint32_t max_height;   /* most operand values ever on the stack in this body */
    uint32_t max_depth;    /* most nested blocks, function body included */
    SnxwCtl *ctl;
    uint32_t ctl_count;
} SnxwFuncMeta;

/* Validation result for a whole module (SnxwModule.meta). */
struct SnxwMeta
{
    uint32_t func_total;   /* imported + defined functions */
    uint32_t import_funcs; /* imported functions come first in the index space */
    uint32_t global_total;
    uint32_t import_globals;
    uint32_t table_total;
    uint32_t memory_total;
    SnxwFuncMeta *funcs;   /* one per defined function */
    uint32_t *func_types;  /* type index of every function, imports first */
    SnxwGlobalType *global_types; /* every global, imports first */
    SnxwTableType *table_types;   /* every table, imports first */
    SnxwLimits memory;     /* the memory, when memory_total is 1 */
};

/* Validate one function body (snxw_vbody.c). `refs` marks the function
 * indices allowed in ref.func (spec 3.4.10 C.refs). */
int snxw_validate_body(const SnxwModule *m, const struct SnxwMeta *mt, uint32_t def_index,
                       const bool *refs, SnxwFuncMeta *out, SnxwError *err);

/* ---- Run-time state (design.md section 4) ---- */

/* One call frame. The stacks belong to the instance that snxw_call was
 * made on; a frame may run a function of another instance (an imported
 * function, or one reached through a shared table). */
typedef struct
{
    SnxwInstance *owner;  /* instance whose function this frame runs */
    uint32_t func;        /* function index in owner (a defined function) */
    size_t pc;            /* next instruction, offset into the module buffer */
    uint32_t locals_base; /* value-stack index of local 0 */
    uint32_t label_base;  /* label-stack index of this frame's first label */
    uint32_t arity;       /* result count */
} SnxwFrame;

/* One open block (spec 4.2.14 stack: labels). */
typedef struct
{
    size_t cont;     /* where a branch to this label continues */
    uint32_t height; /* value-stack height below the block's parameters */
    uint32_t arity;  /* values a branch carries (results; params for loop) */
    bool is_loop;    /* a branch keeps the label open (loop) */
} SnxwLabel;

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
} SnxwTableInst;

/* A memory instance (spec 4.2.8). Owned like a table. */
typedef struct
{
    uint8_t *data;
    uint64_t size;  /* bytes */
    uint32_t pages;
    uint32_t max;   /* the lower of the type's max and the host limit */
    bool has_type_max;
    uint32_t type_max;
} SnxwMemory;

/* A function instance (spec 4.2.6): the instance that owns the code (or
 * the host function binding) and the index there. A funcref value is a
 * pointer to one of these. */
typedef struct
{
    SnxwInstance *owner;
    uint32_t index;
} SnxwFuncInst;

typedef struct
{
    uint64_t *refs; /* evaluated references (spec 4.2.10 element instances) */
    uint32_t count; /* 0 once dropped */
} SnxwElemInst;

/* Run states of an instance. */
enum
{
    SNXW_ST_IDLE = 0,   /* no call prepared */
    SNXW_ST_READY = 1,  /* a call is prepared or paused; snxw_run goes on */
    SNXW_ST_PARKED = 2, /* waiting for snxw_host_resume */
    SNXW_ST_DONE = 3,   /* the last call finished */
    SNXW_ST_TRAP = 4    /* dead */
};

struct SnxwInstance
{
    const SnxwModule *mod;
    const struct SnxwMeta *meta;
    SnxwConfig cfg;

    const SnxwHostFunc **host_funcs; /* one per imported function; NULL when
                                      * the import is another instance's */
    SnxwFuncInst *own_funcs;          /* one record per function index */
    const SnxwFuncInst **funcs;       /* what function index x is: own_funcs[x],
                                      * or the exporter's record for an import */

    SnxwMemory *memory;    /* NULL when the module has no memory */
    SnxwMemory own_memory; /* used when the memory is defined here */

    SnxwTableInst **tables;    /* table index -> instance (own or imported) */
    SnxwTableInst *own_tables; /* tables defined here, or NULL slots */
    uint32_t table_count;
    uint64_t **globals;        /* global index -> its value cell */
    uint64_t *global_cells;    /* cells of the globals defined here (and copies
                                * of host globals) */
    SnxwElemInst *elems;
    bool *data_dropped;

    uint64_t *values;
    uint32_t value_top;
    SnxwFrame *frames;
    uint32_t frame_top;
    SnxwLabel *labels;
    uint32_t label_top;

    int state;
    int trap;
    uint32_t result_count; /* results at values[0 .. result_count) when DONE */
    uint32_t park_results; /* result count the parked host call owes */
    uint32_t pending_host; /* host function called by snxw_call itself, else UINT32_MAX */
    uint64_t scratch[16];  /* host results for small calls */
};

/* Numeric instructions (snxw_numeric.c), spec 4.3. Each returns
 * SNXW_TRAP_NONE and the result in *out, or a trap code. `op` is the
 * opcode byte; for the 0xFC saturating group, `op` is 0x100 + sub-opcode. */
int snxw_num_unary(uint32_t op, uint64_t a, uint64_t *out);
int snxw_num_binary(uint32_t op, uint64_t a, uint64_t b, uint64_t *out);

/* Enter function `func` of instance `owner` with its arguments already on
 * the value stack of `inst` (snxw_exec.c). Host functions run at once.
 * Returns a SNXW_ST_* state (of `inst`). */
int snxw_enter(SnxwInstance *inst, SnxwInstance *owner, uint32_t func);

/* The funcref value of function `x` of `inst` (spec 4.4.2 ref.func). */
static inline uint64_t snxw_funcref_of(const SnxwInstance *inst, uint32_t x)
{
    return (uint64_t)(uintptr_t)inst->funcs[x];
}

/* Evaluate a constant expression of the module (snxw_instance.c). */
int snxw_eval_const(const SnxwInstance *inst, SnxwConstExpr e, uint64_t *out);

#endif /* SNXW_ENGINE_INTERNAL_H */
