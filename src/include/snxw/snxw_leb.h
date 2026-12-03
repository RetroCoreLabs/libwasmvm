/*
 * snxw_leb.h - bounded byte reader with LEB128 numbers, as used by the decoder.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * WebAssembly Core Specification 2.0, section 5.2.2 "Integers":
 * an N-bit integer is LEB128-encoded in at most ceil(N/7) bytes, and in the
 * last byte the bits above N must be 0 (unsigned) or copies of the sign bit
 * (signed). Both rules are checked here.
 */
#ifndef SNXW_LEB_H
#define SNXW_LEB_H

#include <stddef.h>
#include <stdint.h>

/* A cursor over [pos, end) of a buffer that starts at `base`. */
typedef struct
{
    const uint8_t *base;
    size_t pos;
    size_t end;
} SnxwReader;

/* Each reader returns 0 or a negative SnxwResult. On failure `pos` is left
 * at the byte where the fault was seen, and *out is not written. */
int snxw_leb_byte(SnxwReader *r, uint8_t *out);
int snxw_leb_u32(SnxwReader *r, uint32_t *out);
int snxw_leb_s32(SnxwReader *r, int32_t *out);
int snxw_leb_s33(SnxwReader *r, int64_t *out); /* block type index, spec 5.4.1 */
int snxw_leb_s64(SnxwReader *r, int64_t *out);
int snxw_leb_skip(SnxwReader *r, size_t n);     /* move on n bytes */

#endif /* SNXW_LEB_H */
