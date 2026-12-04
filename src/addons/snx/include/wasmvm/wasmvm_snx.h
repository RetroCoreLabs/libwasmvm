/*
 * wasmvm_snx.h - read the sintranx custom sections of a decoded .snx module.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * The layout of every section read here is in docs/snx-format.md, Part B,
 * "Decided by the owner, 2026-12-04". A .snx file is a standard
 * WebAssembly module; these sections are custom sections (id 0) named
 * `snx.<name>`. Numbers and names use the encodings of Part A (LEB128 u32,
 * spec 5.2.2; names, spec 5.2.4).
 *
 * This is the .snx add-on (library libwasmvm_snx). It is built on the
 * engine (libwasmvm) and uses its decoder; the engine knows nothing of it.
 */
#ifndef WASMVM_SNX_H
#define WASMVM_SNX_H

#include <stdbool.h>
#include <stdint.h>

#include "wasmvm/wasmvm_module.h"

/** Highest `snx.version` format_version this add-on understands. */
#define WASMVM_SNX_FORMAT_VERSION 1u

/**
 * Result codes of this add-on, in the add-on range of WasmvmResult (-100
 * and below). WASMVM_OK and WASMVM_ERR_ARG are returned as in the engine.
 */
typedef enum
{
    WASMVM_SNX_ERR_NO_VERSION = -101, /**< no snx.version section (snx-format.md B.2) */
    WASMVM_SNX_ERR_TOO_NEW = -102,    /**< snx.version newer than WASMVM_SNX_FORMAT_VERSION */
    WASMVM_SNX_ERR_MALFORMED = -103   /**< an snx. section does not follow its layout */
} WasmvmSnxResult;

/**
 * @brief A short English text for a result code: the add-on's own codes,
 * and every engine code through wasmvm_result_text.
 *
 * @param code  a WasmvmSnxResult or WasmvmResult value
 * @return a static string, never NULL.
 */
const char *wasmvm_snx_result_text(int code);

/** Contents of the `snx.version` and `snx.name` sections. */
typedef struct
{
    uint32_t format_version; /**< from `snx.version` (required) */
    bool has_name;           /**< true when an `snx.name` section is present */
    WasmvmSpan program_name;   /**< `snx.name` name 1, UTF-8, into the module buffer */
    WasmvmSpan language;       /**< `snx.name` name 2: source language */
    WasmvmSpan compiler;       /**< `snx.name` name 3: compiler version */
} WasmvmSnxInfo;

/** What wasmvm_snx_check_entry found about the door import and the exports. */
typedef struct
{
    bool has_mon_call;          /**< import "snx" "mon_call" of type (i32,i32,i32)->i32 */
    bool mon_call_wrong_type;   /**< "snx" "mon_call" imported, but not as that function */
    uint32_t other_import_count; /**< imports other than "snx" "mon_call" */
    bool has_start;             /**< export "_start", a function of type ()->() */
    bool has_memory;            /**< export "memory", a memory */
} WasmvmSnxEntry;

/**
 * @brief Read `snx.version` and (if present) `snx.name` from a decoded module.
 *
 * `snx.version` payload: one u32 format_version (LEB128), nothing after it.
 * `snx.name` payload: three names in this order - program name, source
 * language, compiler version - nothing after them. Only the first section
 * of each name is read.
 *
 * @param mod  a module decoded by wasmvm_module_decode
 * @param out  filled on success; zeroed on failure
 * @return WASMVM_OK;
 *         WASMVM_ERR_ARG when mod or out is NULL;
 *         WASMVM_SNX_ERR_NO_VERSION when there is no `snx.version` section;
 *         WASMVM_SNX_ERR_TOO_NEW when format_version > WASMVM_SNX_FORMAT_VERSION;
 *         WASMVM_SNX_ERR_MALFORMED when either section is badly formed
 *         (bad LEB128, truncated, bad UTF-8, bytes left over, version 0).
 */
int wasmvm_snx_info(const WasmvmModule *mod, WasmvmSnxInfo *out);

/**
 * @brief Check the door import and the entry exports (snx-format.md B.3, B.4).
 *
 * Other imports are not an error here; they are counted. A missing door or
 * entry is reported in `out`, not as an error code.
 *
 * @param mod  a module decoded by wasmvm_module_decode
 * @param out  filled on success; zeroed on failure
 * @return WASMVM_OK, or WASMVM_ERR_ARG when mod or out is NULL.
 */
int wasmvm_snx_check_entry(const WasmvmModule *mod, WasmvmSnxEntry *out);

#endif /* WASMVM_SNX_H */
