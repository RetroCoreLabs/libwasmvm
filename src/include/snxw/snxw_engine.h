/*
 * snxw_engine.h - validate, instantiate and run a WebAssembly module.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * WebAssembly Core Specification, release 2.0:
 *   chapter 3 "Validation"      -> snxw_module_validate
 *   section 4.5 "Modules"       -> snxw_instance_new (4.5.4 "Instantiation")
 *   section 4.4 "Instructions"  -> snxw_run
 *
 * The interpreter is resumable: every piece of run state (value stack, call
 * frames, label stack, program counter) lives in the SnxwInstance, wasm
 * calls never use C recursion, and snxw_run executes at most `budget`
 * instructions before it returns SNXW_RUN_BUDGET. The next snxw_run carries
 * on at exactly the instruction where it stopped.
 *
 * Values cross this interface as 64-bit "slots" (uint64_t):
 *   i32  - the 32 bits, zero-extended
 *   i64  - the 64 bits
 *   f32  - the IEEE 754 bit pattern in the low 32 bits, zero-extended
 *   f64  - the IEEE 754 bit pattern
 *   funcref   - 0 is null, otherwise a handle of the function instance
 *               (spec 4.2.3 function address); snxw_funcref_info reads it.
 *               A handle stays valid while the instance that owns the
 *               function exists.
 *   externref - 0 is null, otherwise any value the host chooses
 *   v128 - TWO slots: bytes 0-7 of the vector first, then bytes 8-15
 *          (lanes in little-endian order).
 * So the slot count of arguments and results is the value count plus one
 * per v128 value; arg_count, result_count and snxw_results count slots.
 *
 * The library never prints and never exits.
 */
#ifndef SNXW_ENGINE_H
#define SNXW_ENGINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "snxw/snxw_module.h"

/*
 * Validate a decoded module (spec chapter 3). On success the module carries
 * side tables (module->meta) that the interpreter needs, and SNXW_OK is
 * returned. On failure a negative SnxwResult is returned and `err` (if not
 * NULL) holds the code and the byte offset where the fault was seen.
 */
int snxw_module_validate(SnxwModule *module, SnxwError *err);

/* What snxw_run reports. */
typedef enum
{
    SNXW_RUN_DONE = 0,   /* the call finished; results are ready */
    SNXW_RUN_BUDGET = 1, /* the budget ran out; call snxw_run again to go on */
    SNXW_RUN_PARKED = 2, /* a host function asked to park; see snxw_host_resume */
    SNXW_RUN_TRAP = 3,   /* the call trapped; see snxw_trap_code. The instance
                          * keeps its store and takes new calls (spec 4.4.8) */
    SNXW_RUN_IDLE = 4    /* nothing to run (no call prepared) */
} SnxwRunStatus;

/* Trap reasons (spec 4.4: an instruction "traps"). */
typedef enum
{
    SNXW_TRAP_NONE = 0,
    SNXW_TRAP_UNREACHABLE = 1,     /* unreachable executed (4.4.8) */
    SNXW_TRAP_DIV_ZERO = 2,        /* integer divide or remainder by zero (4.3.2) */
    SNXW_TRAP_INT_OVERFLOW = 3,    /* signed divide of the minimum by -1 (4.3.2), or
                                    * trunc of a value out of range (4.3.3) */
    SNXW_TRAP_BAD_CONVERSION = 4,  /* trunc of NaN (4.3.3) */
    SNXW_TRAP_MEMORY_OOB = 5,      /* memory access out of bounds (4.4.7) */
    SNXW_TRAP_TABLE_OOB = 6,       /* table access out of bounds (4.4.6) */
    SNXW_TRAP_NULL_ELEMENT = 7,    /* call_indirect reached a null entry (4.4.8) */
    SNXW_TRAP_INDIRECT_TYPE = 8,   /* call_indirect type differs (4.4.8) */
    SNXW_TRAP_STACK_EXHAUSTED = 9, /* engine stack limit hit (spec 4.4.8 allows it) */
    SNXW_TRAP_HOST = 10            /* a host function reported a trap */
} SnxwTrap;

/* What a host function returns. */
typedef enum
{
    SNXW_HOST_DONE = 0, /* results are written; the program goes on */
    SNXW_HOST_PARK = 1, /* the program waits; snxw_host_resume supplies results */
    SNXW_HOST_TRAP = 2  /* the program traps with SNXW_TRAP_HOST */
} SnxwHostAnswer;

typedef struct SnxwInstance SnxwInstance;

/*
 * A host function. `args` holds the parameters as slots, first parameter
 * first; `results` has room for the result count of the function type.
 * Returns a SnxwHostAnswer.
 */
typedef int (*SnxwHostFn)(void *user, SnxwInstance *inst, const uint64_t *args,
                          uint64_t *results);

/*
 * One host function offered for imports. The pair (module, field) is
 * compared with the import's names byte for byte; the type must be equal to
 * the import's function type (spec 4.5.4 instantiation, 3.2.8 import subtyping).
 * Types are value-type codes (SNXW_I32 ...).
 */
typedef struct
{
    const char *module;
    const char *field;
    const uint8_t *params;
    uint32_t param_count;
    const uint8_t *results;
    uint32_t result_count;
    SnxwHostFn fn;
    void *user;
} SnxwHostFunc;

/* One host global offered for imports: type and mutability must match. */
typedef struct
{
    const char *module;
    const char *field;
    uint8_t valtype;
    bool is_mutable;
    uint64_t value;    /* initial value as a slot (bytes 0-7 of a v128) */
    uint64_t value_hi; /* bytes 8-15 of a v128 global, else 0 */
} SnxwHostGlobal;

/*
 * One export of another instance offered for import (spec 4.5.4: the
 * external values given to instantiation may come from any module
 * instance). `kind` is SNXW_KIND_*, `index` is in that instance's index
 * space of the kind. The import then IS that function, table, memory or
 * global: changes through one instance are seen through the other.
 * The instance `inst` must stay alive while any instance that imported
 * from it exists (the engine does not count references).
 */
typedef struct
{
    const char *module;
    const char *field;
    SnxwInstance *inst;
    uint8_t kind;
    uint32_t index;
} SnxwHostExport;

/* The generic host door: every import is looked up here, first in funcs or
 * globals, then in exports. */
typedef struct
{
    const SnxwHostFunc *funcs;
    uint32_t func_count;
    const SnxwHostGlobal *globals;
    uint32_t global_count;
    const SnxwHostExport *exports;
    uint32_t export_count;
} SnxwHostTable;

/* Per-instance limits chosen by the host (design.md section 3). */
typedef struct
{
    uint32_t max_memory_pages; /* pages of 65536 bytes; at most 65536 */
    uint32_t max_table_size;   /* entries per table */
    uint32_t max_value_slots;  /* value stack: locals and operands of all frames */
    uint32_t max_frames;       /* call depth */
    uint32_t max_labels;       /* open blocks over all frames */
} SnxwConfig;

/* Fill `cfg` with the default limits (256 pages, 100000 table entries,
 * 65536 slots, 1024 frames, 8192 labels). */
void snxw_config_default(SnxwConfig *cfg);

/*
 * Instantiate a validated module (spec 4.5.4): bind imports through `host`,
 * allocate memory, tables and globals, evaluate constant expressions,
 * initialise active element and data segments. The start function is NOT
 * run here: if the module has one, it is prepared as the first call, and
 * the caller runs it with snxw_run (it may park or use up budgets like any
 * call). `cfg` may be NULL for the defaults. The module must stay alive
 * while the instance exists.
 * Returns SNXW_OK and *out, or a negative SnxwResult (SNXW_ERR_TRAP when a
 * segment is out of bounds; `err->offset` is then 0).
 * With SNXW_ERR_TRAP, *out is STILL set: segments before the one that
 * trapped have been written, into imported tables and memories too, and
 * may name functions of this instance (spec 4.5.4). Keep the instance as
 * long as any instance it shares a table or memory with exists, then free
 * it. With any other error *out is NULL.
 */
int snxw_instance_new(const SnxwModule *module, const SnxwHostTable *host,
                      const SnxwConfig *cfg, SnxwInstance **out, SnxwError *err);

/* Free an instance. NULL is allowed. */
void snxw_instance_free(SnxwInstance *inst);

/* Find an exported function by name. Returns its function index or -1. */
int64_t snxw_instance_find_func(const SnxwInstance *inst, const char *name);

/*
 * Find an export of kind `kind` (SNXW_KIND_*) whose name is the `len` bytes
 * at `name` (spec 4.2.12 export instances; names may hold any UTF-8, so the
 * length is given). Returns SNXW_OK and its index in *index, or
 * SNXW_ERR_INDEX when there is no such export.
 */
int snxw_instance_find_export(const SnxwInstance *inst, const char *name, size_t len,
                              uint8_t kind, uint32_t *index);

/*
 * Prepare a call of function `func_index` with `arg_count` argument slots.
 * The instance must be idle, finished or trapped (not parked, not in a
 * budget pause). Returns SNXW_OK, or SNXW_ERR_INDEX / SNXW_ERR_TYPE (wrong
 * argument count) / SNXW_ERR_STATE.
 */
int snxw_call(SnxwInstance *inst, uint32_t func_index, const uint64_t *args, uint32_t arg_count);

/* Run the prepared call for at most `budget` instructions (budget 0 runs
 * nothing and returns SNXW_RUN_BUDGET). Returns a SnxwRunStatus. */
int snxw_run(SnxwInstance *inst, uint64_t budget);

/* After SNXW_RUN_PARKED: give the host function's results and make the
 * instance runnable again. Returns SNXW_OK, SNXW_ERR_STATE or SNXW_ERR_TYPE
 * (wrong result count). */
int snxw_host_resume(SnxwInstance *inst, const uint64_t *results, uint32_t result_count);

/* After SNXW_RUN_PARKED: the host gives up the call; the instance traps. */
void snxw_host_trap(SnxwInstance *inst);

/* After SNXW_RUN_DONE: the result slots and their count (valid until the
 * next snxw_call). */
const uint64_t *snxw_results(const SnxwInstance *inst, uint32_t *count);

/* The trap reason after SNXW_RUN_TRAP, else SNXW_TRAP_NONE. */
int snxw_trap_code(const SnxwInstance *inst);

/* Linear memory of the instance (for host functions). NULL and size 0 when
 * the module has no memory. The pointer changes when memory grows; an
 * imported memory is the exporter's memory. */
uint8_t *snxw_instance_memory(SnxwInstance *inst, uint64_t *size);

/* Read global `index` (imports first) as a slot; a v128 global fills
 * value[0] and value[1]. Returns SNXW_OK or SNXW_ERR_INDEX. */
int snxw_global_get(const SnxwInstance *inst, uint32_t index, uint64_t *value);

/* Value type (SNXW_I32 ...) of global `index`, or 0 when there is none. */
uint8_t snxw_global_type(const SnxwInstance *inst, uint32_t index);

/* Read a funcref handle: the instance that owns the function and the
 * function's index there. Returns SNXW_OK, or SNXW_ERR_ARG for null. */
int snxw_funcref_info(uint64_t ref, SnxwInstance **owner, uint32_t *index);

/* Short English text for a trap code. Never NULL. */
const char *snxw_trap_text(int trap);

#endif /* SNXW_ENGINE_H */
