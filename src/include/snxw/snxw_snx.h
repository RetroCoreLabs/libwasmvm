/*
 * snxw_snx.h - read the sintranx custom sections of a decoded .snx module.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * The layout of every section read here is in docs/snx-format.md, Part B,
 * "Decided by the owner, 2026-12-04". A .snx file is a standard
 * WebAssembly module; these sections are custom sections (id 0) named
 * `snx.<name>`. Numbers and names use the encodings of Part A (LEB128 u32,
 * spec 5.2.2; names, spec 5.2.4).
 */
#ifndef SNXW_SNX_H
#define SNXW_SNX_H

#include <stdbool.h>
#include <stdint.h>

#include "snxw/snxw_module.h"

/** Highest `snx.version` format_version this engine understands. */
#define SNXW_SNX_FORMAT_VERSION 1u

/** Contents of the `snx.version` and `snx.name` sections. */
typedef struct
{
    uint32_t format_version; /**< from `snx.version` (required) */
    bool has_name;           /**< true when an `snx.name` section is present */
    SnxwSpan program_name;   /**< `snx.name` name 1, UTF-8, into the module buffer */
    SnxwSpan language;       /**< `snx.name` name 2: source language */
    SnxwSpan compiler;       /**< `snx.name` name 3: compiler version */
} SnxwSnxInfo;

/** What snxw_snx_check_entry found about the door import and the exports. */
typedef struct
{
    bool has_mon_call;          /**< import "snx" "mon_call" of type (i32,i32,i32)->i32 */
    bool mon_call_wrong_type;   /**< "snx" "mon_call" imported, but not as that function */
    uint32_t other_import_count; /**< imports other than "snx" "mon_call" */
    bool has_start;             /**< export "_start", a function of type ()->() */
    bool has_memory;            /**< export "memory", a memory */
} SnxwSnxEntry;

/**
 * @brief Read `snx.version` and (if present) `snx.name` from a decoded module.
 *
 * `snx.version` payload: one u32 format_version (LEB128), nothing after it.
 * `snx.name` payload: three names in this order - program name, source
 * language, compiler version - nothing after them. Only the first section
 * of each name is read.
 *
 * @param mod  a module decoded by snxw_module_decode
 * @param out  filled on success; zeroed on failure
 * @return SNXW_OK;
 *         SNXW_ERR_ARG when mod or out is NULL;
 *         SNXW_ERR_SNX_NO_VERSION when there is no `snx.version` section;
 *         SNXW_ERR_SNX_TOO_NEW when format_version > SNXW_SNX_FORMAT_VERSION;
 *         SNXW_ERR_SNX_MALFORMED when either section is badly formed
 *         (bad LEB128, truncated, bad UTF-8, bytes left over, version 0).
 */
int snxw_snx_info(const SnxwModule *mod, SnxwSnxInfo *out);

/**
 * @brief Check the door import and the entry exports (snx-format.md B.3, B.4).
 *
 * Other imports are not an error here; they are counted. A missing door or
 * entry is reported in `out`, not as an error code.
 *
 * @param mod  a module decoded by snxw_module_decode
 * @param out  filled on success; zeroed on failure
 * @return SNXW_OK, or SNXW_ERR_ARG when mod or out is NULL.
 */
int snxw_snx_check_entry(const SnxwModule *mod, SnxwSnxEntry *out);

#endif /* SNXW_SNX_H */
