/*
 * wasmvm_leb.h - bounded byte reader with LEB128 numbers, as used by the decoder.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * WebAssembly Core Specification 2.0, section 5.2.2 "Integers":
 * an N-bit integer is LEB128-encoded in at most ceil(N/7) bytes, and in the
 * last byte the bits above N must be 0 (unsigned) or copies of the sign bit
 * (signed). Both rules are checked here.
 */
#ifndef WASMVM_LEB_H
#define WASMVM_LEB_H

#include <stddef.h>
#include <stdint.h>

/* A cursor over [pos, end) of a buffer that starts at `base`. */
typedef struct
{
    const uint8_t *base;
    size_t pos;
    size_t end;
} WasmvmReader;

/* Each reader returns 0 or a negative WasmvmResult. On failure `pos` is left
 * at the byte where the fault was seen, and *out is not written. */
int wasmvm_leb_byte(WasmvmReader *r, uint8_t *out);
int wasmvm_leb_u32(WasmvmReader *r, uint32_t *out);
int wasmvm_leb_s32(WasmvmReader *r, int32_t *out);
int wasmvm_leb_s33(WasmvmReader *r, int64_t *out); /* block type index, spec 5.4.1 */
int wasmvm_leb_s64(WasmvmReader *r, int64_t *out);
int wasmvm_leb_skip(WasmvmReader *r, size_t n);     /* move on n bytes */

#endif /* WASMVM_LEB_H */
