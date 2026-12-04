# libwasmvm design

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
bytes --> decoder --> WasmvmModule --> validator --> instance --> interpreter
          (done)                       (done)        (done)       (done)
```

| Layer | Spec | What it does |
|-------|------|--------------|
| Decoder (`wasmvm_module.c`, `wasmvm_sections.c`, `wasmvm_segments.c`, `wasmvm_types.c`, `wasmvm_leb.c`) | chapter 5 | Reads the binary format; checks every count, LEB128 number, type code, length and the section order. Keeps function bodies as byte ranges. |
| Validator (`wasmvm_validate.c` module rules, `wasmvm_vbody.c` bodies) | chapter 3 | Index ranges, limits, constant expressions, C.refs, segments, start, exports; every instruction typed with the operand and control stacks of the spec appendix "Validation Algorithm". Builds side tables for the interpreter (below). |
| Instance (`wasmvm_instance.c`) | 4.5.4 | Imports bound through the host table (host functions and globals, or exports of other instances), memory, tables, globals, element and data segments; the start function is prepared as the first call. |
| Interpreter (`wasmvm_exec.c`, numerics in `wasmvm_numeric.c`, vector instructions in `wasmvm_simd.c`) | 4.3, 4.4 | Runs the validated bytes. Resumable (section 4). |

Validator side tables, kept in `WasmvmModule.meta` (`wasmvm_engine_internal.h`):
for every defined function the types of its locals, the largest operand
stack height, the deepest block nesting, and for each `block` and `if` the
byte position of its `else` and `end` (sorted by position; the interpreter
finds an entry by binary search). With these the interpreter never scans
forward and checks stack room once per call instead of once per push.

The decoder never prints and never exits. It returns a negative result code
and a `WasmvmError` with the byte offset and the section id where it stopped.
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
- A trap (spec 4.4 "trap") ends that call with a trap code. The host gets
  a result value; the engine never calls `abort`, never uses
  `setjmp`/`longjmp` across host code, and never touches other instances.
  The instance keeps its store (memory, tables, globals as the trap left
  them) and takes new calls, as the spec's store model requires.
- Who decides what a trap means: the ENGINE follows the spec (a trap ends
  the call; the instance stays usable). The HOST decides, as its own
  policy, what a trap means for its program (for example that it ends the program); it simply makes no further call
  and frees the instance. The engine does not carry that policy (owner,
  2026-12-04).
- Sharing between instances happens only when the host links them: a
  `WasmvmHostExport` offers a function, table, memory or global of one
  instance as an import of another (spec 4.5.4). The import is then that
  very object, not a copy (section 5).
- Limits set per instance by the host: maximum memory pages (each page is
  65536 bytes), maximum value-stack depth, maximum call depth,
  maximum table size. A module that asks for more is refused at instantiation,
  and `memory.grow` past the limit returns -1 as the spec allows.
- Engine-wide decode limits are in `wasmvm_module.h` (`WASMVM_MAX_*`); a module
  past one is refused with `WASMVM_ERR_LIMIT`.

## 4. Resumable interpreter

A host scheduler may give programs time slices from a pool of worker
threads. So the interpreter must be able to stop at any instruction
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
   `fuel` units (one per instruction; the bulk instructions pay by length,
   see "Bulk instructions" below), then saves the
   pc and returns "budget used up". The next `run` continues at exactly that
   instruction. Fuel is checked at least at every branch back and every call,
   so a loop cannot run forever inside one slice.
4. **Host calls can park the instance.** When the program calls an import,
   the host function either returns results at once, or answers "park": the
   run returns "waiting in host call" with the frame already set up, and the
   host later supplies the results and calls `run` again.
5. **Run results:** finished (with results), trap (with code), budget used
   up, waiting in host call. Nothing else.

How it is built (`wasmvm_engine_internal.h`, `wasmvm_exec.c`):

- **Value stack** `WasmvmSlot values[max_value_slots]`: one 128-bit slot
  (`lo`, `hi`) per value. Numbers and references use `lo` (i32/f32 in its
  low half; a funcref is a pointer to its function instance, an externref
  the host's value + 1, 0 = null); a v128 uses both halves, bytes 0-7 in
  `lo`. Every value is one slot, so locals, labels, branches, `drop` and
  `select` need no knowledge of the value's type. Each frame's locals sit
  on it, followed by its operands.
- **Public slots**: at the interface (`wasmvm_call`, `wasmvm_results`, host
  functions, `wasmvm_host_resume`, `wasmvm_global_get`) values are 64-bit
  slots as before, and a v128 takes two of them (`lo` first); the engine
  converts at those points (`wasmvm_to_public` / `wasmvm_from_public`).
- **Vector instructions** (`wasmvm_simd.c`, spec 4.4.3): plain portable C,
  lane by lane, no host SIMD intrinsics. Float lanes call the scalar
  operators of `wasmvm_numeric.c`, because the spec defines each float
  vector operator as the scalar one per lane; NaN, signed-zero and
  rounding behaviour is therefore the scalar behaviour.
- **Frame stack** `WasmvmFrame frames[max_frames]`: function index, `pc`
  (byte offset of the next instruction in the module buffer), base of its
  locals, base of its labels, result count.
- **Label stack** `WasmvmLabel labels[max_labels]`: where a branch goes on,
  the stack height under the block's parameters, how many values a branch
  carries, and whether it is a loop (a branch to a loop keeps the label).
- **State**: idle, ready (prepared or paused), parked, done, trapped.
- The three stacks are allocated once at instantiation from the host's
  limits. `wasmvm_enter` checks the callee's needs (locals + largest operand
  height, block depth, frame count) against them before it pushes a frame;
  running out is a trap (`WASMVM_TRAP_STACK_EXHAUSTED`, allowed by spec
  4.4.8 "call" resource exhaustion), never a crash.
- `wasmvm_run(inst, budget)` counts one unit per instruction and returns
  `WASMVM_RUN_BUDGET` with `pc` at the next instruction. Bulk instructions
  are the exception, below. The loop keeps `pc`
  and the stack top in C locals and writes them back before any return
  and before entering a call.
- A host function answers done (results go on the stack), park (the run
  returns `WASMVM_RUN_PARKED`; `wasmvm_host_resume` later pushes the results
  and the next `wasmvm_run` goes on after the `call`), or trap.
- Proof: every interpreter unit test runs its call twice, once with an
  unlimited budget and once with budget 1 per `wasmvm_run`, and compares
  status, trap code and results (`tsame` in `src/tests/test_build.c`).

### Bulk instructions: charged by length, split across run calls

`memory.fill`, `memory.copy`, `memory.init`, `table.fill`, `table.copy` and
`table.init` cost one unit per started 4096 bytes (memory) or 512 entries
(table, also 4096 bytes), at least one (`WASMVM_BULK_BYTES_PER_UNIT`,
`WASMVM_BULK_REFS_PER_UNIT`). So a copy of 1 MiB is 256 units, not 1, and
cannot keep a worker thread past its slice.

How: the instruction pops its operands and checks the bounds of the whole
range first; a trap is raised there, before any element is written (spec
2.0 sections 4.4.6 and 4.4.7: the 2.0 bulk instructions trap up front, they
never write part of the range). Then it moves the first piece, paid by the
instruction's own unit, and puts what is left in `inst->bulk` (`WasmvmBulk`:
kind, elements left, next destination and source index, fill value, the
memory or table). The loop pays one unit per further piece; when the budget
runs out, `wasmvm_run` returns `WASMVM_RUN_BUDGET` with `pc` already past the
instruction and the rest still in `inst->bulk`, and the next `wasmvm_run`
finishes it before it reads another instruction.

Chosen over charging the whole cost up front, because up front does not
meet the aim: a run with 1 unit left still has to do the whole copy at
once (or refuse to start it, and then a run of budget 1 never gets past
it). Splitting keeps a slice to at most 4096 bytes of copying past its
budget. It keeps exact spec results:

- traps come before any write, as above, so a trap never leaves a half-done
  range, and what is left after the check can no longer trap;
- a copy whose destination lies above its source goes from the high end,
  piece by piece, so every source element is read before it is written
  over: the same bytes as one `memmove` of the whole range;
- the paused state holds indexes, not pointers, and every piece reads the
  memory or table base again: a memory or table shared with another
  instance may be grown (and moved) by that instance between two runs;
- a run paused at budget 1 everywhere gives the same result as one
  uninterrupted run (unit tests `exec_bulk_budget`, `exec_bulk_budget_table`
  check the result through `tsame` and the exact unit count).

What a host must know: between two `wasmvm_run` calls a bulk instruction may
be half done. Another instance that shares the memory or table and runs in
that gap sees the half-done range. A wasm 2.0 program cannot see this on
its own (there are no threads in 2.0); only a host that interleaves
instances sharing memory can. `wasmvm_call` on the paused instance is refused
as for any budget pause, so the instance itself never sees it.

## 5. Linking instances (store model)

The spec keeps every function, table, memory and global in one store and a
module instance holds addresses into it (spec 4.2.3, 4.2.5). libwasmvm keeps
each object inside the instance that defined it and lets importers point at
it:

- **Function instances** (`WasmvmFuncInst`, spec 4.2.6): every instance has
  one record per function index - the owning instance and the index there.
  `funcs[x]` is the instance's own record, or, for an import of another
  instance's function, the exporter's record. A funcref value is a pointer
  to such a record, so a reference keeps its meaning in any table of any
  instance (`wasmvm_funcref_info` reads it).
- **Tables, memories, globals**: `tables[x]` and `memory` point at
  `WasmvmTableInst` / `WasmvmMemory` objects, `globals[x]` at a value cell;
  each is owned by the instance that defined it. `memory.grow` and
  `table.grow` change the shared object, so every importer sees the new
  size.
- **Calls across instances**: a frame records the instance that owns its
  function (`WasmvmFrame.owner`). Calling an imported function of another
  instance, or a funcref from another instance, pushes a frame owned by that
  instance onto the stacks of the instance the call was made on; the loop
  then uses the owner's code, globals, tables and memory (`Hot.cur`). There
  is still no C recursion, so budgets and parking work across instances.
- **Import matching** follows spec 3.2.8: equal function types; tables and
  memories by the limits rule on their current size and declared max;
  globals by type and mutability.
- **Failed instantiation**: when a segment traps, the segments before it
  have already been written, also into imported tables and memories, and
  may name functions of the failing instance (spec 4.5.4). So
  `wasmvm_instance_new` returns `WASMVM_ERR_TRAP` together with the instance;
  the host keeps it while the shared objects live.
- **Lifetime**: no reference counts. An instance must outlive every
  instance that imported from it, and every funcref that names its
  functions (BUGS.md, known limits).

## 6. Spec test suite

The official suite (github.com/WebAssembly/testsuite) is a git submodule at
`src/external/testsuite`, pinned to commit 49b5977 (2025-09-03), whose
top-level `.wast` files are byte for byte those of the spec repository's
`test/core` at tag `wg-2.0`. All 148 files run, the 58 `simd_*.wast`
included. `src/tools/run-spec.sh` converts each file
with `wast2json` of wabt (a tool on the build machine; CI downloads the
official 1.0.42 release and checks its sha256) and runs the command list
with `wasmvm_wast` (`src/tools/wasmvm_wast.c`, linked with the library, not
part of it). Every call runs with budget 1 per `wasmvm_run`, so pause and
resume are checked on every command. The `spec` ctest fails on any failure,
any file that cannot be converted or run, and when `wast2json` is missing.

Two places where libwasmvm follows the 2.0 suite or its runner applies a
general rule (BUGS.md B1 and B2, both closed by owner decision):

- An alignment exponent of 32 or more in a memarg is refused while decoding
  (`WASMVM_ERR_BAD_MEMARG`, malformed), as the 2.0 suite requires. The 2.0
  text reads memarg as two plain u32 numbers and would only make it
  invalid; this is a deliberate gap with the text.
- An `assert_invalid` written as a text module whose converter-made binary
  is malformed is counted as not applicable (printed by line, never a pass).

## 7. Debugging (planned, not built)

Owner decision, 2026-12-04. Nothing of this is built yet; outstanding work
is in PLAN.md section 5.

- **In the engine core: debug hooks only.** An inspect API (current
  position, call frames, locals, value stack, memory, globals),
  breakpoints and single-step, and a "stopped" event to the host. A stop
  works the way a host call parks today (section 4, rule 4): `wasmvm_run`
  returns with the instance's state saved, the host looks at it through the
  inspect API, and the next `wasmvm_run` goes on. No network, no threads
  and no JSON in the core.
- **Two optional add-on libraries in this repository, built on the core:**
  a DWARF source-line reader (address to file and line, from the
  `.debug_*` custom sections), and a DAP adapter (Debug Adapter Protocol)
  built on libdap, printing numbers in octal by default with the radix
  selectable.
- A host's own debugger reuses these pieces rather than its own copy.

## 8. Add-ons

The engine knows nothing of any add-on. An add-on is a separate library
target in this repository, built on the engine (it may use the engine's
private headers, since it is built from the same source), with
its own header under `include/wasmvm/` and its own result codes (-100 and
below). Today there is one: the `.snx` reader for sintranx programs
(`src/addons/snx/`, library `libwasmvm_snx`), described in
[snx-format.md](snx-format.md).
