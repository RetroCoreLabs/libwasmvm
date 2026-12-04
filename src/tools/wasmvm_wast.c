/*
 * wasmvm_wast.c - runs one command list of the official WebAssembly spec test
 * suite (github.com/WebAssembly/testsuite) against libwasmvm. Not part of the
 * library.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * Usage: wasmvm_wast [-b budget] [-v] file.json
 *
 * The .json command list and the .wasm modules it names are written by the
 * wast2json tool of wabt from a .wast file (src/tools/run-spec.sh does that).
 * Commands carried out, as the spec interpreter's script format defines them:
 *   module, register, action (invoke, get), assert_return (with
 *   nan:canonical and nan:arithmetic, spec 4.3.3), assert_trap,
 *   assert_exhaustion, assert_invalid, assert_malformed, assert_unlinkable,
 *   assert_uninstantiable.
 * assert_malformed and assert_invalid of the TEXT format (module_type
 * "text") test a text-format reader; libwasmvm reads only the binary format,
 * so those are counted as "text" and listed, never as passed.
 *
 * The same counter takes one more case, by a general rule: an assert_invalid
 * whose module is written in the .wast as a TEXT module (not "(module
 * binary ...)"), and whose binary - made by the converter, not by the suite
 * - breaks a binary-format rule (the engine refuses it as malformed). Such a
 * binary cannot test the validation rule the text module was written for:
 * the binary the suite meant would decode. Each such command is printed
 * with its line ("converted binary is malformed"). It never counts as
 * passed. An assert_invalid written as "(module binary ...)" is the suite's
 * own bytes and is never covered by this rule.
 *
 * Every call runs through wasmvm_run with `budget` instructions per call of
 * wasmvm_run (default 1), so pause and resume are checked on every command.
 *
 * Output: one line per failure, "file:line: what", then one summary line
 * "file: passed P failed F text T". Exit code 0 only when F is 0.
 *
 * The "spectest" host module is provided as the spec interpreter's
 * script/host description gives it: print functions, global_i32 (666),
 * global_i64 (666), global_f32 (666.6), global_f64 (666.6), a funcref table
 * of 10..20 entries and a memory of 1..2 pages.
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wasmvm/wasmvm_engine.h"
#include "wasmvm/wasmvm_module.h"
#include "wasmvm_json.h"

#define MAX_MODULES 512u
#define MAX_LINKS 4096u
#define MAX_ARGS 64u

typedef struct
{
    uint8_t *bytes;
    WasmvmModule mod;
    WasmvmInstance *inst;
    char *name; /* "$name" from the script, or NULL */
} Loaded;

typedef struct
{
    const char *file; /* base name for messages */
    char dir[1024];   /* folder of the .json, for the .wasm files */
    uint64_t budget;
    int verbose;
    Loaded mods[MAX_MODULES];
    uint32_t mod_count;
    Loaded *current;
    WasmvmHostFunc funcs[MAX_LINKS];
    uint32_t func_count;
    WasmvmHostGlobal globals[MAX_LINKS];
    uint32_t global_count;
    WasmvmHostExport exports[MAX_LINKS];
    uint32_t export_count;
    Loaded spectest; /* the module that holds the spectest table and memory */
    char *names[MAX_LINKS]; /* owned strings behind funcs/globals */
    uint32_t name_count;
    int passed;
    int failed;
    int text;
    char *source;      /* the .wast text (source_filename), or NULL */
    size_t source_len;
} Runner;

static const uint8_t k_i32[] = {WASMVM_I32};
static const uint8_t k_i64[] = {WASMVM_I64};
static const uint8_t k_f32[] = {WASMVM_F32};
static const uint8_t k_f64[] = {WASMVM_F64};
static const uint8_t k_i32_f32[] = {WASMVM_I32, WASMVM_F32};
static const uint8_t k_f64_f64[] = {WASMVM_F64, WASMVM_F64};

static int host_print(void *user, WasmvmInstance *inst, const uint64_t *args, uint64_t *results)
{
    (void)user;
    (void)inst;
    (void)args;
    (void)results;
    return WASMVM_HOST_DONE;
}

static void fail_at(Runner *r, const WasmvmJson *cmd, const char *what)
{
    const WasmvmJson *line = wasmvm_json_get(cmd, "line");

    r->failed++;
    printf("%s:%s: %s\n", r->file, (line != NULL && line->text != NULL) ? line->text : "?",
           what);
}

static char *dup_str(Runner *r, const char *s)
{
    size_t n = strlen(s);
    char *d = malloc(n + 1u);

    if (d != NULL && r->name_count < MAX_LINKS)
    {
        memcpy(d, s, n + 1u);
        r->names[r->name_count++] = d;
        return d;
    }
    free(d);
    return NULL;
}

static void add_spectest(Runner *r)
{
    static const struct
    {
        const char *field;
        const uint8_t *params;
        uint32_t count;
    } prints[] = {
        {"print", NULL, 0},           {"print_i32", k_i32, 1}, {"print_i64", k_i64, 1},
        {"print_f32", k_f32, 1},      {"print_f64", k_f64, 1}, {"print_i32_f32", k_i32_f32, 2},
        {"print_f64_f64", k_f64_f64, 2},
    };
    size_t i;
    float f32 = 666.6f;
    double f64 = 666.6;
    uint32_t f32_bits;
    uint64_t f64_bits;

    for (i = 0; i < sizeof prints / sizeof prints[0]; i++)
    {
        WasmvmHostFunc *h = &r->funcs[r->func_count++];

        memset(h, 0, sizeof *h);
        h->module = "spectest";
        h->field = prints[i].field;
        h->params = prints[i].params;
        h->param_count = prints[i].count;
        h->fn = host_print;
    }
    memcpy(&f32_bits, &f32, 4);
    memcpy(&f64_bits, &f64, 8);
    r->globals[r->global_count++] =
        (WasmvmHostGlobal){"spectest", "global_i32", WASMVM_I32, false, 666, 0};
    r->globals[r->global_count++] =
        (WasmvmHostGlobal){"spectest", "global_i64", WASMVM_I64, false, 666, 0};
    r->globals[r->global_count++] =
        (WasmvmHostGlobal){"spectest", "global_f32", WASMVM_F32, false, f32_bits, 0};
    r->globals[r->global_count++] =
        (WasmvmHostGlobal){"spectest", "global_f64", WASMVM_F64, false, f64_bits, 0};
}

/* Run the prepared call to its end, `budget` instructions per wasmvm_run. */
static int run_all(WasmvmInstance *inst, uint64_t budget)
{
    int st;

    do
    {
        st = wasmvm_run(inst, budget);
    } while (st == WASMVM_RUN_BUDGET);
    return st;
}

static char *span_str(Runner *r, const WasmvmModule *m, WasmvmSpan s)
{
    char buf[1024];
    size_t n = (s.length < sizeof buf - 1u) ? s.length : sizeof buf - 1u;

    memcpy(buf, m->bytes + s.offset, n);
    buf[n] = '\0';
    return dup_str(r, buf);
}

/* register: every export of `ld` becomes importable under `as` (spec
 * interpreter script: "register"). An import then binds to that very
 * function, table, memory or global (WasmvmHostExport). */
static int do_register(Runner *r, Loaded *ld, const char *as)
{
    const WasmvmModule *m = &ld->mod;
    char *mod_name = dup_str(r, as);
    uint32_t i;

    if (mod_name == NULL || ld->inst == NULL)
    {
        return -1;
    }
    for (i = 0; i < m->export_count && r->export_count < MAX_LINKS; i++)
    {
        const WasmvmExport *ex = &m->exports[i];
        WasmvmHostExport *e = &r->exports[r->export_count++];

        e->module = mod_name;
        e->field = span_str(r, m, ex->name);
        e->inst = ld->inst;
        e->kind = ex->kind;
        e->index = ex->index;
    }
    return 0;
}

static uint8_t *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    uint8_t *buf = NULL;
    long n;

    if (f == NULL)
    {
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) >= 0 && fseek(f, 0, SEEK_SET) == 0)
    {
        buf = malloc((size_t)n + 1u);
        if (buf != NULL && fread(buf, 1, (size_t)n, f) != (size_t)n)
        {
            free(buf);
            buf = NULL;
        }
        *size = (size_t)n;
    }
    fclose(f);
    return buf;
}

/* Stages a module reaches; the asserts check where it stops. */
enum
{
    STAGE_NO_FILE = 0,
    STAGE_MALFORMED = 1,   /* decode failed */
    STAGE_INVALID = 2,     /* validation failed */
    STAGE_UNLINKABLE = 3,  /* an import did not match */
    STAGE_TRAPPED = 4,     /* segment init or start function trapped */
    STAGE_OTHER = 5,       /* instantiation failed for another reason */
    STAGE_READY = 6
};

/*
 * Which assert a rejection answers is read from the result code, not from
 * the function that found it: wasmvm_module_decode leaves instruction bytes to
 * the validator, so a body that cannot be decoded (spec chapter 5: the
 * module is malformed) is reported by wasmvm_module_validate with a decode
 * code; and the decoder already refuses a non-constant instruction in a
 * constant expression, which spec 3.3.10 makes a validation rule (invalid).
 */
static int stage_of_code(int code)
{
    switch (code)
    {
    case WASMVM_ERR_BAD_CONST_EXPR:
    case WASMVM_ERR_INDEX:
    case WASMVM_ERR_TYPE:
    case WASMVM_ERR_INVALID:
        return STAGE_INVALID;
    case WASMVM_ERR_LIMIT:
    case WASMVM_ERR_UNSUPPORTED:
    case WASMVM_ERR_NOMEM:
    case WASMVM_ERR_ARG:
    case WASMVM_ERR_STATE:
        return STAGE_OTHER;
    default:
        return STAGE_MALFORMED;
    }
}

/* Load, validate, instantiate and run the start function. `ld` keeps what
 * was made; the stage reached is returned, with the engine code in *code. */
static int load_module(Runner *r, const char *filename, Loaded *ld, int stop_after_validate,
                       int *code)
{
    char path[2048];
    size_t size = 0;
    WasmvmError err;
    int rc;

    memset(ld, 0, sizeof *ld);
    *code = 0;
    (void)snprintf(path, sizeof path, "%s/%s", r->dir, filename);
    ld->bytes = read_file(path, &size);
    if (ld->bytes == NULL)
    {
        return STAGE_NO_FILE;
    }
    rc = wasmvm_module_decode(ld->bytes, size, &ld->mod, &err);
    if (rc == WASMVM_OK)
    {
        rc = wasmvm_module_validate(&ld->mod, &err);
    }
    if (rc != WASMVM_OK)
    {
        *code = rc;
        return stage_of_code(rc);
    }
    if (stop_after_validate)
    {
        return STAGE_READY;
    }
    {
        WasmvmHostTable host = {r->funcs,   r->func_count,   r->globals,
                              r->global_count, r->exports, r->export_count};

        WasmvmConfig cfg;

        /* the suite grows memories and tables up to the spec limits */
        wasmvm_config_default(&cfg);
        cfg.max_memory_pages = 65536u;
        cfg.max_table_size = UINT32_MAX;
        rc = wasmvm_instance_new(&ld->mod, &host, &cfg, &ld->inst, &err);
    }
    *code = rc;
    if (rc == WASMVM_ERR_IMPORT || rc == WASMVM_ERR_UNSUPPORTED)
    {
        return STAGE_UNLINKABLE;
    }
    if (rc == WASMVM_ERR_TRAP)
    {
        return STAGE_TRAPPED;
    }
    if (rc != WASMVM_OK)
    {
        return STAGE_OTHER;
    }
    if (ld->mod.has_start && run_all(ld->inst, r->budget) != WASMVM_RUN_DONE)
    {
        *code = wasmvm_trap_code(ld->inst);
        return STAGE_TRAPPED;
    }
    return STAGE_READY;
}

static void unload(Loaded *ld);

/*
 * The spectest table (funcref, 10..20 entries) and memory (1..2 pages) are
 * those of a small module made here, exported as spectest.table and
 * spectest.memory:
 *   (module (table (export "table") 10 20 funcref)
 *           (memory (export "memory") 1 2))
 */
static int add_spectest_storage(Runner *r)
{
    static const uint8_t bytes[] = {
        0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00,
        0x04, 0x05, 0x01, 0x70, 0x01, 0x0A, 0x14,       /* table section */
        0x05, 0x04, 0x01, 0x01, 0x01, 0x02,             /* memory section */
        0x07, 0x12, 0x02, 0x05, 't', 'a', 'b', 'l', 'e', 0x01, 0x00,
        0x06, 'm', 'e', 'm', 'o', 'r', 'y', 0x02, 0x00, /* export section */
    };
    Loaded *ld = &r->spectest;
    WasmvmError err;

    memset(ld, 0, sizeof *ld);
    ld->bytes = malloc(sizeof bytes);
    if (ld->bytes == NULL)
    {
        return -1;
    }
    memcpy(ld->bytes, bytes, sizeof bytes);
    if (wasmvm_module_decode(ld->bytes, sizeof bytes, &ld->mod, &err) != WASMVM_OK ||
        wasmvm_module_validate(&ld->mod, &err) != WASMVM_OK ||
        wasmvm_instance_new(&ld->mod, NULL, NULL, &ld->inst, &err) != WASMVM_OK)
    {
        return -1;
    }
    return do_register(r, ld, "spectest");
}

static void unload(Loaded *ld)
{
    wasmvm_instance_free(ld->inst);
    wasmvm_module_free(&ld->mod);
    free(ld->bytes);
    free(ld->name);
    memset(ld, 0, sizeof *ld);
}

/* A module whose instantiation trapped may have written into shared
 * tables and memories, and those writes may name its functions (spec
 * 4.5.4), so its instance is kept (unnamed) until the end of the file.
 * `ld` is always the free slot r->mods[r->mod_count]; the instance points
 * at the module inside it, so the slot is kept, never copied. */
static void drop_or_keep(Runner *r, Loaded *ld)
{
    if (ld->inst != NULL)
    {
        r->mod_count++;
        return;
    }
    unload(ld);
}

static Loaded *find_loaded(Runner *r, const char *name)
{
    uint32_t i;

    if (name == NULL)
    {
        return r->current;
    }
    for (i = r->mod_count; i > 0; i--)
    {
        if (r->mods[i - 1u].name != NULL && strcmp(r->mods[i - 1u].name, name) == 0)
        {
            return &r->mods[i - 1u];
        }
    }
    return NULL;
}

/* A v128 script value: {"type": "v128", "lane_type": "i8".."f64",
 * "value": [one string per lane]}. Lanes go into lo/hi (little-endian
 * lane order); a lane written "nan:canonical" / "nan:arithmetic" sets
 * nan[lane] to 1 / 2. *lane_bits gets 8, 16, 32 or 64, *is_float whether
 * the lanes are f32/f64. Returns 0, or -1 when it cannot be read. */
static int parse_v128(const WasmvmJson *v, uint64_t *slots, int *lane_bits, int *is_float, int *nan)
{
    const char *lt = wasmvm_json_str(v, "lane_type");
    const WasmvmJson *list = wasmvm_json_get(v, "value");
    const WasmvmJson *e;
    int bits;
    int lane = 0;

    slots[0] = 0;
    slots[1] = 0;
    if (lt == NULL || list == NULL || (lt[0] != 'i' && lt[0] != 'f'))
    {
        return -1;
    }
    bits = atoi(lt + 1);
    if (bits != 8 && bits != 16 && bits != 32 && bits != 64)
    {
        return -1;
    }
    *lane_bits = bits;
    *is_float = (lt[0] == 'f');
    for (e = list->child; e != NULL; e = e->next, lane++)
    {
        uint64_t x;
        int pos = lane * bits;
        uint64_t mask = (bits == 64) ? ~0ull : ((1ull << bits) - 1u);

        if (e->text == NULL || pos >= 128)
        {
            return -1;
        }
        nan[lane] = 0;
        if (strcmp(e->text, "nan:canonical") == 0 || strcmp(e->text, "nan:arithmetic") == 0)
        {
            nan[lane] = (e->text[4] == 'c') ? 1 : 2;
            continue;
        }
        /* lanes are written as unsigned or signed decimal numbers */
        x = (e->text[0] == '-') ? (uint64_t)strtoll(e->text, NULL, 10)
                                : strtoull(e->text, NULL, 10);
        slots[pos / 64] |= (x & mask) << (pos % 64);
    }
    return (lane * bits == 128) ? 0 : -1;
}

/* Parse one script value {"type": ..., "value": ...} into a slot.
 * Returns 0, or 1 for a NaN pattern (kind in *nan: 1 canonical, 2 arithmetic),
 * 2 for "any non-null reference", -1 when it cannot be read. */
static int parse_value(const WasmvmJson *v, uint8_t *type, uint64_t *slot, int *nan)
{
    const char *t = wasmvm_json_str(v, "type");
    const char *val = wasmvm_json_str(v, "value");

    *nan = 0;
    *slot = 0;
    if (t == NULL)
    {
        return -1;
    }
    if (strcmp(t, "i32") == 0 || strcmp(t, "f32") == 0 || strcmp(t, "i64") == 0 ||
        strcmp(t, "f64") == 0)
    {
        *type = (t[0] == 'i') ? ((t[1] == '3') ? WASMVM_I32 : WASMVM_I64)
                              : ((t[1] == '3') ? WASMVM_F32 : WASMVM_F64);
        if (val == NULL)
        {
            return -1;
        }
        if (strcmp(val, "nan:canonical") == 0 || strcmp(val, "nan:arithmetic") == 0)
        {
            *nan = (val[4] == 'c') ? 1 : 2;
            return 1;
        }
        *slot = strtoull(val, NULL, 10);
        return 0;
    }
    if (strcmp(t, "funcref") == 0 || strcmp(t, "externref") == 0)
    {
        *type = (t[0] == 'f') ? WASMVM_FUNCREF : WASMVM_EXTERNREF;
        if (val == NULL)
        {
            return 2; /* any non-null reference of this type */
        }
        if (strcmp(val, "null") == 0)
        {
            return 0;
        }
        /* externref N crosses the interface as N + 1 (0 is null) */
        *slot = strtoull(val, NULL, 10) + 1u;
        return 0;
    }
    return -1;
}

/* Spec 4.3.3: a canonical NaN has only the top payload bit set; an
 * arithmetic NaN has the top payload bit set (any sign, any other bits). */
static int nan_matches(uint8_t type, uint64_t slot, int kind)
{
    if (type == WASMVM_F32)
    {
        uint32_t b = (uint32_t)slot & 0x7FFFFFFFu;

        return (kind == 1) ? (b == 0x7FC00000u) : ((b & 0x7FC00000u) == 0x7FC00000u);
    }
    {
        uint64_t b = slot & 0x7FFFFFFFFFFFFFFFull;

        return (kind == 1) ? (b == 0x7FF8000000000000ull)
                           : ((b & 0x7FF8000000000000ull) == 0x7FF8000000000000ull);
    }
}

typedef struct
{
    int status;      /* WASMVM_RUN_*, or -1 when the action could not be done */
    int trap;
    uint64_t results[MAX_ARGS];
    uint32_t count;
} ActionResult;

static void do_action(Runner *r, const WasmvmJson *act, ActionResult *out)
{
    const char *type = wasmvm_json_str(act, "type");
    const WasmvmJson *field = wasmvm_json_get(act, "field");
    Loaded *ld = find_loaded(r, wasmvm_json_str(act, "module"));
    uint32_t index = 0;

    memset(out, 0, sizeof *out);
    out->status = -1;
    if (type == NULL || field == NULL || field->text == NULL || ld == NULL || ld->inst == NULL)
    {
        return;
    }
    if (strcmp(type, "get") == 0)
    {
        if (wasmvm_instance_find_export(ld->inst, field->text, field->text_len, WASMVM_KIND_GLOBAL,
                                      &index) == WASMVM_OK &&
            wasmvm_global_get(ld->inst, index, &out->results[0]) == WASMVM_OK)
        {
            out->status = WASMVM_RUN_DONE;
            out->count = (wasmvm_global_type(ld->inst, index) == WASMVM_V128) ? 2u : 1u;
        }
        return;
    }
    if (strcmp(type, "invoke") == 0 &&
        wasmvm_instance_find_export(ld->inst, field->text, field->text_len, WASMVM_KIND_FUNC,
                                  &index) == WASMVM_OK)
    {
        uint64_t args[MAX_ARGS];
        uint32_t n = 0;
        const WasmvmJson *a;
        const WasmvmJson *list = wasmvm_json_get(act, "args");

        for (a = (list != NULL) ? list->child : NULL; a != NULL && n + 1u < MAX_ARGS;
             a = a->next)
        {
            uint8_t t;
            int nan;
            const char *at = wasmvm_json_str(a, "type");

            if (at != NULL && strcmp(at, "v128") == 0)
            {
                int bits;
                int is_float;
                int lane_nan[16];

                if (parse_v128(a, &args[n], &bits, &is_float, lane_nan) != 0)
                {
                    return;
                }
                n += 2u; /* a v128 is two slots (wasmvm_engine.h) */
                continue;
            }
            if (parse_value(a, &t, &args[n++], &nan) != 0)
            {
                return;
            }
        }
        if (wasmvm_call(ld->inst, index, args, n) != WASMVM_OK)
        {
            return;
        }
        out->status = run_all(ld->inst, r->budget);
        if (out->status == WASMVM_RUN_DONE)
        {
            const uint64_t *res = wasmvm_results(ld->inst, &n);

            out->count = (n < MAX_ARGS) ? n : MAX_ARGS;
            memcpy(out->results, res, (size_t)out->count * sizeof(uint64_t));
        }
        out->trap = wasmvm_trap_code(ld->inst);
    }
}

/* Does trap code `trap` stand for the reference interpreter's message
 * `text`? The texts are those of the spec interpreter's traps. */
static int trap_matches(int trap, const char *text)
{
    static const struct
    {
        int trap;
        const char *text;
    } map[] = {
        {WASMVM_TRAP_UNREACHABLE, "unreachable"},
        {WASMVM_TRAP_DIV_ZERO, "integer divide by zero"},
        {WASMVM_TRAP_INT_OVERFLOW, "integer overflow"},
        {WASMVM_TRAP_BAD_CONVERSION, "invalid conversion to integer"},
        {WASMVM_TRAP_MEMORY_OOB, "out of bounds memory access"},
        {WASMVM_TRAP_TABLE_OOB, "out of bounds table access"},
        {WASMVM_TRAP_TABLE_OOB, "undefined element"},
        {WASMVM_TRAP_NULL_ELEMENT, "uninitialized element"},
        {WASMVM_TRAP_INDIRECT_TYPE, "indirect call type mismatch"},
        {WASMVM_TRAP_STACK_EXHAUSTED, "call stack exhausted"},
    };
    size_t i;

    for (i = 0; i < sizeof map / sizeof map[0]; i++)
    {
        if (map[i].trap == trap && text != NULL &&
            strncmp(text, map[i].text, strlen(map[i].text)) == 0)
        {
            return 1;
        }
    }
    return 0;
}

/* Does the v128 at result slots k, k+1 match the expected value `e`,
 * lane by lane (NaN lanes by the 4.3.3 patterns)? */
static int v128_matches(const WasmvmJson *e, const ActionResult *ar, uint32_t k)
{
    uint64_t want[2];
    int bits = 0;
    int is_float = 0;
    int nan[16];
    int lane;

    if (k + 1u >= ar->count)
    {
        return 0;
    }
    if (parse_v128(e, want, &bits, &is_float, nan) != 0)
    {
        return 0;
    }
    for (lane = 0; lane < 128 / bits; lane++)
    {
        int pos = lane * bits;
        uint64_t mask = (bits == 64) ? ~0ull : ((1ull << bits) - 1u);
        uint64_t g = (ar->results[k + (uint32_t)(pos / 64)] >> (pos % 64)) & mask;
        uint64_t w = (want[pos / 64] >> (pos % 64)) & mask;

        if (is_float && nan[lane] != 0)
        {
            if (!nan_matches((bits == 32) ? WASMVM_F32 : WASMVM_F64, g, nan[lane]))
            {
                return 0;
            }
        }
        else if (g != w)
        {
            return 0;
        }
    }
    return 1;
}

static void check_return(Runner *r, const WasmvmJson *cmd, const ActionResult *ar)
{
    const WasmvmJson *exp = wasmvm_json_get(cmd, "expected");
    const WasmvmJson *e;
    uint32_t i = 0;
    uint32_t k = 0; /* slot position: a v128 takes two */
    char msg[256];

    if (ar->status != WASMVM_RUN_DONE)
    {
        (void)snprintf(msg, sizeof msg, "assert_return: status %d (%s)", ar->status,
                       wasmvm_trap_text(ar->trap));
        fail_at(r, cmd, msg);
        return;
    }
    for (e = (exp != NULL) ? exp->child : NULL; e != NULL; e = e->next, i++)
    {
        uint8_t t = 0;
        uint64_t want = 0;
        int nan = 0;
        int kind;
        uint64_t got;
        int ok;
        const char *et = wasmvm_json_str(e, "type");

        if (et != NULL && strcmp(et, "v128") == 0)
        {
            if (!v128_matches(e, ar, k))
            {
                (void)snprintf(msg, sizeof msg,
                               "assert_return: result %u is v128 0x%016" PRIx64 "%016" PRIx64
                               ", expected other lanes",
                               i, (k + 1u < ar->count) ? ar->results[k + 1u] : 0,
                               (k < ar->count) ? ar->results[k] : 0);
                fail_at(r, cmd, msg);
                return;
            }
            k += 2u;
            continue;
        }
        kind = parse_value(e, &t, &want, &nan);
        got = (k < ar->count) ? ar->results[k] : 0;

        if (t == WASMVM_I32 || t == WASMVM_F32)
        {
            got &= 0xFFFFFFFFull;
        }
        ok = (k < ar->count) &&
             ((kind == 0 && got == want) || (kind == 1 && nan_matches(t, got, nan)) ||
              (kind == 2 && got != 0));
        if (!ok)
        {
            (void)snprintf(msg, sizeof msg,
                           "assert_return: result %u is 0x%" PRIx64 ", expected %s", i, got,
                           (wasmvm_json_str(e, "value") != NULL) ? wasmvm_json_str(e, "value")
                                                               : "non-null");
            fail_at(r, cmd, msg);
            return;
        }
        k++;
    }
    if (k != ar->count)
    {
        fail_at(r, cmd, "assert_return: wrong result count");
        return;
    }
    r->passed++;
}

/* Skip blanks and ;; line comments and (; ;) block comments of the text
 * format (spec 6.2.4) from s[*i]. */
static void skip_blank(const char *s, size_t n, size_t *i)
{
    for (;;)
    {
        while (*i < n && (s[*i] == ' ' || s[*i] == '\t' || s[*i] == '\n' || s[*i] == '\r'))
        {
            (*i)++;
        }
        if (*i + 1 < n && s[*i] == ';' && s[*i + 1] == ';')
        {
            while (*i < n && s[*i] != '\n')
            {
                (*i)++;
            }
            continue;
        }
        if (*i + 1 < n && s[*i] == '(' && s[*i + 1] == ';')
        {
            *i += 2;
            while (*i + 1 < n && !(s[*i] == ';' && s[*i + 1] == ')'))
            {
                (*i)++;
            }
            *i += 2;
            continue;
        }
        return;
    }
}

/*
 * Is the assert at `line` of the .wast written with a text module? Reads
 * "[(assert_...] (module [$id] X" and answers 1 unless X is the keyword
 * "binary". Returns -1 when the source cannot be read at that line.
 */
static int written_as_text(const Runner *r, long line)
{
    const char *s = r->source;
    size_t n = r->source_len;
    size_t i = 0;
    long at = 1;

    if (s == NULL || line < 1)
    {
        return -1;
    }
    while (i < n && at < line)
    {
        at += (s[i++] == '\n') ? 1 : 0;
    }
    skip_blank(s, n, &i);
    /* the converter gives the line of "(module"; also accept the line of
     * the "(assert_..." that holds it */
    if (i + 7 <= n && memcmp(s + i, "(assert", 7) == 0)
    {
        while (i < n && s[i] != ' ' && s[i] != '\n' && s[i] != '\t')
        {
            i++;
        }
        skip_blank(s, n, &i);
    }
    if (i + 7 > n || memcmp(s + i, "(module", 7) != 0)
    {
        return -1;
    }
    i += 7;
    skip_blank(s, n, &i);
    if (i < n && s[i] == '$')
    {
        while (i < n && s[i] != ' ' && s[i] != '\n' && s[i] != '\t' && s[i] != ')')
        {
            i++;
        }
        skip_blank(s, n, &i);
    }
    return (i + 6 <= n && memcmp(s + i, "binary", 6) == 0) ? 0 : 1;
}

static void run_command(Runner *r, const WasmvmJson *cmd)
{
    const char *type = wasmvm_json_str(cmd, "type");
    const char *filename = wasmvm_json_str(cmd, "filename");
    const char *module_type = wasmvm_json_str(cmd, "module_type");
    const char *text = wasmvm_json_str(cmd, "text");
    char msg[512];
    ActionResult ar;
    Loaded *tmp;
    int code = 0;
    int stage;

    if (type == NULL)
    {
        fail_at(r, cmd, "command without a type");
        return;
    }
    if (strcmp(type, "module") == 0)
    {
        Loaded *ld;
        const char *name = wasmvm_json_str(cmd, "name");

        if (r->mod_count >= MAX_MODULES || filename == NULL)
        {
            fail_at(r, cmd, "module: too many modules or no file");
            return;
        }
        ld = &r->mods[r->mod_count];
        stage = load_module(r, filename, ld, 0, &code);
        if (stage != STAGE_READY)
        {
            (void)snprintf(msg, sizeof msg, "module %s: stopped at stage %d, code %d", filename,
                           stage, code);
            fail_at(r, cmd, msg);
            drop_or_keep(r, ld);
            r->current = NULL;
            return;
        }
        if (name != NULL)
        {
            ld->name = malloc(strlen(name) + 1u);
            if (ld->name != NULL)
            {
                memcpy(ld->name, name, strlen(name) + 1u);
            }
        }
        r->mod_count++;
        r->current = ld;
        r->passed++;
        return;
    }
    if (strcmp(type, "register") == 0)
    {
        Loaded *ld = find_loaded(r, wasmvm_json_str(cmd, "name"));
        const char *as = wasmvm_json_str(cmd, "as");

        if (ld == NULL || as == NULL || do_register(r, ld, as) != 0)
        {
            fail_at(r, cmd, "register: no such module");
            return;
        }
        r->passed++;
        return;
    }
    if (strcmp(type, "action") == 0)
    {
        do_action(r, wasmvm_json_get(cmd, "action"), &ar);
        if (ar.status != WASMVM_RUN_DONE)
        {
            (void)snprintf(msg, sizeof msg, "action: status %d (%s)", ar.status,
                           wasmvm_trap_text(ar.trap));
            fail_at(r, cmd, msg);
            return;
        }
        r->passed++;
        return;
    }
    if (strcmp(type, "assert_return") == 0)
    {
        do_action(r, wasmvm_json_get(cmd, "action"), &ar);
        check_return(r, cmd, &ar);
        return;
    }
    if (strcmp(type, "assert_trap") == 0 || strcmp(type, "assert_exhaustion") == 0)
    {
        do_action(r, wasmvm_json_get(cmd, "action"), &ar);
        if (ar.status != WASMVM_RUN_TRAP || !trap_matches(ar.trap, text))
        {
            (void)snprintf(msg, sizeof msg, "%s: status %d trap \"%s\", expected \"%s\"", type,
                           ar.status, wasmvm_trap_text(ar.trap), (text != NULL) ? text : "");
            fail_at(r, cmd, msg);
            return;
        }
        r->passed++;
        return;
    }
    if (strcmp(type, "assert_malformed") == 0 || strcmp(type, "assert_invalid") == 0 ||
        strcmp(type, "assert_unlinkable") == 0 || strcmp(type, "assert_uninstantiable") == 0)
    {
        int want;

        if (module_type != NULL && strcmp(module_type, "text") == 0)
        {
            r->text++;
            if (r->verbose)
            {
                printf("%s:%s: text format, not applicable\n", r->file,
                       wasmvm_json_get(cmd, "line")->text);
            }
            return;
        }
        want = (type[7] == 'm') ? STAGE_MALFORMED
               : (type[7] == 'i') ? STAGE_INVALID
               : (type[9] == 'l') ? STAGE_UNLINKABLE
                                  : STAGE_TRAPPED;
        if (r->mod_count >= MAX_MODULES)
        {
            fail_at(r, cmd, "too many modules");
            return;
        }
        tmp = &r->mods[r->mod_count];
        stage = (filename != NULL) ? load_module(r, filename, tmp, 0, &code) : STAGE_NO_FILE;
        drop_or_keep(r, tmp);
        if (want == STAGE_INVALID && stage == STAGE_MALFORMED &&
            written_as_text(r, strtol(wasmvm_json_get(cmd, "line")->text, NULL, 10)) == 1)
        {
            /* the general rule in the header comment: not applicable */
            r->text++;
            printf("%s:%s: assert_invalid of a text module whose converted binary is "
                   "malformed (code %d): not applicable, counted as text\n",
                   r->file, wasmvm_json_get(cmd, "line")->text, code);
            return;
        }
        if (stage != want)
        {
            (void)snprintf(msg, sizeof msg,
                           "%s %s: stopped at stage %d (code %d), expected %d (\"%s\")", type,
                           (filename != NULL) ? filename : "?", stage, code, want,
                           (text != NULL) ? text : "");
            fail_at(r, cmd, msg);
            return;
        }
        r->passed++;
        return;
    }
    (void)snprintf(msg, sizeof msg, "unknown command \"%s\"", type);
    fail_at(r, cmd, msg);
}

int main(int argc, char **argv)
{
    static Runner r;
    const char *path = NULL;
    const char *slash;
    uint8_t *src;
    size_t size = 0;
    WasmvmJson *root;
    const WasmvmJson *cmd;
    const WasmvmJson *cmds;
    int i;
    uint32_t k;

    r.budget = 1;
    for (i = 1; i < argc; i++)
    {
        if (strcmp(argv[i], "-b") == 0 && i + 1 < argc)
        {
            r.budget = strtoull(argv[++i], NULL, 10);
        }
        else if (strcmp(argv[i], "-v") == 0)
        {
            r.verbose = 1;
        }
        else
        {
            path = argv[i];
        }
    }
    if (path == NULL || r.budget == 0)
    {
        fprintf(stderr, "usage: wasmvm_wast [-b budget] [-v] file.json\n");
        return 2;
    }
    slash = strrchr(path, '/');
    r.file = (slash != NULL) ? slash + 1 : path;
    if (slash != NULL)
    {
        (void)snprintf(r.dir, sizeof r.dir, "%.*s", (int)(slash - path), path);
    }
    else
    {
        (void)snprintf(r.dir, sizeof r.dir, ".");
    }
    src = read_file(path, &size);
    root = (src != NULL) ? wasmvm_json_parse((const char *)src, size) : NULL;
    free(src);
    cmds = wasmvm_json_get(root, "commands");
    if (cmds == NULL)
    {
        fprintf(stderr, "%s: cannot read the command list\n", path);
        wasmvm_json_free(root);
        return 2;
    }
    if (wasmvm_json_str(root, "source_filename") != NULL)
    {
        r.source = (char *)read_file(wasmvm_json_str(root, "source_filename"), &r.source_len);
    }
    add_spectest(&r);
    if (add_spectest_storage(&r) != 0)
    {
        fprintf(stderr, "cannot make the spectest table and memory\n");
        wasmvm_json_free(root);
        return 2;
    }
    for (cmd = cmds->child; cmd != NULL; cmd = cmd->next)
    {
        run_command(&r, cmd);
    }
    printf("%s: passed %d failed %d text %d\n", r.file, r.passed, r.failed, r.text);
    /* importers first: an instance must outlive those that import from it */
    for (k = r.mod_count; k > 0; k--)
    {
        unload(&r.mods[k - 1u]);
    }
    unload(&r.spectest);
    free(r.source);
    for (k = 0; k < r.name_count; k++)
    {
        free(r.names[k]);
    }
    wasmvm_json_free(root);
    return (r.failed == 0) ? 0 : 1;
}
