/*
 * snxw_exec.c - the resumable interpreter (spec 2.0 section 4.4
 * "Instructions"; design.md section 4).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * The interpreter runs the validated instruction bytes directly. Every
 * piece of state is in the SnxwInstance the call was made on: the value
 * stack (locals and operands of every frame), the frame stack and the label
 * stack. A frame may run a function of another instance (an import of
 * another instance's function, or a funcref from a shared table); its code,
 * globals, tables and memory are then that instance's (frame owner, kept in
 * Hot.cur while it runs). The loop
 * keeps copies of pc and the stack top in C locals for speed and writes
 * them back (SYNC) before it returns or calls anything that looks at the
 * instance. A wasm call pushes a frame and the same loop goes on: there is
 * no C recursion, so the C stack does not grow with the program.
 *
 * Budget: one unit per instruction executed, except the bulk instructions
 * (memory.fill / copy / init, table.fill / copy / init), which cost one
 * unit per SNXW_BULK_BYTES_PER_UNIT bytes or SNXW_BULK_REFS_PER_UNIT
 * entries, at least one. When the budget is used up the loop returns
 * SNXW_RUN_BUDGET with pc at the next instruction, and the next snxw_run
 * starts exactly there. A bulk instruction that is not finished keeps what
 * is left in inst->bulk (pc is already past it) and the next snxw_run
 * finishes it first (design.md section 4).
 *
 * The code was validated (snxw_vbody.c), so immediates are read here
 * without bounds checks: a validated body always ends with its 0x0B
 * inside the module buffer, and every LEB128 number in it is well formed.
 */
#include <stdlib.h>
#include <string.h>

#include "snxw_engine_internal.h"

/* Unchecked LEB128 readers for validated code (spec 5.2.2). */
static uint64_t rd_uleb(const uint8_t *b, size_t *pc)
{
    uint64_t v = 0;
    unsigned shift = 0;
    uint8_t byte;

    do
    {
        byte = b[(*pc)++];
        v |= (uint64_t)(byte & 0x7Fu) << shift;
        shift += 7;
    } while ((byte & 0x80u) != 0 && shift < 64);
    return v;
}

static int64_t rd_sleb(const uint8_t *b, size_t *pc)
{
    uint64_t v = 0;
    unsigned shift = 0;
    uint8_t byte;

    do
    {
        byte = b[(*pc)++];
        v |= (uint64_t)(byte & 0x7Fu) << shift;
        shift += 7;
    } while ((byte & 0x80u) != 0 && shift < 64);
    if (shift < 64 && (byte & 0x40u) != 0)
    {
        v |= ~(uint64_t)0 << shift; /* sign-extend */
    }
    return (int64_t)v;
}

static uint32_t rd_u32(const uint8_t *b, size_t *pc)
{
    return (uint32_t)rd_uleb(b, pc);
}

/* Parameter and result counts of a block type at *pc (spec 5.4.1). */
static void rd_blocktype(const SnxwModule *m, size_t *pc, uint32_t *np, uint32_t *nr)
{
    uint8_t b = m->bytes[*pc];

    if (b == 0x40)
    {
        (*pc)++;
        *np = 0;
        *nr = 0;
    }
    else if (b >= 0x6F && b <= 0x7F && (b >= 0x7B || b <= 0x70))
    {
        (*pc)++;
        *np = 0;
        *nr = 1;
    }
    else
    {
        int64_t idx = rd_sleb(m->bytes, pc);

        *np = m->types[idx].param_count;
        *nr = m->types[idx].result_count;
    }
}

/* Side-table entry of the block or if whose opcode is at `pc`. */
static const SnxwCtl *find_ctl(const SnxwFuncMeta *fm, size_t pc)
{
    uint32_t lo = 0;
    uint32_t hi = fm->ctl_count;

    while (lo < hi)
    {
        uint32_t mid = lo + (hi - lo) / 2u;

        if (fm->ctl[mid].pc < pc)
        {
            lo = mid + 1u;
        }
        else
        {
            hi = mid;
        }
    }
    return &fm->ctl[lo]; /* always present: the validator made one for each */
}

/* Two function types are equal when params and results match (4.4.8). */
static bool same_type(const SnxwFuncType *a, const SnxwFuncType *b)
{
    return a->param_count == b->param_count && a->result_count == b->result_count &&
           (a->param_count == 0 || memcmp(a->params, b->params, a->param_count) == 0) &&
           (a->result_count == 0 || memcmp(a->results, b->results, a->result_count) == 0);
}

static int set_trap(SnxwInstance *inst, int code)
{
    inst->state = SNXW_ST_TRAP;
    inst->trap = code;
    return SNXW_ST_TRAP;
}

/* Call host function `func` of `owner` with its arguments on top of the
 * value stack of `inst`. The host function is given `owner`, so it sees the
 * memory of the instance that imported it. */
static int enter_host(SnxwInstance *inst, SnxwInstance *owner, uint32_t func,
                      const SnxwFuncType *ft)
{
    const SnxwHostFunc *hf = owner->host_funcs[func];
    uint32_t base = inst->value_top - ft->param_count;
    int ans;

    (void)snxw_to_public(inst->flat, inst->values + base, ft->params, ft->param_count);
    ans = hf->fn(hf->user, owner, inst->flat, inst->scratch);
    inst->value_top = base;
    if (ans == SNXW_HOST_DONE)
    {
        (void)snxw_from_public(inst->values + base, inst->scratch, ft->results,
                               ft->result_count);
        inst->value_top = base + ft->result_count;
        return SNXW_ST_READY;
    }
    if (ans == SNXW_HOST_PARK)
    {
        inst->park_results = ft->result_count;
        inst->park_types = ft->results;
        inst->state = SNXW_ST_PARKED;
        return SNXW_ST_PARKED;
    }
    return set_trap(inst, SNXW_TRAP_HOST);
}

int snxw_enter(SnxwInstance *inst, SnxwInstance *owner, uint32_t func)
{
    const SnxwModule *m = owner->mod;
    const struct SnxwMeta *mt = owner->meta;
    const SnxwFuncType *ft = &m->types[mt->func_types[func]];
    const SnxwFuncMeta *fm;
    SnxwFrame *fr;
    uint32_t base;

    /* an imported function is either a host function or the function
     * instance of another module instance (spec 4.4.10 invocation of a
     * function address: the code runs in the instance that defined it).
     * Each hop goes to an instance made earlier, so the chain ends. */
    while (func < mt->import_funcs)
    {
        const SnxwFuncInst *fi = owner->funcs[func];

        if (owner->host_funcs[func] != NULL)
        {
            return enter_host(inst, owner, func, ft);
        }
        owner = fi->owner;
        func = fi->index;
        m = owner->mod;
        mt = owner->meta;
    }
    fm = &mt->funcs[func - mt->import_funcs];
    base = inst->value_top - ft->param_count;
    /* every stack limit is checked once here, from the validator's maxima,
     * so the instructions of the body need no checks of their own */
    if (inst->frame_top >= inst->cfg.max_frames ||
        (uint64_t)base + fm->local_count + fm->max_height > inst->cfg.max_value_slots ||
        (uint64_t)inst->label_top + fm->max_depth > inst->cfg.max_labels)
    {
        return set_trap(inst, SNXW_TRAP_STACK_EXHAUSTED);
    }
    /* declared locals start at zero (spec 4.4.10 invocation, default values) */
    memset(inst->values + inst->value_top, 0,
           (size_t)(fm->local_count - ft->param_count) * sizeof(SnxwSlot));
    fr = &inst->frames[inst->frame_top++];
    fr->owner = owner;
    fr->func = func;
    fr->pc = m->codes[func - mt->import_funcs].code.offset;
    fr->locals_base = base;
    fr->label_base = inst->label_top;
    fr->arity = ft->result_count;
    inst->value_top = base + fm->local_count;
    return SNXW_ST_READY;
}

/* Effective address check for an access of `size` bytes (spec 4.4.7):
 * computed in 64 bits so address + offset cannot wrap. */
static uint8_t *mem_at(SnxwInstance *inst, uint32_t addr, uint32_t offset, uint32_t size)
{
    uint64_t ea = (uint64_t)addr + offset;

    if (ea + size > inst->memory->size)
    {
        return NULL;
    }
    return inst->memory->data + ea;
}

/* Loads 0x28-0x35. Returns a trap code; the value replaces the address. */
static int do_load(SnxwInstance *inst, uint8_t op, uint32_t offset, uint64_t *slot)
{
    static const uint8_t size[14] = {4, 8, 4, 8, 1, 1, 2, 2, 1, 1, 2, 2, 4, 4};
    unsigned k = (unsigned)(op - 0x28u);
    const uint8_t *p = mem_at(inst, (uint32_t)*slot, offset, size[k]);
    uint64_t v = 0;

    if (p == NULL)
    {
        return SNXW_TRAP_MEMORY_OOB;
    }
    memcpy(&v, p, size[k]); /* little-endian host, checked in the header */
    switch (op)
    {
    case 0x2C: v = (uint32_t)(int32_t)(int8_t)(uint8_t)v; break;
    case 0x2E: v = (uint32_t)(int32_t)(int16_t)(uint16_t)v; break;
    case 0x30: v = (uint64_t)(int64_t)(int8_t)(uint8_t)v; break;
    case 0x32: v = (uint64_t)(int64_t)(int16_t)(uint16_t)v; break;
    case 0x34: v = (uint64_t)(int64_t)(int32_t)(uint32_t)v; break;
    default: break; /* unsigned and full-width loads: already zero-extended */
    }
    *slot = v;
    return SNXW_TRAP_NONE;
}

/* Stores 0x36-0x3E: value v at address addr. */
static int do_store(SnxwInstance *inst, uint8_t op, uint32_t offset, uint32_t addr, uint64_t v)
{
    static const uint8_t size[9] = {4, 8, 4, 8, 1, 2, 1, 2, 4};
    unsigned k = (unsigned)(op - 0x36u);
    uint8_t *p = mem_at(inst, addr, offset, size[k]);

    if (p == NULL)
    {
        return SNXW_TRAP_MEMORY_OOB;
    }
    memcpy(p, &v, size[k]);
    return SNXW_TRAP_NONE;
}

/* memory.grow (spec 4.4.7.9): returns the old page count or -1. The
 * memory may be shared with other instances; all of them see the growth. */
static uint32_t do_grow(SnxwMemory *mem, uint32_t n)
{
    uint32_t old = mem->pages;
    uint64_t pages = (uint64_t)old + n;
    uint8_t *p;

    if (pages > mem->max)
    {
        return 0xFFFFFFFFu;
    }
    if (n == 0)
    {
        return old;
    }
    p = realloc(mem->data, (size_t)(pages * SNXW_PAGE_SIZE));
    if (p == NULL)
    {
        return 0xFFFFFFFFu; /* the spec lets grow fail at any time */
    }
    memset(p + mem->size, 0, (size_t)(pages * SNXW_PAGE_SIZE - mem->size));
    mem->data = p;
    mem->pages = (uint32_t)pages;
    mem->size = pages * SNXW_PAGE_SIZE;
    return old;
}

/* table.grow (spec 4.4.6.4): returns the old size or -1. */
static uint32_t table_grow(SnxwTableInst *t, uint32_t n, uint64_t ref)
{
    uint32_t old = t->size;
    uint64_t size = (uint64_t)old + n;
    uint64_t *p;
    uint32_t i;

    if (size > t->max)
    {
        return 0xFFFFFFFFu;
    }
    if (n == 0)
    {
        return old;
    }
    p = realloc(t->refs, (size_t)size * sizeof(uint64_t));
    if (p == NULL)
    {
        return 0xFFFFFFFFu;
    }
    for (i = old; i < size; i++)
    {
        p[i] = ref;
    }
    t->refs = p;
    t->size = (uint32_t)size;
    return old;
}

/* Move one budget unit of the bulk instruction in progress. */
static void bulk_step(SnxwBulk *b)
{
    bool mem = (b->kind == SNXW_BULK_MEM_FILL || b->kind == SNXW_BULK_MEM_COPY);
    uint64_t k = mem ? SNXW_BULK_BYTES_PER_UNIT : SNXW_BULK_REFS_PER_UNIT;
    uint64_t i;

    if (k > b->left)
    {
        k = b->left;
    }
    b->left -= k;
    if (b->down)
    {
        b->d -= k; /* d and s are one past the piece; move them to its start */
        b->s -= k;
    }
    switch (b->kind)
    {
    case SNXW_BULK_MEM_FILL:
        memset(b->mem->data + b->d, (int)b->value, (size_t)k);
        break;
    case SNXW_BULK_MEM_COPY:
        /* memmove: within one piece source and destination may overlap */
        memmove(b->mem->data + b->d,
                (b->src_bytes != NULL) ? b->src_bytes + b->s : b->mem->data + b->s, (size_t)k);
        break;
    case SNXW_BULK_TAB_FILL:
        for (i = 0; i < k; i++)
        {
            b->dt->refs[b->d + i] = b->value;
        }
        break;
    default:
        memmove(b->dt->refs + b->d, (b->st != NULL) ? b->st->refs + b->s : b->se->refs + b->s,
                (size_t)k * sizeof(uint64_t));
        break;
    }
    if (!b->down)
    {
        b->d += k;
        b->s += k;
    }
}

/* Start a bulk instruction whose bounds are checked: the first unit is
 * paid by the instruction itself, the rest by bulk_drain. A copy whose
 * destination lies above its source goes from the high end, so a source
 * byte is read before the copy writes over it (the result of spec 4.4.7.6
 * memory.copy and 4.4.6.10 table.copy). */
static void bulk_start(SnxwBulk *b, uint8_t kind, uint64_t d, uint64_t s, uint64_t n)
{
    b->kind = kind;
    b->left = n;
    b->down = (kind == SNXW_BULK_MEM_COPY || kind == SNXW_BULK_TAB_COPY) && d > s;
    b->d = b->down ? d + n : d;
    b->s = b->down ? s + n : s;
    if (n != 0)
    {
        bulk_step(b);
    }
}

/* Go on with the bulk instruction in progress while budget is left.
 * Returns the budget that is left. */
static uint64_t bulk_drain(SnxwBulk *b, uint64_t budget)
{
    while (b->left != 0 && budget > 0)
    {
        bulk_step(b);
        budget--;
    }
    return budget;
}

/* Bulk memory 0xFC 8-11 (spec 4.4.7). Pops its operands from vs/sp.
 * `inst` is the instance whose function runs (the frame owner); `b` is the
 * bulk state of the instance whose stacks run the call. */
static int bulk_memory(SnxwInstance *inst, SnxwBulk *b, uint32_t sub, const uint8_t *code,
                       size_t *pc, SnxwSlot *vs, uint32_t *sp)
{
    uint32_t x = 0;
    uint64_t n;
    uint64_t s;
    uint64_t d;

    if (sub == 8 || sub == 9)
    {
        x = rd_u32(code, pc);
    }
    if (sub == 9) /* data.drop */
    {
        inst->data_dropped[x] = true;
        return SNXW_TRAP_NONE;
    }
    *pc += (sub == 10) ? 2u : 1u; /* the 0x00 memory index bytes */
    n = (uint32_t)vs[--*sp].lo;
    s = (uint32_t)vs[--*sp].lo; /* memory.fill: the byte value */
    d = (uint32_t)vs[--*sp].lo;
    if (sub == 8)
    {
        const SnxwData *seg = &inst->mod->datas[x];
        uint64_t len = inst->data_dropped[x] ? 0u : seg->bytes.length;

        if (s + n > len || d + n > inst->memory->size)
        {
            return SNXW_TRAP_MEMORY_OOB;
        }
        b->mem = inst->memory;
        b->src_bytes = inst->mod->bytes + seg->bytes.offset;
        bulk_start(b, SNXW_BULK_MEM_COPY, d, s, n);
        return SNXW_TRAP_NONE;
    }
    if (sub == 10)
    {
        if (s + n > inst->memory->size || d + n > inst->memory->size)
        {
            return SNXW_TRAP_MEMORY_OOB;
        }
        b->mem = inst->memory;
        b->src_bytes = NULL;
        bulk_start(b, SNXW_BULK_MEM_COPY, d, s, n);
        return SNXW_TRAP_NONE;
    }
    if (d + n > inst->memory->size)
    {
        return SNXW_TRAP_MEMORY_OOB;
    }
    b->mem = inst->memory;
    b->value = s & 0xFFu;
    bulk_start(b, SNXW_BULK_MEM_FILL, d, 0, n);
    return SNXW_TRAP_NONE;
}

/* Table instructions 0xFC 12-17 (spec 4.4.6). */
static int bulk_table(SnxwInstance *inst, SnxwBulk *b, uint32_t sub, const uint8_t *code,
                      size_t *pc, SnxwSlot *vs, uint32_t *sp)
{
    uint32_t x = rd_u32(code, pc);
    uint32_t y = (sub == 12 || sub == 14) ? rd_u32(code, pc) : 0u;
    uint64_t n;
    uint64_t s;
    uint64_t d;

    if (sub == 13) /* elem.drop */
    {
        inst->elems[x].count = 0;
        return SNXW_TRAP_NONE;
    }
    if (sub == 16) /* table.size */
    {
        vs[(*sp)++].lo = inst->tables[x]->size;
        return SNXW_TRAP_NONE;
    }
    if (sub == 15) /* table.grow */
    {
        uint32_t cnt = (uint32_t)vs[--*sp].lo;
        uint64_t ref = vs[--*sp].lo;

        vs[(*sp)++].lo = table_grow(inst->tables[x], cnt, ref);
        return SNXW_TRAP_NONE;
    }
    n = (uint32_t)vs[--*sp].lo;
    s = vs[--*sp].lo; /* table.fill: the reference */
    d = (uint32_t)vs[--*sp].lo;
    if (sub == 17)
    {
        SnxwTableInst *t = inst->tables[x];

        if (d + n > t->size)
        {
            return SNXW_TRAP_TABLE_OOB;
        }
        b->dt = t;
        b->value = s;
        bulk_start(b, SNXW_BULK_TAB_FILL, d, 0, n);
        return SNXW_TRAP_NONE;
    }
    s = (uint32_t)s;
    if (sub == 12) /* table.init x=elem y=table */
    {
        const SnxwElemInst *e = &inst->elems[x];
        SnxwTableInst *t = inst->tables[y];

        if (s + n > e->count || d + n > t->size)
        {
            return SNXW_TRAP_TABLE_OOB;
        }
        b->dt = t;
        b->st = NULL;
        b->se = e;
        bulk_start(b, SNXW_BULK_TAB_COPY, d, s, n);
        return SNXW_TRAP_NONE;
    }
    /* table.copy x=destination y=source */
    if (s + n > inst->tables[y]->size || d + n > inst->tables[x]->size)
    {
        return SNXW_TRAP_TABLE_OOB;
    }
    b->dt = inst->tables[x];
    b->st = inst->tables[y];
    b->se = NULL;
    bulk_start(b, SNXW_BULK_TAB_COPY, d, s, n);
    return SNXW_TRAP_NONE;
}

/* Is opcode 0x45-0xC4 a binary operator? (spec 5.4.7 order) */
static bool is_binary(uint8_t op)
{
    return (op >= 0x46 && op <= 0x4F) || (op >= 0x51 && op <= 0x66) ||
           (op >= 0x6A && op <= 0x78) || (op >= 0x7C && op <= 0x8A) ||
           (op >= 0x92 && op <= 0x98) || (op >= 0xA0 && op <= 0xA6);
}

/* Local copies of the hot state, written back by SYNC. */
typedef struct
{
    SnxwInstance *cur; /* owner of the running frame: its code and storage */
    SnxwFrame *fr;
    const SnxwFuncMeta *fm;
    SnxwSlot *loc;
    size_t pc;
    uint32_t sp;
} Hot;

static void hot_load(SnxwInstance *inst, Hot *h)
{
    h->fr = &inst->frames[inst->frame_top - 1];
    h->cur = h->fr->owner;
    h->fm = &h->cur->meta->funcs[h->fr->func - h->cur->meta->import_funcs];
    h->loc = inst->values + h->fr->locals_base;
    h->pc = h->fr->pc;
    h->sp = inst->value_top;
}

static void hot_sync(SnxwInstance *inst, const Hot *h)
{
    h->fr->pc = h->pc;
    inst->value_top = h->sp;
}

/*
 * Branch to label `l` (spec 4.4.8.6 br): l counted from the innermost
 * label of the current frame; l equal to the frame's label count means the
 * function body itself, which is a return. Returns 1 for a return.
 */
static int do_branch(SnxwInstance *inst, Hot *h, uint32_t l)
{
    uint32_t nlab = inst->label_top - h->fr->label_base;
    const SnxwLabel *lab;
    uint32_t idx;

    if (l >= nlab)
    {
        return 1;
    }
    idx = inst->label_top - 1u - l;
    lab = &inst->labels[idx];
    memmove(inst->values + lab->height, inst->values + h->sp - lab->arity,
            (size_t)lab->arity * sizeof(SnxwSlot));
    h->sp = lab->height + lab->arity;
    h->pc = lab->cont;
    inst->label_top = lab->is_loop ? idx + 1u : idx;
    return 0;
}

/* Return from the current frame (spec 4.4.10 returning). Returns 1 when the
 * outermost frame returned and the call is finished. */
static int do_return(SnxwInstance *inst, Hot *h)
{
    uint32_t arity = h->fr->arity;
    uint32_t base = h->fr->locals_base;

    memmove(inst->values + base, inst->values + h->sp - arity, (size_t)arity * sizeof(SnxwSlot));
    inst->value_top = base + arity;
    inst->label_top = h->fr->label_base;
    inst->frame_top--;
    if (inst->frame_top == 0)
    {
        inst->state = SNXW_ST_DONE;
        inst->result_count = arity;
        return 1;
    }
    hot_load(inst, h);
    return 0;
}

static void push_label(SnxwInstance *inst, size_t cont, uint32_t height, uint32_t arity,
                       bool is_loop)
{
    SnxwLabel *lab = &inst->labels[inst->label_top++];

    lab->cont = cont;
    lab->height = height;
    lab->arity = arity;
    lab->is_loop = is_loop;
}

/* Run status for an instance state after a call or return. */
static int status_of(const SnxwInstance *inst)
{
    switch (inst->state)
    {
    case SNXW_ST_DONE:
        return SNXW_RUN_DONE;
    case SNXW_ST_PARKED:
        return SNXW_RUN_PARKED;
    case SNXW_ST_TRAP:
        return SNXW_RUN_TRAP;
    case SNXW_ST_IDLE:
        return SNXW_RUN_IDLE;
    default:
        return SNXW_RUN_BUDGET;
    }
}

/* Control instructions that change frames or labels. Returns -1 to go on,
 * or a SnxwRunStatus to leave the loop (state already synced). */
static int control(SnxwInstance *inst, Hot *h, uint8_t op)
{
    const uint8_t *code = h->cur->mod->bytes;
    size_t at = h->pc - 1u;
    uint32_t np = 0;
    uint32_t nr = 0;
    uint32_t x;

    switch (op)
    {
    case 0x02: /* block */
    case 0x04: /* if */
    {
        const SnxwCtl *c = find_ctl(h->fm, at);
        uint64_t cond = (op == 0x04) ? inst->values[--h->sp].lo : 1u;

        rd_blocktype(h->cur->mod, &h->pc, &np, &nr);
        push_label(inst, c->end_pc + 1u, h->sp - np, nr, false);
        if (cond == 0)
        {
            /* false: run the else branch, or go to the end (which pops the label) */
            h->pc = (c->else_pc != 0) ? c->else_pc + 1u : c->end_pc;
        }
        return -1;
    }
    case 0x03: /* loop: a branch goes back to the start and carries the params */
        rd_blocktype(h->cur->mod, &h->pc, &np, &nr);
        push_label(inst, h->pc, h->sp - np, np, true);
        return -1;
    case 0x05: /* else reached from the then branch: go to the if's end */
        h->pc = inst->labels[inst->label_top - 1u].cont - 1u;
        return -1;
    case 0x0B: /* end */
        if (inst->label_top > h->fr->label_base)
        {
            inst->label_top--;
            return -1;
        }
        break;
    case 0x0C: /* br */
        if (do_branch(inst, h, rd_u32(code, &h->pc)) == 0)
        {
            return -1;
        }
        break;
    case 0x0D: /* br_if */
        x = rd_u32(code, &h->pc);
        if (inst->values[--h->sp].lo == 0 || do_branch(inst, h, x) == 0)
        {
            return -1;
        }
        break;
    default: /* 0x0E br_table */
    {
        uint32_t count = rd_u32(code, &h->pc);
        uint32_t i = (uint32_t)inst->values[--h->sp].lo;
        uint32_t k;
        uint32_t target = 0;

        for (k = 0; k <= count; k++)
        {
            uint32_t l = rd_u32(code, &h->pc);

            if (k == i || k == count)
            {
                target = l;
                break;
            }
        }
        if (do_branch(inst, h, target) == 0)
        {
            return -1;
        }
        break;
    }
    }
    /* end of the function body, a branch to it, or return */
    if (do_return(inst, h) == 1)
    {
        return SNXW_RUN_DONE;
    }
    return -1;
}

/* call and call_indirect (spec 4.4.8.10, 4.4.8.11). */
static int do_call(SnxwInstance *inst, Hot *h, uint8_t op)
{
    SnxwInstance *cur = h->cur;
    const uint8_t *code = cur->mod->bytes;
    uint32_t x = rd_u32(code, &h->pc);
    SnxwInstance *owner = cur;
    uint32_t func = x;
    int st;

    if (op == 0x11)
    {
        SnxwTableInst *t = cur->tables[rd_u32(code, &h->pc)];
        const SnxwFuncInst *fi;
        uint32_t i = (uint32_t)inst->values[--h->sp].lo;
        uint64_t ref;

        if (i >= t->size)
        {
            hot_sync(inst, h);
            set_trap(inst, SNXW_TRAP_TABLE_OOB);
            return SNXW_RUN_TRAP;
        }
        ref = t->refs[i];
        if (ref == 0)
        {
            hot_sync(inst, h);
            set_trap(inst, SNXW_TRAP_NULL_ELEMENT);
            return SNXW_RUN_TRAP;
        }
        /* the reference may name a function of another instance; types
         * are compared by their contents (spec 4.4.8.11) */
        fi = (const SnxwFuncInst *)(uintptr_t)ref;
        owner = fi->owner;
        func = fi->index;
        if (!same_type(&owner->mod->types[owner->meta->func_types[func]], &cur->mod->types[x]))
        {
            hot_sync(inst, h);
            set_trap(inst, SNXW_TRAP_INDIRECT_TYPE);
            return SNXW_RUN_TRAP;
        }
    }
    hot_sync(inst, h);
    st = snxw_enter(inst, owner, func);
    if (st != SNXW_ST_READY)
    {
        return status_of(inst);
    }
    hot_load(inst, h);
    return -1;
}

/* Variable, table-access, reference and memory-size instructions. */
static int misc(SnxwInstance *inst, Hot *h, uint8_t op)
{
    SnxwInstance *cur = h->cur;
    const uint8_t *code = cur->mod->bytes;
    SnxwSlot *vs = inst->values;
    uint32_t x = rd_u32(code, &h->pc);
    SnxwTableInst *t;

    switch (op)
    {
    case 0x20: vs[h->sp++] = h->loc[x]; return SNXW_TRAP_NONE;
    case 0x21: h->loc[x] = vs[--h->sp]; return SNXW_TRAP_NONE;
    case 0x22: h->loc[x] = vs[h->sp - 1u]; return SNXW_TRAP_NONE;
    case 0x23: vs[h->sp++] = *cur->globals[x]; return SNXW_TRAP_NONE;
    case 0x24: *cur->globals[x] = vs[--h->sp]; return SNXW_TRAP_NONE;
    case 0x25: /* table.get */
        t = cur->tables[x];
        if ((uint32_t)vs[h->sp - 1u].lo >= t->size)
        {
            return SNXW_TRAP_TABLE_OOB;
        }
        vs[h->sp - 1u].lo = t->refs[(uint32_t)vs[h->sp - 1u].lo];
        return SNXW_TRAP_NONE;
    case 0x26: /* table.set */
        t = cur->tables[x];
        h->sp -= 2u;
        if ((uint32_t)vs[h->sp].lo >= t->size)
        {
            return SNXW_TRAP_TABLE_OOB;
        }
        t->refs[(uint32_t)vs[h->sp].lo] = vs[h->sp + 1u].lo;
        return SNXW_TRAP_NONE;
    case 0x3F: /* memory.size; x was the 0x00 memory index */
        vs[h->sp++].lo = cur->memory->pages;
        return SNXW_TRAP_NONE;
    case 0x40: /* memory.grow */
        vs[h->sp - 1u].lo = do_grow(cur->memory, (uint32_t)vs[h->sp - 1u].lo);
        return SNXW_TRAP_NONE;
    case 0xD0: /* ref.null t: x was the type byte */
        vs[h->sp++].lo = 0;
        return SNXW_TRAP_NONE;
    default: /* 0xD2 ref.func x */
        vs[h->sp++].lo = snxw_funcref_of(cur, x);
        return SNXW_TRAP_NONE;
    }
}

/* Everything that is not control flow or a call. Returns a trap code. */
static int simple(SnxwInstance *inst, Hot *h, uint8_t op)
{
    const uint8_t *code = h->cur->mod->bytes;
    SnxwSlot *vs = inst->values;
    uint64_t r = 0;
    int t;

    if (op >= 0x45 && op <= 0xC4)
    {
        if (is_binary(op))
        {
            h->sp--;
            t = snxw_num_binary(op, vs[h->sp - 1u].lo, vs[h->sp].lo, &r);
        }
        else
        {
            t = snxw_num_unary(op, vs[h->sp - 1u].lo, &r);
        }
        vs[h->sp - 1u].lo = r;
        return t;
    }
    if (op >= 0x28 && op <= 0x3E)
    {
        uint32_t offset;

        (void)rd_u32(code, &h->pc); /* alignment hint: no effect on results */
        offset = rd_u32(code, &h->pc);
        if (op <= 0x35)
        {
            return do_load(h->cur, op, offset, &vs[h->sp - 1u].lo);
        }
        h->sp -= 2u;
        return do_store(h->cur, op, offset, (uint32_t)vs[h->sp].lo, vs[h->sp + 1u].lo);
    }
    switch (op)
    {
    case 0x41: vs[h->sp++].lo = (uint32_t)(int32_t)rd_sleb(code, &h->pc); return 0;
    case 0x42: vs[h->sp++].lo = (uint64_t)rd_sleb(code, &h->pc); return 0;
    case 0x43:
    {
        uint32_t u;

        memcpy(&u, code + h->pc, 4);
        h->pc += 4;
        vs[h->sp++].lo = u;
        return 0;
    }
    case 0x44:
        memcpy(&r, code + h->pc, 8);
        h->pc += 8;
        vs[h->sp++].lo = r;
        return 0;
    case 0x1A: h->sp--; return 0; /* drop */
    case 0x1C: h->pc += 2; /* select t*: the vector is always one type */
        /* fall through */
    case 0x1B: /* select */
        h->sp -= 2u;
        if (vs[h->sp + 1u].lo == 0)
        {
            vs[h->sp - 1u] = vs[h->sp];
        }
        return 0;
    case 0xD1: vs[h->sp - 1u].lo = (vs[h->sp - 1u].lo == 0); return 0; /* ref.is_null */
    case 0xFD: return snxw_simd(h->cur, code, &h->pc, vs, &h->sp); /* spec 4.4.3 */
    case 0xFC:
    {
        uint32_t sub = rd_u32(code, &h->pc);

        if (sub <= 7)
        {
            t = snxw_num_unary(0x100u + sub, vs[h->sp - 1u].lo, &r);
            vs[h->sp - 1u].lo = r;
            return t;
        }
        if (sub <= 11)
        {
            return bulk_memory(h->cur, &inst->bulk, sub, code, &h->pc, vs, &h->sp);
        }
        return bulk_table(h->cur, &inst->bulk, sub, code, &h->pc, vs, &h->sp);
    }
    default:
        return misc(inst, h, op);
    }
}

/* Start a host function that was the target of snxw_call itself. */
static int run_pending_host(SnxwInstance *inst)
{
    uint32_t f = inst->pending_host;
    const SnxwFuncType *ft = &inst->mod->types[inst->meta->func_types[f]];
    int st;

    inst->pending_host = UINT32_MAX;
    st = enter_host(inst, inst, f, ft);
    if (st == SNXW_ST_READY)
    {
        inst->state = SNXW_ST_DONE;
        inst->result_count = ft->result_count;
    }
    return status_of(inst);
}

int snxw_run(SnxwInstance *inst, uint64_t budget)
{
    Hot h;
    int rc;

    if (inst == NULL)
    {
        return SNXW_RUN_IDLE;
    }
    if (inst->state != SNXW_ST_READY)
    {
        return status_of(inst);
    }
    if (inst->frame_top == 0)
    {
        if (inst->pending_host != UINT32_MAX && budget > 0)
        {
            return run_pending_host(inst);
        }
        if (inst->pending_host == UINT32_MAX)
        {
            inst->state = SNXW_ST_DONE; /* a host call that resumed was the whole call */
            return SNXW_RUN_DONE;
        }
        return SNXW_RUN_BUDGET;
    }
    hot_load(inst, &h);
    if (inst->bulk.left != 0) /* a bulk instruction paused in the middle */
    {
        budget = bulk_drain(&inst->bulk, budget);
        if (inst->bulk.left != 0)
        {
            return SNXW_RUN_BUDGET; /* nothing in h has changed */
        }
    }
    while (budget > 0)
    {
        uint8_t op = h.cur->mod->bytes[h.pc++];

        budget--;
        if (op == 0x00) /* unreachable (spec 4.4.8.2) */
        {
            hot_sync(inst, &h);
            set_trap(inst, SNXW_TRAP_UNREACHABLE);
            return SNXW_RUN_TRAP;
        }
        if (op == 0x01) /* nop */
        {
            continue;
        }
        if ((op >= 0x02 && op <= 0x05) || (op >= 0x0B && op <= 0x0F))
        {
            if (op == 0x0F)
            {
                rc = (do_return(inst, &h) == 1) ? SNXW_RUN_DONE : -1;
            }
            else
            {
                rc = control(inst, &h, op);
            }
            if (rc == SNXW_RUN_DONE)
            {
                return SNXW_RUN_DONE;
            }
            continue;
        }
        if (op == 0x10 || op == 0x11)
        {
            rc = do_call(inst, &h, op);
            if (rc >= 0)
            {
                return rc;
            }
            continue;
        }
        rc = simple(inst, &h, op);
        if (rc != SNXW_TRAP_NONE)
        {
            hot_sync(inst, &h);
            set_trap(inst, rc);
            return SNXW_RUN_TRAP;
        }
        if (op == 0xFC && inst->bulk.left != 0) /* the rest of a long bulk instruction */
        {
            budget = bulk_drain(&inst->bulk, budget);
            if (inst->bulk.left != 0)
            {
                hot_sync(inst, &h);
                return SNXW_RUN_BUDGET;
            }
        }
    }
    hot_sync(inst, &h);
    return SNXW_RUN_BUDGET;
}
