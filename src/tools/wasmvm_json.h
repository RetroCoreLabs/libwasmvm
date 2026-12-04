/*
 * wasmvm_json.h - a small JSON reader for the spec-suite runner (wasmvm_wast).
 * Not part of the library.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * Reads the command lists that wabt's wast2json writes (RFC 8259 JSON).
 * Strings are decoded to UTF-8 (\uXXXX escapes and surrogate pairs too) and
 * keep their length, because spec-suite names may hold a zero byte.
 * Numbers are kept as their text; the runner reads them itself.
 */
#ifndef WASMVM_JSON_H
#define WASMVM_JSON_H

#include <stddef.h>

typedef enum
{
    WASMVM_JSON_NULL = 0,
    WASMVM_JSON_BOOL,
    WASMVM_JSON_NUMBER,
    WASMVM_JSON_STRING,
    WASMVM_JSON_ARRAY,
    WASMVM_JSON_OBJECT
} WasmvmJsonKind;

typedef struct WasmvmJson WasmvmJson;

struct WasmvmJson
{
    WasmvmJsonKind kind;
    char *key;        /* member name when inside an object, else NULL */
    char *text;       /* string (decoded, zero-terminated) or number text */
    size_t text_len;  /* bytes in text, without the terminator */
    int boolean;
    WasmvmJson *child;  /* first element or member */
    WasmvmJson *next;   /* next sibling */
};

/* Parse `len` bytes. Returns the root, or NULL on bad JSON or no memory. */
WasmvmJson *wasmvm_json_parse(const char *src, size_t len);

/* Free a tree. NULL is allowed. */
void wasmvm_json_free(WasmvmJson *j);

/* Member `key` of an object, or NULL. */
const WasmvmJson *wasmvm_json_get(const WasmvmJson *obj, const char *key);

/* The string value of member `key`, or NULL when it is missing or not a string. */
const char *wasmvm_json_str(const WasmvmJson *obj, const char *key);

#endif /* WASMVM_JSON_H */
