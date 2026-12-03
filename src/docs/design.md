# snxwasm design

This document describes how the engine is built and why. It follows the
WebAssembly Core Specification, **release 2.0** (webassembly.github.io/spec,
"WebAssembly Specification, Release 2.0 (2025-09-16)"; every section number in the code and the documents was checked against the table of contents of that release). Where this document says
"spec 5.5.2" it means section 5.5.2 of that release.

## 1. Clean room

All code is written fresh from the specification. Other engines (wasm3, WAMR,
wasmtime, wabt and the rest) and their documents may be read to understand
the specification, but no code, table or structure is copied or ported from
them.

## 2. Layers

```
bytes --> decoder --> SnxwModule --> validator --> instance --> interpreter
          (done)                     (planned)     (planned)    (planned)
```

| Layer | Spec | What it does |
|-------|------|--------------|
| Decoder (`snxw_module.c`, `snxw_sections.c`, `snxw_segments.c`, `snxw_types.c`, `snxw_leb.c`) | chapter 5 | Reads the binary format; checks every count, LEB128 number, type code, length and the section order. Keeps function bodies as byte ranges. |
| Validator | chapter 3 | Index ranges, types of every instruction. Builds side tables (branch targets) for the interpreter. |
| Instance | chapter 4.5 | Linear memory, tables, globals, resolved imports. |
| Interpreter | chapter 4.4 | Runs function bodies. Resumable (section 4). |

The decoder never prints and never exits. It returns a negative result code
and a `SnxwError` with the byte offset and the section id where it stopped.
It never reads outside the buffer it is given (checked by the deterministic
fuzz tests under the address sanitizer and valgrind). Before it allocates
an array for a vector, it checks that the bytes left could hold that many
items, so a short hostile module cannot ask for gigabytes.

## 3. Isolation

- Each instance owns its own linear memory (a single heap block per memory).
  Nothing is shared between instances unless the host explicitly passes it
  through the host door.
- Every load and store checks `address + offset + size <= memory size`, done
  in 64-bit arithmetic so the sum cannot wrap (spec 4.4.7: an out-of-bounds
  access traps).
- A trap (spec 4.4 "trap") ends that instance's run with a trap code. The
  host gets a result value; the engine never calls `abort`, never uses
  `setjmp`/`longjmp` across host code, and never touches other instances.
- Limits set per instance by the host: maximum memory pages (each page is
  65536 bytes), maximum value-stack depth, maximum call depth,
  maximum table size. A module that asks for more is refused at instantiation,
  and `memory.grow` past the limit returns -1 as the spec allows.
- Engine-wide decode limits are in `snxw_module.h` (`SNXW_MAX_*`); a module
  past one is refused with `SNXW_ERR_LIMIT`.

## 4. Resumable interpreter

The scheduler in sintranx will give programs time slices from a pool of
worker threads. So the interpreter must be able to stop at any instruction
boundary and continue later, possibly on another thread. Threads are not
part of this library yet; only the ability to stop and resume is.

Rules that make this possible:

1. **All interpreter state lives in one struct per instance**, not on the C
   stack: the value stack, the call-frame stack, the label (block) stack, the
   current function and the program counter.
2. **No C recursion for wasm calls.** A wasm `call` pushes a frame onto the
   frame stack in the struct and the main loop carries on. A `return` pops
   it. The C stack depth does not depend on the program.
3. **A fuel budget per run call.** `run(instance, fuel)` executes at most
   `fuel` instructions (or a weighted count; to be decided), then saves the
   pc and returns "budget used up". The next `run` continues at exactly that
   instruction. Fuel is checked at least at every branch back and every call,
   so a loop cannot run forever inside one slice.
4. **Host calls can park the instance.** When the program calls an import,
   the host function either returns results at once, or answers "park": the
   run returns "waiting in host call" with the frame already set up, and the
   host later supplies the results and calls `run` again.
5. **Run results:** finished (with results), trap (with code), budget used
   up, waiting in host call. Nothing else.

The struct design (types only) is the next item in `PLAN.md`. Draft of the
shape, to be made exact before any execution code is written:

```c
typedef struct
{
    uint32_t func_index;    /* function being executed */
    uint32_t pc;            /* offset into the function's code bytes */
    uint32_t locals_base;   /* index in the value stack of local 0 */
    uint32_t labels_base;   /* index in the label stack of this frame's first label */
} SnxwFrame;                /* DRAFT */

typedef struct
{
    uint64_t *values;       /* value stack; v128 takes two slots - DRAFT */
    uint32_t value_top;
    uint32_t value_cap;
    SnxwFrame *frames;
    uint32_t frame_top;
    uint32_t frame_cap;
    /* label stack, run status, pending host call, trap code ... */
} SnxwExec;                 /* DRAFT */
```

## 5. Host door

The host provides imported functions through a generic table: each entry is
a (module name, field name) pair, a function type, and a C function pointer
with a user pointer. The engine matches imports against this table at
instantiation (spec 4.5.4 "Instantiation" requires the types to match).

sintranx will offer one door for SINTRAN monitor calls ("make a call": a MON
number and the address of an argument block in the program's memory). The
name and signature of that import are **not decided** (see
`snx-format.md`, OPEN points), so the engine does not hard-code it: the door
is just one more entry in the host-function table.

## 6. Spec test suite

Correctness is proven by the official WebAssembly spec test suite
(`github.com/WebAssembly/testsuite`, `.wast` scripts), brought in later as a
git submodule or by a fetch script - never copied into this repository.
Every failing test is listed by name in `BUGS.md`; there is no tolerance count.

## 7. House rules for the code

C11 with GNU extensions, Tier A warnings, Allman braces, 4 spaces, 100
columns, functions of at most 100 lines, `snxw_` prefix on every public name,
every allocation checked, ASCII only, comments that state facts and cite the
spec section. `src/.clang-format` holds the format.
