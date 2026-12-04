/*
 * test_modules.h - small valid WebAssembly modules shared by several tests.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 */
#ifndef TEST_MODULES_H
#define TEST_MODULES_H

#include <stddef.h>
#include <stdint.h>

/* Magic "\0asm" and version 1 (spec 2.0 section 5.5.16). */
#define WASMVM_TEST_HEADER 0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00

typedef struct
{
    const char *name;
    const uint8_t *bytes;
    size_t size;
} SampleModule;

/* Every module in this table decodes with WASMVM_OK. */
extern const SampleModule g_sample_modules[];
extern const size_t g_sample_module_count;

#endif /* TEST_MODULES_H */
