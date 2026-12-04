/*
 * snxw_json.h - a small JSON reader for the spec-suite runner (snxw_wast).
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
#ifndef SNXW_JSON_H
#define SNXW_JSON_H

#include <stddef.h>

typedef enum
{
    SNXW_JSON_NULL = 0,
    SNXW_JSON_BOOL,
    SNXW_JSON_NUMBER,
    SNXW_JSON_STRING,
    SNXW_JSON_ARRAY,
    SNXW_JSON_OBJECT
} SnxwJsonKind;

typedef struct SnxwJson SnxwJson;

struct SnxwJson
{
    SnxwJsonKind kind;
    char *key;        /* member name when inside an object, else NULL */
    char *text;       /* string (decoded, zero-terminated) or number text */
    size_t text_len;  /* bytes in text, without the terminator */
    int boolean;
    SnxwJson *child;  /* first element or member */
    SnxwJson *next;   /* next sibling */
};

/* Parse `len` bytes. Returns the root, or NULL on bad JSON or no memory. */
SnxwJson *snxw_json_parse(const char *src, size_t len);

/* Free a tree. NULL is allowed. */
void snxw_json_free(SnxwJson *j);

/* Member `key` of an object, or NULL. */
const SnxwJson *snxw_json_get(const SnxwJson *obj, const char *key);

/* The string value of member `key`, or NULL when it is missing or not a string. */
const char *snxw_json_str(const SnxwJson *obj, const char *key);

#endif /* SNXW_JSON_H */
