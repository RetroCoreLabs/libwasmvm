/*
 * wasmvm_engine.h - validate, instantiate and run a WebAssembly module.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * WebAssembly Core Specification, release 2.0:
 *   chapter 3 "Validation"      -> wasmvm_module_validate
 *   section 4.5 "Modules"       -> wasmvm_instance_new (4.5.4 "Instantiation")
 *   section 4.4 "Instructions"  -> wasmvm_run
 *
 * The interpreter is resumable: every piece of run state (value stack, call
 * frames, label stack, program counter) lives in the WasmvmInstance, wasm
 * calls never use C recursion, and wasmvm_run executes at most `budget`
 * instructions before it returns WASMVM_RUN_BUDGET. The next wasmvm_run carries
 * on at exactly the instruction where it stopped.
 *
 * Values cross this interface as 64-bit "slots" (uint64_t):
 *   i32  - the 32 bits, zero-extended
 *   i64  - the 64 bits
 *   f32  - the IEEE 754 bit pattern in the low 32 bits, zero-extended
 *   f64  - the IEEE 754 bit pattern
 *   funcref   - 0 is null, otherwise a handle of the function instance
 *               (spec 4.2.3 function address); wasmvm_funcref_info reads it.
 *               A handle stays valid while the instance that owns the
 *               function exists.
 *   externref - 0 is null, otherwise any value the host chooses
 *   v128 - TWO slots: bytes 0-7 of the vector first, then bytes 8-15
 *          (lanes in little-endian order).
 * So the slot count of arguments and results is the value count plus one
 * per v128 value; arg_count, result_count and wasmvm_results count slots.
 *
 * The library never prints and never exits.
 */
#ifndef WASMVM_ENGINE_H
#define WASMVM_ENGINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "wasmvm/wasmvm_module.h"

/*
 * Validate a decoded module (spec chapter 3). On success the module carries
 * side tables (module->meta) that the interpreter needs, and WASMVM_OK is
 * returned. On failure a negative WasmvmResult is returned and `err` (if not
 * NULL) holds the code and the byte offset where the fault was seen.
 */
int wasmvm_module_validate(WasmvmModule *module, WasmvmError *err);

/* What wasmvm_run reports. */
typedef enum
{
    WASMVM_RUN_DONE = 0,   /* the call finished; results are ready */
    WASMVM_RUN_BUDGET = 1, /* the budget ran out; call wasmvm_run again to go on */
    WASMVM_RUN_PARKED = 2, /* a host function asked to park; see wasmvm_host_resume */
    WASMVM_RUN_TRAP = 3,   /* the call trapped; see wasmvm_trap_code. The instance
                          * keeps its store and takes new calls (spec 4.4.8) */
    WASMVM_RUN_IDLE = 4    /* nothing to run (no call prepared) */
} WasmvmRunStatus;

/* Trap reasons (spec 4.4: an instruction "traps"). */
typedef enum
{
    WASMVM_TRAP_NONE = 0,
    WASMVM_TRAP_UNREACHABLE = 1,     /* unreachable executed (4.4.8) */
    WASMVM_TRAP_DIV_ZERO = 2,        /* integer divide or remainder by zero (4.3.2) */
    WASMVM_TRAP_INT_OVERFLOW = 3,    /* signed divide of the minimum by -1 (4.3.2), or
                                    * trunc of a value out of range (4.3.3) */
    WASMVM_TRAP_BAD_CONVERSION = 4,  /* trunc of NaN (4.3.3) */
    WASMVM_TRAP_MEMORY_OOB = 5,      /* memory access out of bounds (4.4.7) */
    WASMVM_TRAP_TABLE_OOB = 6,       /* table access out of bounds (4.4.6) */
    WASMVM_TRAP_NULL_ELEMENT = 7,    /* call_indirect reached a null entry (4.4.8) */
    WASMVM_TRAP_INDIRECT_TYPE = 8,   /* call_indirect type differs (4.4.8) */
    WASMVM_TRAP_STACK_EXHAUSTED = 9, /* engine stack limit hit (spec 4.4.8 allows it) */
    WASMVM_TRAP_HOST = 10            /* a host function reported a trap */
} WasmvmTrap;

/* What a host function returns. */
typedef enum
{
    WASMVM_HOST_DONE = 0, /* results are written; the program goes on */
    WASMVM_HOST_PARK = 1, /* the program waits; wasmvm_host_resume supplies results */
    WASMVM_HOST_TRAP = 2  /* the program traps with WASMVM_TRAP_HOST */
} WasmvmHostAnswer;

typedef struct WasmvmInstance WasmvmInstance;

/*
 * A host function. `args` holds the parameters as slots, first parameter
 * first; `results` has room for the result count of the function type.
 * Returns a WasmvmHostAnswer.
 */
typedef int (*WasmvmHostFn)(void *user, WasmvmInstance *inst, const uint64_t *args,
                          uint64_t *results);

/*
 * One host function offered for imports. The pair (module, field) is
 * compared with the import's names byte for byte; the type must be equal to
 * the import's function type (spec 4.5.4 instantiation, 3.2.8 import subtyping).
 * Types are value-type codes (WASMVM_I32 ...).
 */
typedef struct
{
    const char *module;
    const char *field;
    const uint8_t *params;
    uint32_t param_count;
    const uint8_t *results;
    uint32_t result_count;
    WasmvmHostFn fn;
    void *user;
} WasmvmHostFunc;

/* One host global offered for imports: type and mutability must match. */
typedef struct
{
    const char *module;
    const char *field;
    uint8_t valtype;
    bool is_mutable;
    uint64_t value;    /* initial value as a slot (bytes 0-7 of a v128) */
    uint64_t value_hi; /* bytes 8-15 of a v128 global, else 0 */
} WasmvmHostGlobal;

/*
 * One export of another instance offered for import (spec 4.5.4: the
 * external values given to instantiation may come from any module
 * instance). `kind` is WASMVM_KIND_*, `index` is in that instance's index
 * space of the kind. The import then IS that function, table, memory or
 * global: changes through one instance are seen through the other.
 * The instance `inst` must stay alive while any instance that imported
 * from it exists (the engine does not count references).
 */
typedef struct
{
    const char *module;
    const char *field;
    WasmvmInstance *inst;
    uint8_t kind;
    uint32_t index;
} WasmvmHostExport;

/* The generic host door: every import is looked up here, first in funcs or
 * globals, then in exports. */
typedef struct
{
    const WasmvmHostFunc *funcs;
    uint32_t func_count;
    const WasmvmHostGlobal *globals;
    uint32_t global_count;
    const WasmvmHostExport *exports;
    uint32_t export_count;
} WasmvmHostTable;

/* Per-instance limits chosen by the host (design.md section 3). */
typedef struct
{
    uint32_t max_memory_pages; /* pages of 65536 bytes; at most 65536 */
    uint32_t max_table_size;   /* entries per table */
    uint32_t max_value_slots;  /* value stack: locals and operands of all frames */
    uint32_t max_frames;       /* call depth */
    uint32_t max_labels;       /* open blocks over all frames */
} WasmvmConfig;

/* Fill `cfg` with the default limits (256 pages, 100000 table entries,
 * 65536 slots, 1024 frames, 8192 labels). */
void wasmvm_config_default(WasmvmConfig *cfg);

/*
 * Instantiate a validated module (spec 4.5.4): bind imports through `host`,
 * allocate memory, tables and globals, evaluate constant expressions,
 * initialise active element and data segments. The start function is NOT
 * run here: if the module has one, it is prepared as the first call, and
 * the caller runs it with wasmvm_run (it may park or use up budgets like any
 * call). `cfg` may be NULL for the defaults. The module must stay alive
 * while the instance exists.
 * Returns WASMVM_OK and *out, or a negative WasmvmResult (WASMVM_ERR_TRAP when a
 * segment is out of bounds; `err->offset` is then 0).
 * With WASMVM_ERR_TRAP, *out is STILL set: segments before the one that
 * trapped have been written, into imported tables and memories too, and
 * may name functions of this instance (spec 4.5.4). Keep the instance as
 * long as any instance it shares a table or memory with exists, then free
 * it. With any other error *out is NULL.
 */
int wasmvm_instance_new(const WasmvmModule *module, const WasmvmHostTable *host,
                      const WasmvmConfig *cfg, WasmvmInstance **out, WasmvmError *err);

/* Free an instance. NULL is allowed. */
void wasmvm_instance_free(WasmvmInstance *inst);

/* Find an exported function by name. Returns its function index or -1. */
int64_t wasmvm_instance_find_func(const WasmvmInstance *inst, const char *name);

/*
 * Find an export of kind `kind` (WASMVM_KIND_*) whose name is the `len` bytes
 * at `name` (spec 4.2.12 export instances; names may hold any UTF-8, so the
 * length is given). Returns WASMVM_OK and its index in *index, or
 * WASMVM_ERR_INDEX when there is no such export.
 */
int wasmvm_instance_find_export(const WasmvmInstance *inst, const char *name, size_t len,
                              uint8_t kind, uint32_t *index);

/*
 * Prepare a call of function `func_index` with `arg_count` argument slots.
 * The instance must be idle, finished or trapped (not parked, not in a
 * budget pause). Returns WASMVM_OK, or WASMVM_ERR_INDEX / WASMVM_ERR_TYPE (wrong
 * argument count) / WASMVM_ERR_STATE.
 */
int wasmvm_call(WasmvmInstance *inst, uint32_t func_index, const uint64_t *args, uint32_t arg_count);

/* Run the prepared call for at most `budget` instructions (budget 0 runs
 * nothing and returns WASMVM_RUN_BUDGET). Returns a WasmvmRunStatus. */
int wasmvm_run(WasmvmInstance *inst, uint64_t budget);

/* After WASMVM_RUN_PARKED: give the host function's results and make the
 * instance runnable again. Returns WASMVM_OK, WASMVM_ERR_STATE or WASMVM_ERR_TYPE
 * (wrong result count). */
int wasmvm_host_resume(WasmvmInstance *inst, const uint64_t *results, uint32_t result_count);

/* After WASMVM_RUN_PARKED: the host gives up the call; the instance traps. */
void wasmvm_host_trap(WasmvmInstance *inst);

/* After WASMVM_RUN_DONE: the result slots and their count (valid until the
 * next wasmvm_call). */
const uint64_t *wasmvm_results(const WasmvmInstance *inst, uint32_t *count);

/* The trap reason after WASMVM_RUN_TRAP, else WASMVM_TRAP_NONE. */
int wasmvm_trap_code(const WasmvmInstance *inst);

/* Linear memory of the instance (for host functions). NULL and size 0 when
 * the module has no memory. The pointer changes when memory grows; an
 * imported memory is the exporter's memory. */
uint8_t *wasmvm_instance_memory(WasmvmInstance *inst, uint64_t *size);

/* Read global `index` (imports first) as a slot; a v128 global fills
 * value[0] and value[1]. Returns WASMVM_OK or WASMVM_ERR_INDEX. */
int wasmvm_global_get(const WasmvmInstance *inst, uint32_t index, uint64_t *value);

/* Value type (WASMVM_I32 ...) of global `index`, or 0 when there is none. */
uint8_t wasmvm_global_type(const WasmvmInstance *inst, uint32_t index);

/* Read a funcref handle: the instance that owns the function and the
 * function's index there. Returns WASMVM_OK, or WASMVM_ERR_ARG for null. */
int wasmvm_funcref_info(uint64_t ref, WasmvmInstance **owner, uint32_t *index);

/* Short English text for a trap code. Never NULL. */
const char *wasmvm_trap_text(int trap);

#endif /* WASMVM_ENGINE_H */
