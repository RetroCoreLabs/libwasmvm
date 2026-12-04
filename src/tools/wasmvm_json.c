/*
 * wasmvm_json.c - a small JSON reader (RFC 8259) for the spec-suite runner.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * Recursive descent; nesting is limited to WASMVM_JSON_MAX_DEPTH so a hostile
 * file cannot use up the C stack.
 */
#include "wasmvm_json.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define WASMVM_JSON_MAX_DEPTH 64

typedef struct
{
    const char *s;
    size_t pos;
    size_t len;
} JsonReader;

static void skip_ws(JsonReader *r)
{
    while (r->pos < r->len && (r->s[r->pos] == ' ' || r->s[r->pos] == '\t' ||
                               r->s[r->pos] == '\n' || r->s[r->pos] == '\r'))
    {
        r->pos++;
    }
}

static int hex4(JsonReader *r, uint32_t *out)
{
    uint32_t v = 0;
    int i;

    if (r->pos + 4 > r->len)
    {
        return -1;
    }
    for (i = 0; i < 4; i++)
    {
        char c = r->s[r->pos++];

        v <<= 4;
        if (c >= '0' && c <= '9')
        {
            v |= (uint32_t)(c - '0');
        }
        else if (c >= 'a' && c <= 'f')
        {
            v |= (uint32_t)(c - 'a' + 10);
        }
        else if (c >= 'A' && c <= 'F')
        {
            v |= (uint32_t)(c - 'A' + 10);
        }
        else
        {
            return -1;
        }
    }
    *out = v;
    return 0;
}

/* Write code point `cp` as UTF-8 at out[*n]; out has room for 4 more bytes. */
static void put_utf8(char *out, size_t *n, uint32_t cp)
{
    if (cp < 0x80u)
    {
        out[(*n)++] = (char)cp;
    }
    else if (cp < 0x800u)
    {
        out[(*n)++] = (char)(0xC0u | (cp >> 6));
        out[(*n)++] = (char)(0x80u | (cp & 0x3Fu));
    }
    else if (cp < 0x10000u)
    {
        out[(*n)++] = (char)(0xE0u | (cp >> 12));
        out[(*n)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[(*n)++] = (char)(0x80u | (cp & 0x3Fu));
    }
    else
    {
        out[(*n)++] = (char)(0xF0u | (cp >> 18));
        out[(*n)++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        out[(*n)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[(*n)++] = (char)(0x80u | (cp & 0x3Fu));
    }
}

/* Read a string; r->pos is at the opening quote. */
static int read_string(JsonReader *r, char **out, size_t *out_len)
{
    size_t start = ++r->pos;
    size_t n = 0;
    char *buf;

    /* the decoded string is never longer than the raw text */
    while (r->pos < r->len && r->s[r->pos] != '"')
    {
        r->pos += (r->s[r->pos] == '\\') ? 2u : 1u;
    }
    if (r->pos >= r->len)
    {
        return -1;
    }
    buf = malloc(r->pos - start + 1u);
    if (buf == NULL)
    {
        return -1;
    }
    r->pos = start;
    while (r->s[r->pos] != '"')
    {
        char c = r->s[r->pos++];
        uint32_t cp = 0;
        uint32_t lo = 0;

        if (c != '\\')
        {
            buf[n++] = c;
            continue;
        }
        c = r->s[r->pos++];
        switch (c)
        {
        case 'n': buf[n++] = '\n'; break;
        case 't': buf[n++] = '\t'; break;
        case 'r': buf[n++] = '\r'; break;
        case 'b': buf[n++] = '\b'; break;
        case 'f': buf[n++] = '\f'; break;
        case 'u':
            if (hex4(r, &cp) != 0)
            {
                free(buf);
                return -1;
            }
            /* a high surrogate followed by a low one is one code point */
            if (cp >= 0xD800u && cp <= 0xDBFFu && r->pos + 6 <= r->len &&
                r->s[r->pos] == '\\' && r->s[r->pos + 1] == 'u')
            {
                size_t keep = r->pos;

                r->pos += 2;
                if (hex4(r, &lo) == 0 && lo >= 0xDC00u && lo <= 0xDFFFu)
                {
                    cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                }
                else
                {
                    r->pos = keep;
                }
            }
            put_utf8(buf, &n, cp);
            break;
        default: buf[n++] = c; break; /* \" \\ \/ */
        }
    }
    r->pos++;
    buf[n] = '\0';
    *out = buf;
    *out_len = n;
    return 0;
}

static WasmvmJson *read_value(JsonReader *r, int depth);

static WasmvmJson *new_node(WasmvmJsonKind kind)
{
    WasmvmJson *j = calloc(1, sizeof *j);

    if (j != NULL)
    {
        j->kind = kind;
    }
    return j;
}

/* Read the items of an array or object; r->pos is after the opening bracket. */
static int read_items(JsonReader *r, WasmvmJson *parent, char close, int depth)
{
    WasmvmJson **tail = &parent->child;

    skip_ws(r);
    if (r->pos < r->len && r->s[r->pos] == close)
    {
        r->pos++;
        return 0;
    }
    for (;;)
    {
        char *key = NULL;
        size_t key_len = 0;
        WasmvmJson *v;

        skip_ws(r);
        if (close == '}')
        {
            if (r->pos >= r->len || r->s[r->pos] != '"' || read_string(r, &key, &key_len) != 0)
            {
                return -1;
            }
            skip_ws(r);
            if (r->pos >= r->len || r->s[r->pos] != ':')
            {
                free(key);
                return -1;
            }
            r->pos++;
        }
        v = read_value(r, depth + 1);
        if (v == NULL)
        {
            free(key);
            return -1;
        }
        v->key = key;
        *tail = v;
        tail = &v->next;
        skip_ws(r);
        if (r->pos >= r->len)
        {
            return -1;
        }
        if (r->s[r->pos] == ',')
        {
            r->pos++;
            continue;
        }
        if (r->s[r->pos] == close)
        {
            r->pos++;
            return 0;
        }
        return -1;
    }
}

static WasmvmJson *read_value(JsonReader *r, int depth)
{
    WasmvmJson *j = NULL;
    char c;

    skip_ws(r);
    if (r->pos >= r->len || depth > WASMVM_JSON_MAX_DEPTH)
    {
        return NULL;
    }
    c = r->s[r->pos];
    if (c == '{' || c == '[')
    {
        j = new_node((c == '{') ? WASMVM_JSON_OBJECT : WASMVM_JSON_ARRAY);
        r->pos++;
        if (j != NULL && read_items(r, j, (c == '{') ? '}' : ']', depth) != 0)
        {
            wasmvm_json_free(j);
            j = NULL;
        }
    }
    else if (c == '"')
    {
        j = new_node(WASMVM_JSON_STRING);
        if (j != NULL && read_string(r, &j->text, &j->text_len) != 0)
        {
            wasmvm_json_free(j);
            j = NULL;
        }
    }
    else if (r->pos + 4 <= r->len && memcmp(r->s + r->pos, "true", 4) == 0)
    {
        j = new_node(WASMVM_JSON_BOOL);
        r->pos += 4;
        if (j != NULL)
        {
            j->boolean = 1;
        }
    }
    else if (r->pos + 5 <= r->len && memcmp(r->s + r->pos, "false", 5) == 0)
    {
        j = new_node(WASMVM_JSON_BOOL);
        r->pos += 5;
    }
    else if (r->pos + 4 <= r->len && memcmp(r->s + r->pos, "null", 4) == 0)
    {
        j = new_node(WASMVM_JSON_NULL);
        r->pos += 4;
    }
    else
    {
        size_t start = r->pos;

        while (r->pos < r->len && strchr("+-0123456789.eE", r->s[r->pos]) != NULL)
        {
            r->pos++;
        }
        if (r->pos == start)
        {
            return NULL;
        }
        j = new_node(WASMVM_JSON_NUMBER);
        if (j != NULL)
        {
            j->text_len = r->pos - start;
            j->text = malloc(j->text_len + 1u);
            if (j->text == NULL)
            {
                wasmvm_json_free(j);
                return NULL;
            }
            memcpy(j->text, r->s + start, j->text_len);
            j->text[j->text_len] = '\0';
        }
    }
    return j;
}

WasmvmJson *wasmvm_json_parse(const char *src, size_t len)
{
    JsonReader r = {src, 0, len};
    WasmvmJson *j;

    if (src == NULL)
    {
        return NULL;
    }
    j = read_value(&r, 0);
    skip_ws(&r);
    if (j != NULL && r.pos != r.len)
    {
        wasmvm_json_free(j);
        return NULL;
    }
    return j;
}

void wasmvm_json_free(WasmvmJson *j)
{
    while (j != NULL)
    {
        WasmvmJson *next = j->next;

        wasmvm_json_free(j->child);
        free(j->key);
        free(j->text);
        free(j);
        j = next;
    }
}

const WasmvmJson *wasmvm_json_get(const WasmvmJson *obj, const char *key)
{
    const WasmvmJson *c;

    if (obj == NULL || obj->kind != WASMVM_JSON_OBJECT)
    {
        return NULL;
    }
    for (c = obj->child; c != NULL; c = c->next)
    {
        if (c->key != NULL && strcmp(c->key, key) == 0)
        {
            return c;
        }
    }
    return NULL;
}

const char *wasmvm_json_str(const WasmvmJson *obj, const char *key)
{
    const WasmvmJson *v = wasmvm_json_get(obj, key);

    return (v != NULL && v->kind == WASMVM_JSON_STRING) ? v->text : NULL;
}
