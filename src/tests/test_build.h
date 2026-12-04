/*
 * test_build.h - build small WebAssembly modules for the validator and
 * interpreter tests, and run them.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * A test gives the contents of each section (spec 2.0 section 5.5) as raw
 * bytes; the builder adds the section id and size, and the size of each
 * function body (spec 5.5.13).
 */
#ifndef TEST_BUILD_H
#define TEST_BUILD_H

#include <stddef.h>
#include <stdint.h>

#include "wasmvm/wasmvm_engine.h"

typedef struct
{
    const uint8_t *b;
    size_t n;
} TBytes;

/* Raw bytes from an array literal. */
#define TB(...)                                                                        \
    ((TBytes){(const uint8_t[]){__VA_ARGS__}, sizeof((const uint8_t[]){__VA_ARGS__})})

/* One function body: type index and the bytes after the body size
 * (local groups, instructions, final 0x0B). */
typedef struct
{
    uint32_t type;
    TBytes body;
} TFunc;

/* The sections of a module. An empty TBytes leaves a section out. */
typedef struct
{
    TBytes types; /* contents of the type section: count, then entries */
    TBytes imports;
    const TFunc *funcs;
    uint32_t func_count;
    TBytes tables;
    TBytes memories;
    TBytes globals;
    TBytes exports;
    TBytes start;
    TBytes elems;
    TBytes datacount;
    TBytes datas;
} TModSpec;

/* A built, decoded, validated and instantiated module. */
typedef struct
{
    uint8_t bytes[16384];
    size_t size;
    WasmvmModule mod;
    WasmvmInstance *inst;
    WasmvmError err;
} TInst;

/* Build the bytes of `spec` into t->bytes. Returns the size or 0. */
size_t tbuild(const TModSpec *spec, uint8_t *out, size_t cap);

/* Build, decode and validate. Returns the first failing result code. */
int tvalidate(const TModSpec *spec);

/* Build, decode, validate and instantiate. Returns WASMVM_OK or the first
 * failing result code. t must be closed with tclose in either case. */
int topen(TInst *t, const TModSpec *spec, const WasmvmHostTable *host, const WasmvmConfig *cfg);
void tclose(TInst *t);

/* Prepare a call and run it with slices of `budget` until it is no longer
 * WASMVM_RUN_BUDGET. Returns the last run status; results are copied to
 * `res` (room for 8). *steps counts the wasmvm_run calls (may be NULL). */
int tcall(WasmvmInstance *inst, uint32_t func, const uint64_t *args, uint32_t argc,
          uint64_t budget, uint64_t *res, uint32_t *nres, uint64_t *steps);

/* Run the call once with an unlimited budget and once with budget 1, and
 * check both give the same status, trap and results. Returns the status;
 * *trap (may be NULL) gets the trap code. */
int tsame(const TModSpec *spec, uint32_t func, const uint64_t *args, uint32_t argc,
          uint64_t *res, int *trap);

/* Bit patterns of floats, for arguments and results. */
uint64_t tf32(float f);
uint64_t tf64(double d);
float tasf32(uint64_t v);
double tasf64(uint64_t v);

#endif /* TEST_BUILD_H */
