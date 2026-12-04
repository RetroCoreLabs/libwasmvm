/*
 * test_modules.c - small valid WebAssembly modules shared by several tests.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * Each module is written byte by byte; the comment on each line names the
 * section (spec 2.0 section 5.5) and what the bytes mean.
 */
#include "test_modules.h"

static const uint8_t s_empty[] = {WASMVM_TEST_HEADER};

/* One of every standard section, in the required order, and a custom section. */
static const uint8_t s_full[] = {
    WASMVM_TEST_HEADER,
    0x01, 0x08, 0x02, 0x60, 0x00, 0x00, 0x60, 0x01, 0x7F, 0x00, /* types: ()->(), (i32)->() */
    0x02, 0x0C, 0x01, 0x03, 'e', 'n', 'v', 0x04, 'c', 'a', 'l', 'l',
    0x00, 0x01,                                     /* import env.call, func type 1 */
    0x03, 0x02, 0x01, 0x00,                         /* function: 1 func of type 0 */
    0x04, 0x04, 0x01, 0x70, 0x00, 0x01,             /* table: funcref, min 1 */
    0x05, 0x04, 0x01, 0x01, 0x01, 0x02,             /* memory: min 1 max 2 */
    0x06, 0x06, 0x01, 0x7F, 0x01, 0x41, 0x00, 0x0B, /* global: mut i32 = 0 */
    0x07, 0x08, 0x01, 0x04, 'm', 'a', 'i', 'n', 0x00, 0x01, /* export "main" func 1 */
    0x08, 0x01, 0x01,                               /* start: func 1 */
    0x09, 0x07, 0x01, 0x00, 0x41, 0x00, 0x0B, 0x01, 0x01, /* elem: table 0 at 0, func 1 */
    0x0C, 0x01, 0x01,                               /* data count: 1 */
    0x0A, 0x04, 0x01, 0x02, 0x00, 0x0B,             /* code: 1 body, no locals, end */
    0x0B, 0x07, 0x01, 0x00, 0x41, 0x00, 0x0B, 0x01, 'X', /* data: mem 0 at 0, "X" */
    0x00, 0x0A, 0x08, 's', 'n', 'x', '.', 'n', 'a', 'm', 'e', 'P', /* custom "snx.name" */
};

/* Imports of every kind and the explicit-index forms of elem and data. */
static const uint8_t s_kinds[] = {
    WASMVM_TEST_HEADER,
    0x01, 0x04, 0x01, 0x60, 0x00, 0x00,             /* type ()->() */
    0x02, 0x1E, 0x04,                               /* import section, 4 imports */
    0x01, 'm', 0x01, 'f', 0x00, 0x00,               /* m.f func type 0 */
    0x01, 'm', 0x01, 't', 0x01, 0x6F, 0x01, 0x00, 0x05, /* m.t table externref 0..5 */
    0x01, 'm', 0x01, 'k', 0x02, 0x00, 0x01,         /* m.k memory min 1 */
    0x01, 'm', 0x01, 'g', 0x03, 0x7C, 0x00,         /* m.g global f64 const */
    0x06, 0x0E, 0x02, 0x7D, 0x00, 0x43, 0x00, 0x00, 0x80, 0x3F, 0x0B, /* f32 1.0 */
    0x7E, 0x00, 0x23, 0x00, 0x0B,                   /* i64 = global.get 0 */
    0x09, 0x0B, 0x02,                               /* elem section, 2 segments */
    0x02, 0x00, 0x41, 0x00, 0x0B, 0x00, 0x00,       /* flag 2: table 0, kind 0, 0 items */
    0x03, 0x00, 0x00,                               /* flag 3: declarative, kind 0, 0 */
    0x0B, 0x07, 0x01, 0x02, 0x00, 0x41, 0x04, 0x0B, 0x00, /* data flag 2: mem 0 at 4, 0 bytes */
};

/* The worked example of wasm-format.md section A.9, byte for byte (69 bytes). */
static const uint8_t s_doc_example[] = {
    WASMVM_TEST_HEADER,
    0x01, 0x06, 0x01, 0x60, 0x01, 0x7F, 0x01, 0x7F, /* type 0: (i32) -> (i32) */
    0x02, 0x0C, 0x01, 0x03, 'e', 'n', 'v', 0x04, 'c', 'a', 'l', 'l',
    0x00, 0x00,                                     /* import env.call, type 0 */
    0x03, 0x02, 0x01, 0x00,                         /* function 1, type 0 */
    0x05, 0x03, 0x01, 0x00, 0x01,                   /* memory, min 1 page */
    0x07, 0x08, 0x01, 0x04, 'm', 'a', 'i', 'n', 0x00, 0x01, /* export "main" func 1 */
    0x0A, 0x08, 0x01, 0x06, 0x00, 0x41, 0x10, 0x10, 0x00, 0x0B, /* i32.const 16, call 0 */
    0x0B, 0x08, 0x01, 0x00, 0x41, 0x10, 0x0B, 0x02, 'H', 'i', /* "Hi" at 16 */
};
_Static_assert(sizeof s_doc_example == 69, "wasm-format.md A.9 says 69 bytes");

const SampleModule g_sample_modules[] = {
    {"empty", s_empty, sizeof s_empty},
    {"full", s_full, sizeof s_full},
    {"kinds", s_kinds, sizeof s_kinds},
    {"doc_example", s_doc_example, sizeof s_doc_example},
};
const size_t g_sample_module_count = sizeof g_sample_modules / sizeof g_sample_modules[0];
